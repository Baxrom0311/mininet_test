// The drawing surface of the node editor: one node model's modules as boxes and its connections
// as wires.
//
// WHAT THIS CLASS IS AND IS NOT. It is a view. It owns which node model it is showing, the zoom,
// the scroll position, what the user has selected and the gesture the pointer is in the middle
// of. It owns NO geometry: where a box is, where a wire runs and what is under a point are all
// `ui::layout_of_node_model`, `ui::module_at` and `ui::wire_at` in `sim/ui/core`, over the model,
// with no widget in sight. That is the canvas's split (`sim/docs/ui-canvas.md` 3.1 and 3.3) and
// it is kept here for the same reason: the arithmetic that decides what a click lands on is then
// checked in a suite that needs no display.
//
// There is no scene graph and there are no item objects. One `QAbstractScrollArea` paints the
// layout it is holding. A node model is tens of modules, not thousands, but the reason is not
// size: a second object per module is a second place a name can go stale.
//
// A MODULE CAN NOW BE DRAGGED, and the position it is dragged to is a fact of the MODEL
// (`model::Module::x`/`::y`), reached through `ui::MoveModule` like every other change - see
// `sim/docs/model-authoring.md` 4a. This view still owns no geometry: it submits a command and
// redraws whatever the layout says afterwards. What it owns is the GESTURE, which is the one
// thing a layer with no pointer in it cannot.
#pragma once

#include <QAbstractScrollArea>
#include <QPoint>
#include <QPointF>
#include <QString>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/node_layout.hpp"

class QMouseEvent;
class QPainter;
class QPaintEvent;
class QResizeEvent;
class QWheelEvent;

namespace netlab::ui::node {

// What the user has picked out of the diagram. A module and a connection are both named, and
// both names are looked up again after every edit - a rename moves one and a delete takes one
// away.
enum class PickKind : std::uint8_t { None = 0, Module, Wire };

struct Pick {
    PickKind kind = PickKind::None;
    std::string name;
    bool operator==(const Pick&) const = default;
    bool empty() const { return kind == PickKind::None; }
};

class NodeDiagram final : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit NodeDiagram(frame::DocumentHost& host, QWidget* parent = nullptr);
    ~NodeDiagram() override;

    // --- which node model ------------------------------------------------------------------

    const std::string& node_model() const { return nm_; }
    // A name the document does not hold is accepted and shown as "no such node model": the
    // editor's combo box and the document can disagree for the moment between two edits, and a
    // view that refused the name would have nothing to show while they did.
    void set_node_model(std::string name);

    // --- the document moved ----------------------------------------------------------------

    // Re-reads the layout, drops a pick whose object has gone, and repaints.
    void rebuild();
    // The document was REPLACED. No node model, no pick: a name that happens to match in the
    // new document is not the same object.
    void document_reloaded();

    // --- what the user picked --------------------------------------------------------------

    const Pick& pick() const { return pick_; }
    void set_pick(Pick p);
    void clear_pick() { set_pick(Pick{}); }

    // --- zoom ------------------------------------------------------------------------------

    static constexpr double kMinScale = 1.0 / 8.0;
    static constexpr double kMaxScale = 4.0;
    double scale() const { return scale_; }
    void set_scale(double s);
    void zoom_in();
    void zoom_out();
    void zoom_reset();
    // Scales so that the whole diagram fits the viewport, then scrolls to its top-left.
    void zoom_to_fit();

    // --- geometry, for the editor and for a test -------------------------------------------

    const ui::NodeLayout& layout() const { return layout_; }
    QPointF to_pixel(ui::Point p) const;
    ui::Point to_model(QPointF px) const;
    // The centre of a module's box in viewport pixels. Nothing when the module is not drawn.
    std::optional<QPoint> pixel_of_module(const std::string& name) const;
    // How far from a wire a click may be, in LAYOUT units: a comfortable pointer target in
    // pixels divided by the zoom, so the target is the same size on screen at every zoom.
    double wire_tolerance() const;
    // The module the pointer is on in the middle of a connect gesture, empty when none.
    const std::string& connect_from() const { return connect_from_; }
    // The module the pointer is dragging, empty when none.
    const std::string& moving() const { return move_module_; }

    // How many boxes and wires the LAST repaint actually drew, as against how many the node
    // model holds. A view that draws what the viewport cannot show pays for every one of them -
    // a box costs two text measurements and a wire costs a label - and the cost is invisible in
    // every test that measures a document small enough to fit on screen. These two counters are
    // what makes "only what is visible is painted" a thing a headless test can assert rather
    // than a thing a timing has to imply (`sim/docs/ui-node.md` 7.4).
    std::size_t boxes_painted() const { return boxes_painted_; }
    std::size_t wires_painted() const { return wires_painted_; }

Q_SIGNALS:
    void pick_changed();
    // A drag that started on one module and ended on another. The EDITOR turns it into a
    // `ui::Connect`: what kind of wire it is and what indices it carries are the editor's form,
    // not this view's business.
    void connect_requested(const QString& src, const QString& dst);
    // A double-click on a module. The editor asks for a new name.
    void rename_requested(const QString& module);
    // Something to tell the user that is not a dialog: a gesture that cannot be made. The
    // editor shows it; nothing in this directory raises a dialog.
    void status_message(const QString& text);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;

private:
    // What this view is doing with the left button down.
    //
    // A PLAIN drag of a module MOVES it, because a module has a position of its own now and
    // moving one is overwhelmingly the commoner gesture. The connect gesture keeps the same
    // drag with SHIFT held: the editor's `Connect` form is the discoverable route to a wire and
    // the drag is the shortcut, where dragging a box is the only route to a position. Shift is
    // free here in a way it is not on the project canvas - this diagram picks one object at a
    // time, so there is no additive selection for it to mean.
    enum class Gesture : std::uint8_t { None = 0, Move, Connect };

    const model::Model& model() const { return host_.model(); }
    // `keep_view` holds the layout point under the viewport's top-left corner still while the
    // box the scroll bars span is recomputed. It matters during a drag and nowhere else: the box
    // comes from the modules' own coordinates, so dragging the leftmost box to the right shrinks
    // the box on the left, which moves the origin, which moves where the pointer points while
    // the pointer is holding something - and the box then runs away from it. This is the project
    // canvas's `recompute_content(keep_view)` (`sim/docs/ui-canvas.md` 3.9) in this view's own
    // terms.
    void update_scrollbars(bool keep_view = false);
    void recompute_content(bool keep_view);
    void drag_to(QPointF at);
    const ui::ModuleBox* box_of(const std::string& name) const;
    void paint_bands(QPainter& p);
    void paint_wires(QPainter& p);
    void paint_boxes(QPainter& p);
    void paint_pending(QPainter& p);
    // The module or wire at a viewport point, module first - the canvas's precedence rule: a
    // box the pointer is inside beats a line that merely passes nearby.
    Pick pick_at(QPoint px) const;

    frame::DocumentHost& host_;
    std::string nm_;
    ui::NodeLayout layout_;
    Pick pick_;
    double scale_ = 1.0;
    // The box the scroll bars span: the layout's bounds, clamped to what a scroll bar can
    // address and never smaller than one window's worth, and during a drag grown to include
    // what the viewport is already looking at.
    ui::Rect content_;
    // The layout-space point at the viewport's top-left corner, from the scroll bars.
    ui::Point origin_;

    Gesture gesture_ = Gesture::None;
    // The connect gesture. The source is held by NAME and looked up again on every move, so a
    // module deleted from another editor in the middle of a drag ends the drag rather than
    // dangling.
    std::string connect_from_;
    bool dragging_ = false;
    // The move gesture, and the same rule about names. `move_origin_` is where the box was when
    // the gesture started, so the box follows the pointer by the DISTANCE it has travelled
    // rather than jumping its centre under the pointer.
    std::string move_module_;
    ui::Point move_origin_;
    ui::Point press_model_;
    QPointF press_px_;
    bool move_submitted_ = false;
    QPoint pointer_px_;

    // What the last repaint drew. Mutable because painting is const as far as this view's own
    // state is concerned and `paintEvent` is not.
    mutable std::size_t boxes_painted_ = 0;
    mutable std::size_t wires_painted_ = 0;
};

}  // namespace netlab::ui::node
