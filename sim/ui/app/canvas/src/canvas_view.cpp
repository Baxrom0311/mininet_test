#include "netlab/ui/canvas/canvas_view.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include "netlab/ui/commands.hpp"
#include "netlab/ui/frame/selection.hpp"

namespace netlab::ui::canvas {
namespace {

// Icons are a fixed size in PIXELS rather than in model units, so that they stay legible at every
// zoom and so that the hit radii - which are model units divided by the scale, i.e. a constant
// number of pixels - describe exactly the circle the user can see. An icon that scaled with the
// sheet would be a target the hit test agrees with at 1:1 and nowhere else.
constexpr double kNodePixels = 24.0;    // 2 x HitParams::node_radius
constexpr double kSubnetPixels = 32.0;  // 2 x HitParams::subnet_radius
// Below this zoom a name is unreadable and there may be thousands of them, so they are left out.
constexpr double kLabelScale = 0.5;
// How much room there is around the content, in model units, so that an object on the edge can be
// dragged outwards and a new one placed beside it.
constexpr double kMargin = 120.0;
// A sheet is never smaller than this, so that an empty scope is still something to click on.
constexpr double kMinSheet = 600.0;
// A band smaller than this many pixels in both directions is a click, not a band.
constexpr int kBandSlop = 3;
// Everything a pixel coordinate is clamped to before it becomes an int. A document is allowed to
// hold any double at all, including an infinity, and `static_cast<int>` of one is undefined
// behaviour - which is a crash in a repaint rather than a complaint in the status area.
constexpr double kPixelLimit = 1.0e7;
// How far out a MODEL coordinate may be and still take part in the sheet's bounding box.
//
// This is not tidiness, it is the difference between a usable canvas and a dead one. The box the
// scroll bars span is the min and max of the objects' own coordinates, and `origin()` is
// `content_.x0` plus a bounded scroll offset - so one node at 1e300 puts `content_.x0` at
// -1e300, every other object's pixel at about 1e300, and NOTHING on the sheet can be clicked,
// moved or deleted any more. `model::validate` asks a coordinate to be finite and nothing else,
// so that document is VALID: the status area says so while the editor is unusable, and a unit
// mix-up is all it takes.
//
// So a coordinate too far out to put on a sheet is left out of the bounds exactly as a
// non-finite one is, and for the same reason. The value is `kPixelLimit`, which is the longest
// scroll bar this view can have: a box wider than that in model units could not be scrolled
// across at 1:1 even if it were kept, so keeping it buys nothing and costs the sheet. The object
// is still in the layout, still in `Select all`, and still deletable - it is simply not
// somewhere the pointer can go, which is the truth about it.
constexpr double kCoordLimit = kPixelLimit;

bool finite(const ui::Point& p) { return std::isfinite(p.x) && std::isfinite(p.y); }

// Whether a point can take part in the sheet's extent: finite, and near enough to be addressed.
bool boundable(const ui::Point& p) {
    return finite(p) && std::abs(p.x) <= kCoordLimit && std::abs(p.y) <= kCoordLimit;
}

bool has_subnet(const model::Model& m, const std::string& name) {
    for (const model::Subnet& s : m.subnets) {
        if (s.name == name) return true;
    }
    return false;
}

const model::Subnet* subnet_of(const model::Model& m, const std::string& name) {
    for (const model::Subnet& s : m.subnets) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

// How far outside the viewport a painted coordinate may be before it is clamped. A model may hold
// a node at 1e300, and the whole point of this editor is that it SHOWS an invalid document rather
// than refusing to; a raster engine asked to draw a line a billion pixels long is slow enough to
// look like a hang. The clamp is three orders of magnitude outside any window, so the slope error
// it introduces in the part the user can see is far under a pixel.
constexpr double kDrawLimit = 40000.0;

QPointF clamp_px(QPointF p) {
    return QPointF(std::clamp(std::isfinite(p.x()) ? p.x() : 0.0, -kDrawLimit, kDrawLimit),
                   std::clamp(std::isfinite(p.y()) ? p.y() : 0.0, -kDrawLimit, kDrawLimit));
}

int to_int(double v) {
    if (!std::isfinite(v)) return 0;
    return static_cast<int>(std::clamp(v, -kPixelLimit, kPixelLimit));
}

// Orders a layout the way `layout_of_scope` returns it, so that a lookup is a binary search.
bool before(const ui::ScopeItem& i, const ui::ObjectRef& r) { return i.ref < r; }

ui::ObjectKind kind_of(frame::Selection::Kind k) {
    switch (k) {
        case frame::Selection::Kind::Link: return ui::ObjectKind::Link;
        case frame::Selection::Kind::Subnet: return ui::ObjectKind::Subnet;
        default: return ui::ObjectKind::Node;
    }
}

}  // namespace

CanvasView::CanvasView(frame::DocumentHost& host, QWidget* parent)
    : QAbstractScrollArea(parent), host_(host) {
    setObjectName(QStringLiteral("canvas.view"));
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setMouseTracking(true);
    viewport()->setBackgroundRole(QPalette::Base);
    rebuild();
}

CanvasView::~CanvasView() = default;

// --- what the document is doing ----------------------------------------------------------

void CanvasView::rebuild() {
    // Where the viewport is looking, in model units, BEFORE anything is recomputed. The scroll
    // bars span the content's bounding box, and a drag that takes an object past the edge of it
    // moves that box - so a view that only re-ranged the bars would slide sideways under the
    // pointer, which during a drag is a feedback loop between the pointer and the thing it is
    // holding.
    const ui::Point looking_at = origin();

    // The scope is held by NAME and looked up again here, because a command can take it away: a
    // document whose subnet is gone must not leave the canvas showing a scope that is not there,
    // with no way back to the top.
    bool scope_moved = false;
    if (!scope_.empty() && !has_subnet(model(), scope_)) {
        scope_.clear();
        scope_moved = true;  // announced at the end, with everything else already consistent
    }

    items_ = ui::layout_of_scope(model(), scope_);

    const ui::Selection was = selection_;
    selection_.prune(model());
    // And what is no longer DRAWN here goes too: an object moved into another subnet is not on
    // this sheet, and a highlight on a sheet the user is not looking at is a lie.
    if (!selection_.empty()) {
        ui::Selection kept;
        for (const ui::ObjectRef& r : selection_.refs()) {
            if (item(r) != nullptr) kept.add(r);
        }
        selection_ = std::move(kept);
    }
    // The other name this view holds across an edit is the FIRST end of a link being drawn, and
    // it gets the same treatment as the selection: a name is only a handle, and a delete takes
    // one away. Keeping it would make the user's next click the second end of a link from an
    // object that is not there - an `AddLink` the document refuses, reported as an error for a
    // gesture the user had already been given no sign of (the dotted preview line is gone, since
    // there is nothing to draw it from). Dropping it here makes that click what the user means
    // by it: the first end of a new link.
    if (!link_from_.empty() && item(ui::ObjectRef{ui::ObjectKind::Node, link_from_}) == nullptr) {
        const QString lost = QString::fromStdString(link_from_);
        link_from_.clear();
        Q_EMIT status_message(
            QStringLiteral("'%1' is no longer here, so the link was not started; "
                           "click the end you want")
                .arg(lost));
    }
    // Keeping the viewport where it is looking is what stops the sheet sliding under a drag -
    // but only while it is the SAME sheet. When the scope has fallen back to the top level the
    // old origin is a position in a sheet that is gone, and restoring it drops the user on
    // whatever part of the top level happens to share those coordinates, which is usually
    // nothing at all. A fallback lands where `set_scope` lands: at the corner of the content.
    recompute_content(!scope_moved);
    update_scrollbars();
    set_origin(scope_moved ? ui::Point{content_.x0, content_.y0} : looking_at);
    viewport()->update();
    if (scope_moved) Q_EMIT scope_changed();
    emit_if_selection_moved(was);
}

void CanvasView::document_reloaded() {
    cancel_gesture();
    arm_select();
    const ui::Selection was = selection_;
    selection_.clear();
    const bool scope_moved = !scope_.empty();
    scope_.clear();
    scale_ = 1.0;
    items_ = ui::layout_of_scope(model(), scope_);
    recompute_content(false);
    update_scrollbars();
    set_origin(ui::Point{content_.x0, content_.y0});
    viewport()->update();
    if (scope_moved) Q_EMIT scope_changed();
    emit_if_selection_moved(was);
}

void CanvasView::emit_if_selection_moved(const ui::Selection& before_sel) {
    if (selection_ != before_sel) Q_EMIT selection_changed();
}

// --- scope -------------------------------------------------------------------------------

void CanvasView::set_scope(std::string name) {
    if (!name.empty()) {
        if (!has_subnet(model(), name)) {
            Q_EMIT status_message(
                QStringLiteral("there is no subnet called '%1'").arg(QString::fromStdString(name)));
            name.clear();
        }
    }
    if (name == scope_) return;
    cancel_gesture();
    scope_ = std::move(name);
    const ui::Selection was = selection_;
    // A selection belongs to the sheet it was made on. Carrying it across would leave the
    // inspector showing an object this canvas is not drawing.
    selection_.clear();
    items_ = ui::layout_of_scope(model(), scope_);
    recompute_content(false);
    update_scrollbars();
    set_origin(ui::Point{content_.x0, content_.y0});
    viewport()->update();
    Q_EMIT scope_changed();
    emit_if_selection_moved(was);
}

std::vector<std::string> CanvasView::scope_chain() const {
    std::vector<std::string> chain;
    std::string cur = scope_;
    // Bounded twice over. A cycle is a model the loader refuses, but an editor holds one between
    // two commands and the frame's own outline had to be fixed twice for exactly this shape: the
    // walk stops at a subnet it has already been through, so no step is ever shown twice, and the
    // subnet count is the backstop.
    for (std::size_t guard = 0; guard <= model().subnets.size() && !cur.empty(); ++guard) {
        if (std::find(chain.begin(), chain.end(), cur) != chain.end()) break;
        chain.push_back(cur);
        const model::Subnet* s = subnet_of(model(), cur);
        if (s == nullptr) break;
        cur = s->parent;
    }
    std::reverse(chain.begin(), chain.end());
    chain.insert(chain.begin(), std::string{});  // the top level is the front of every chain
    return chain;
}

bool CanvasView::scope_chain_broken() const {
    std::string cur = scope_;
    for (std::size_t guard = 0; guard <= model().subnets.size(); ++guard) {
        if (cur.empty()) return false;  // it reached the top level, which is a whole chain
        const model::Subnet* s = subnet_of(model(), cur);
        if (s == nullptr) return true;  // a parent that is not in the model
        cur = s->parent;
    }
    return true;  // longer than the subnet count: the chain closes into a cycle
}

bool CanvasView::go_up() {
    if (scope_.empty()) return false;
    // When the chain out of here does not reach the top level - a cycle, or a parent that is not
    // in the document - "up" goes straight to the top. Up means towards the top, and in a broken
    // chain nothing above is on the way there: stepping to the parent of a subnet inside a cycle
    // walks round the cycle for as long as the user keeps pressing, which is a window that never
    // lets them out of a document the validator is already complaining about.
    if (scope_chain_broken()) {
        set_scope(std::string{});
        return true;
    }
    const std::vector<std::string> chain = scope_chain();
    // The chain is [top, ..., parent, scope], so the parent is the one before the end.
    set_scope(chain.size() >= 2 ? chain[chain.size() - 2] : std::string{});
    return true;
}

// --- selection ---------------------------------------------------------------------------

void CanvasView::select_all() {
    const ui::Selection was = selection_;
    selection_.clear();
    for (const ui::ScopeItem& i : items_) selection_.add(i.ref);
    viewport()->update();
    emit_if_selection_moved(was);
}

void CanvasView::clear_selection() {
    const ui::Selection was = selection_;
    selection_.clear();
    viewport()->update();
    emit_if_selection_moved(was);
}

void CanvasView::set_selection(ui::Selection s) {
    const ui::Selection was = selection_;
    selection_ = std::move(s);
    viewport()->update();
    emit_if_selection_moved(was);
}

// --- zoom and pan ------------------------------------------------------------------------

ui::Point CanvasView::origin() const {
    return ui::Point{content_.x0 + static_cast<double>(horizontalScrollBar()->value()) / scale_,
                     content_.y0 + static_cast<double>(verticalScrollBar()->value()) / scale_};
}

void CanvasView::set_origin(ui::Point p) {
    if (!finite(p)) return;
    horizontalScrollBar()->setValue(to_int((p.x - content_.x0) * scale_));
    verticalScrollBar()->setValue(to_int((p.y - content_.y0) * scale_));
}

QPointF CanvasView::to_pixel(ui::Point p) const {
    const ui::Point o = origin();
    return QPointF((p.x - o.x) * scale_, (p.y - o.y) * scale_);
}

ui::Point CanvasView::to_model(QPointF px) const {
    const ui::Point o = origin();
    return ui::Point{o.x + px.x() / scale_, o.y + px.y() / scale_};
}

ui::HitParams CanvasView::hit_params() const {
    ui::HitParams p;  // the model-unit defaults, which are the pixel sizes at 1:1
    p.node_radius /= scale_;
    p.link_tolerance /= scale_;
    p.subnet_radius /= scale_;
    return p;
}

void CanvasView::set_scale(double s, QPoint anchor_px) {
    if (!std::isfinite(s)) return;
    s = std::clamp(s, kMinScale, kMaxScale);
    if (s == scale_) return;
    const ui::Point held = to_model(QPointF(anchor_px));
    scale_ = s;
    if (finite(held)) {
        const ui::Point want{held.x - static_cast<double>(anchor_px.x()) / scale_,
                             held.y - static_cast<double>(anchor_px.y()) / scale_};
        // The sheet has to be able to SHOW where the zoom wants to look before the scroll bars
        // are asked to go there, or the value is clamped and the point under the pointer moves.
        grow_content_to_view(want);
        update_scrollbars();
        set_origin(want);
    } else {
        update_scrollbars();
    }
    viewport()->update();
}

void CanvasView::zoom_in() {
    set_scale(scale_ * 1.25, QPoint(viewport()->width() / 2, viewport()->height() / 2));
}

void CanvasView::zoom_out() {
    set_scale(scale_ / 1.25, QPoint(viewport()->width() / 2, viewport()->height() / 2));
}

void CanvasView::zoom_reset() {
    set_scale(1.0, QPoint(viewport()->width() / 2, viewport()->height() / 2));
}

void CanvasView::zoom_to_fit() {
    // The content box, not the padded sheet: the padding exists for dragging, not for looking at.
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    bool any = false;
    for (const ui::ScopeItem& i : items_) {
        for (const ui::Point& p : {i.a, i.b}) {
            // The same rule the bounding box uses: an object too far out to be addressed is not
            // one to fit to either, or a single node at 1e300 would make `Zoom to fit` mean
            // "zoom all the way out and show nothing".
            if (!boundable(p)) continue;
            if (!any) {
                x0 = x1 = p.x;
                y0 = y1 = p.y;
                any = true;
                continue;
            }
            x0 = std::min(x0, p.x);
            y0 = std::min(y0, p.y);
            x1 = std::max(x1, p.x);
            y1 = std::max(y1, p.y);
        }
    }
    if (!any) {
        zoom_reset();
        return;
    }
    const double pad = 20.0;
    const double w = std::max(x1 - x0 + 2.0 * pad, 1.0);
    const double h = std::max(y1 - y0 + 2.0 * pad, 1.0);
    // The room kept for an icon and its label is in PIXELS, because that is what they are drawn
    // in: a margin in model units would be the right size at one zoom and the wrong size at every
    // other, and the first render of this editor showed a subnet's name running off the edge.
    const double room_w = std::max(static_cast<double>(viewport()->width()) - 140.0, 40.0);
    const double room_h = std::max(static_cast<double>(viewport()->height()) - 60.0, 40.0);
    const double want = std::min(room_w / w, room_h / h);
    scale_ = std::clamp(std::isfinite(want) ? want : 1.0, kMinScale, kMaxScale);
    // Back to the objects' own box: a fit after a long session of panning should not be a fit to
    // everywhere the user has ever looked.
    recompute_content(false);
    update_scrollbars();
    // Centre what was measured, rather than the sheet: a scope whose objects sit in one corner of
    // a large sheet should fill the window, not sit in a corner of it.
    const double cx = (x0 + x1) / 2.0;
    const double cy = (y0 + y1) / 2.0;
    set_origin(ui::Point{cx - static_cast<double>(viewport()->width()) / (2.0 * scale_),
                         cy - static_cast<double>(viewport()->height()) / (2.0 * scale_)});
    viewport()->update();
}

void CanvasView::grow_content_to_view(ui::Point o) {
    if (!finite(o)) return;
    const double vw = static_cast<double>(viewport()->width()) / scale_;
    const double vh = static_cast<double>(viewport()->height()) / scale_;
    content_.x0 = std::min(content_.x0, o.x);
    content_.y0 = std::min(content_.y0, o.y);
    content_.x1 = std::max(content_.x1, o.x + vw);
    content_.y1 = std::max(content_.y1, o.y + vh);
    clamp_content();
}

// The box never reaches further out than a scroll bar can address. `origin()` is `content_.x0`
// plus a bounded offset, so a corner a long way out is an origin a long way out, and then every
// pixel this view computes is a long way out as well - see `kCoordLimit`.
void CanvasView::clamp_content() {
    content_.x0 = std::clamp(content_.x0, -kCoordLimit, kCoordLimit);
    content_.y0 = std::clamp(content_.y0, -kCoordLimit, kCoordLimit);
    content_.x1 = std::clamp(content_.x1, -kCoordLimit, kCoordLimit);
    content_.y1 = std::clamp(content_.y1, -kCoordLimit, kCoordLimit);
    // A sheet is still never smaller than one window's worth, even when the clamp has squeezed
    // it to nothing because everything in the scope is out past the limit.
    if (content_.x1 - content_.x0 < kMinSheet) content_.x1 = content_.x0 + kMinSheet;
    if (content_.y1 - content_.y0 < kMinSheet) content_.y1 = content_.y0 + kMinSheet;
}

// The box the scroll bars span: what is drawn in this scope, padded, and never empty.
//
// `keep_view` unions it with the rectangle the viewport is looking at, and that is not a detail.
// The box is derived from the objects' own coordinates, so dragging the leftmost node to the
// right SHRINKS it on the left - and a scroll bar whose range has shrunk clamps its value, which
// moves the origin, which moves where the pointer points, while the pointer is holding something.
// The node then runs away from the pointer. Keeping what is on screen inside the box means the
// origin is always representable and never has to be clamped.
void CanvasView::recompute_content(bool keep_view) {
    const ui::Point look = origin();
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    bool any = false;
    for (const ui::ScopeItem& i : items_) {
        // A non-finite coordinate is a document the validator is already complaining about. It is
        // left out of the bounds rather than allowed to turn them into NaN, which would take the
        // scroll bars and every later conversion with it. A coordinate that is finite but out
        // past `kCoordLimit` is left out for the same reason and a worse one: the validator does
        // NOT complain about that one, and keeping it would put the origin out there with it and
        // make every other object on the sheet unclickable.
        for (const ui::Point& p : {i.a, i.b}) {
            if (!boundable(p)) continue;
            if (!any) {
                x0 = x1 = p.x;
                y0 = y1 = p.y;
                any = true;
                continue;
            }
            x0 = std::min(x0, p.x);
            y0 = std::min(y0, p.y);
            x1 = std::max(x1, p.x);
            y1 = std::max(y1, p.y);
        }
    }
    if (!any) {
        content_ = ui::Rect{0.0, 0.0, kMinSheet, kMinSheet};
    } else {
        content_ = ui::Rect{x0 - kMargin, y0 - kMargin, x1 + kMargin, y1 + kMargin};
        if (content_.x1 - content_.x0 < kMinSheet) content_.x1 = content_.x0 + kMinSheet;
        if (content_.y1 - content_.y0 < kMinSheet) content_.y1 = content_.y0 + kMinSheet;
    }
    clamp_content();
    if (keep_view) grow_content_to_view(look);  // which clamps again
}

void CanvasView::update_scrollbars() {
    const int w = viewport()->width();
    const int h = viewport()->height();
    const double cw = std::clamp((content_.x1 - content_.x0) * scale_, 0.0, kPixelLimit);
    const double ch = std::clamp((content_.y1 - content_.y0) * scale_, 0.0, kPixelLimit);
    horizontalScrollBar()->setPageStep(w);
    verticalScrollBar()->setPageStep(h);
    horizontalScrollBar()->setSingleStep(std::max(1, w / 16));
    verticalScrollBar()->setSingleStep(std::max(1, h / 16));
    horizontalScrollBar()->setRange(0, std::max(0, to_int(cw) - w));
    verticalScrollBar()->setRange(0, std::max(0, to_int(ch) - h));
}

void CanvasView::scrollContentsBy(int dx, int dy) {
    (void)dx;
    (void)dy;
    viewport()->update();
}

void CanvasView::resizeEvent(QResizeEvent* event) {
    QAbstractScrollArea::resizeEvent(event);
    update_scrollbars();
}

// --- tools -------------------------------------------------------------------------------

void CanvasView::arm_select() {
    tool_ = Tool::Select;
    armed_.clear();
    link_from_.clear();
    viewport()->update();
}

void CanvasView::arm_place_node(QString palette_name) {
    tool_ = Tool::PlaceNode;
    armed_ = std::move(palette_name);
    link_from_.clear();
    viewport()->update();
}

void CanvasView::arm_place_link(QString palette_name) {
    tool_ = Tool::PlaceLink;
    armed_ = std::move(palette_name);
    link_from_.clear();
    viewport()->update();
}

// --- the layout this view is holding ------------------------------------------------------

const ui::ScopeItem* CanvasView::item(const ui::ObjectRef& r) const {
    const auto it = std::lower_bound(items_.begin(), items_.end(), r, before);
    if (it == items_.end() || !(it->ref == r)) return nullptr;
    return &*it;
}

std::optional<ui::Point> CanvasView::item_position(const ui::ObjectRef& r) const {
    const ui::ScopeItem* i = item(r);
    if (i == nullptr) return std::nullopt;
    return i->at;
}

std::optional<ui::ObjectRef> CanvasView::invalid_object() const {
    const ui::Validity& v = host_.validity();
    if (v.valid || v.object.empty()) return std::nullopt;
    // The validator's path is positional (`nodes[12].x`); the frame already owns turning one into
    // the object it is about, and there is no reason for a second resolver here.
    const frame::Selection s = frame::object_at_path(model(), v.object);
    if (s.empty()) return std::nullopt;
    const ui::ObjectRef r{kind_of(s.kind), s.object};
    return item(r) == nullptr ? std::nullopt : std::optional<ui::ObjectRef>{r};
}

// --- painting ----------------------------------------------------------------------------

void CanvasView::paintEvent(QPaintEvent* event) {
    QPainter p(viewport());
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(event->rect(), palette().color(QPalette::Base));
    paint_grid(p);
    paint_links(p);
    paint_objects(p);
    paint_overlays(p);
}

void CanvasView::paint_grid(QPainter& p) {
    // One decade of model units whose pixel step lands between 8 and 80, so the grid is a usable
    // reference at every zoom and is never a solid fill.
    double step = 1.0;
    while (step * scale_ < 8.0) step *= 10.0;
    while (step * scale_ > 80.0) step /= 10.0;
    const ui::Point o = origin();
    if (!finite(o) || !std::isfinite(step) || step <= 0.0) return;
    const double w = static_cast<double>(viewport()->width());
    const double h = static_cast<double>(viewport()->height());
    QColor line = palette().color(QPalette::Text);
    line.setAlpha(28);
    p.setPen(QPen(line, 1.0));
    const double first_x = std::ceil(o.x / step) * step;
    const double first_y = std::ceil(o.y / step) * step;
    if (!std::isfinite(first_x) || !std::isfinite(first_y)) return;
    // The line count is bounded as well as the condition: `x += step` does not move x at all when
    // x is 1e300 and step is 10, so the condition alone would never end. The model is allowed to
    // hold a coordinate like that, and a repaint is not allowed to hang on one.
    const int limit = to_int(std::max(w, h) / 8.0) + 2;
    for (int n = 0; n < limit; ++n) {
        const double px = (first_x + static_cast<double>(n) * step - o.x) * scale_;
        if (!std::isfinite(px) || px > w) break;
        p.drawLine(QPointF(px, 0.0), QPointF(px, h));
    }
    for (int n = 0; n < limit; ++n) {
        const double py = (first_y + static_cast<double>(n) * step - o.y) * scale_;
        if (!std::isfinite(py) || py > h) break;
        p.drawLine(QPointF(0.0, py), QPointF(w, py));
    }
}

void CanvasView::paint_links(QPainter& p) {
    const QRectF vp(0.0, 0.0, static_cast<double>(viewport()->width()),
                    static_cast<double>(viewport()->height()));
    const QColor wire = palette().color(QPalette::Text);
    const QColor picked = palette().color(QPalette::Highlight);
    for (const ui::ScopeItem& i : items_) {
        if (i.ref.kind != ui::ObjectKind::Link) continue;
        if (!finite(i.a) || !finite(i.b)) continue;  // an invalid document: nothing to draw
        const QPointF a = clamp_px(to_pixel(i.a));
        const QPointF b = clamp_px(to_pixel(i.b));
        if (!QRectF(a, b).normalized().adjusted(-4.0, -4.0, 4.0, 4.0).intersects(vp)) continue;
        const bool on = selection_.contains(i.ref);
        p.setPen(QPen(on ? picked : wire, on ? 3.0 : 1.5));
        p.drawLine(a, b);
    }
}

void CanvasView::paint_objects(QPainter& p) {
    const QRectF vp(0.0, 0.0, static_cast<double>(viewport()->width()),
                    static_cast<double>(viewport()->height()));
    const QColor ink = palette().color(QPalette::Text);
    const QColor fill = palette().color(QPalette::Button);
    const QColor picked = palette().color(QPalette::Highlight);
    const bool labels = scale_ >= kLabelScale;
    for (const ui::ScopeItem& i : items_) {
        if (i.ref.kind == ui::ObjectKind::Link) continue;
        if (!finite(i.at)) continue;
        const bool is_subnet = i.ref.kind == ui::ObjectKind::Subnet;
        const double size = is_subnet ? kSubnetPixels : kNodePixels;
        const QPointF c = clamp_px(to_pixel(i.at));
        const QRectF box(c.x() - size / 2.0, c.y() - size / 2.0, size, size);
        if (!box.adjusted(-2.0, -2.0, 2.0, 2.0).intersects(vp)) continue;
        const bool on = selection_.contains(i.ref);
        p.setPen(QPen(on ? picked : ink, on ? 2.5 : 1.2));
        p.setBrush(fill);
        if (is_subnet) {
            // A subnet stands for a whole network, so it is drawn as a container: a rounded box
            // with a second outline inside it. A node is a single thing and is drawn as one.
            p.drawRoundedRect(box, 5.0, 5.0);
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(box.adjusted(4.0, 4.0, -4.0, -4.0), 3.0, 3.0);
        } else {
            p.drawEllipse(box);
        }
        if (labels) {
            p.setPen(ink);
            p.drawText(QPointF(c.x() + size / 2.0 + 3.0, c.y() + 4.0),
                       QString::fromStdString(i.ref.name));
        }
    }
}

void CanvasView::paint_overlays(QPainter& p) {
    // What the validator is complaining about, if it is on this sheet. The frame says so in
    // words in the status area; this is the object it is talking about.
    if (const std::optional<ui::ObjectRef> bad = invalid_object()) {
        const ui::ScopeItem* i = item(*bad);
        if (i != nullptr && finite(i->at)) {
            const double size = bad->kind == ui::ObjectKind::Subnet ? kSubnetPixels : kNodePixels;
            const QPointF c = clamp_px(to_pixel(i->at));
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(203, 60, 44), 2.0, Qt::DashLine));
            p.drawEllipse(QRectF(c.x() - size / 2.0 - 5.0, c.y() - size / 2.0 - 5.0, size + 10.0,
                                 size + 10.0));
        }
    }
    if (band_live_) {
        QColor band = palette().color(QPalette::Highlight);
        p.setPen(QPen(band, 1.0, Qt::DashLine));
        band.setAlpha(40);
        p.setBrush(band);
        p.drawRect(QRectF(press_px_, pointer_px_).normalized());
    }
    if (tool_ == Tool::PlaceLink && !link_from_.empty()) {
        const std::optional<ui::Point> from =
            item_position(ui::ObjectRef{ui::ObjectKind::Node, link_from_});
        if (from && finite(*from)) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(palette().color(QPalette::Highlight), 1.5, Qt::DotLine));
            p.drawLine(clamp_px(to_pixel(*from)), pointer_px_);
        }
    }
}

// --- the pointer -------------------------------------------------------------------------

void CanvasView::mousePressEvent(QMouseEvent* event) {
    pointer_px_ = event->position();
    if (event->button() == Qt::MiddleButton) {
        gesture_ = Gesture::Pan;
        pan_from_ = event->position().toPoint();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mousePressEvent(event);
        return;
    }
    setFocus(Qt::MouseFocusReason);
    press_px_ = event->position();
    press_model_ = to_model(press_px_);
    if (!finite(press_model_)) return;

    if (tool_ == Tool::PlaceNode) {
        Q_EMIT place_node_requested(armed_, press_model_.x, press_model_.y);
        return;
    }
    if (tool_ == Tool::PlaceLink) {
        const std::optional<ui::ObjectRef> hit =
            ui::hit_test(model(), scope_, press_model_, hit_params());
        if (!hit) {
            Q_EMIT status_message(QStringLiteral("a link has to end on a node"));
            return;
        }
        if (hit->kind != ui::ObjectKind::Node) {
            // A subnet icon is not an endpoint: `Link::a` and `Link::b` are node names, and the
            // node the user means is on the sheet inside it.
            Q_EMIT status_message(
                QStringLiteral("a link ends on a node; open '%1' and pick one inside it")
                    .arg(QString::fromStdString(hit->name)));
            return;
        }
        if (link_from_.empty()) {
            link_from_ = hit->name;
            Q_EMIT status_message(QStringLiteral("from %1 - now click the other end")
                                      .arg(QString::fromStdString(link_from_)));
            viewport()->update();
            return;
        }
        if (hit->name == link_from_) {
            Q_EMIT status_message(QStringLiteral("a link cannot end where it starts"));
            return;
        }
        const QString a = QString::fromStdString(link_from_);
        link_from_.clear();
        Q_EMIT place_link_requested(armed_, a, QString::fromStdString(hit->name));
        return;
    }

    const std::optional<ui::ObjectRef> hit =
        ui::hit_test(model(), scope_, press_model_, hit_params());
    const bool add = (event->modifiers() & Qt::ShiftModifier) != 0;
    if (!hit) {
        const ui::Selection was = selection_;
        if (!add) selection_.clear();
        gesture_ = Gesture::Band;
        band_live_ = false;  // not until the pointer actually moves
        viewport()->update();
        emit_if_selection_moved(was);
        return;
    }
    const ui::Selection was = selection_;
    if (add) {
        selection_.toggle(*hit);
        gesture_ = Gesture::None;  // a shift-click adds to the selection; it does not drag
        viewport()->update();
        emit_if_selection_moved(was);
        return;
    }
    if (!selection_.contains(*hit)) {
        selection_.clear();
        selection_.add(*hit);
    }
    if (hit->kind == ui::ObjectKind::Link) {
        // A link has no position of its own - it is the segment between its ends - so there is
        // nothing to drag. Moving a link means moving a node.
        gesture_ = Gesture::None;
    } else {
        gesture_ = Gesture::Drag;
        drag_ref_ = *hit;
        const std::optional<ui::Point> at = item_position(drag_ref_);
        drag_origin_ = at.value_or(press_model_);
        drag_submitted_ = false;
        if (selection_.size() > 1) {
            // One command moves one object and `MoveNode::absorb` only merges moves of the same
            // object, so a drag of several would be one undo entry per object per mouse event.
            // That wants a command that moves a SET, which `sim/ui/core` does not have.
            Q_EMIT status_message(QStringLiteral("dragging moves one object at a time"));
        }
    }
    viewport()->update();
    emit_if_selection_moved(was);
}

void CanvasView::mouseMoveEvent(QMouseEvent* event) {
    pointer_px_ = event->position();
    switch (gesture_) {
        case Gesture::Pan: {
            const QPoint now = event->position().toPoint();
            const QPoint d = now - pan_from_;
            pan_from_ = now;
            horizontalScrollBar()->setValue(horizontalScrollBar()->value() - d.x());
            verticalScrollBar()->setValue(verticalScrollBar()->value() - d.y());
            return;
        }
        case Gesture::Band:
            if (!band_live_ && (std::abs(event->position().x() - press_px_.x()) > kBandSlop ||
                                std::abs(event->position().y() - press_px_.y()) > kBandSlop)) {
                band_live_ = true;
            }
            if (band_live_) viewport()->update();
            return;
        case Gesture::Drag:
            drag_to(event->position());
            return;
        case Gesture::None:
            if (tool_ == Tool::PlaceLink && !link_from_.empty()) viewport()->update();
            return;
    }
}

void CanvasView::drag_to(QPointF at) {
    // A gesture does not begin until the pointer has actually gone somewhere. Without this, a
    // hand that moves one pixel between pressing and releasing has moved the node one pixel,
    // marked the document modified and put an undo entry on the stack - which is the same defect
    // as a click producing a move to where the node already is, arriving one pixel later.
    if (!drag_submitted_ && std::abs(at.x() - press_px_.x()) <= kBandSlop &&
        std::abs(at.y() - press_px_.y()) <= kBandSlop) {
        return;
    }
    const ui::Point now = to_model(at);
    if (!finite(now) || !finite(press_model_) || !finite(drag_origin_)) return;
    const ui::Point target{drag_origin_.x + (now.x - press_model_.x),
                           drag_origin_.y + (now.y - press_model_.y)};
    if (!finite(target)) return;
    // The object is looked up again by name on every move, and the drag ends quietly if it has
    // gone: a command from another view can delete what the pointer is holding.
    if (item(drag_ref_) == nullptr) {
        gesture_ = Gesture::None;
        return;
    }
    ui::CommandPtr c;
    if (drag_ref_.kind == ui::ObjectKind::Subnet) {
        c = std::make_unique<ui::MoveSubnet>(drag_ref_.name, target.x, target.y);
    } else {
        c = std::make_unique<ui::MoveNode>(drag_ref_.name, target.x, target.y);
    }
    // THE FIRST move of the gesture goes through `submit` and every later one through
    // `submit_coalescing`, which is what makes the whole drag one undo entry: only this view
    // knows where the gesture began. A move that changes nothing answers `NothingToDo` and is
    // not an edit at all, so a press and a release at one place leaves no entry behind.
    const ui::EditError e = drag_submitted_ ? host_.submit_coalescing(std::move(c))
                                            : host_.submit(std::move(c));
    if (e == ui::EditError::Ok) {
        drag_submitted_ = true;
        return;
    }
    if (e == ui::EditError::NothingToDo) return;
    gesture_ = Gesture::None;
    Q_EMIT status_message(QStringLiteral("%1 could not be moved: %2")
                              .arg(QString::fromStdString(drag_ref_.name),
                                   QString::fromUtf8(ui::describe(e))));
}

void CanvasView::mouseReleaseEvent(QMouseEvent* event) {
    pointer_px_ = event->position();
    const Gesture was = gesture_;
    gesture_ = Gesture::None;
    if (was == Gesture::Band) {
        const bool live = band_live_;
        band_live_ = false;
        if (live) {
            finish_band(event->position(), (event->modifiers() & Qt::ShiftModifier) != 0);
        }
        viewport()->update();
        return;
    }
    if (was == Gesture::Drag || was == Gesture::Pan) {
        viewport()->update();
        return;
    }
    QAbstractScrollArea::mouseReleaseEvent(event);
}

void CanvasView::finish_band(QPointF at, bool add) {
    const ui::Point to = to_model(at);
    if (!finite(to) || !finite(press_model_)) return;
    const ui::Rect box{press_model_.x, press_model_.y, to.x, to.y};
    const ui::Selection was = selection_;
    if (!add) selection_.clear();
    for (const ui::ObjectRef& r : ui::objects_in(model(), scope_, box)) selection_.add(r);
    emit_if_selection_moved(was);
}

void CanvasView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || tool_ != Tool::Select) {
        QAbstractScrollArea::mouseDoubleClickEvent(event);
        return;
    }
    const ui::Point at = to_model(event->position());
    if (!finite(at)) return;
    const std::optional<ui::ObjectRef> hit = ui::hit_test(model(), scope_, at, hit_params());
    if (hit && hit->kind == ui::ObjectKind::Subnet) {
        set_scope(hit->name);
        return;
    }
    QAbstractScrollArea::mouseDoubleClickEvent(event);
}

void CanvasView::wheelEvent(QWheelEvent* event) {
    if ((event->modifiers() & Qt::ControlModifier) != 0) {
        const double notches = static_cast<double>(event->angleDelta().y()) / 120.0;
        set_scale(scale_ * std::pow(1.25, notches), event->position().toPoint());
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

void CanvasView::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        const bool had = gesture_ != Gesture::None || tool_ != Tool::Select || !link_from_.empty();
        cancel_gesture();
        arm_select();
        if (had) Q_EMIT status_message(QString{});
        event->accept();
        return;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

void CanvasView::cancel_gesture() {
    gesture_ = Gesture::None;
    band_live_ = false;
    drag_submitted_ = false;
    link_from_.clear();
    viewport()->update();
}

}  // namespace netlab::ui::canvas
