// Where a process model's state machine is DRAWN, and what the engine will make of it.
//
// WHY THIS IS HERE AND NOT IN THE WIDGET. A layout computed in this layer is a function - one
// that a headless test can ask "where is state `idle`, and is the arrow the user can see at
// (120, 40)?" without a window existing. The project canvas learnt the lesson the hard way
// (`sim/docs/ui-canvas.md` 3.3): a view that carries its own geometry is a second copy of the
// model, and the first time the two disagree the tested one is the one in this layer.
//
// WHERE A STATE'S POSITION COMES FROM, SINCE 2026-12-17. `process::StateDef` carries one - `x`,
// `y` and `has_position`, the centre of its circle in these same units - and the state table
// carries it from `fsm_version` 3 onwards. `sim/docs/model-authoring.md` 4a is the decision.
// `layout_fsm` is therefore the STARTING arrangement rather than the only answer:
//
//   * a state the machine has placed is drawn where the machine says;
//   * a state it has NOT placed is laid out here, by the breadth-first layering below, exactly
//     as every state was before;
//   * when nothing is placed, the result is the one this function has always produced - which
//     is what every model compiled into this build gets, what a state table written at version 1
//     or 2 gets, and what `ui::computed_state_positions` hands to an `Arrange`;
//   * when SOME are placed, the block of unplaced ones is translated to sit below the placed
//     ones, keeping its own internal layering, so a state added to an arranged machine appears
//     under the arrangement rather than somewhere inside it.
//
// So there is never a state being drawn whose geometry is unknown, and it holds per STATE.
//
// DETERMINISM IS STILL THE CONTRACT. `layout_fsm` depends on nothing but the `FsmDef` it is
// given: the same machine always produces the same picture, on any machine, in any build,
// whatever order the user made the edits in. Dragging changes the MACHINE (`ui::MoveState`), not
// a view's private copy of where things are, so reopening a document still cannot rearrange it
// and two users looking at one process model are still looking at one diagram.
// `sim/docs/ui-process.md` section 3 is the earlier decision and what this one paid for it.
//
// TRANSITION ORDER IS SEMANTICS. `FsmEngine::choose` tries the transitions out of a state in
// declaration order and takes the FIRST whose condition is true, so two transitions in the wrong
// order are a different program. This header is where that order is turned into something a
// picture can show: `FsmTransitionItem::order` is the position the engine will try it in, and
// `unreachable` says the engine can never reach it at all. It also separates the two things that
// are easy to confuse, because the engine does (`FsmEngine::compile`):
//
//   * a transition whose condition is EMPTY is unconditional. It is evaluated in order and is
//     always true, so everything ordered after it out of the same state is dead code.
//   * a transition whose condition is the word "default" is the FALLBACK. `compile` keeps it out
//     of the state's evaluation list entirely and takes it only when no other condition was
//     true, so its position in the list means nothing. There may be one per state.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/process/fsm.hpp"
#include "netlab/ui/selection.hpp"  // Point, Rect

namespace netlab::ui {

// The drawn size of the things on an FSM diagram, in MODEL units, which are pixels at 1:1 zoom.
// A view that is zoomed divides the hit radii by its scale, exactly as the canvas does, so a
// target is always the same number of pixels as the shape the user can see.
struct FsmLayoutParams {
    double state_radius = 26.0;        // a state is drawn as a CIRCLE of this radius
    double column_pitch = 190.0;       // between two layers of the breadth-first walk
    double row_pitch = 104.0;          // between two states of one layer
    std::size_t rows_per_column = 12;  // a layer taller than this spills into a second column
    double bow = 26.0;                 // how far a transition's curve bows off the straight line
    double bow_step = 22.0;            // ... per further transition between the same two states
    double loop_reach = 66.0;          // how far above its state a self-loop reaches
    bool operator==(const FsmLayoutParams&) const = default;
};

// What a target is, in model units. Same shape of decision as `HitParams`: a state is measured as
// the circle it is drawn as, and a transition needs real slack because a curve is two pixels wide.
// The tolerance is deliberately smaller than the radius - every transition ends on a state, and a
// tolerance as wide as the circle would steal the clicks meant for the state it arrives at.
struct FsmHitParams {
    double state_radius = 26.0;
    double transition_tolerance = 7.0;
    bool operator==(const FsmHitParams&) const = default;
};

// How `FsmEngine::compile` will treat a transition out of its source state.
enum class FsmRole : std::uint8_t {
    // A named condition: evaluated in declaration order, and its position decides the program.
    Ordered = 0,
    // No condition at all: evaluated in order and ALWAYS true. Everything after it is dead.
    Always,
    // The literal condition "default": the fallback, taken only when nothing else was true, and
    // not part of the evaluation order at all.
    Default,
};

const char* describe(FsmRole r);

struct FsmStateItem {
    std::string name;
    std::size_t index = 0;  // into `FsmDef::states`, which is what a command addresses it by
    Point at;               // the centre of the circle
    // True when `at` came from `StateDef::x`/`::y` rather than from the layering below.
    bool placed = false;
    bool forced = false;
    // The state the machine starts in: what `FsmDef::initial` names, or the FIRST state when it
    // names nothing (which is what the engine does, and what a fresh machine holds).
    bool initial = false;
    // A second state of the same name. The engine refuses such a table (`DuplicateState`); it is
    // still drawn, because a state the user cannot see is one they cannot delete.
    bool duplicate_name = false;

    bool operator==(const FsmStateItem&) const = default;
};

struct FsmTransitionItem {
    std::size_t index = 0;  // into `FsmDef::transitions`: what every FSM command addresses
    std::string from, to;
    FsmRole role = FsmRole::Ordered;
    // The 1-based position the engine will try this transition in, among those out of `from`.
    // Zero for a `Default`, which is not tried in that order, and for one that is not drawn.
    std::size_t order = 0;
    std::size_t order_count = 0;  // how many transitions are in that order
    // The engine can never take this one: an unconditional transition out of the same state is
    // ordered before it. Dead code, drawn as such, and reported as a warning - never refused.
    bool unreachable = false;
    bool self_loop = false;
    // `from` or `to` is not a state of this machine. Nothing is drawn (there is nowhere to draw
    // it) and the engine refuses the table with `UnknownState`.
    bool endpoint_missing = false;

    // Geometry: a quadratic Bezier from `tail` to `head` through `control`, both ends sitting on
    // the rim of their state's circle. A straight line is the same thing with the control point
    // on the line, so a view has one path to draw and one curve to hit-test.
    Point tail, head, control;
    Point label_at;  // where the condition text goes
    Point badge_at;  // where the order number goes: just outside the source state's rim

    bool operator==(const FsmTransitionItem&) const = default;
};

// A point on a transition's curve. `u` runs 0 (the tail) to 1 (the head).
Point fsm_curve_point(const FsmTransitionItem& t, double u);

struct FsmLayout {
    std::vector<FsmStateItem> states;            // in `FsmDef::states` order
    std::vector<FsmTransitionItem> transitions;  // in `FsmDef::transitions` order
    Rect bounds;                                 // what is drawn, padded; never empty
    // The state the machine starts in, resolved the engine's way. Empty when there are no states,
    // or when `FsmDef::initial` names something that is not one of them - which is a warning.
    std::string initial;
    bool initial_missing = false;
    // How many circles came from the machine's own coordinates and how many from the layering.
    // They sum to `states.size()`.
    std::size_t placed = 0;
    std::size_t unplaced = 0;

    const FsmStateItem* state(std::string_view name) const;
    const FsmStateItem* state_at(std::size_t index) const;

    // Defaulted, and used: "the same machine lays out the same way" is one assertion with it.
    bool operator==(const FsmLayout&) const = default;
};

// The whole diagram, computed from the machine and from nothing else.
FsmLayout layout_fsm(const process::FsmDef& def, const FsmLayoutParams& p = {},
                     LayoutMode mode = LayoutMode::Stored);

// Where the layering would put every state if nothing were placed, as the centre of each circle,
// in `FsmDef::states` order. This is what `ui::ArrangeFsm` stores and what a machine is given at
// creation; it is separate from the mutation for the reason `computed_module_positions` is.
std::vector<Point> computed_state_positions(const process::FsmDef& def,
                                            const FsmLayoutParams& p = {});

// --- hit testing ---------------------------------------------------------------------------

struct FsmHit {
    enum class Kind : std::uint8_t { None = 0, State, Transition };
    Kind kind = Kind::None;
    std::string state;           // Kind::State
    std::size_t transition = 0;  // Kind::Transition: the index a command takes
    bool empty() const { return kind == Kind::None; }
    bool operator==(const FsmHit&) const = default;
};

// What is under a point. A state wins over a transition that passes under it, for the reason the
// canvas gives for a node winning over its links: the icon is what the user is aiming at.
FsmHit hit_test_fsm(const FsmLayout& l, Point at, const FsmHitParams& h = {});

// --- the evaluation order, as an editor has to edit it ---------------------------------------

// The transitions out of one state, as indices into `FsmDef::transitions`, in the order the
// engine will try them. A `default` transition is NOT in this list: it is not tried in that
// order. This is the list a numbered diagram and an order list both show.
std::vector<std::size_t> transitions_in_order(const process::FsmDef& def, std::string_view state);

// The `to` index for `ui::ReorderTransition` that moves transition `which` one place EARLIER
// (delta -1) or LATER (delta +1) in its own state's evaluation order, leaving every other state's
// order alone. Nothing when there is nowhere to go, or when `which` is not an ordered transition.
//
// This exists because `ReorderTransition` addresses the FLAT list - which it must, since that is
// what the engine reads and what the undo has to restore exactly - while a user moves a
// transition within one state's order and should not have to know what lies between them in the
// table. Getting this arithmetic wrong in a widget would be an editor that silently reorders a
// different state's program, which is why it is here with its own tests.
std::optional<std::size_t> reorder_within_state(const process::FsmDef& def, std::size_t which,
                                                int delta);

// --- what the engine will refuse, or do that the user did not mean ---------------------------

enum class FsmWarningKind : std::uint8_t {
    InitialUnknown = 0,  // `initial` names a state that is not here: `UnknownInitial`
    DuplicateState,      // two states of one name: `DuplicateState`
    EndpointUnknown,     // a transition to or from a state that is not here: `UnknownState`
    DuplicateDefault,    // two `default` transitions out of one state: `DuplicateDefault`
    UnreachableOrdered,  // ordered after an unconditional transition out of the same state
    UnreachableDefault,  // the fallback can never be reached: something always holds first
    NoTransitionOut,     // a state the engine would fail in when asked for a transition
    ForcedLoop,          // forced states that unconditionally lead round to each other
};

const char* describe(FsmWarningKind k);

struct FsmWarning {
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);

    FsmWarningKind kind = FsmWarningKind::InitialUnknown;
    std::string text;   // written for the user
    std::string state;  // the state it is about, when it is about one
    // The transition it is about, as an index into `FsmDef::transitions`; `kNone` for none.
    std::size_t transition = kNone;
};

// Everything this layer can tell about a machine without running it, in a fixed order so that a
// view's list never depends on how the machine was built. Each one is something `FsmEngine` will
// refuse or do, and none of them is a reason to refuse an EDIT: a machine halfway through being
// drawn is allowed to be broken, exactly as a model halfway through being built is allowed to be
// invalid (`sim/docs/ui-frame.md` section 5).
std::vector<FsmWarning> fsm_warnings(const process::FsmDef& def);
// The same, for a caller that already has the layout - which a view does, and recomputing it per
// edit is the one cost in this header big enough to notice (section 8 of the document has the
// figure). The layout must be `layout_fsm(def)`: it is read for the roles, the order and the
// resolved names, not re-derived.
std::vector<FsmWarning> fsm_warnings(const process::FsmDef& def, const FsmLayout& layout);

}  // namespace netlab::ui
