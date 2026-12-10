#pragma once
// Test support for the ospf module.
//
//  * `in_process(fn)` runs `fn` inside a real process invocation of a one-module network, which
//    is what the packet builders, the statistic writers and every KP need.
//  * `Topology` (ospfnet.hpp) builds multi-node OSPF networks on top of the real ip module.
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "netlab/ospf/formats.hpp"
#include "netlab/ospf/processes.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"

namespace netlab::ospf::testing {

using namespace netlab::process;

inline SimTime sec(double s) { return SimTime::from_seconds(s); }

inline Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }

// A process whose only job is to call the stored function once, at begsim.
class CallbackProcess final : public Process {
public:
    explicit CallbackProcess(std::shared_ptr<std::function<void()>> fn) : fn_(std::move(fn)) {
        def_.model = "ospf_test_callback";
        def_.initial = "init";
        def_.states = {{"init", true, "init_enter", "", ""}, {"idle", false, "", "", ""}};
        def_.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override { b.exec("init_enter", &CallbackProcess::init_enter); }

private:
    void init_enter() {
        if (fn_ && *fn_) (*fn_)();
    }
    std::shared_ptr<std::function<void()>> fn_;
    FsmDef def_;
};

// Runs `fn` inside one process invocation. Returns the network so a caller can inspect
// statistics afterwards.
inline std::unique_ptr<Network> in_process(std::function<void()> fn, std::uint64_t seed = 1) {
    NetworkConfig cfg;
    cfg.seed = seed;
    auto net = std::make_unique<Network>(cfg);
    register_formats(net->formats());
    register_models(net->models());
    auto shared = std::make_shared<std::function<void()>>(std::move(fn));
    (void)net->models().add("ospf_test_callback",
                            [shared] { return std::unique_ptr<Process>(std::make_unique<CallbackProcess>(shared)); });
    const ObjId node = *net->add_node("n");
    ModuleAttrs a;
    a.process_model = "ospf_test_callback";
    (void)net->add_module(node, "m", ModuleKind::Processor, a);
    (void)net->run_until(sec(1.0));
    return net;
}

// A process that runs a list of (time, function) pairs, each inside its own invocation.
class ScheduledProcess final : public Process {
public:
    using Script = std::vector<std::pair<double, std::function<void()>>>;
    explicit ScheduledProcess(std::shared_ptr<Script> s) : script_(std::move(s)) {
        def_.model = "ospf_test_scheduled";
        def_.initial = "init";
        def_.states = {{"init", true, "init_enter", "", ""}, {"idle", false, "", "idle_exit", ""}};
        def_.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override {
        b.exec("init_enter", &ScheduledProcess::init_enter);
        b.exec("idle_exit", &ScheduledProcess::idle_exit);
    }

private:
    void init_enter() {
        if (!script_) return;
        for (std::size_t k = 0; k < script_->size(); ++k) {
            (void)kp::op_intrpt_schedule_self(SimTime::from_seconds((*script_)[k].first),
                                              static_cast<int>(k));
        }
    }
    void idle_exit() {
        if (!script_) return;
        if (kp::op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Self) return;
        const auto k = static_cast<std::size_t>(kp::op_intrpt_code().value_or(-1));
        if (k < script_->size() && (*script_)[k].second) (*script_)[k].second();
    }
    std::shared_ptr<Script> script_;
    FsmDef def_;
};

// Runs each entry of `script` inside its own invocation of one process, at its time.
inline std::unique_ptr<Network> in_process_at(ScheduledProcess::Script script, double until,
                                              std::uint64_t seed = 1) {
    NetworkConfig cfg;
    cfg.seed = seed;
    auto net = std::make_unique<Network>(cfg);
    register_formats(net->formats());
    register_models(net->models());
    auto shared = std::make_shared<ScheduledProcess::Script>(std::move(script));
    (void)net->models().add("ospf_test_scheduled", [shared] {
        return std::unique_ptr<Process>(std::make_unique<ScheduledProcess>(shared));
    });
    const ObjId node = *net->add_node("n");
    ModuleAttrs a;
    a.process_model = "ospf_test_scheduled";
    (void)net->add_module(node, "m", ModuleKind::Processor, a);
    (void)net->run_until(SimTime::from_seconds(until));
    return net;
}

}  // namespace netlab::ospf::testing
