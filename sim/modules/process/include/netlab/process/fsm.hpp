#pragma once
// The FSM is data: a table of states and transitions. Conditions and executives are member
// functions of a Process subclass, bound by name through FsmBuilder<Derived>.
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/process/types.hpp"

namespace netlab::process {

class Process;

using ExecFn = std::function<void(Process&)>;
using CondFn = std::function<bool(Process&)>;

struct StateDef {
    std::string name;
    bool forced = false;
    std::string enter_name;  // bound executive names (for JSON / diagnostics); empty = none
    std::string exit_name;
    ExecFn enter;
    ExecFn exit;
};

struct TransitionDef {
    std::string name;  // tr_N by default
    std::size_t from = 0;
    std::size_t to = 0;
    std::string cond_name;  // empty = unconditional (always true), "default" = default transition
    std::string exec_name;
    bool is_default = false;
    CondFn cond;  // null for unconditional/default
    ExecFn exec;
};

class FsmTable {
public:
    explicit FsmTable(std::string model_name) : model_(std::move(model_name)) {}

    const std::string& model_name() const { return model_; }
    const std::vector<StateDef>& states() const { return states_; }
    const std::vector<TransitionDef>& transitions() const { return transitions_; }
    std::size_t initial_state() const { return initial_; }
    std::optional<std::size_t> state_index(std::string_view name) const;

    // Outgoing transitions of a state, in declaration order (indices into transitions()).
    const std::vector<std::size_t>& outgoing(std::size_t state) const { return out_[state]; }

    // Structural checks: initial state exists, every transition endpoint valid, at most one default
    // per state, every non-forced... (states may lack outgoing transitions; a transition error is raised at run time).
    Status validate() const;

    // Minimal JSON (no dependency): {"model":..,"initial":..,"states":[..],"transitions":[..]}.
    std::string to_json() const;

    // Low-level mutation (FsmBuilder is the convenient front end).
    std::size_t add_state(StateDef s);
    std::size_t add_transition(TransitionDef t);
    void set_initial(std::size_t s) { initial_ = s; }

private:
    std::string model_;
    std::vector<StateDef> states_;
    std::vector<TransitionDef> transitions_;
    std::vector<std::vector<std::size_t>> out_;
    std::size_t initial_ = 0;
};

// Typed builder: binds `bool (D::*)()` conditions and `void (D::*)()` executives by name.
template <class D>
class FsmBuilder {
public:
    explicit FsmBuilder(std::string model_name) : table_(std::make_shared<FsmTable>(std::move(model_name))) {}

    using Exec = void (D::*)();
    using Cond = bool (D::*)();

    FsmBuilder& state(std::string name, bool forced, Exec enter = nullptr, std::string enter_name = "",
                      Exec exit = nullptr, std::string exit_name = "") {
        StateDef s;
        s.name = std::move(name);
        s.forced = forced;
        s.enter_name = enter ? (enter_name.empty() ? s.name + "_enter" : std::move(enter_name)) : "";
        s.exit_name = exit ? (exit_name.empty() ? s.name + "_exit" : std::move(exit_name)) : "";
        s.enter = wrap(enter);
        s.exit = wrap(exit);
        table_->add_state(std::move(s));
        return *this;
    }
    FsmBuilder& forced(std::string name, Exec enter = nullptr, Exec exit = nullptr) {
        return state(std::move(name), true, enter, "", exit, "");
    }
    FsmBuilder& unforced(std::string name, Exec enter = nullptr, Exec exit = nullptr) {
        return state(std::move(name), false, enter, "", exit, "");
    }
    FsmBuilder& initial(std::string_view name) {
        auto i = table_->state_index(name);
        if (i) table_->set_initial(*i);
        return *this;
    }
    // Conditional transition. `cond_name` is what the JSON/diagnostics show (e.g. "ARRIVAL").
    FsmBuilder& transition(std::string_view from, std::string_view to, Cond cond, std::string cond_name,
                           Exec exec = nullptr, std::string exec_name = "") {
        TransitionDef t = make(from, to);
        t.cond_name = std::move(cond_name);
        t.cond = cond ? CondFn([cond](Process& p) { return (static_cast<D&>(p).*cond)(); }) : CondFn{};
        t.exec = wrap(exec);
        t.exec_name = exec ? (exec_name.empty() ? "exec" : std::move(exec_name)) : "";
        table_->add_transition(std::move(t));
        return *this;
    }
    // Unconditional transition (condition text empty: always true).
    FsmBuilder& always(std::string_view from, std::string_view to, Exec exec = nullptr, std::string exec_name = "") {
        return transition(from, to, nullptr, "", exec, std::move(exec_name));
    }
    FsmBuilder& default_transition(std::string_view from, std::string_view to, Exec exec = nullptr,
                                   std::string exec_name = "") {
        TransitionDef t = make(from, to);
        t.cond_name = "default";
        t.is_default = true;
        t.exec = wrap(exec);
        t.exec_name = exec ? (exec_name.empty() ? "exec" : std::move(exec_name)) : "";
        table_->add_transition(std::move(t));
        return *this;
    }
    std::shared_ptr<const FsmTable> build() const { return table_; }

private:
    static ExecFn wrap(Exec e) {
        if (!e) return {};
        return [e](Process& p) { (static_cast<D&>(p).*e)(); };
    }
    TransitionDef make(std::string_view from, std::string_view to) {
        TransitionDef t;
        t.name = "tr_" + std::to_string(table_->transitions().size() + 1);
        t.from = table_->state_index(from).value_or(static_cast<std::size_t>(-1));
        t.to = table_->state_index(to).value_or(static_cast<std::size_t>(-1));
        return t;
    }
    std::shared_ptr<FsmTable> table_;
};

}  // namespace netlab::process
