#pragma once
// Test helpers: a scripted process model whose behaviour is injected through hooks, an event
// log, and a builder for small networks.
#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "netlab/process/kp.hpp"
#include "netlab/process/models.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/process.hpp"

namespace netlab::process::testing {

struct Event {
    std::string module;
    IntrptType type = IntrptType::Invalid;
    int code = 0;
    int strm = -1;
    int stat = -1;
    double stat_value = 0;
    ObjId source = kInvalidObjId;
    SimTime time{};
    packet::PacketId pk = 0;
    std::uint64_t pk_bits = 0;
    double ici_value = 0;  // "value" attribute of an attached ICI, if any
    bool had_ici = false;
};

// Canonical order of a log collected from several partitions: the push order is the execution
// order, and modules of different partitions may execute simultaneous events concurrently, so a
// log is compared in simulation order (time, module, type, code, stream) - the same canonicalising
// the kernel's trace diff and Network::logs() do.
// Catch2's assertion macros are not thread safe, and a handler of a partitioned run executes on an
// arbitrary worker thread: handlers count their failed expectations here and the test asserts
// `fails() == 0` after the run.
struct Tally {
    void expect(bool ok) {
        if (!ok) bad.fetch_add(1, std::memory_order_relaxed);
    }
    int fails() const { return bad.load(std::memory_order_relaxed); }
    std::atomic<int> bad{0};
};

// One lock for every event log: several models of a test share one log vector, and modules of
// different partitions append to it from different threads.
inline std::mutex& log_mutex() {
    static std::mutex m;
    return m;
}

inline void canonicalise(std::vector<Event>& log) {
    std::stable_sort(log.begin(), log.end(), [](const Event& a, const Event& b) {
        return std::tie(a.time, a.module, a.type, a.code, a.strm) <
               std::tie(b.time, b.module, b.type, b.code, b.strm);
    });
}

struct Hooks {
    std::function<void(Process&)> on_init;                         // enter executive of `init`
    std::function<void(Process&, const Interrupt&)> on_intrpt;     // exit executive of `wait`
    std::vector<Event>* log = nullptr;
    bool take_packets = true;  // stream interrupts: op_pk_get + destroy, recording id and size
    bool begsim = true;  // most tests need the init state to run at t=0
    bool endsim = false;
    FailMode failure = FailMode::Disabled;
    FailMode recovery = FailMode::Disabled;
    SimTime interval{};
    std::int32_t priority = 0;
};

// init (forced, enter: init) -> wait (unforced, exit: wake) ; wait -> wait unconditional.
class Scripted final : public Process {
public:
    explicit Scripted(std::shared_ptr<Hooks> h) : hooks_(std::move(h)) {
        def_.model = "scripted";
        def_.initial = "init";
        def_.states = {{"init", true, "init", "", ""}, {"wait", false, "", "wake", ""}};
        def_.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
        def_.intrpts.begsim = hooks_->begsim;
        def_.intrpts.endsim = hooks_->endsim;
        def_.intrpts.failure = hooks_->failure;
        def_.intrpts.recovery = hooks_->recovery;
        def_.intrpts.interval = hooks_->interval;
        def_.intrpts.priority = hooks_->priority;
        def_.subqueue_count = 1;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override {
        b.exec("init", &Scripted::init_enter);
        b.exec("wake", &Scripted::wake_exit);
    }
    const Hooks& hooks() const { return *hooks_; }

private:
    void init_enter() {
        if (hooks_->on_init) hooks_->on_init(*this);
    }
    void wake_exit() {
        const Interrupt& in = intrpt();
        if (hooks_->log) {
            Event e;
            e.module = module().hname();
            e.type = in.type;
            e.code = in.code;
            e.strm = in.strm;
            e.stat = in.stat;
            e.stat_value = in.stat_value;
            e.source = in.source;
            e.time = in.time;
            if (in.ici) {
                e.had_ici = true;
                e.ici_value = kp::op_ici_attr_get_dbl(*in.ici, "value").value_or(0.0);
            }
            if (in.type == IntrptType::Stream && hooks_->take_packets) {
                auto pk = kp::op_pk_get(in.strm);
                if (pk) {
                    e.pk = pk->id();
                    e.pk_bits = pk->size_bits();
                    (void)kp::op_pk_destroy(*pk);
                }
            }
            {
                std::lock_guard lk(log_mutex());
                hooks_->log->push_back(std::move(e));
            }
        }
        if (hooks_->on_intrpt) hooks_->on_intrpt(*this, in);
    }
    std::shared_ptr<Hooks> hooks_;
    FsmDef def_;  // per instance: interrupt settings come from the hooks
};

inline std::shared_ptr<Hooks> add_scripted(Network& net, const std::string& model, std::vector<Event>* log = nullptr) {
    auto h = std::make_shared<Hooks>();
    h->log = log;
    (void)net.models().add(model, [h] { return std::unique_ptr<Process>(std::make_unique<Scripted>(h)); });
    return h;
}

// Node + module in one step. Returns the module objid.
inline ObjId add_proc(Network& net, const std::string& node, const std::string& module, const std::string& model,
                      kernel::PartitionId part = 0, ModuleKind kind = ModuleKind::Processor) {
    ObjId n;
    if (auto found = net.find_child(0, ObjType::Node, node)) {
        n = *found;
    } else {
        n = *net.add_node(node, part);
    }
    ModuleAttrs a;
    a.process_model = model;
    return *net.add_module(n, module, kind, a);
}

inline SimTime sec(double s) { return SimTime::from_seconds(s); }
inline SimTime ms(std::int64_t v) { return SimTime::from_ms(v); }

}  // namespace netlab::process::testing
