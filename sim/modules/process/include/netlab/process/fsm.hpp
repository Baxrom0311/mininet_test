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
    std::string enter_exec;  // bound executive name, "" = none
    std::string exit_exec;
    std::string doc;
};

struct TransitionDef {
    std::string from;
    std::string to;
    std::string condition;  // bound condition name, "default", or "" = unconditional
    std::string executive;  // bound executive name or ""
    std::string name;       // optional label (tr_N)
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
    std::vector<std::string> state_vars;  // documentation only ("int server_busy")
    std::vector<std::string> temp_vars;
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
