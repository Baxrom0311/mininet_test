#pragma once
// The FSM is data: a table of states and transitions whose executives and conditions are
// member functions bound by name. FsmEngine compiles the table once and runs invocations with
// the OPNET observable semantics (see sim/docs/process.md section 2).
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/process/types.hpp"

namespace netlab::process {

struct AttrDef {
    std::string name;
    AttrValue default_value;
    std::string units;
    std::string doc;
    // Symbolic values of a numeric attribute: the display string and the number a model reads
    // through op_ima_obj_attr_get. The real simple_source pairs "Infinity" with -1.0, and its
    // code branches on exactly that value, so the mapping is per attribute, not global.
    std::vector<std::pair<std::string, double>> symbols;
};

struct StateDef {
    std::string name;
    bool forced = false;
    // The NAME of the executive the engine binds: `Bindings::find_exec` looks this up, and a name
    // it does not hold fails the model with `FsmErrc::UnboundExecutive`. "" = none.
    std::string enter_exec;
    std::string exit_exec;
    std::string doc;
    // The BODY the user wrote, if this model is authored rather than compiled in. Nothing in the
    // engine reads these: a generator turns them into the methods that `enter_exec`/`exit_exec`
    // then name, which is why the name stays the engine's wiring and the body is only cargo here.
    // Empty on every model this build compiles in, and on every document written before
    // state-table version 2. See sim/docs/model-authoring.md.
    //
    // AT THE END, AND WITH INITIALISERS, ON PURPOSE. Every model compiled into this build fills
    // a `StateDef` positionally, so a field inserted in the MIDDLE silently shifts a model's
    // `doc` string into its `enter_code`. The first draft of this change did exactly that and
    // only `-Werror=missing-field-initializers` caught it. The initialiser is what keeps that
    // warning useful rather than noisy: without it, every one of those call sites would have to
    // be edited to say "no code" in a product where almost no model has any.
    std::string enter_code{};
    std::string exit_code{};
    // WHERE THE EDITOR DRAWS IT: the centre of the state's circle, in the process editor's layout
    // units. Nothing in the engine reads these either - a position is presentation, and it is in
    // the model for the reason `sim/docs/model-authoring.md` 4a gives, which is that an author's
    // arrangement of a machine of any size is knowledge no layout algorithm has.
    //
    // `has_position` false means "nobody has placed this state", and that is a state with a
    // meaning rather than a missing value: `ui::layout_fsm` places such a state itself, so a
    // state added to a machine somebody arranged by hand is laid out by the engine while its
    // neighbours keep what they were given. Every model compiled into this build leaves all
    // three alone, and so does every document written before state-table version 3.
    //
    // AT THE END, for the reason the code blocks above are at the end: positional aggregate
    // initialisation.
    double x{};
    double y{};
    bool has_position{};
};

struct TransitionDef {
    std::string from;
    std::string to;
    std::string condition;  // bound condition name, "default", or "" = unconditional
    std::string executive;  // bound executive name or ""
    std::string name;       // optional label (tr_N)
    // The bodies behind those two names, on an authored model. Same rule as `StateDef`: the
    // engine binds by name and never reads these, they go last, and they carry initialisers.
    std::string condition_code{};
    std::string executive_code{};
};

// Module-level interrupt settings carried by every process model (node editor attributes).
// The defaults are the inherited defaults of the real `.pr.m` attributes: `begsim intrpt` and
// `endsim intrpt` disabled, `failure/recovery intrpts` "disabled", `intrpt interval` disabled,
// priority 0, super priority off (sim/docs/process.md section 1).
struct InterruptSettings {
    bool begsim = false;
    bool endsim = false;
    FailMode failure = FailMode::Disabled;
    FailMode recovery = FailMode::Disabled;
    SimTime interval{};         // 0 = no regular interrupts
    std::int32_t priority = 0;  // higher runs first among simultaneous interrupts
    bool super_priority = false;
};

struct FsmDef {
    std::string model;
    std::string initial;  // state name ("" = first state)
    std::vector<StateDef> states;
    std::vector<TransitionDef> transitions;  // declaration order == evaluation order
    std::vector<AttrDef> attributes;
    // Declarations, one per entry, in the form a C++ declaration takes ("int server_busy").
    // They were documentation when nothing could be generated from them; they are now what the
    // generator emits as the members that live for one process (`state_vars`) and the ones that
    // do not (`temp_vars`). Models compiled into this build still only document themselves with
    // them, which is why nothing here validates them as declarations.
    std::vector<std::string> state_vars;
    std::vector<std::string> temp_vars;
    // Model-wide code on an authored model. Four blocks, and they are four because the reference
    // has six places code can live and two of them are already lists above (`state_vars`,
    // `temp_vars`). All empty on a model compiled into this build.
    //
    //   header_block       what the generated unit begins with: includes, types, constants
    //   function_block     the helpers the states call
    //   diagnostic_block   an entry point the KERNEL calls, not the state machine, to print
    //                      whatever this model wants to say about itself when asked
    //   termination_block  an entry point the kernel calls once at the end of the run, for a
    //                      model that has something to free or something final to record
    //
    // The last two are a different kind of thing from the first two: they are called from
    // outside the machine, so the generator emits them as overrides rather than as helpers, and
    // a model may have them with no states at all.
    std::string header_block{};
    std::string function_block{};
    std::string diagnostic_block{};
    std::string termination_block{};
    InterruptSettings intrpts;
    std::uint32_t subqueue_count = 0;  // queue modules
    std::string doc;
};

enum class FsmErrc {
    UnknownState,
    UnknownInitial,
    DuplicateState,
    DuplicateDefault,
    UnboundExecutive,
    UnboundCondition,
    NoStates,
    NoTransition,
    ForcedLoop,
    NotCompiled,
    Failed,  // invoked after an earlier error
};
std::string_view to_string(FsmErrc e);

struct FsmError {
    FsmErrc code;
    std::string message;
};

class Process;

// Collects executives (void()) and conditions (bool()) under names. Methods of the derived
// process class are bound with their `this`; the Binder never outlives the process.
class Binder {
public:
    explicit Binder(Process* self) : self_(self) {}

    template <class D>
    void exec(std::string name, void (D::*fn)()) {
        auto* d = static_cast<D*>(self_);
        execs_[std::move(name)] = [d, fn] { (d->*fn)(); };
    }
    template <class D>
    void cond(std::string name, bool (D::*fn)()) {
        auto* d = static_cast<D*>(self_);
        conds_[std::move(name)] = [d, fn] { return (d->*fn)(); };
    }
    template <class D>
    void cond(std::string name, bool (D::*fn)() const) {
        auto* d = static_cast<D*>(self_);
        conds_[std::move(name)] = [d, fn] { return (d->*fn)(); };
    }
    void exec(std::string name, std::function<void()> fn) { execs_[std::move(name)] = std::move(fn); }
    void cond(std::string name, std::function<bool()> fn) { conds_[std::move(name)] = std::move(fn); }

    const std::function<void()>* find_exec(std::string_view name) const;
    const std::function<bool()>* find_cond(std::string_view name) const;

private:
    Process* self_;
    std::map<std::string, std::function<void()>, std::less<>> execs_;
    std::map<std::string, std::function<bool()>, std::less<>> conds_;
};

// Compiled FSM instance (one per process). `def` must outlive the engine (static tables).
class FsmEngine {
public:
    FsmEngine() = default;
    static std::expected<FsmEngine, FsmError> compile(const FsmDef& def, const Binder& b);

    // One invocation: first call enters the initial state; later calls resume the blocked
    // unforced state. Runs until an unforced state blocks or an error occurs.
    std::expected<void, FsmError> invoke();

    bool compiled() const { return def_ != nullptr; }
    bool started() const { return started_; }
    bool failed() const { return failed_; }
    std::size_t state() const { return cur_; }
    std::string_view state_name() const;
    const FsmDef& def() const { return *def_; }
    std::uint64_t invocations() const { return invocations_; }
    // Number of times several non-default conditions were true at once (the first was taken).
    std::uint64_t ambiguous_transitions() const { return ambiguous_; }

    // Optional trace callback (tests, debugger): what = "enter"/"exit"/"trans"/"block".
    std::function<void(std::string_view what, std::string_view name)> trace;

    static constexpr std::uint64_t kForcedStepLimit = 1'000'000;

private:
    struct CTrans {
        std::size_t from = 0, to = 0, def_index = 0;
        std::function<bool()> cond;  // empty = unconditional
        std::function<void()> exec;
        bool is_default = false;
    };
    struct CState {
        std::function<void()> enter, exit;
        bool forced = false;
        std::vector<std::size_t> trans;  // indices into trans_, declaration order
        int default_trans = -1;
    };
    std::expected<std::size_t, FsmError> choose(std::size_t st);
    std::expected<void, FsmError> run_from(std::size_t st, bool entering);

    const FsmDef* def_ = nullptr;
    std::vector<CState> states_;
    std::vector<CTrans> trans_;
    std::size_t initial_ = 0;
    std::size_t cur_ = 0;
    bool started_ = false;
    bool failed_ = false;
    std::uint64_t invocations_ = 0;
    std::uint64_t ambiguous_ = 0;
};

}  // namespace netlab::process
