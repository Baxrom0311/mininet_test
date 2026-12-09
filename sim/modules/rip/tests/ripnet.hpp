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
