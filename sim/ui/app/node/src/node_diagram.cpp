#include "netlab/ui/node/node_diagram.hpp"

#include <QFont>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPen>
#include <QPolygonF>
#include <QResizeEvent>
#include <QScrollBar>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <utility>

namespace netlab::ui::node {
namespace {

// A comfortable pointer target for a line, in PIXELS. The view divides it by the zoom before it
// asks `ui::wire_at`, which works in layout units, so the target the user can hit is the one
// they can see - the canvas's rule (`sim/docs/ui-canvas.md` 3.2).
constexpr double kWireTargetPixels = 6.0;
QColor box_colour(model::ModuleKind k, const QPalette& pal) {
    // The hues say what a module DOES, and the two that face the wire are the two that are
    // different: everything else is a shade of the window's own text colour so the diagram
    // stays legible in a light theme and in a dark one.
    switch (k) {
        case model::ModuleKind::Transmitter: return QColor(0x2e, 0x6f, 0xa8);
        case model::ModuleKind::Receiver: return QColor(0x2e, 0x8b, 0x57);
        case model::ModuleKind::Generator: return QColor(0x8a, 0x6d, 0x1f);
        case model::ModuleKind::Sink: return QColor(0x8a, 0x3d, 0x3d);
        case model::ModuleKind::Queue: return QColor(0x5a, 0x4a, 0x8a);
        case model::ModuleKind::Processor:
        case model::ModuleKind::Other: break;
    }
    return pal.color(QPalette::Mid);
}

}  // namespace

NodeDiagram::NodeDiagram(frame::DocumentHost& host, QWidget* parent)
    : QAbstractScrollArea(parent), host_(host) {
    setObjectName(QStringLiteral("node.diagram"));
    viewport()->setMouseTracking(true);
    rebuild();
}

NodeDiagram::~NodeDiagram() = default;

void NodeDiagram::set_node_model(std::string name) {
    if (nm_ == name) return;
    nm_ = std::move(name);
    pick_ = Pick{};
    rebuild();
    Q_EMIT pick_changed();
}

void NodeDiagram::rebuild() {
    layout_ = ui::layout_of_node_model(model(), nm_);
    // A pick is a NAME, and a name does not survive every edit: a delete takes one away and a
    // rename moves it. Look it up again and be willing to find nothing.
    if (pick_.kind == PickKind::Module) {
        bool found = false;
        for (const ui::ModuleBox& b : layout_.modules) {
            if (b.name == pick_.name) { found = true; break; }
        }
        if (!found) pick_ = Pick{};
    } else if (pick_.kind == PickKind::Wire) {
        bool found = false;
        for (const ui::WireRoute& w : layout_.wires) {
            if (w.name == pick_.name) { found = true; break; }
        }
        if (!found) pick_ = Pick{};
    }
    // A gesture in flight is holding a name too.
    if (!connect_from_.empty()) {
        bool found = false;
        for (const ui::ModuleBox& b : layout_.modules) {
            if (b.name == connect_from_) { found = true; break; }
        }
        if (!found) {
            connect_from_.clear();
            dragging_ = false;
        }
    }
    update_scrollbars();
    viewport()->update();
}

void NodeDiagram::document_reloaded() {
    nm_.clear();
    pick_ = Pick{};
    connect_from_.clear();
    dragging_ = false;
    rebuild();
}

void NodeDiagram::set_pick(Pick p) {
    if (p == pick_) return;
    pick_ = std::move(p);
    viewport()->update();
    Q_EMIT pick_changed();
}

void NodeDiagram::set_scale(double s) {
    const double next = std::clamp(s, kMinScale, kMaxScale);
    if (std::abs(next - scale_) < 1e-12) return;
    scale_ = next;
    update_scrollbars();
    viewport()->update();
}

void NodeDiagram::zoom_in() { set_scale(scale_ * 1.25); }
void NodeDiagram::zoom_out() { set_scale(scale_ / 1.25); }
void NodeDiagram::zoom_reset() { set_scale(1.0); }

void NodeDiagram::zoom_to_fit() {
    const double w = layout_.bounds.x1 - layout_.bounds.x0;
    const double h = layout_.bounds.y1 - layout_.bounds.y0;
    const int vw = viewport()->width();
    const int vh = viewport()->height();
    if (w <= 0.0 || h <= 0.0 || vw <= 0 || vh <= 0) return;
    const double wanted = std::min(static_cast<double>(vw) / w, static_cast<double>(vh) / h);
    set_scale(wanted);
    horizontalScrollBar()->setValue(horizontalScrollBar()->minimum());
    verticalScrollBar()->setValue(verticalScrollBar()->minimum());
    // AND SAY SO WHEN IT DID NOT FIT. The bands are one row of boxes per kind, so the diagram is
    // 166 layout units wider per module, and a node model of thirty modules already needs a
    // scale below `kMinScale` in a pane this size - a node model of two thousand needs 0.0036,
    // at which a box is half a pixel. The view clamps, which is right; saying nothing about it
    // is not, because the command is called "Zoom to fit" and the user is then looking at the
    // left-hand end of something with no sign that there is a right-hand end. The measurement
    // and the test that used to assert a click 4141 pixels outside a 546-pixel viewport are in
    // `sim/docs/ui-node.md` 7.4.
    if (wanted < kMinScale) {
        Q_EMIT status_message(
            QStringLiteral("This node model is too wide to fit: showing it at the smallest zoom "
                           "(1:%1). Scroll to see the rest of the %2 modules.")
                .arg(QString::number(1.0 / kMinScale, 'f', 0))
                .arg(layout_.modules.size()));
    }
}

QPointF NodeDiagram::to_pixel(ui::Point p) const {
    return QPointF((p.x - origin_.x) * scale_, (p.y - origin_.y) * scale_);
}

ui::Point NodeDiagram::to_model(QPointF px) const {
    return ui::Point{origin_.x + px.x() / scale_, origin_.y + px.y() / scale_};
}

std::optional<QPoint> NodeDiagram::pixel_of_module(const std::string& name) const {
    for (const ui::ModuleBox& b : layout_.modules) {
        if (b.name == name) return to_pixel(b.centre()).toPoint();
    }
    return std::nullopt;
}

double NodeDiagram::wire_tolerance() const { return kWireTargetPixels / scale_; }

void NodeDiagram::update_scrollbars() {
    const double w = (layout_.bounds.x1 - layout_.bounds.x0) * scale_;
    const double h = (layout_.bounds.y1 - layout_.bounds.y0) * scale_;
    const int vw = viewport()->width();
    const int vh = viewport()->height();
    horizontalScrollBar()->setRange(0, std::max(0, static_cast<int>(std::ceil(w)) - vw));
    horizontalScrollBar()->setPageStep(vw);
    verticalScrollBar()->setRange(0, std::max(0, static_cast<int>(std::ceil(h)) - vh));
    verticalScrollBar()->setPageStep(vh);
    origin_.x = layout_.bounds.x0 + horizontalScrollBar()->value() / scale_;
    origin_.y = layout_.bounds.y0 + verticalScrollBar()->value() / scale_;
}

void NodeDiagram::scrollContentsBy(int dx, int dy) {
    (void)dx;
    (void)dy;
    origin_.x = layout_.bounds.x0 + horizontalScrollBar()->value() / scale_;
    origin_.y = layout_.bounds.y0 + verticalScrollBar()->value() / scale_;
    viewport()->update();
}

void NodeDiagram::resizeEvent(QResizeEvent* event) {
    QAbstractScrollArea::resizeEvent(event);
    update_scrollbars();
}

Pick NodeDiagram::pick_at(QPoint px) const {
    const ui::Point at = to_model(QPointF(px));
    if (const auto module = ui::module_at(layout_, at); module.has_value()) {
        return Pick{PickKind::Module, *module};
    }
    if (const auto wire = ui::wire_at(layout_, at, wire_tolerance()); wire.has_value()) {
        return Pick{PickKind::Wire, *wire};
    }
    return Pick{};
}

void NodeDiagram::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mousePressEvent(event);
        return;
    }
    pointer_px_ = event->position().toPoint();
    const Pick hit = pick_at(pointer_px_);
    set_pick(hit);
    // A drag out of a box is a connection, and it is the only thing a drag out of a box can be:
    // a module has no position of its own to drag it to. See `sim/docs/ui-node.md` 3.
    connect_from_ = hit.kind == PickKind::Module ? hit.name : std::string{};
    dragging_ = false;
    event->accept();
}

void NodeDiagram::mouseMoveEvent(QMouseEvent* event) {
    pointer_px_ = event->position().toPoint();
    if (!connect_from_.empty() && (event->buttons() & Qt::LeftButton) != 0) {
        dragging_ = true;
        viewport()->update();
    }
    event->accept();
}

void NodeDiagram::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mouseReleaseEvent(event);
        return;
    }
    const QPoint at = event->position().toPoint();
    const std::string from = connect_from_;
    const bool was_dragging = dragging_;
    connect_from_.clear();
    dragging_ = false;
    viewport()->update();
    event->accept();
    if (from.empty() || !was_dragging) return;  // a plain click, which is a selection and no more

    const Pick hit = pick_at(at);
    if (hit.kind != PickKind::Module) {
        Q_EMIT status_message(QStringLiteral("Drop a connection on a module."));
        return;
    }
    if (hit.name == from) {
        // A module may stream into itself, and the engine allows it - but a drag that starts
        // and ends inside one box is far more often a click that wobbled than a deliberate
        // self-connection, so it is not taken as one. The editor's form can still make one.
        return;
    }
    Q_EMIT connect_requested(QString::fromStdString(from), QString::fromStdString(hit.name));
}

void NodeDiagram::mouseDoubleClickEvent(QMouseEvent* event) {
    const Pick hit = pick_at(event->position().toPoint());
    if (hit.kind == PickKind::Module) {
        set_pick(hit);
        Q_EMIT rename_requested(QString::fromStdString(hit.name));
    }
    event->accept();
}

void NodeDiagram::wheelEvent(QWheelEvent* event) {
    if ((event->modifiers() & Qt::ControlModifier) != 0) {
        const int notches = event->angleDelta().y();
        if (notches > 0) {
            zoom_in();
        } else if (notches < 0) {
            zoom_out();
        }
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

// --- painting ------------------------------------------------------------------------------

void NodeDiagram::paintEvent(QPaintEvent* event) {
    QPainter p(viewport());
    boxes_painted_ = 0;
    wires_painted_ = 0;
    p.fillRect(event->rect(), palette().color(QPalette::Base));
    if (layout_.missing) {
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(viewport()->rect(), Qt::AlignCenter,
                   nm_.empty() ? QStringLiteral("No node model selected")
                               : QStringLiteral("No node model called '%1'")
                                     .arg(QString::fromStdString(nm_)));
        return;
    }
    if (layout_.modules.empty()) {
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(viewport()->rect(), Qt::AlignCenter,
                   QStringLiteral("This node model has no modules yet"));
        return;
    }
    p.setRenderHint(QPainter::Antialiasing, true);
    paint_bands(p);
    paint_wires(p);
    paint_boxes(p);
    paint_pending(p);
}

void NodeDiagram::paint_bands(QPainter& p) {
    const ui::NodeLayoutParams params;
    QColor line = palette().color(QPalette::Mid);
    line.setAlpha(60);
    p.setPen(QPen(line, 1.0, Qt::DotLine));
    for (int band = 0; band < ui::kBandCount; ++band) {
        const double y = static_cast<double>(band) * (params.box_height + params.band_gap) +
                         params.box_height + params.band_gap / 2.0;
        const QPointF a = to_pixel(ui::Point{layout_.bounds.x0, y});
        const QPointF b = to_pixel(ui::Point{layout_.bounds.x1, y});
        if (band + 1 < ui::kBandCount) p.drawLine(a, b);
    }
    // The band captions, in the margin the layout's padding leaves on the left.
    p.setPen(palette().color(QPalette::PlaceholderText));
    const QFont original = p.font();
    QFont small = original;
    small.setPointSizeF(std::max(6.0, small.pointSizeF() - 1.0));
    p.setFont(small);
    for (int band = 0; band < ui::kBandCount; ++band) {
        const double y = static_cast<double>(band) * (params.box_height + params.band_gap);
        const QPointF at = to_pixel(ui::Point{layout_.bounds.x0 + 2.0, y - 4.0});
        p.drawText(at, QString::fromLatin1(ui::describe_band(band)));
    }
    p.setFont(original);
}

void NodeDiagram::paint_wires(QPainter& p) {
    const QColor text = palette().color(QPalette::Text);
    // Only what the viewport can show. The bands are left-aligned and every module gets a column
    // of its own, so a node model of 2000 modules is 332 014 layout units wide and this pane
    // shows FOUR of them at the zoom the editor opens at: painting the other 1996 boxes and the
    // 4000 wires between them costs the whole repaint and puts not one pixel on screen. This is
    // the project canvas's own rule (`canvas_view.cpp` tests every link and every node box
    // against the viewport) and the field stack's; it was missing here, and
    // `sim/docs/ui-node.md` 7.4 has what it cost.
    const QRectF vp(viewport()->rect());
    // The widest character of the font, so that the room a label needs to the right of the
    // midpoint can be bounded without MEASURING it: a statistic wire's label is two statistic
    // names and may be hundreds of characters, and `QFontMetrics::horizontalAdvance` per wire
    // is the per-object text measurement this culling exists to avoid.
    const QFontMetrics wire_fm(p.font());
    const double char_width = wire_fm.maxWidth();
    // The label's baseline is three pixels above `via`, so it reaches a whole line height above
    // it; the arrow head reaches eight pixels back from `b`.
    const double label_rise = wire_fm.height() + 12.0;
    for (const ui::WireRoute& w : layout_.wires) {
        if (!w.resolved) continue;  // nothing to draw it between; it is in the table instead
        {
            // The bounding box of the whole polyline a->via->b, grown by the widest pen, the
            // arrow head and the label beside the midpoint. A wire whose box misses the
            // viewport cannot have drawn anything in it.
            const QPointF pa = to_pixel(w.a);
            const QPointF pv = to_pixel(w.via);
            const QPointF pb = to_pixel(w.b);
            const QRectF span = QRectF(pa, pb).normalized().united(QRectF(pv, pv));
            const double label_room =
                12.0 + char_width * static_cast<double>(w.label.size());
            if (!span.adjusted(-12.0, -label_rise, label_room, 12.0).intersects(vp)) continue;
        }
        ++wires_painted_;
        const bool selected = pick_.kind == PickKind::Wire && pick_.name == w.name;
        QColor ink = w.kind == model::ConnKind::Stream ? text : QColor(0x9a, 0x5c, 0x00);
        if (selected) ink = palette().color(QPalette::Highlight);
        // A packet stream is a solid line with an arrow head; a statistic wire is dashed and
        // has none. They are not the same thing and are not drawn as if they were.
        QPen pen(ink, selected ? 2.6 : 1.6);
        pen.setStyle(w.kind == model::ConnKind::Stream ? Qt::SolidLine : Qt::DashLine);
        p.setPen(pen);
        const QPointF a = to_pixel(w.a);
        const QPointF v = to_pixel(w.via);
        const QPointF b = to_pixel(w.b);
        if (w.shape == ui::WireShape::Loop) {
            QPainterPath path(a);
            path.quadTo(v, b);
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
        } else {
            p.drawLine(a, v);
            p.drawLine(v, b);
        }
        if (w.kind == model::ConnKind::Stream) {
            // An arrow head at the destination end, so the direction of a stream is on screen.
            const double dx = b.x() - v.x();
            const double dy = b.y() - v.y();
            const double len = std::sqrt(dx * dx + dy * dy);
            if (len > 1e-6) {
                const double ux = dx / len;
                const double uy = dy / len;
                const double h = 8.0;
                const QPointF tip = b;
                const QPointF left(tip.x() - ux * h - uy * h * 0.5,
                                   tip.y() - uy * h + ux * h * 0.5);
                const QPointF right(tip.x() - ux * h + uy * h * 0.5,
                                    tip.y() - uy * h - ux * h * 0.5);
                p.setBrush(ink);
                p.drawPolygon(QPolygonF({tip, left, right}));
                p.setBrush(Qt::NoBrush);
            }
        }
        // The label goes beside the middle of the wire. For a stream it is the two stream
        // indices, which is the thing `sim/docs/spec-ui.md` 4.2 insists is on screen.
        p.setPen(ink);
        p.drawText(v + QPointF(4.0, -3.0), QString::fromStdString(w.label));
    }
}

void NodeDiagram::paint_boxes(QPainter& p) {
    const QFontMetrics fm(p.font());
    const QRectF vp(viewport()->rect());
    for (const ui::ModuleBox& b : layout_.modules) {
        const QPointF tl = to_pixel(ui::Point{b.box.x0, b.box.y0});
        const QPointF br = to_pixel(ui::Point{b.box.x1, b.box.y1});
        const QRectF r(tl, br);
        // Off screen: nothing to paint, and - which is the expensive half - no text to elide.
        // `QFontMetrics::elidedText` is two measurements of a string per box.
        if (!r.adjusted(-2.0, -2.0, 2.0, 2.0).intersects(vp)) continue;
        ++boxes_painted_;
        const bool selected = pick_.kind == PickKind::Module && pick_.name == b.name;
        const bool connecting = !connect_from_.empty() && connect_from_ == b.name;
        QColor fill = box_colour(b.kind, palette());
        fill.setAlpha(selected ? 220 : 150);
        p.setBrush(fill);
        QColor edge = selected || connecting ? palette().color(QPalette::Highlight)
                                             : palette().color(QPalette::Dark);
        p.setPen(QPen(edge, selected || connecting ? 2.4 : 1.2));
        p.drawRoundedRect(r, 4.0, 4.0);

        p.setPen(palette().color(QPalette::BrightText));
        const QString name = QString::fromStdString(b.name);
        const QString kind = QString::fromLatin1(ui::describe(b.kind));
        QRectF top = r.adjusted(4.0, 2.0, -4.0, -r.height() / 2.0);
        QRectF bottom = r.adjusted(4.0, r.height() / 2.0, -4.0, -2.0);
        p.drawText(top, Qt::AlignCenter, fm.elidedText(name, Qt::ElideRight,
                                                       static_cast<int>(top.width())));
        p.drawText(bottom, Qt::AlignCenter,
                   fm.elidedText(kind, Qt::ElideRight, static_cast<int>(bottom.width())));
    }
}

void NodeDiagram::paint_pending(QPainter& p) {
    if (!dragging_ || connect_from_.empty()) return;
    const std::optional<QPoint> from = pixel_of_module(connect_from_);
    if (!from.has_value()) return;
    QPen pen(palette().color(QPalette::Highlight), 1.8, Qt::DashLine);
    p.setPen(pen);
    p.drawLine(QPointF(*from), QPointF(pointer_px_));
}

}  // namespace netlab::ui::node
