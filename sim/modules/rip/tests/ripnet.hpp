#pragma once
// Test harness: small RIP networks on the real stack. Every router node carries the four
// modules a RIP router has in the reference node models (sim/docs/spec-rip.md 19.2)
//
//     rip (rip_v3) <-> udp (rip_udp_v3) <-> ip_encap (ip_encap_v4) <-> ip (ip_dispatch)
//
// and the nodes are joined by a pair of streams between their `ip` modules, one per interface,
// exactly as sim/modules/ip's own harness joins them.
//
// Module creation order matters and is part of the node model: a module's events at one
// simulation instant are ordered by its objid, so `udp` must be created before `ip` for UDP's
// own initialisation (a self interrupt at t = 0) to run before IP's wake-up phases reach RIP
// with the CREATE_PORT command.
#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "netlab/ip/config.hpp"
#include "netlab/ip/ip.hpp"
#include "netlab/ip/processes.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/rip/rip_v3.hpp"
#include "netlab/udp/formats.hpp"
#include "netlab/udp/constants.hpp"
#include "netlab/udp/udp.hpp"

namespace netlab::rip::testing {

using namespace netlab::process;
using netlab::SimTime;
using netaddr::Ipv4Address;
using netaddr::Ipv4Prefix;

inline SimTime sec(double s) { return SimTime::from_seconds(s); }
inline Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }

struct RipNode {
    std::string name;
    ObjId node = kInvalidObjId;
    ObjId rip = kInvalidObjId;
    ObjId udp = kInvalidObjId;
    ObjId encap = kInvalidObjId;
    ObjId ip = kInvalidObjId;
    std::size_t interfaces = 0;
};

// ---- configuration shorthands ------------------------------------------------------------------

// A router interface running RIP. `cidr` is "10.0.1.1/24".
inline ip::IfaceConfig rip_iface(const std::string& cidr) {
    const auto slash = cidr.find('/');
    ip::IfaceConfig f;
    f.address = cidr.substr(0, slash);
    const unsigned len = static_cast<unsigned>(std::stoul(cidr.substr(slash + 1)));
    f.subnet_mask = Ipv4Prefix{a4(f.address), len}.mask().to_string();
    f.routing_protocols = ip::rte_proto_bit::rip;
    f.mtu = 1500;
    return f;
}

// A RIP router: n interfaces named IF0.., plus the loopback every node carries.
inline ip::NodeIpConfig rip_router(const std::vector<std::string>& cidrs) {
    ip::NodeIpConfig c;
    c.gateway = true;
    for (std::size_t k = 0; k < cidrs.size(); ++k) {
        ip::IfaceConfig f = rip_iface(cidrs[k]);
        f.name = "IF" + std::to_string(k);
        c.interfaces.push_back(f);
    }
    c.loopbacks.push_back(ip::default_loopback());
    c.processing.forwarding_rate = -1;  // Efficiency Mode: no CPU delay
    c.multipath_threshold = -1;
    return c;
}

// A host that does not route (no RIP bit, not a gateway).
inline ip::NodeIpConfig plain_host(const std::vector<std::string>& cidrs) {
    ip::NodeIpConfig c;
    c.gateway = false;
    for (std::size_t k = 0; k < cidrs.size(); ++k) {
        ip::IfaceConfig f = rip_iface(cidrs[k]);
        f.name = "IF" + std::to_string(k);
        f.routing_protocols = ip::rte_proto_bit::rip;
        c.interfaces.push_back(f);
    }
    c.loopbacks.push_back(ip::default_loopback());
    c.processing.forwarding_rate = -1;
    return c;
}

// `n` default interface rows, named the way the IP interface table names them.
inline std::vector<IfaceRowConfig> default_rows(std::size_t n) {
    std::vector<IfaceRowConfig> rows;
    for (std::size_t k = 0; k < n; ++k) {
        IfaceRowConfig r;
        r.name = "IF" + std::to_string(k);
        r.status = true;
        rows.push_back(r);
    }
    return rows;
}

// A RIP process configuration with `n` interface rows and a pinned start time.
inline RipConfig rip_cfg(std::size_t n, const std::string& start_time = "constant (7.0)") {
    RipConfig c;
    c.processes.front().start_time = start_time;
    c.interfaces = default_rows(n);
    return c;
}

// ---- a scripted RIP neighbour -------------------------------------------------------------------

// What one scripted transmission carries. The peer builds a `rip_message2` out of `updates`,
// writes `version` into every entry and hands it to its own udp module with the same ICI RIP
// fills, so the receiving router sees an ordinary RIP datagram from UDP port 520.
struct PeerSend {
    double at = 10.0;
    std::string dest;  // dotted: the subnet broadcast of the link, or the router's own address
    // The source address of this datagram; empty means the peer's own `PeerHooks::src`. A test
    // that needs two gateways on one subnet gives each transmission its own source, which is
    // exactly how RIP tells its neighbours apart (spec 11.2).
    std::string src;
    RteUpdateSet updates;
    int command = RIPC_COMMAND_RESPONSE;
    int version = static_cast<int>(VersionMode::RIPv1);
    int repeat = 1;
    double interval = 0;
};

struct PeerHooks {
    std::vector<PeerSend> sends;
    std::int32_t iface = 0;  // the outgoing IP interface index (the ICI's `strm_index`)
    std::string src;         // the address the datagram is sourced from
    std::uint64_t sent = 0;
    std::uint64_t received = 0;
};

// The interrupt-code stride between two scripted transmissions: code = spec index * stride +
// repetition.
inline constexpr int kPeerCodeStride = 1000;

class RipPeer final : public Process {
public:
    explicit RipPeer(std::shared_ptr<PeerHooks> h) : hooks_(std::move(h)) {}
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = "rip_test_peer";
            d.initial = "init";
            d.states = {{"init", true, "init_enter", "", "binds UDP port 520 and schedules the script"},
                        {"wait", false, "", "wait_exit", "sends one scripted message per self interrupt"}};
            d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "default", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override {
        b.exec("init_enter", &RipPeer::init_enter);
        b.exec("wait_exit", &RipPeer::wait_exit);
    }

private:
    void init_enter() {
        using namespace kp;
        module_ = op_id_self().value_or(kInvalidObjId);
        node_ = op_topo_parent(module_).value_or(kInvalidObjId);
        (void)oms::oms_pr_process_register(node_, module_, self(), std::string("rip"));
        (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{std::string("rip")});
        for (std::size_t k = 0; k < hooks_->sends.size(); ++k) {
            const PeerSend& p = hooks_->sends[k];
            for (int i = 0; i < p.repeat; ++i) {
                const double at = p.at + static_cast<double>(i) * p.interval;
                (void)op_intrpt_schedule_self(SimTime::from_seconds(at),
                                              static_cast<int>(k) * kPeerCodeStride + i);
            }
        }
    }

    void wait_exit() {
        using namespace kp;
        const IntrptType type = op_intrpt_type().value_or(IntrptType::Invalid);
        if (type == IntrptType::Stream) {
            const int strm = op_intrpt_strm().value_or(0);
            if (auto pk = op_pk_get(strm)) {
                ++hooks_->received;
                (void)op_pk_destroy(*pk);
            }
            return;
        }
        if (type == IntrptType::Remote) {
            // The first wake-up from IP is when the UDP port is created: the udp module has
            // registered by then and the interface table exists.
            bind_port();
            return;
        }
        if (type != IntrptType::Self) return;
        bind_port();
        const int code = op_intrpt_code().value_or(0);
        const auto index = static_cast<std::size_t>(code / kPeerCodeStride);
        if (index >= hooks_->sends.size()) return;
        send(hooks_->sends[index]);
    }

    void bind_port() {
        using namespace kp;
        if (bound_) return;
        auto handles = oms::oms_pr_process_discover(node_, "", {{"protocol", AttrValue{std::string("udp")}}});
        if (!handles || handles->empty()) return;
        auto entry = op_kp_network()->registry().entry(handles->front());
        if (!entry) return;
        udp_module_ = entry->module;
        auto ici = udp::formats::create_ici(udp::formats::udp_command_v3_name);
        if (!ici) return;
        (void)op_ici_attr_set_int64(*ici, "local_port", RIPC_PORT_NUMBER);
        (void)op_ici_attr_set_int64(*ici, "strm_index", udp::UDPC_STRM_INDEX_UNSPEC);
        (void)op_ici_install(std::move(*ici));
        (void)op_intrpt_force_remote(udp::UDPC_COMMAND_CREATE_PORT, udp_module_);
        (void)op_ici_install(std::nullopt);
        bound_ = true;
    }

    void send(const PeerSend& spec) {
        using namespace kp;
        RteUpdateSet set = spec.updates;
        for (RteUpdate& u : set) u.update_version = spec.version;
        auto pk = make_response(set);
        if (!pk) return;
        (void)op_pk_nfd_set_int32(*pk, fd_command, spec.command);
        auto ici = udp::formats::create_ici(udp::formats::udp_command_v3_name);
        if (!ici) {
            (void)op_pk_destroy(*pk);
            return;
        }
        (void)op_ici_attr_set_int64(*ici, "local_port", RIPC_PORT_NUMBER);
        (void)op_ici_attr_set_int64(*ici, "rem_port", RIPC_PORT_NUMBER);
        (void)op_ici_attr_set_int32(*ici, "rem_addr", static_cast<std::int32_t>(a4(spec.dest).value()));
        const std::string& src = spec.src.empty() ? hooks_->src : spec.src;
        (void)op_ici_attr_set_int32(*ici, "src_addr", static_cast<std::int32_t>(a4(src).value()));
        (void)op_ici_attr_set_int64(*ici, "strm_index", hooks_->iface);
        (void)op_ici_attr_set_int64(*ici, "connection_class", CONNECTION_CLASS_1);
        (void)op_ici_install(std::move(*ici));
        ++hooks_->sent;
        (void)op_pk_send_forced(std::move(*pk), 0);
        (void)op_ici_install(std::nullopt);
    }

    std::shared_ptr<PeerHooks> hooks_;
    ObjId module_ = kInvalidObjId;
    ObjId node_ = kInvalidObjId;
    ObjId udp_module_ = kInvalidObjId;
    bool bound_ = false;
};

// ---- a route injector ---------------------------------------------------------------------------

// A module beside RIP that installs or withdraws a route of another protocol in the node's FIB
// at a scheduled time, which is what makes the FIB announce it to RIP as a redistribution
// (spec 12.2). The node's own static routes are parsed before RIP registers as a routing
// process, so a test that wants to see the redistribution interrupt has to add the route after
// RIP is up - exactly as a protocol of the node would.
struct Injection {
    double at = 20.0;
    std::string prefix;  // "192.168.7.0/24"
    std::string next_hop;
    ip::RouteProto proto = ip::RouteProto::Static;
    double metric = 1;
    bool withdraw = false;
};

struct InjectorHooks {
    std::vector<Injection> injections;
    std::uint64_t installed = 0;
    std::uint64_t withdrawn = 0;
};

class RouteInjector final : public Process {
public:
    explicit RouteInjector(std::shared_ptr<InjectorHooks> h) : hooks_(std::move(h)) {}
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = "rip_test_injector";
            d.initial = "init";
            d.states = {{"init", true, "init_enter", "", "schedules the script"},
                        {"wait", false, "", "wait_exit", "installs or withdraws one route"}};
            d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "default", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override {
        b.exec("init_enter", &RouteInjector::init_enter);
        b.exec("wait_exit", &RouteInjector::wait_exit);
    }

private:
    void init_enter() {
        using namespace kp;
        node_ = op_topo_parent(op_id_self().value_or(kInvalidObjId)).value_or(kInvalidObjId);
        for (std::size_t k = 0; k < hooks_->injections.size(); ++k) {
            (void)op_intrpt_schedule_self(SimTime::from_seconds(hooks_->injections[k].at),
                                          static_cast<int>(k));
        }
    }
    void wait_exit() {
        using namespace kp;
        if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Self) return;
        const auto k = static_cast<std::size_t>(op_intrpt_code().value_or(0));
        if (k >= hooks_->injections.size()) return;
        const Injection& i = hooks_->injections[k];
        ip::RouteApi api = ip::RouteApi::attach(node_);
        if (!api.attached()) return;
        const auto prefix = Ipv4Prefix::parse(i.prefix);
        if (!prefix) return;
        if (i.withdraw) {
            (void)api.withdraw(*prefix, i.proto, 0);
            ++hooks_->withdrawn;
            return;
        }
        ip::RouteSpec spec;
        spec.prefix = *prefix;
        spec.next_hop = a4(i.next_hop);
        spec.metric = i.metric;
        spec.proto = i.proto;
        spec.indirect_next_hop = true;
        (void)api.install(spec);
        ++hooks_->installed;
    }

    std::shared_ptr<InjectorHooks> hooks_;
    ObjId node_ = kInvalidObjId;
};

// ---- the topology builder ----------------------------------------------------------------------

class Topology {
public:
    explicit Topology(NetworkConfig cfg = {}) : net_(cfg) {
        clear_rip_hooks();
        clear_globals();
        ip::register_models(net_);
        rip::register_models(net_);
        (void)net_.models().add<udp::UdpProcess>(std::string(udp::kUdpModel));
        // The shipped defaults of the two simulation attributes `rip_v3` declares (spec 14.4).
        apply_sim_attr_defaults(net_);
    }
    ~Topology() {
        clear_rip_hooks();
        clear_globals();
    }
    Topology(const Topology&) = delete;
    Topology& operator=(const Topology&) = delete;

    Network& net() { return net_; }

    RipNode& add(const std::string& name, const ip::NodeIpConfig& ipcfg, const RipConfig& ripcfg,
                 kernel::PartitionId part = 0, RipHooks hooks = {}, bool with_rip = true) {
        RipNode n;
        n.name = name;
        n.node = *net_.add_node(name, part);
        // Creation order: rip, udp, ip_encap, ip (see the file comment).
        if (with_rip) n.rip = module(n.node, "rip", std::string(kModelRipV3));
        n.udp = module(n.node, "udp", std::string(udp::kUdpModel));
        n.encap = module(n.node, "ip_encap", std::string(ip::kModelEncap));
        n.ip = module(n.node, "ip", std::string(ip::kModelDispatch));
        // rip <-> udp on index 0 of both; udp <-> ip_encap on udp's index 1 and encap's index 0;
        // ip_encap <-> ip on encap's index 1 and ip's index 0 (the layout ip's own harness uses).
        if (with_rip) join(n.rip, n.udp, 0, 0, 0, 0);
        join(n.udp, n.encap, 1, 0, 0, 1);
        join(n.encap, n.ip, 1, 0, 0, 1);
        n.interfaces = ipcfg.interfaces.size();
        ip::apply_config(net_, n.ip, ipcfg);
        if (with_rip) {
            apply_config(net_, n.rip, ripcfg);
            // The message and log histories are test-only and off in a production run
            // (RipHooks::record_history); every test in this suite wants them.
            hooks.record_history = true;
            set_rip_hooks(n.rip, std::move(hooks));
        }
        nodes_[name] = n;
        return nodes_[name];
    }

    // A node that only terminates a link, so that the router interface facing it is connected
    // rather than Unconnected. It runs no RIP process.
    RipNode& add_host(const std::string& name, const ip::NodeIpConfig& ipcfg, kernel::PartitionId part = 0) {
        return add(name, ipcfg, RipConfig{}, part, RipHooks{}, false);
    }

    // A scripted RIP neighbour: a node whose `rip` module is the test peer, so a test can inject
    // exactly the updates it wants, with the metrics, masks, versions and timing it chooses.
    RipNode& add_peer(const std::string& name, const ip::NodeIpConfig& ipcfg, std::shared_ptr<PeerHooks> hooks,
                      kernel::PartitionId part = 0) {
        const std::string model = "rip_test_peer_" + name;
        (void)net_.models().add(model, [hooks] { return std::unique_ptr<Process>(std::make_unique<RipPeer>(hooks)); });
        RipNode n;
        n.name = name;
        n.node = *net_.add_node(name, part);
        n.rip = module(n.node, "rip", model);
        n.udp = module(n.node, "udp", std::string(udp::kUdpModel));
        n.encap = module(n.node, "ip_encap", std::string(ip::kModelEncap));
        n.ip = module(n.node, "ip", std::string(ip::kModelDispatch));
        join(n.rip, n.udp, 0, 0, 0, 0);
        join(n.udp, n.encap, 1, 0, 0, 1);
        join(n.encap, n.ip, 1, 0, 0, 1);
        n.interfaces = ipcfg.interfaces.size();
        ip::apply_config(net_, n.ip, ipcfg);
        nodes_[name] = n;
        return nodes_[name];
    }

    // Adds a route injector to an existing node, in its own module.
    ObjId add_injector(const std::string& name, std::shared_ptr<InjectorHooks> hooks) {
        const std::string model = "rip_test_injector_" + name;
        (void)net_.models().add(model,
                                [hooks] { return std::unique_ptr<Process>(std::make_unique<RouteInjector>(hooks)); });
        return module(nodes_.at(name).node, "injector", model);
    }

    // Wakes a node's RIP process the way `ip_dispatch` does (a remote interrupt with code 0).
    // Needed only where IP itself does not wake it: on a node that is neither a gateway nor a
    // passive-RIP host, which is exactly what acceptance test 8 is about.
    KpStatus wake(const std::string& name, SimTime at, int code = ip::kCodeRoutingWakeOperate) {
        return net_.post_remote(nodes_.at(name).rip, at, code);
    }

    // Joins interface `a_if` of node `a` to interface `b_if` of node `b`, with `delay` each way.
    void connect(const std::string& a, std::int32_t a_if, const std::string& b, std::int32_t b_if, SimTime delay) {
        RipNode& na = nodes_.at(a);
        RipNode& nb = nodes_.at(b);
        auto s1 = net_.add_stream(na.ip, nb.ip, StreamAttrs{a_if + 1, b_if + 1, delay, IntrptMethod::Scheduled});
        auto s2 = net_.add_stream(nb.ip, na.ip, StreamAttrs{b_if + 1, a_if + 1, delay, IntrptMethod::Scheduled});
        if (s1) net_.set_attr(*s1, "ip addr index", AttrValue{static_cast<std::int64_t>(a_if)});
        if (s2) net_.set_attr(*s2, "ip addr index", AttrValue{static_cast<std::int64_t>(b_if)});
        if (s1) net_.set_attr(*s1, "ip addr index dest", AttrValue{static_cast<std::int64_t>(b_if)});
        if (s2) net_.set_attr(*s2, "ip addr index dest", AttrValue{static_cast<std::int64_t>(a_if)});
    }

    KpStatus run(SimTime until, bool final = true) { return net_.run_until(until, final); }

    RipNode& node(const std::string& name) { return nodes_.at(name); }
    // The FSM state the node's RIP process is parked in, or "" when there is none.
    std::string fsm_state(const std::string& name) {
        ProcessorModule* m = net_.module(nodes_.at(name).rip);
        if (m == nullptr) return {};
        Process* p = m->process(m->root());
        if (p == nullptr) return {};
        return std::string(p->engine().state_name());
    }
    RipState* state(const std::string& name) { return state_of(nodes_.at(name).rip); }
    const ip::ModuleData* ip_data(const std::string& name) const {
        const ProcessorModule* m = net_.module(nodes_.at(name).ip);
        return m == nullptr ? nullptr : static_cast<const ip::ModuleData*>(m->modmem());
    }
    ProcessParams* params(const std::string& name) {
        RipState* s = state(name);
        if (s == nullptr || s->processes.empty()) return nullptr;
        return &s->global();
    }
    RipRouteTable* table(const std::string& name) {
        ProcessParams* p = params(name);
        return p == nullptr ? nullptr : &p->rip_rte_table;
    }
    const RteEntry* route(const std::string& name, std::string_view prefix) {
        RipRouteTable* t = table(name);
        if (t == nullptr) return nullptr;
        const auto p = Ipv4Prefix::parse(prefix);
        if (!p) return nullptr;
        return t->find(*p);
    }

    std::vector<Sample> stat(const std::string& name, std::string_view stat_name) const {
        const auto* s = net_.local_stat(nodes_.at(name).rip, stat_name);
        return s == nullptr ? std::vector<Sample>{} : *s;
    }
    // Rate statistics are written as a value followed by a zero: count the non-zero samples.
    std::size_t stat_count(const std::string& name, std::string_view stat_name) const {
        const auto s = stat(name, stat_name);
        return static_cast<std::size_t>(
            std::count_if(s.begin(), s.end(), [](const Sample& x) { return x.value != 0.0; }));
    }
    double stat_sum(const std::string& name, std::string_view stat_name) const {
        double total = 0;
        for (const Sample& x : stat(name, stat_name)) total += x.value;
        return total;
    }

private:
    ObjId module(ObjId node, const std::string& name, const std::string& model) {
        ModuleAttrs a;
        a.process_model = model;
        return net_.add_module(node, name, ModuleKind::Processor, a).value_or(kInvalidObjId);
    }
    void join(ObjId a, ObjId b, int a_out, int b_in, int b_out, int a_in) {
        (void)net_.add_stream(a, b, StreamAttrs{a_out, b_in, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(b, a, StreamAttrs{b_out, a_in, SimTime{}, IntrptMethod::Scheduled});
    }

    Network net_;
    std::map<std::string, RipNode> nodes_;
};

// ---- the two standard topologies of spec 20 -----------------------------------------------------

// S1: H1 - R1 - R2 - H2 (the hosts are only addresses here; the tests that need them add them).
//   R1 IF0 10.0.1.1/24, IF1 10.0.2.1/24 ; R2 IF0 10.0.2.2/24, IF1 10.0.3.1/24
inline void build_s1(Topology& t, const RipConfig& r1 = rip_cfg(2), const RipConfig& r2 = rip_cfg(2),
                     SimTime delay = SimTime{}) {
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), r1);
    t.add("R2", rip_router({"10.0.2.2/24", "10.0.3.1/24"}), r2);
    // The two hosts of S1. Without them the routers' outer interfaces would have no link, and IP
    // reports an interface with no usable stream as Unconnected - which RIP turns into a disabled
    // interface (spec 4.8), so neither router would advertise on it.
    t.add_host("H1", plain_host({"10.0.1.2/24"}));
    t.add_host("H2", plain_host({"10.0.3.2/24"}));
    t.connect("R1", 1, "R2", 0, delay);
    t.connect("R1", 0, "H1", 0, delay);
    t.connect("R2", 1, "H2", 0, delay);
}

// S2: S1 plus R3 behind R2. R2 IF2 10.0.4.1/24, R3 IF0 10.0.4.2/24, IF1 10.0.5.1/24.
inline void build_s2(Topology& t, SimTime delay = SimTime{}) {
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), rip_cfg(2));
    t.add("R2", rip_router({"10.0.2.2/24", "10.0.3.1/24", "10.0.4.1/24"}), rip_cfg(3));
    t.add("R3", rip_router({"10.0.4.2/24", "10.0.5.1/24"}), rip_cfg(2));
    t.add_host("H1", plain_host({"10.0.1.2/24"}));
    t.add_host("H2", plain_host({"10.0.3.2/24"}));
    t.add_host("H3", plain_host({"10.0.5.2/24"}));
    t.connect("R1", 1, "R2", 0, delay);
    t.connect("R2", 2, "R3", 0, delay);
    t.connect("R1", 0, "H1", 0, delay);
    t.connect("R2", 1, "H2", 0, delay);
    t.connect("R3", 1, "H3", 0, delay);
}

}  // namespace netlab::rip::testing
