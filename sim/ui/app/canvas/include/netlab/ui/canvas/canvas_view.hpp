// The drawing surface of the project canvas: the objects of one scope as icons and wires, on a
// scrollable, zoomable sheet.
//
// WHAT THIS CLASS IS AND IS NOT. It is a view: it owns the scope it is showing, the zoom, the pan,
// the selection the user can see, and the gesture the pointer is in the middle of. It owns no
// geometry. Every question of the form "what is at this point", "what is drawn in this scope" and
// "where is this object drawn" is answered by `sim/ui/core`, which answers it over the model with
// no widget in sight - so the rule that decides whether a click lands on a node or on the link
// that ends at it is tested in the engine's own test suite and not here.
//
// There is no scene graph. One `QAbstractScrollArea` paints the scope straight from
// `ui::layout_of_scope`, which is the model's geometry and nothing else; see sim/docs/ui-canvas.md
// section 3 for why a `QGraphicsScene` full of items was not used, since the specification
// suggests one.
//
// Positions are MODEL units. Icons are a fixed number of PIXELS, so they stay legible at every
// zoom and so the hit radii - which `ui::HitParams` gives in model units and this view divides by
// its scale - describe exactly the circle the user can see.
#pragma once

#include <QAbstractScrollArea>
#include <QPoint>
#include <QPointF>
#include <QString>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/selection.hpp"

class QKeyEvent;
class QMouseEvent;
class QPainter;
class QPaintEvent;
class QResizeEvent;
class QWheelEvent;

namespace netlab::ui::canvas {

// What the next click will do.
enum class Tool : std::uint8_t {
    Select = 0,  // click, shift-click, rubber band, drag
    PlaceNode,   // the next click puts a node from the palette down
    PlaceLink,   // the next two clicks name a link's two ends
};

class CanvasView final : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit CanvasView(frame::DocumentHost& host, QWidget* parent = nullptr);
    ~CanvasView() override;

    // --- the document moved ---------------------------------------------------------------
    //
    // Re-reads the scope's geometry, drops a scope or a selection that no longer exists, and
    // repaints. Called for every `ChangeScope::Edited`.
    void rebuild();
    // The document was REPLACED. Back to the top level with nothing selected: a name that
    // happens to match in the new document is not the same object.
    void document_reloaded();

    // --- scope ----------------------------------------------------------------------------

    const std::string& scope() const { return scope_; }
    // "" is the top level. A name that is not a subnet of the model falls back to the top level
    // rather than showing an empty sheet the user cannot get out of.
    void set_scope(std::string name);
    // Where this scope sits in the subnet tree: the steps a breadcrumb shows and whether the
    // chain reaches the top level at all. `ui::scope_chain_of` is the one walk, indexed and
    // bounded - a parent chain is allowed to be a cycle in a document being built, and a
    // breadcrumb that walks one for ever is a hung window. Ask for it ONCE per refresh: the walk
    // is cheap but it is not free, and a breadcrumb is refreshed after every edit.
    ui::ScopeChain scope_path() const;
    // The two questions above, each as its own answer, for a caller that wants only one.
    std::vector<std::string> scope_chain() const;
    bool scope_chain_broken() const;
    bool go_up();

    // --- selection ------------------------------------------------------------------------

    const ui::Selection& selection() const { return selection_; }
    void select_all();
    void clear_selection();
    void set_selection(ui::Selection s);

    // --- zoom and pan ---------------------------------------------------------------------

    static constexpr double kMinScale = 1.0 / 32.0;
    static constexpr double kMaxScale = 16.0;

    double scale() const { return scale_; }
    // Sets the zoom, keeping the model point under `anchor_px` where it is - which is what makes
    // a wheel zoom feel as if it is pulling the sheet towards the pointer.
    void set_scale(double s, QPoint anchor_px);
    void zoom_in();
    void zoom_out();
    void zoom_reset();
    // Scales so that the whole scope fits, then centres it. A scope with nothing in it is left
    // at 1:1 - there is nothing to fit to.
    void zoom_to_fit();
    // The model point at the viewport's top-left corner.
    ui::Point origin() const;
    void set_origin(ui::Point p);

    // --- tools ----------------------------------------------------------------------------

    Tool tool() const { return tool_; }
    const QString& armed_entry() const { return armed_; }
    void arm_select();
    // `palette_name` is reported straight back in `place_node_requested`: this view knows nothing
    // about palettes, libraries or imports, which live in the editor.
    void arm_place_node(QString palette_name);
    void arm_place_link(QString palette_name);
    // The first end of a link being drawn, empty when none has been picked yet.
    const std::string& link_source() const { return link_from_; }

    // --- geometry, for the editor and for a test ------------------------------------------

    QPointF to_pixel(ui::Point p) const;
    ui::Point to_model(QPointF px) const;
    // The hit radii for this view: `ui::HitParams`'s model-unit defaults divided by the scale, so
    // that a target is the same size in pixels however far the user has zoomed in.
    ui::HitParams hit_params() const;
    const std::vector<ui::ScopeItem>& items() const { return items_; }
    // Where an object of this scope is drawn, from the layout this view is holding. Nothing for
    // an object that is not drawn here.
    std::optional<ui::Point> item_position(const ui::ObjectRef& r) const;
    const ui::ScopeItem* item(const ui::ObjectRef& r) const;
    // The object the validator is complaining about, when it is one this scope draws.
    std::optional<ui::ObjectRef> invalid_object() const;

Q_SIGNALS:
    // The selection changed, by a click, a band, a prune or a scope change.
    void selection_changed();
    void scope_changed();
    // Something to tell the user that is not an error dialog: a refused edit, a gesture that
    // cannot be made here. The editor shows it; nothing in this directory raises a dialog.
    void status_message(const QString& text);
    // A click with a tool armed. The editor owns the palette and the commands.
    void place_node_requested(const QString& palette_name, double x, double y);
    void place_link_requested(const QString& palette_name, const QString& a, const QString& b);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;

private:
    enum class Gesture : std::uint8_t { None = 0, Band, Drag, Pan };

    const model::Model& model() const { return host_.model(); }
    // The model-space box the scroll bars span. `keep_view` unions it with what the viewport is
    // looking at right now, which is what stops the sheet sliding under the pointer when an edit
    // changes the bounding box of the content - see the comment on the definition.
    void recompute_content(bool keep_view);
    void grow_content_to_view(ui::Point o);
    // Keeps the box inside what a scroll bar can address, so that `origin()` is always a model
    // point this view can convert to and from a pixel. See `kCoordLimit` in the source.
    void clamp_content();
    void update_scrollbars();
    void emit_if_selection_moved(const ui::Selection& before);
    void paint_grid(QPainter& p);
    void paint_links(QPainter& p);
    void paint_objects(QPainter& p);
    void paint_overlays(QPainter& p);
    void finish_band(QPointF at, bool add);
    void drag_to(QPointF at);
    void cancel_gesture();

    frame::DocumentHost& host_;

    std::string scope_;
    double scale_ = 1.0;
    ui::Selection selection_;
    // The scope's drawing geometry, re-read from `ui::layout_of_scope` whenever the document
    // changes. Held so that a pan, a zoom or a repaint costs nothing: a repaint that asked the
    // model for each object's position would search its lists once per object.
    std::vector<ui::ScopeItem> items_;
    // The model-space box the scroll bars span: what is in the scope, padded, and never empty.
    ui::Rect content_;

    Tool tool_ = Tool::Select;
    QString armed_;
    std::string link_from_;

    Gesture gesture_ = Gesture::None;
    QPointF press_px_;
    ui::Point press_model_;
    QPointF pointer_px_;
    // The object being dragged, by NAME, and where it was when the gesture started. Re-looked-up
    // on every move, and the drag ends if it stops being there.
    ui::ObjectRef drag_ref_;
    ui::Point drag_origin_;
    // False until this gesture's FIRST move has been submitted. The first goes through `submit`
    // and the rest through `submit_coalescing`, which is what makes a whole drag one undo entry.
    bool drag_submitted_ = false;
    QPoint pan_from_;
    bool band_live_ = false;
};

}  // namespace netlab::ui::canvas
