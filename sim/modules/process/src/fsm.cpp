#include "netlab/process/fsm.hpp"

#include <map>

namespace netlab::process {

std::string_view to_string(FsmErrc e) {
    switch (e) {
        case FsmErrc::UnknownState: return "unknown state";
        case FsmErrc::UnknownInitial: return "unknown initial state";
        case FsmErrc::DuplicateState: return "duplicate state";
        case FsmErrc::DuplicateDefault: return "duplicate default transition";
        case FsmErrc::UnboundExecutive: return "unbound executive";
        case FsmErrc::UnboundCondition: return "unbound condition";
        case FsmErrc::NoStates: return "no states";
        case FsmErrc::NoTransition: return "no transition condition true";
        case FsmErrc::ForcedLoop: return "endless forced-state loop";
        case FsmErrc::NotCompiled: return "fsm not compiled";
        case FsmErrc::Failed: return "fsm failed earlier";
    }
    return "?";
}

const std::function<void()>* Binder::find_exec(std::string_view name) const {
    auto it = execs_.find(name);
    return it == execs_.end() ? nullptr : &it->second;
}

const std::function<bool()>* Binder::find_cond(std::string_view name) const {
    auto it = conds_.find(name);
    return it == conds_.end() ? nullptr : &it->second;
}

namespace {
std::unexpected<FsmError> fsm_fail(FsmErrc c, std::string msg) {
    return std::unexpected(FsmError{c, std::move(msg)});
}
}  // namespace

std::expected<FsmEngine, FsmError> FsmEngine::compile(const FsmDef& def, const Binder& b) {
    FsmEngine e;
    e.def_ = &def;
    if (def.states.empty()) return fsm_fail(FsmErrc::NoStates, def.model + ": no states");
    std::map<std::string_view, std::size_t> index;
    for (std::size_t i = 0; i < def.states.size(); ++i) {
        const StateDef& s = def.states[i];
        if (!index.emplace(s.name, i).second)
            return fsm_fail(FsmErrc::DuplicateState, def.model + ": duplicate state '" + s.name + "'");
        CState cs;
        cs.forced = s.forced;
        if (!s.enter_exec.empty()) {
            const auto* f = b.find_exec(s.enter_exec);
            if (!f) return fsm_fail(FsmErrc::UnboundExecutive, def.model + ": enter executive '" + s.enter_exec + "'");
            cs.enter = *f;
        }
        if (!s.exit_exec.empty()) {
            const auto* f = b.find_exec(s.exit_exec);
            if (!f) return fsm_fail(FsmErrc::UnboundExecutive, def.model + ": exit executive '" + s.exit_exec + "'");
            cs.exit = *f;
        }
        e.states_.push_back(std::move(cs));
    }
    if (def.initial.empty()) {
        e.initial_ = 0;
    } else {
        auto it = index.find(def.initial);
        if (it == index.end())
            return fsm_fail(FsmErrc::UnknownInitial, def.model + ": initial state '" + def.initial + "'");
        e.initial_ = it->second;
    }
    for (std::size_t i = 0; i < def.transitions.size(); ++i) {
        const TransitionDef& t = def.transitions[i];
        auto from = index.find(t.from);
        auto to = index.find(t.to);
        if (from == index.end() || to == index.end())
            return fsm_fail(FsmErrc::UnknownState,
                            def.model + ": transition '" + t.name + "' " + t.from + " -> " + t.to);
        CTrans ct;
        ct.from = from->second;
        ct.to = to->second;
        ct.def_index = i;
        if (t.condition == "default") {
            ct.is_default = true;
            CState& cs = e.states_[ct.from];
            if (cs.default_trans >= 0)
                return fsm_fail(FsmErrc::DuplicateDefault, def.model + ": state '" + t.from + "' has two defaults");
            cs.default_trans = static_cast<int>(e.trans_.size());
        } else if (!t.condition.empty()) {
            const auto* c = b.find_cond(t.condition);
            if (!c) return fsm_fail(FsmErrc::UnboundCondition, def.model + ": condition '" + t.condition + "'");
            ct.cond = *c;
        }
        if (!t.executive.empty()) {
            const auto* f = b.find_exec(t.executive);
            if (!f)
                return fsm_fail(FsmErrc::UnboundExecutive, def.model + ": transition executive '" + t.executive + "'");
            ct.exec = *f;
        }
        if (!ct.is_default) e.states_[ct.from].trans.push_back(e.trans_.size());
        e.trans_.push_back(std::move(ct));
    }
    e.cur_ = e.initial_;
    return e;
}

std::string_view FsmEngine::state_name() const {
    if (!def_ || cur_ >= def_->states.size()) return {};
    return def_->states[cur_].name;
}

std::expected<std::size_t, FsmError> FsmEngine::choose(std::size_t st) {
    const CState& cs = states_[st];
    std::size_t chosen = trans_.size();
    unsigned true_count = 0;
    for (std::size_t ti : cs.trans) {
        const CTrans& t = trans_[ti];
        const bool ok = !t.cond || t.cond();
        if (ok) {
            if (true_count == 0) chosen = ti;
            ++true_count;
        }
    }
    if (true_count > 1) ++ambiguous_;  // first true transition wins (observed OPNET behaviour)
    if (true_count > 0) return chosen;
    if (cs.default_trans >= 0) return static_cast<std::size_t>(cs.default_trans);
    return fsm_fail(FsmErrc::NoTransition,
                    def_->model + ": state '" + def_->states[st].name + "' has no transition for this interrupt");
}

std::expected<void, FsmError> FsmEngine::run_from(std::size_t st, bool entering) {
    std::uint64_t steps = 0;
    for (;;) {
        if (entering) {
            const CState& cs = states_[st];
            if (trace) trace("enter", def_->states[st].name);
            if (cs.enter) cs.enter();
            if (!cs.forced) {
                cur_ = st;
                if (trace) trace("block", def_->states[st].name);
                return {};
            }
        }
        if (trace) trace("exit", def_->states[st].name);
        if (states_[st].exit) states_[st].exit();
        auto t = choose(st);
        if (!t) {
            failed_ = true;
            return std::unexpected(t.error());
        }
        const CTrans& tr = trans_[*t];
        if (trace) trace("trans", def_->transitions[tr.def_index].name);
        if (tr.exec) tr.exec();
        st = tr.to;
        cur_ = st;
        entering = true;
        if (++steps > kForcedStepLimit) {
            failed_ = true;
            return fsm_fail(FsmErrc::ForcedLoop, def_->model + ": forced states loop without blocking");
        }
    }
}

std::expected<void, FsmError> FsmEngine::invoke() {
    if (!def_) return fsm_fail(FsmErrc::NotCompiled, "fsm not compiled");
    if (failed_) return fsm_fail(FsmErrc::Failed, def_->model + ": process failed earlier");
    ++invocations_;
    if (!started_) {
        started_ = true;
        cur_ = initial_;
        return run_from(initial_, true);
    }
    return run_from(cur_, false);
}

}  // namespace netlab::process
