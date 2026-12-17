// The drawing surface of the process editor: one `process::FsmDef` as states and transitions.
//
// WHAT THIS CLASS IS AND IS NOT. It is a view. It owns the zoom, the pan, what is selected and
// the gesture the pointer is in the middle of, and it owns NO geometry and no document: it is
// handed a decoded machine, it asks `sim/ui/core` where everything goes (`ui::layout_fsm`) and
// what the engine will make of it (`ui::fsm_warnings`), and it draws that. It never sees a
// `model::Model`, never submits a command and never knows which process model it is showing -
// `ProcessEditor` owns all of that. So every rule about what is where, and about which
// transition the engine tries first, is tested in `netlab_ui_core_tests` without a widget.
//
// There is no scene graph, for the reason `sim/docs/ui-canvas.md` 3.1 gives: one item per state
// would be a second copy of a layout that is already a pure function of the machine, and it
// would have to be rebuilt after every edit.
//
// A STATE CAN NOW BE DRAGGED, because a state has a position of its own
// (`process::StateDef::x`/`::y`, encoded at `fsm_version` 3 - `sim/docs/model-authoring.md` 4a).
// A plain drag moves it; SHIFT held draws a transition, which is the gesture that used to be
// plain. The same split as the node diagram's, and for the same reason: a position can only be
// reached by dragging, while a transition can also be drawn from the editor's own panel.
//
// This view still owns no geometry and submits no command. It emits `move_requested` with the
// position the pointer has reached and whether the gesture is already under way; `ProcessEditor`
// turns that into `ui::MoveState` through `submit` or `submit_coalescing`, which is what makes a
// whole drag one undo entry.
#pragma once

#include <QAbstractScrollArea>
#include <QFont>
#include <QPoint>
#include <QPointF>
#include <QString>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "netlab/process/fsm.hpp"
#include "netlab/ui/fsm_layout.hpp"

class QKeyEvent;
class QMouseEvent;
class QPainter;
class QPaintEvent;
class QResizeEvent;
class QWheelEvent;

namespace netlab::ui::proc {

// What is selected on the sheet. A state is held by NAME, as the frame's contract requires. A
// transition has no name to hold - `TransitionDef::name` is optional and the command set
// addresses a transition by its position - so it is held by index, and `ProcessEditor` is where
// that index is checked against the transition it was pointing at after every edit.
struct DiagramSelection {
    enum class Kind : std::uint8_t { None = 0, State, Transition };
    Kind kind = Kind::None;
    std::string state;
    std::size_t transition = 0;

    bool empty() const { return kind == Kind::None; }
    bool operator==(const DiagramSelection&) const = default;
};

class FsmDiagram final : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit FsmDiagram(QWidget* parent = nullptr);
    ~FsmDiagram() override;

    // --- the machine ----------------------------------------------------------------------

    // The machine to draw, decoded by the editor. Recomputes the layout and the warnings, keeps
    // the selection when what it names is still there, and repaints.
    void set_machine(process::FsmDef def);
    // There is nothing to draw: no process model, or a state table this build cannot read. The
    // sheet is blank and the selection is gone.
    void clear_machine();

    const process::FsmDef& machine() const { return def_; }
    const ui::FsmLayout& layout() const { return layout_; }
    const std::vector<ui::FsmWarning>& warnings() const { return warnings_; }
    // The transitions out of one state, in the order the engine tries them. The order list in the
    // editor's panel and the numbers on the sheet are the same answer.
    std::vector<std::size_t> order_of(const std::string& state) const;

    // --- selection ------------------------------------------------------------------------

    // --- what a compile said ----------------------------------------------------------------
    //
    // The diagram draws a diagnostic where the author wrote the code it is about, which is the
    // whole point of phase 3.4: a state whose enter block will not compile is marked on the
    // DIAGRAM, not only in a wall of text about a generated file. It is handed names and
    // positions and nothing else - which severity belongs to which state is worked out by
    // `ui::DiagnosticSet` in `sim/ui/core`, where it is tested without a window.
    //
    // `true` in either map means an error (or worse); `false` means a warning only. A state or a
    // transition the maps do not mention is drawn exactly as it was.
    void set_diagnostics(std::map<std::string, bool, std::less<>> states,
                         std::map<std::size_t, bool> transitions);
    void clear_diagnostics();
    bool has_diagnostics() const { return !diag_states_.empty() || !diag_transitions_.empty(); }

    const DiagramSelection& selection() const { return sel_; }
    // The state the pointer is dragging, empty when none. The editor calls `move_refused` when a
    // `ui::MoveState` it submitted was not applied, which ends the gesture rather than leaving
    // the pointer apparently dragging something that is not moving.
    const std::string& moving() const { return move_state_; }
    void move_refused();
    void select_state(const std::string& name);
    void select_transition(std::size_t index);
    void clear_selection();

    // --- zoom and pan ---------------------------------------------------------------------

    static constexpr double kMinScale = 1.0 / 8.0;
    static constexpr double kMaxScale = 4.0;

    double scale() const { return scale_; }
    void set_scale(double s, QPoint anchor_px);
    void zoom_in();
    void zoom_out();
    void zoom_reset();
    void zoom_to_fit();
    ui::Point origin() const;

    // --- geometry, for the editor and for a test -------------------------------------------

    QPointF to_pixel(ui::Point p) const;
    ui::Point to_model(QPointF px) const;
    // The hit radii for this view: the model-unit sizes divided by the scale, so that a target is
    // always the same number of pixels as the shape the user can see.
    ui::FsmHitParams hit_params() const;
    // Where a state is drawn, in pixels. A test aims at this rather than at a guess.
    QPoint pixel_of_state(const std::string& name) const;
    QPoint pixel_on_transition(std::size_t index, double u) const;

Q_SIGNALS:
    void selection_changed();
    // A shift-drag from one state to another: the editor turns it into `ui::AddTransition`.
    void connect_requested(const QString& from, const QString& to);
    // A plain drag of a state. `x` and `y` are where its centre should go, in layout units;
    // `continuing` is false for the FIRST command of the gesture and true for every later one,
    // which is exactly the `submit` / `submit_coalescing` distinction. Only this view knows where
    // a gesture began, which is why the flag comes from here and not from the editor.
    void move_requested(const QString& state, double x, double y, bool continuing);
    // A double click on empty space.
    void add_state_requested();
    // A double click on a state: the editor puts the cursor in its name field.
    void state_activated(const QString& name);
    // Delete or Backspace with something selected.
    void delete_requested();
    // Something to tell the user that is not an error dialog. Nothing in this directory raises a
    // modal dialog at all.
    void status_message(const QString& text);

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
    enum class Gesture : std::uint8_t { None = 0, Connect, Pan, Move };

    void recompute(bool keep_view);
    void update_scrollbars();
    void paint_transitions(QPainter& p);
    void paint_states(QPainter& p);
    void paint_pending(QPainter& p);
    void cancel_gesture();
    void drag_to(QPointF at);
    bool state_has_warning(const std::string& name) const;
    void set_selection(DiagramSelection s);

    process::FsmDef def_;
    ui::FsmLayout layout_;
    std::vector<ui::FsmWarning> warnings_;
    // THE NAMES IN `warnings_`, ONCE. Each painted state asks whether it has a warning, and
    // asking the list was a scan of it: one repaint cost states-on-screen times warnings, and
    // BOTH of those grow with the document - a machine whose every state has no transition out of
    // it has one warning per state, and a thousand dead transitions out of one state are a
    // thousand warnings. A repaint of 200 states on screen went from 30 ms to 122 ms as the
    // warning count went from 0 to 8000 with the picture unchanged, which is a cost the editor's
    // own cost test could not see: its machines have no warnings at all. `sim/docs/ui-process.md`
    // section 8.6.
    std::set<std::string, std::less<>> warned_states_;
    // What the last compile said, by the name or the position of the thing it was about. Kept
    // across a repaint and across an edit: a diagnostic goes stale when the code it is about
    // changes, and the editor is what decides that (it clears them when it recompiles or when the
    // machine it is showing changes), because only the editor knows what was compiled.
    std::map<std::string, bool, std::less<>> diag_states_;
    std::map<std::size_t, bool> diag_transitions_;
    bool has_machine_ = false;

    DiagramSelection sel_;
    double scale_ = 1.0;
    ui::Rect content_;

    Gesture gesture_ = Gesture::None;
    QPointF press_px_;
    QPointF pointer_px_;
    // The state a connect gesture started on, by NAME, re-looked-up on every move and dropped
    // when it stops being there - the rule the canvas's half-drawn link had to learn.
    std::string connect_from_;
    // The move gesture, held by name and re-looked-up on every move for the same reason.
    // `move_origin_` is where the circle was when the gesture started, so the state follows the
    // pointer by the distance it has travelled rather than jumping its centre under the pointer.
    std::string move_state_;
    ui::Point move_origin_;
    ui::Point press_model_;
    bool move_submitted_ = false;
    QPoint pan_from_;
    QFont badge_font_;
};

}  // namespace netlab::ui::proc
