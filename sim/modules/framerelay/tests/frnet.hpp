#pragma once
// Test harness: Frame Relay networks with a scriptable traffic source above each access module.
//
// A node built here holds two modules: `app` (a processor running `fr_test_app`) on stream 0 of
// the `fr` access module, and `fr` itself. A switch node holds one `fr_switch` module.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "netlab/framerelay/access.hpp"
#include "netlab/framerelay/builder.hpp"
#include "netlab/framerelay/fr_switch.hpp"
#include "netlab/framerelay/models.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"

namespace netlab::framerelay::testing {

using namespace netlab::process;
using netlab::SimTime;

inline SimTime sec(double s) { return SimTime::from_seconds(s); }

inline constexpr std::string_view kTestApp = "fr_test_app";
// code = spec index * stride + repetition.
inline constexpr int kSendCodeStride = 100'000;

struct SendSpec {
    double at = 0;
    int count = 1;
    double interval = 0;
    std::uint64_t payload_bits = 1000;
    std::int32_t pvc_index = 0;
};

struct Rx {
    SimTime time{};
    std::uint64_t bits = 0;
    std::int32_t dlci = -1;
    std::int32_t pvc_index = -1;
    bool fecn = false;
    bool becn = false;
    bool de = false;
};

struct AppHooks {
    std::vector<SendSpec> sends;
    std::vector<Rx> rx;
    std::uint64_t sent = 0;
};

class TestApp final : public Process {
public:
    explicit TestApp(std::shared_ptr<AppHooks> h) : hooks_(std::move(h)) {
        def_.model = std::string(kTestApp);
        def_.initial = "init";
        def_.states = {{"init", true, "", "init_exit", ""}, {"wait", false, "", "wake", ""}};
        def_.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override {
        b.exec("init_exit", &TestApp::init_exit);
        b.exec("wake", &TestApp::wake);
    }

private:
    void init_exit() {
        using namespace kp;
        for (std::size_t k = 0; k < hooks_->sends.size(); ++k) {
            const SendSpec& s = hooks_->sends[k];
            if (s.count >= kSendCodeStride) {
                std::fputs("frnet.hpp: SendSpec::count is too large for the interrupt code\n", stderr);
                std::abort();
            }
            for (int i = 0; i < s.count; ++i) {
                const double at = s.at + static_cast<double>(i) * s.interval;
                (void)op_intrpt_schedule_self(sec(at), static_cast<int>(k) * kSendCodeStride + i);
            }
        }
    }

    void wake() {
        using namespace kp;
        const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
        if (t == IntrptType::Self) {
            const int code = op_intrpt_code().value_or(0);
            const auto which = static_cast<std::size_t>(code / kSendCodeStride);
            if (which >= hooks_->sends.size()) return;
            const SendSpec& s = hooks_->sends[which];
            auto pk = op_pk_create(s.payload_bits);
            if (!pk) return;
            if (auto req = op_ici_create(fmt_name::kFrReq)) {
                (void)op_ici_attr_set_int32(*req, "pvc index", s.pvc_index);
                (void)op_ici_attr_set_int32(*req, "dlci", kDlciAutoAssign);
                (void)op_ici_attr_set_int32(*req, "nlpid", kNlpidIpv4);
                (void)req->set_uint("snap", 0);
                (void)op_ici_install(std::move(*req));
            }
            hooks_->sent += 1;
            (void)op_pk_send(std::move(*pk), 0);
            (void)op_ici_install(std::nullopt);
            return;
        }
        if (t != IntrptType::Stream) return;
        auto pk = op_pk_get(op_intrpt_strm().value_or(0));
        if (!pk) return;
        Rx r;
        r.time = op_sim_time().value_or(SimTime{});
        r.bits = pk->size_bits();
        if (const packet::Ici* ind = op_intrpt_ici().value_or(nullptr)) {
            r.dlci = static_cast<std::int32_t>(ind->get_int("dlci").value_or(-1));
            r.pvc_index = static_cast<std::int32_t>(ind->get_int("pvc index").value_or(-1));
            r.fecn = ind->get_uint("fecn").value_or(0) != 0;
            r.becn = ind->get_uint("becn").value_or(0) != 0;
            r.de = ind->get_uint("de").value_or(0) != 0;
        }
        hooks_->rx.push_back(r);
        (void)op_pk_destroy(*pk);
    }

    FsmDef def_;
    std::shared_ptr<AppHooks> hooks_;
};

// One access node and its traffic source.
struct AccessNode {
    ObjId node = kInvalidObjId;
    ObjId app = kInvalidObjId;
    ObjId fr = kInvalidObjId;
    std::shared_ptr<AppHooks> hooks;
};

class Net {
public:
    explicit Net(NetworkConfig cfg = {}) : net_(cfg), b_(net_) {}

    // `app_delay` is the delay of the two streams between the traffic source and the access
    // module. It is zero in every test but the one that needs the application packet to have
    // been created strictly before the frame that carries it.
    AccessNode& add_access(const std::string& name, const AccessConfig& cfg, std::int32_t ports,
                           std::vector<SendSpec> sends = {}, std::uint32_t partition = 0,
                           SimTime app_delay = SimTime{}) {
        auto hooks = std::make_shared<AppHooks>();
        hooks->sends = std::move(sends);
        const std::string model = std::string(kTestApp) + "_" + name;
        (void)net_.models().add(model, [hooks] { return std::unique_ptr<Process>(std::make_unique<TestApp>(hooks)); });

        const ObjId fr = b_.add_access(name, cfg, ports, partition);
        const ObjId node = b_.node_of(fr).value_or(kInvalidObjId);
        ModuleAttrs app_attrs;
        app_attrs.process_model = model;
        const ObjId app = net_.add_module(node, "app", ModuleKind::Processor, app_attrs).value_or(kInvalidObjId);
        (void)net_.add_stream(app, fr, StreamAttrs{0, 0, app_delay, IntrptMethod::Scheduled});
        (void)net_.add_stream(fr, app, StreamAttrs{0, 0, app_delay, IntrptMethod::Scheduled});
        access_[name] = AccessNode{node, app, fr, hooks};
        return access_[name];
    }

    ObjId add_switch(const std::string& name, const SwitchConfig& cfg, std::uint32_t partition = 0) {
        const ObjId m = b_.add_switch(name, cfg, partition);
        switches_[name] = m;
        return m;
    }

    bool link(ObjId a, std::int32_t a_port, ObjId b, std::int32_t b_port, SimTime delay) {
        return b_.link(a, a_port, b, b_port, delay);
    }

    KpStatus run(SimTime until, bool final = true) { return net_.run_until(until, final); }

    AccessNode& access(const std::string& name) { return access_.at(name); }
    const AccessNode& access(const std::string& name) const { return access_.at(name); }
    ObjId switch_module(const std::string& name) const { return switches_.at(name); }
    Network& network() { return net_; }

    const FrAccess* access_process(const std::string& name) const {
        const ProcessorModule* m = net_.module(access_.at(name).fr);
        if (m == nullptr) return nullptr;
        return dynamic_cast<const FrAccess*>(m->process(m->root()));
    }
    const FrSwitch* switch_process(const std::string& name) const {
        const ProcessorModule* m = net_.module(switches_.at(name));
        if (m == nullptr) return nullptr;
        return dynamic_cast<const FrSwitch*>(m->process(m->root()));
    }

    std::vector<Sample> stat(ObjId module, std::string_view name, int index = kStatIndexNone) const {
        const auto* s = net_.local_stat(module, name, index);
        if (s == nullptr) return {};
        return *s;
    }

private:
    Network net_;
    Builder b_;
    std::map<std::string, AccessNode> access_;
    std::map<std::string, ObjId> switches_;
};

// A PVC row for an access module.
inline AccessPvc pvc(std::int32_t dlci, double cir, double bc, double be, std::int32_t port = 0,
                     std::string name = {}) {
    AccessPvc p;
    p.dlci = dlci;
    p.port = port;
    p.rate = PvcRate{cir, bc, be};
    p.name = std::move(name);
    return p;
}

}  // namespace netlab::framerelay::testing
