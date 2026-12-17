#include "netlab/ui/process/fsm_diagram.hpp"

#include "netlab/ui/process/label_text.hpp"

#include <QFontDatabase>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPalette>
#include <QPen>
#include <QResizeEvent>
#include <QScrollBar>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <utility>

namespace netlab::ui::proc {
namespace {

// A sheet is never smaller than this, in model units, so that an empty machine is still a surface
// with an origin and something to double-click on.
constexpr double kMinSheet = 600.0;
// Room around the layout's own box.
constexpr double kMargin = 60.0;
// Everything a pixel coordinate is clamped to before it becomes an int: `static_cast<int>` of a
// value outside the int range is undefined behaviour, which under this build's UBSan is a failed
// test and in a shipped one is anybody's guess. The layout's own coordinates cannot be NaN - they
// are computed from a column index, not read out of a document - which is one of the quieter
// benefits of the geometry decision in sim/docs/ui-process.md section 3. They CAN be enormous: a
// machine with a hundred thousand states is 19 million units wide.
constexpr double kPixelLimit = 1.0e7;
constexpr double kCoordLimit = kPixelLimit;
// How far outside the viewport a painted coordinate may be before it is clamped. A raster engine
// asked to draw a curve a million pixels long is slow enough to look like a hang.
constexpr double kDrawLimit = 40000.0;
// Below this zoom a name is unreadable and there may be thousands of them.
constexpr double kLabelScale = 0.45;
// A press and a release this close together is a click, not a gesture: a hand that trembles
// between pressing and releasing must not draw a transition.
constexpr int kDragSlop = 3;
// How many straight segments a transition's curve is drawn with. The hit test in `sim/ui/core`
// samples the same curve at the same count, so what is drawn and what is measured agree.
constexpr int kCurveSegments = 24;

int to_int(double v) {
    if (!std::isfinite(v)) return 0;
    return static_cast<int>(std::clamp(v, -kPixelLimit, kPixelLimit));
}

QPointF clamp_px(QPointF p) {
    return QPointF(std::clamp(std::isfinite(p.x()) ? p.x() : 0.0, -kDrawLimit, kDrawLimit),
                   std::clamp(std::isfinite(p.y()) ? p.y() : 0.0, -kDrawLimit, kDrawLimit));
}

// The text beside a transition: what the engine will test, in the engine's own words. An empty
// condition is not blank - it is the one that always holds, and the user has to be able to see
// the difference between "no condition yet" and "a condition I have not typed".
// A condition is a `String` in the state table and the format bounds no `String`'s length, so
// this is `label_of` and not `QString::fromStdString`: the text below is elided to 216 pixels
// anyway, and laying out a 2 MB condition to throw all but twenty characters of it away cost
// 423 ms per repaint. See `label_text.hpp`.
QString condition_label(const ui::FsmTransitionItem& t, const process::TransitionDef& def) {
    switch (t.role) {
        case ui::FsmRole::Always: return QStringLiteral("(always)");
        case ui::FsmRole::Default: return QStringLiteral("default");
        case ui::FsmRole::Ordered: break;
    }
    return label_of(def.condition);
}

}  // namespace

FsmDiagram::FsmDiagram(QWidget* parent) : QAbstractScrollArea(parent) {
    setObjectName(QStringLiteral("process.diagram"));
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setMouseTracking(true);
    viewport()->setBackgroundRole(QPalette::Base);
    badge_font_ = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    badge_font_.setBold(true);
    content_ = ui::Rect{0.0, 0.0, kMinSheet, kMinSheet};
    recompute(false);
}

FsmDiagram::~FsmDiagram() = default;

// --- the machine --------------------------------------------------------------------------

void FsmDiagram::set_machine(process::FsmDef def) {
    def_ = std::move(def);
    layout_ = ui::layout_fsm(def_);
    // The layout is read rather than recomputed: `fsm_warnings` would otherwise lay the machine
    // out a second time, which on a 500-state machine is the one cost in this layer big enough
    // to notice (sim/docs/ui-process.md section 8).
    warnings_ = ui::fsm_warnings(def_, layout_);
    // The names of the warned states, gathered once per machine rather than scanned once per
    // painted state. See the member's comment for what the scan cost.
    warned_states_.clear();
    for (const ui::FsmWarning& w : warnings_) {
        if (!w.state.empty()) warned_states_.insert(w.state);
    }
    has_machine_ = true;

    // The selection is held by name and by index, and both are looked up again here. A state that
    // has gone, or a transition index past the end, is dropped - the editor checks a transition's
    // identity as well, which is the part an index cannot do on its own.
    DiagramSelection keep = sel_;
    if (keep.kind == DiagramSelection::Kind::State && layout_.state(keep.state) == nullptr) {
        keep = DiagramSelection{};
    }
    if (keep.kind == DiagramSelection::Kind::Transition &&
        keep.transition >= layout_.transitions.size()) {
        keep = DiagramSelection{};
    }
    if (!move_state_.empty() && layout_.state(move_state_) == nullptr) {
        const bool was_moving = gesture_ == Gesture::Move;
        move_refused();
        if (was_moving) Q_EMIT status_message(QStringLiteral("the state being moved has gone"));
    }
    if (!connect_from_.empty() && layout_.state(connect_from_) == nullptr) {
        const bool was_drawing = gesture_ == Gesture::Connect;
        cancel_gesture();
        // Said rather than done silently: the user is still holding the button down, and a
        // gesture that has quietly stopped existing is worse than one that says so. Emitting a
        // signal is not submitting a command, so this is still safe inside a notification.
        if (was_drawing) {
            Q_EMIT status_message(
                QStringLiteral("the state this transition started from has gone"));
        }
    }
    set_selection(keep);
    recompute(true);
    viewport()->update();
}

void FsmDiagram::clear_machine() {
    def_ = process::FsmDef{};
    layout_ = ui::FsmLayout{};
    warnings_.clear();
    warned_states_.clear();
    has_machine_ = false;
    cancel_gesture();
    set_selection(DiagramSelection{});
    recompute(false);
    viewport()->update();
}

std::vector<std::size_t> FsmDiagram::order_of(const std::string& state) const {
    return ui::transitions_in_order(def_, state);
}

// --- selection ----------------------------------------------------------------------------

void FsmDiagram::set_selection(DiagramSelection s) {
    if (s == sel_) return;
    sel_ = std::move(s);
    viewport()->update();
    Q_EMIT selection_changed();
}

void FsmDiagram::select_state(const std::string& name) {
    if (layout_.state(name) == nullptr) {
        set_selection(DiagramSelection{});
        return;
    }
    DiagramSelection s;
    s.kind = DiagramSelection::Kind::State;
    s.state = name;
    set_selection(std::move(s));
}

void FsmDiagram::select_transition(std::size_t index) {
    if (index >= layout_.transitions.size()) {
        set_selection(DiagramSelection{});
        return;
    }
    DiagramSelection s;
    s.kind = DiagramSelection::Kind::Transition;
    s.transition = index;
    set_selection(std::move(s));
}

void FsmDiagram::clear_selection() { set_selection(DiagramSelection{}); }

// --- geometry -----------------------------------------------------------------------------

ui::Point FsmDiagram::origin() const {
    return ui::Point{content_.x0 + static_cast<double>(horizontalScrollBar()->value()) / scale_,
                     content_.y0 + static_cast<double>(verticalScrollBar()->value()) / scale_};
}

QPointF FsmDiagram::to_pixel(ui::Point p) const {
    const ui::Point o = origin();
    return QPointF((p.x - o.x) * scale_, (p.y - o.y) * scale_);
}

ui::Point FsmDiagram::to_model(QPointF px) const {
    const ui::Point o = origin();
    return ui::Point{o.x + px.x() / scale_, o.y + px.y() / scale_};
}

// THE HIT TEST MEASURES THE SHAPE THAT IS DRAWN, and the two numbers here are drawn differently,
// which is why only one of them is divided by the zoom.
//
// A state's circle is drawn in MODEL units - `26.0 * scale_` pixels - so zooming in magnifies the
// picture and the circle with it. Its hit radius is therefore the model radius, unscaled: at 2x a
// click 40 pixels from the centre is 20 model units out and inside a circle that is 52 pixels
// across on screen. Dividing it, which is what the project canvas does, would be right there and
// wrong here: the canvas draws its icons at a FIXED number of pixels, so its targets have to be a
// fixed number of pixels too (`sim/docs/ui-canvas.md` 3.2). Copying that without noticing which
// way round this view draws would make the target a quarter of the circle at 2x, and a test that
// clicks 40 pixels out at 2x fails exactly that way - it did.
//
// A transition's curve is drawn 1.6 PIXELS wide at every zoom, so its slack is a constant number
// of pixels and that one IS divided.
ui::FsmHitParams FsmDiagram::hit_params() const {
    ui::FsmHitParams h;
    h.transition_tolerance /= scale_;
    return h;
}

QPoint FsmDiagram::pixel_of_state(const std::string& name) const {
    const ui::FsmStateItem* s = layout_.state(name);
    if (s == nullptr) return QPoint(-1, -1);
    return to_pixel(s->at).toPoint();
}

QPoint FsmDiagram::pixel_on_transition(std::size_t index, double u) const {
    if (index >= layout_.transitions.size()) return QPoint(-1, -1);
    return to_pixel(ui::fsm_curve_point(layout_.transitions[index], u)).toPoint();
}

void FsmDiagram::set_scale(double s, QPoint anchor_px) {
    if (!std::isfinite(s)) return;
    s = std::clamp(s, kMinScale, kMaxScale);
    if (s == scale_) return;
    const ui::Point held = to_model(QPointF(anchor_px));
    scale_ = s;
    // The sheet has to be able to show where the zoom wants to look before the scroll bars are
    // asked to go there, or the value is clamped and the point under the pointer moves.
    const ui::Point want{held.x - static_cast<double>(anchor_px.x()) / scale_,
                         held.y - static_cast<double>(anchor_px.y()) / scale_};
    const double vw = static_cast<double>(viewport()->width()) / scale_;
    const double vh = static_cast<double>(viewport()->height()) / scale_;
    content_.x0 = std::clamp(std::min(content_.x0, want.x), -kCoordLimit, kCoordLimit);
    content_.y0 = std::clamp(std::min(content_.y0, want.y), -kCoordLimit, kCoordLimit);
    content_.x1 = std::clamp(std::max(content_.x1, want.x + vw), -kCoordLimit, kCoordLimit);
    content_.y1 = std::clamp(std::max(content_.y1, want.y + vh), -kCoordLimit, kCoordLimit);
    update_scrollbars();
    horizontalScrollBar()->setValue(to_int((want.x - content_.x0) * scale_));
    verticalScrollBar()->setValue(to_int((want.y - content_.y0) * scale_));
    viewport()->update();
}

void FsmDiagram::zoom_in() {
    set_scale(scale_ * 1.25, QPoint(viewport()->width() / 2, viewport()->height() / 2));
}

void FsmDiagram::zoom_out() {
    set_scale(scale_ / 1.25, QPoint(viewport()->width() / 2, viewport()->height() / 2));
}

void FsmDiagram::zoom_reset() {
    set_scale(1.0, QPoint(viewport()->width() / 2, viewport()->height() / 2));
}

void FsmDiagram::zoom_to_fit() {
    recompute(false);  // the box of the machine alone, not of where the user has been looking
    const double w = content_.x1 - content_.x0;
    const double h = content_.y1 - content_.y0;
    if (!(w > 0.0) || !(h > 0.0)) return;
    const double want = std::min(static_cast<double>(viewport()->width()) / w,
                                 static_cast<double>(viewport()->height()) / h);
    scale_ = std::clamp(want, kMinScale, kMaxScale);
    update_scrollbars();
    horizontalScrollBar()->setValue(0);
    verticalScrollBar()->setValue(0);
    viewport()->update();
}

// The box the scroll bars span: the layout's own box, padded, never empty, and - when `keep_view`
// - unioned with what the viewport is looking at. The union is the canvas's lesson (ui-canvas.md
// 3.8): a box that shrinks under a scroll bar clamps its value, which moves the origin, which
// moves which model point is under the pointer in the middle of a gesture.
void FsmDiagram::recompute(bool keep_view) {
    const ui::Point look = origin();
    ui::Rect box = layout_.bounds;
    if (layout_.states.empty()) {
        box = ui::Rect{0.0, 0.0, kMinSheet, kMinSheet};
    } else {
        box = ui::Rect{box.x0 - kMargin, box.y0 - kMargin, box.x1 + kMargin, box.y1 + kMargin};
    }
    if (keep_view) {
        const double vw = static_cast<double>(viewport()->width()) / scale_;
        const double vh = static_cast<double>(viewport()->height()) / scale_;
        box.x0 = std::min(box.x0, look.x);
        box.y0 = std::min(box.y0, look.y);
        box.x1 = std::max(box.x1, look.x + vw);
        box.y1 = std::max(box.y1, look.y + vh);
    }
    box.x0 = std::clamp(box.x0, -kCoordLimit, kCoordLimit);
    box.y0 = std::clamp(box.y0, -kCoordLimit, kCoordLimit);
    box.x1 = std::clamp(box.x1, -kCoordLimit, kCoordLimit);
    box.y1 = std::clamp(box.y1, -kCoordLimit, kCoordLimit);
    if (box.x1 - box.x0 < kMinSheet) box.x1 = box.x0 + kMinSheet;
    if (box.y1 - box.y0 < kMinSheet) box.y1 = box.y0 + kMinSheet;
    content_ = box;
    update_scrollbars();
    if (keep_view) {
        horizontalScrollBar()->setValue(to_int((look.x - content_.x0) * scale_));
        verticalScrollBar()->setValue(to_int((look.y - content_.y0) * scale_));
    }
}

void FsmDiagram::update_scrollbars() {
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

void FsmDiagram::scrollContentsBy(int dx, int dy) {
    (void)dx;
    (void)dy;
    viewport()->update();
}

void FsmDiagram::resizeEvent(QResizeEvent* event) {
    QAbstractScrollArea::resizeEvent(event);
    update_scrollbars();
}

bool FsmDiagram::state_has_warning(const std::string& name) const {
    return warned_states_.find(name) != warned_states_.end();
}

// --- painting -----------------------------------------------------------------------------

void FsmDiagram::paintEvent(QPaintEvent* event) {
    QPainter p(viewport());
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(event->rect(), palette().brush(QPalette::Base));
    if (!has_machine_) return;
    paint_transitions(p);
    paint_states(p);
    paint_pending(p);
}

void FsmDiagram::paint_transitions(QPainter& p) {
    const QColor ink = palette().color(QPalette::Text);
    const QColor highlight = palette().color(QPalette::Highlight);
    const QRectF view(0.0, 0.0, static_cast<double>(viewport()->width()),
                      static_cast<double>(viewport()->height()));
    const bool labels = scale_ >= kLabelScale;
    QFont small = font();
    small.setPointSizeF(std::max(6.0, small.pointSizeF() - 1.0));

    for (const ui::FsmTransitionItem& t : layout_.transitions) {
        // A transition whose endpoint is not a state has nowhere to be drawn. The warning list
        // says so in words; a curve to (0, 0) would be a lie about where it goes.
        if (t.endpoint_missing) continue;
        const QPointF tail = clamp_px(to_pixel(t.tail));
        const QPointF head = clamp_px(to_pixel(t.head));
        const QPointF control = clamp_px(to_pixel(t.control));
        // Culling: the curve stays inside the triangle of its three control points, so its
        // bounding box is theirs.
        QRectF box(tail, head);
        box = box.normalized().united(QRectF(control, control));
        if (!box.adjusted(-30.0, -30.0, 30.0, 30.0).intersects(view)) continue;

        const bool selected = sel_.kind == DiagramSelection::Kind::Transition &&
                              sel_.transition == t.index;
        QColor colour = selected ? highlight : ink;
        if (t.unreachable) colour = QColor(150, 110, 20);  // dead code: not ink, not an error
        // A compiler refused the code on this transition. It overrides the selection's colour on
        // purpose: an author who has just pressed Compile is looking for the red one, and the
        // selected transition is already drawn with a thicker pen.
        if (const auto it = diag_transitions_.find(t.index); it != diag_transitions_.end()) {
            colour = it->second ? QColor(190, 50, 40) : QColor(190, 140, 20);
        }
        QPen pen(colour);
        pen.setWidthF(selected ? 3.0 : 1.6);
        // Dead code is dashed, which is the one thing about a transition that is visible without
        // reading anything.
        if (t.unreachable) pen.setStyle(Qt::DashLine);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);

        QPainterPath path(tail);
        for (int i = 1; i <= kCurveSegments; ++i) {
            path.lineTo(clamp_px(to_pixel(
                ui::fsm_curve_point(t, static_cast<double>(i) / kCurveSegments))));
        }
        p.drawPath(path);

        // The arrow head, pointing the way the curve arrives.
        const QPointF before = clamp_px(to_pixel(ui::fsm_curve_point(t, 0.88)));
        const QPointF dir = head - before;
        const double len = std::hypot(dir.x(), dir.y());
        if (len > 1e-6) {
            const QPointF u(dir.x() / len, dir.y() / len);
            const QPointF n(-u.y(), u.x());
            const double size = 9.0;
            QPainterPath arrow(head);
            arrow.lineTo(head - u * size + n * (size * 0.45));
            arrow.lineTo(head - u * size - n * (size * 0.45));
            arrow.closeSubpath();
            p.setBrush(colour);
            p.setPen(Qt::NoPen);
            p.drawPath(arrow);
            p.setBrush(Qt::NoBrush);
        }

        if (!labels) continue;

        // THE ORDER BADGE. This is the thing that makes the diagram say what the program is: the
        // engine tries the transitions out of a state in this order and takes the first whose
        // condition holds. A `default` transition carries "D" rather than a number, because it
        // has no position in that order at all.
        const QPointF badge = clamp_px(to_pixel(t.badge_at));
        const QString mark = t.role == ui::FsmRole::Default
                                 ? QStringLiteral("D")
                                 : QString::number(static_cast<qulonglong>(t.order));
        p.setFont(badge_font_);
        const QFontMetrics badge_metrics(badge_font_);
        const int bw = std::max(14, badge_metrics.horizontalAdvance(mark) + 8);
        const int bh = badge_metrics.height() + 2;
        const QRectF badge_box(badge.x() - bw / 2.0, badge.y() - bh / 2.0, bw, bh);
        p.setPen(QPen(colour, 1.2));
        p.setBrush(palette().brush(QPalette::Base));
        p.drawRoundedRect(badge_box, 4.0, 4.0);
        p.setPen(colour);
        p.drawText(badge_box, Qt::AlignCenter, mark);

        // The condition beside the curve, and what the engine makes of it.
        p.setFont(small);
        QString text = condition_label(t, def_.transitions[t.index]);
        if (t.unreachable) text += QStringLiteral("  [dead]");
        const QPointF at = clamp_px(to_pixel(t.label_at));
        const QFontMetrics metrics(small);
        const QRectF text_box(at.x() - 110.0, at.y() - metrics.height() / 2.0, 220.0,
                              metrics.height());
        p.setPen(colour);
        p.drawText(text_box, Qt::AlignCenter,
                   metrics.elidedText(text, Qt::ElideRight, 216));
        p.setFont(font());
    }
}

void FsmDiagram::paint_states(QPainter& p) {
    const QColor ink = palette().color(QPalette::Text);
    const QColor highlight = palette().color(QPalette::Highlight);
    const double r = 26.0 * scale_;  // the layout's own radius, in pixels
    const QRectF view(0.0, 0.0, static_cast<double>(viewport()->width()),
                      static_cast<double>(viewport()->height()));
    const bool labels = scale_ >= kLabelScale;

    for (const ui::FsmStateItem& s : layout_.states) {
        const QPointF centre = clamp_px(to_pixel(s.at));
        const QRectF circle(centre.x() - r, centre.y() - r, 2.0 * r, 2.0 * r);
        if (!circle.adjusted(-60.0, -40.0, 60.0, 40.0).intersects(view)) continue;
        const bool selected = sel_.kind == DiagramSelection::Kind::State && sel_.state == s.name;

        // FORCED AND UNFORCED ARE THE WHOLE EXECUTION MODEL, so they differ in fill AND in
        // outline, not in colour alone: a forced state is SOLID (it runs and leaves in the same
        // invocation, so nothing ever rests in it) and an unforced one is HOLLOW with a second
        // ring inside it (the machine blocks there and waits for the next interrupt). Greyscale,
        // a dark palette and a light one all keep the difference.
        p.setPen(QPen(selected ? highlight : ink, selected ? 3.0 : 1.8));
        p.setBrush(s.forced ? palette().brush(QPalette::Button)
                            : palette().brush(QPalette::Base));
        p.drawEllipse(circle);
        if (!s.forced) {
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(circle.adjusted(5.0, 5.0, -5.0, -5.0));
        }

        // The initial mark: an arrow into the state from outside, the way a state machine is
        // always drawn. `FsmDef::initial` being empty means the first state, and the mark is
        // drawn from the layout's resolved answer, so it is there either way.
        if (s.initial) {
            const QPointF from(centre.x() - r - 34.0 * scale_, centre.y());
            const QPointF to(centre.x() - r - 2.0, centre.y());
            p.setPen(QPen(ink, 2.4));
            p.drawLine(from, to);
            QPainterPath arrow(to);
            arrow.lineTo(to.x() - 9.0, to.y() - 4.5);
            arrow.lineTo(to.x() - 9.0, to.y() + 4.5);
            arrow.closeSubpath();
            p.setBrush(ink);
            p.setPen(Qt::NoPen);
            p.drawPath(arrow);
            p.setBrush(Qt::NoBrush);
        }

        // Something the engine will refuse or do, marked where the user can see it. A dashed ring
        // and never a dialog: a machine halfway through being drawn is allowed to be broken.
        if (state_has_warning(s.name)) {
            QPen pen(QColor(190, 120, 20), 1.6, Qt::DashLine);
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(circle.adjusted(-6.0, -6.0, 6.0, 6.0));
        }

        // A compiler refused this state's enter or exit block. A SOLID ring, where the engine's
        // own warning is a dashed one: the two mean different things - "the engine will not like
        // this" against "a compiler would not take this" - and an author has to be able to tell
        // which of them they are looking at without reading anything.
        if (const auto it = diag_states_.find(s.name); it != diag_states_.end()) {
            p.setPen(QPen(it->second ? QColor(190, 50, 40) : QColor(190, 140, 20), 2.2));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(circle.adjusted(-10.0, -10.0, 10.0, 10.0));
        }

        if (!labels) continue;
        p.setPen(ink);
        const QFontMetrics metrics(font());
        const QString name = label_of(s.name);
        p.drawText(circle, Qt::AlignCenter,
                   metrics.elidedText(name, Qt::ElideRight, static_cast<int>(2.0 * r - 6.0)));
        // Below the circle, in words, so that the shape never has to be guessed at.
        const QRectF under(centre.x() - 70.0, centre.y() + r + 2.0, 140.0,
                           static_cast<double>(metrics.height()));
        p.drawText(under, Qt::AlignCenter,
                   s.forced ? QStringLiteral("forced") : QStringLiteral("unforced"));
    }
}

void FsmDiagram::set_diagnostics(std::map<std::string, bool, std::less<>> states,
                                 std::map<std::size_t, bool> transitions) {
    diag_states_ = std::move(states);
    diag_transitions_ = std::move(transitions);
    viewport()->update();
}

void FsmDiagram::clear_diagnostics() {
    if (diag_states_.empty() && diag_transitions_.empty()) return;
    diag_states_.clear();
    diag_transitions_.clear();
    viewport()->update();
}

void FsmDiagram::paint_pending(QPainter& p) {
    if (gesture_ != Gesture::Connect || connect_from_.empty()) return;
    const ui::FsmStateItem* from = layout_.state(connect_from_);
    if (from == nullptr) return;
    QPen pen(palette().color(QPalette::Highlight), 2.0, Qt::DotLine);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawLine(clamp_px(to_pixel(from->at)), clamp_px(pointer_px_));
}

// --- the pointer and the keyboard ---------------------------------------------------------

void FsmDiagram::cancel_gesture() {
    gesture_ = Gesture::None;
    connect_from_.clear();
    move_state_.clear();
    move_submitted_ = false;
    viewport()->update();
}

void FsmDiagram::move_refused() {
    move_state_.clear();
    move_submitted_ = false;
    if (gesture_ == Gesture::Move) gesture_ = Gesture::None;
}

void FsmDiagram::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        gesture_ = Gesture::Pan;
        pan_from_ = event->position().toPoint();
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    press_px_ = event->position();
    pointer_px_ = press_px_;
    press_model_ = to_model(press_px_);
    const ui::FsmHit hit = ui::hit_test_fsm(layout_, press_model_, hit_params());
    connect_from_.clear();
    move_state_.clear();
    move_submitted_ = false;
    // WHICH GESTURE THIS IS, decided at the press and not on the first move, so that letting go
    // of the key halfway through a drag does not change what the drag means. A plain drag of a
    // state moves it; Shift held draws a transition out of it.
    const bool wants_connect = (event->modifiers() & Qt::ShiftModifier) != 0;
    switch (hit.kind) {
        case ui::FsmHit::Kind::State:
            select_state(hit.state);
            if (wants_connect) {
                connect_from_ = hit.state;
            } else {
                move_state_ = hit.state;
                const ui::FsmStateItem* s = layout_.state(hit.state);
                move_origin_ = s != nullptr ? s->at : press_model_;
            }
            break;
        case ui::FsmHit::Kind::Transition:
            select_transition(hit.transition);
            break;
        case ui::FsmHit::Kind::None:
            clear_selection();
            break;
    }
}

void FsmDiagram::drag_to(QPointF at) {
    // A gesture does not begin until the pointer has actually gone somewhere: a hand that
    // trembles between pressing and releasing must not leave an undo entry behind.
    if (!move_submitted_ && std::abs(at.x() - press_px_.x()) < kDragSlop &&
        std::abs(at.y() - press_px_.y()) < kDragSlop) {
        return;
    }
    gesture_ = Gesture::Move;
    // The state the gesture started on is re-looked-up on every move: an edit from another view
    // can take it away, and a drag of a name that is gone is the canvas's half-drawn link again.
    const ui::FsmStateItem* s = layout_.state(move_state_);
    if (s == nullptr) {
        move_refused();
        Q_EMIT status_message(QStringLiteral("the state being moved has gone"));
        return;
    }
    const ui::Point now = to_model(at);
    if (!std::isfinite(now.x) || !std::isfinite(now.y)) return;
    if (!std::isfinite(move_origin_.x) || !std::isfinite(press_model_.x)) return;
    const double x = move_origin_.x + (now.x - press_model_.x);
    const double y = move_origin_.y + (now.y - press_model_.y);
    if (!std::isfinite(x) || !std::isfinite(y)) return;
    const bool continuing = move_submitted_;
    move_submitted_ = true;
    Q_EMIT move_requested(QString::fromStdString(move_state_), x, y, continuing);
}

void FsmDiagram::mouseMoveEvent(QMouseEvent* event) {
    pointer_px_ = event->position();
    if (gesture_ == Gesture::Pan) {
        const QPoint at = event->position().toPoint();
        const QPoint delta = at - pan_from_;
        pan_from_ = at;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        return;
    }
    if ((event->buttons() & Qt::LeftButton) == 0) return;
    if (!move_state_.empty()) {
        drag_to(event->position());
        return;
    }
    if (connect_from_.empty()) return;
    if (gesture_ == Gesture::None) {
        const QPointF moved = pointer_px_ - press_px_;
        if (std::abs(moved.x()) < kDragSlop && std::abs(moved.y()) < kDragSlop) return;
        gesture_ = Gesture::Connect;
    }
    // The state the gesture started on is re-looked-up on every move: an edit from another view
    // can take it away, and a preview drawn from a name that is gone is the canvas's half-drawn
    // link all over again.
    if (layout_.state(connect_from_) == nullptr) {
        cancel_gesture();
        Q_EMIT status_message(QStringLiteral("the state this transition started from has gone"));
        return;
    }
    viewport()->update();
}

void FsmDiagram::mouseReleaseEvent(QMouseEvent* event) {
    if (gesture_ == Gesture::Pan) {
        gesture_ = Gesture::None;
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    if (gesture_ == Gesture::Move) {
        cancel_gesture();
        return;
    }
    if (gesture_ != Gesture::Connect) {
        connect_from_.clear();
        move_state_.clear();
        move_submitted_ = false;
        return;
    }
    const std::string from = connect_from_;
    cancel_gesture();
    if (layout_.state(from) == nullptr) return;
    const ui::FsmHit hit = ui::hit_test_fsm(layout_, to_model(event->position()), hit_params());
    if (hit.kind != ui::FsmHit::Kind::State) {
        Q_EMIT status_message(
            QStringLiteral("a transition has to end on a state: release the button over one"));
        return;
    }
    Q_EMIT connect_requested(QString::fromStdString(from), QString::fromStdString(hit.state));
}

void FsmDiagram::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    const ui::FsmHit hit = ui::hit_test_fsm(layout_, to_model(event->position()), hit_params());
    if (hit.kind == ui::FsmHit::Kind::State) {
        Q_EMIT state_activated(QString::fromStdString(hit.state));
        return;
    }
    if (hit.kind == ui::FsmHit::Kind::None && has_machine_) Q_EMIT add_state_requested();
}

void FsmDiagram::wheelEvent(QWheelEvent* event) {
    if ((event->modifiers() & Qt::ControlModifier) == 0) {
        QAbstractScrollArea::wheelEvent(event);
        return;
    }
    const int notches = event->angleDelta().y();
    if (notches == 0) return;
    set_scale(scale_ * std::pow(1.25, static_cast<double>(notches) / 120.0),
              event->position().toPoint());
    event->accept();
}

void FsmDiagram::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
        case Qt::Key_Escape:
            if (gesture_ == Gesture::Connect) {
                cancel_gesture();
                Q_EMIT status_message(QStringLiteral("transition abandoned"));
                event->accept();
                return;
            }
            clear_selection();
            event->accept();
            return;
        case Qt::Key_Delete:
        case Qt::Key_Backspace:
            if (!sel_.empty()) {
                Q_EMIT delete_requested();
                event->accept();
                return;
            }
            break;
        default: break;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

}  // namespace netlab::ui::proc
