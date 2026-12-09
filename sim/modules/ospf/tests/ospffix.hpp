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

}  // namespace netlab::ospf::testing
