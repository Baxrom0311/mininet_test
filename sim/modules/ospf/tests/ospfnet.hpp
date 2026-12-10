#pragma once
// Multi-node OSPF topologies on top of the real `ip` module: each node is an `ospf` module, an
// `ip_encap` module and an `ip` module with the stream pairs wired up exactly as spec-ospf.md
// section 17.3 describes. The OSPF packets really travel through IP.
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "netlab/ip/ip.hpp"
#include "netlab/ospf/processes.hpp"
#include "netlab/process/module.hpp"
#include "ospffix.hpp"

namespace netlab::ospf::testing {

using namespace netlab::process;
namespace ipm = netlab::ip;

// One link of a topology: node A's interface `a_if` to node B's interface `b_if`.
struct Link {
    std::string a;
    std::int32_t a_if = 0;
    std::string b;
    std::int32_t b_if = 0;
    double delay_ms = 1.0;
};

// ---- a shared medium for the broadcast tests ---------------------------------------------------
// Test scaffolding, not a model: a hub module whose ports carry one IP address each. A datagram
// for a multicast or broadcast destination is copied to every other port; a unicast one goes to
// the port that owns its destination address. That is exactly what a broadcast segment looks
// like to the IP modules hanging off it, without needing the ethernet module.
struct HubPorts {
    std::vector<Ipv4Address> addresses;  // one per port index
};

// Held by shared_ptr and handed to the process by its factory: object ids repeat across
// Networks, so a global store keyed by object id could not survive two live topologies.
using HubPortsPtr = std::shared_ptr<HubPorts>;

class HubProcess final : public Process {
public:
    explicit HubProcess(HubPortsPtr ports) : ports_(std::move(ports)) {}
    static constexpr std::string_view kModelName = "ospf_test_hub";
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = std::string(kModelName);
            d.initial = "init";
            d.states = {{"init", true, "init_enter", "", ""}, {"idle", false, "", "idle_exit", ""}};
            d.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override {
        b.exec("init_enter", &HubProcess::init_enter);
        b.exec("idle_exit", &HubProcess::idle_exit);
    }

private:
    void init_enter() { module_ = kp::op_id_self().value_or(kInvalidObjId); }
    void idle_exit() {
        using namespace kp;
        if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Stream) return;
        const int strm = op_intrpt_strm().value_or(-1);
        auto pk = op_pk_get(strm);
        if (!pk) return;
        const auto d = ipm::dgram_get(*pk);
        if (!d) {
            (void)op_pk_destroy(*pk);
            return;
        }
        const bool flood = d->dest.is_multicast() || d->dest.is_limited_broadcast();
        if (!ports_) {
            (void)op_pk_destroy(*pk);
            return;
        }
        for (std::size_t port = 0; port < ports_->addresses.size(); ++port) {
            if (static_cast<int>(port) == strm) continue;
            if (!flood && ports_->addresses[port] != d->dest) continue;
            auto copy = op_pk_copy(*pk);
            if (!copy) continue;
            (void)op_pk_send(std::move(*copy), static_cast<int>(port));
        }
        (void)op_pk_destroy(*pk);
    }
    ObjId module_ = kInvalidObjId;
    HubPortsPtr ports_;
};

// What one node runs.
struct NodeSpec {
    std::string name;
    std::vector<std::pair<std::string, std::string>> ifaces;  // address, mask
    double bandwidth = 1e7;                                    // bit/s on every interface
    InterfaceType type = InterfaceType::PtToPt;
    std::vector<Ipv4Address> areas;  // per interface; empty = area 0 everywhere
    std::vector<int> priorities;     // per interface; empty = priority 1
    std::string router_id;           // empty = Auto Assigned
    double start_time = 5.0;
    std::vector<AreaConfig> area_configs;
    std::vector<ExternalRouteConfig> externals;
    DefaultRouteConfig default_route{};
    std::vector<VirtualLinkConfig> virtual_links;
    std::vector<SummaryRange> summaries;
    double reference_bandwidth = 1e8;
    bool sim_efficiency = false;  // the tests want OSPF to run to the end
    double stop_time = 260.0;
    double idle_timer = kRoutingActivityIdleTimerDefault;  // Routing Activity Idle Timer (14.5)
    std::string vendor_name;
    std::vector<bool> silent;  // per interface
    bool record_history = true;
    std::uint32_t mtu = 1500;
    double hello_interval = 10.0;
    double dead_interval = 40.0;
    double transmit_delay = 1.0;
    double retransmit_interval = 5.0;
    bool spf_lsa_driven = true;
    double spf_delay = 5.0;
    double spf_hold_time = 10.0;
    // Statically configured `Neighbor List` rows, per interface index (NBMA / point-to-multipoint).
    std::map<std::int32_t, std::vector<InterfaceConfig::StaticNeighbor>> static_neighbors;
};

struct NodeHandles {
    std::string name;
    ObjId node = kInvalidObjId;
    ObjId ospf = kInvalidObjId;
    ObjId encap = kInvalidObjId;
    ObjId ip = kInvalidObjId;
    std::size_t interfaces = 0;
};

class Topology {
public:
    explicit Topology(NetworkConfig cfg = {}) : net_(std::make_unique<Network>(cfg)) {
        clear_ospf_setups();
        ipm::register_models(*net_);
        register_models(net_->models());
        register_formats(net_->formats());
        hub_ports_ = std::make_shared<HubPorts>();
        auto shared = hub_ports_;
        (void)net_->models().add(std::string(HubProcess::kModelName),
                                 [shared] { return std::unique_ptr<Process>(std::make_unique<HubProcess>(shared)); });
    }
    ~Topology() { clear_ospf_setups(); }
    Topology(const Topology&) = delete;
    Topology& operator=(const Topology&) = delete;

    Network& net() { return *net_; }

    NodeHandles& add(const NodeSpec& spec, kernel::PartitionId partition = 0) {
        NodeHandles h;
        h.name = spec.name;
        h.node = *net_->add_node(spec.name, partition);
        ModuleAttrs ospf_attrs;
        ospf_attrs.process_model = std::string(OspfRoot::kModelName);
        h.ospf = *net_->add_module(h.node, "ospf", ModuleKind::Processor, ospf_attrs);
        ModuleAttrs encap_attrs;
        encap_attrs.process_model = std::string(ipm::kModelEncap);
        h.encap = *net_->add_module(h.node, "ip_encap", ModuleKind::Processor, encap_attrs);
        ModuleAttrs ip_attrs;
        ip_attrs.process_model = std::string(ipm::kModelDispatch);
        h.ip = *net_->add_module(h.node, "ip", ModuleKind::Processor, ip_attrs);

        // ospf <-> ip_encap on stream 0 of both; ip_encap <-> ip on index 1 / 0.
        (void)net_->add_stream(h.ospf, h.encap, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_->add_stream(h.encap, h.ospf, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_->add_stream(h.encap, h.ip, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_->add_stream(h.ip, h.encap, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});

        // The IP configuration.
        ipm::NodeIpConfig cfg;
        cfg.gateway = true;
        cfg.processing.forwarding_rate = -1;  // efficiency mode: no CPU delay
        cfg.multipath_threshold = -1;
        for (std::size_t k = 0; k < spec.ifaces.size(); ++k) {
            ipm::IfaceConfig f;
            f.name = "IF" + std::to_string(k);
            f.address = spec.ifaces[k].first;
            f.subnet_mask = spec.ifaces[k].second;
            f.mtu = spec.mtu;
            f.speed = spec.bandwidth;
            f.routing_protocols = 1u << 2;  // the OSPF bit
            cfg.interfaces.push_back(f);
        }
        cfg.loopbacks.push_back(ipm::default_loopback());
        ipm::apply_config(*net_, h.ip, cfg);
        h.interfaces = spec.ifaces.size();

        // The OSPF configuration.
        OspfSetup setup;
        setup.sim_efficiency = spec.sim_efficiency;
        setup.stop_time = spec.stop_time;
        setup.routing_activity_idle_timer = spec.idle_timer;
        setup.vendor_name = spec.vendor_name;
        setup.record_history = spec.record_history;
        ProcessConfig pc;
        pc.tag = 1;
        pc.router_id_text = spec.router_id.empty() ? "Auto Assigned" : spec.router_id;
        pc.start_time_fixed = spec.start_time;
        pc.areas = spec.area_configs;
        pc.external_routes = spec.externals;
        pc.default_route = spec.default_route;
        pc.virtual_links = spec.virtual_links;
        pc.summaries = spec.summaries;
        pc.reference_bandwidth = spec.reference_bandwidth;
        pc.spf_lsa_driven = spec.spf_lsa_driven;
        pc.spf_delay = spec.spf_delay;
        pc.spf_hold_time = spec.spf_hold_time;
        setup.processes = {pc};
        for (std::size_t k = 0; k < spec.ifaces.size(); ++k) {
            InterfaceConfig ic;
            ic.name = "IF" + std::to_string(k);
            ic.iface_index = static_cast<std::int32_t>(k);
            ic.area = k < spec.areas.size() ? spec.areas[k] : Ipv4Address{};
            ic.type = spec.type;
            ic.router_priority = k < spec.priorities.size() ? spec.priorities[k] : 1;
            ic.passive_mode = k < spec.silent.size() ? spec.silent[k] : false;
            ic.hello_interval = spec.hello_interval;
            ic.router_dead_interval = spec.dead_interval;
            ic.transmit_delay = spec.transmit_delay;
            ic.retransmit_interval = spec.retransmit_interval;
            if (const auto it = spec.static_neighbors.find(static_cast<std::int32_t>(k));
                it != spec.static_neighbors.end()) {
                ic.neighbors = it->second;
            }
            setup.interfaces.push_back(ic);
        }
        set_ospf_setup(h.ospf, std::move(setup));
        for (std::size_t k = 0; k < spec.ifaces.size(); ++k) {
            segment_address_[{spec.name, static_cast<std::int32_t>(k)}] = a4(spec.ifaces[k].first);
        }
        nodes_[spec.name] = h;
        return nodes_[spec.name];
    }

    void connect(const Link& l) {
        NodeHandles& a = nodes_.at(l.a);
        NodeHandles& b = nodes_.at(l.b);
        const SimTime delay = SimTime::from_seconds(l.delay_ms / 1000.0);
        auto s1 = net_->add_stream(a.ip, b.ip, StreamAttrs{l.a_if + 1, l.b_if + 1, delay, IntrptMethod::Scheduled});
        auto s2 = net_->add_stream(b.ip, a.ip, StreamAttrs{l.b_if + 1, l.a_if + 1, delay, IntrptMethod::Scheduled});
        if (s1) net_->set_attr(*s1, "ip addr index", AttrValue{static_cast<std::int64_t>(l.a_if)});
        if (s2) net_->set_attr(*s2, "ip addr index", AttrValue{static_cast<std::int64_t>(l.b_if)});
        if (s1) net_->set_attr(*s1, "ip addr index dest", AttrValue{static_cast<std::int64_t>(l.b_if)});
        if (s2) net_->set_attr(*s2, "ip addr index dest", AttrValue{static_cast<std::int64_t>(l.a_if)});
        links_.push_back(l);
    }

    // Attaches every (node, interface) pair to one shared medium. Every address must be in the
    // same subnet; the hub's port index is the position in `members`.
    void add_segment(const std::string& name, const std::vector<std::pair<std::string, std::int32_t>>& members,
                     double delay_ms = 1.0) {
        const ObjId hub_node = *net_->add_node(name);
        ModuleAttrs a;
        a.process_model = std::string(HubProcess::kModelName);
        const ObjId hub = *net_->add_module(hub_node, "hub", ModuleKind::Processor, a);
        const SimTime delay = SimTime::from_seconds(delay_ms / 1000.0);
        HubPorts ports;
        for (std::size_t port = 0; port < members.size(); ++port) {
            NodeHandles& h = nodes_.at(members[port].first);
            const std::int32_t iface = members[port].second;
            const auto p = static_cast<int>(port);
            auto s1 = net_->add_stream(h.ip, hub, StreamAttrs{iface + 1, p, delay, IntrptMethod::Scheduled});
            auto s2 = net_->add_stream(hub, h.ip, StreamAttrs{p, iface + 1, delay, IntrptMethod::Scheduled});
            if (s1) net_->set_attr(*s1, "ip addr index", AttrValue{static_cast<std::int64_t>(iface)});
            if (s2) net_->set_attr(*s2, "ip addr index dest", AttrValue{static_cast<std::int64_t>(iface)});
            ports.addresses.push_back(segment_address_.at(members[port]));
        }
        (void)hub;
        *hub_ports_ = std::move(ports);
    }

    KpStatus run(double seconds, bool final = true) {
        return net_->run_until(SimTime::from_seconds(seconds), final);
    }

    NodeHandles& node(const std::string& name) { return nodes_.at(name); }

    // Fails (or recovers) one link from both ends at `at`, the way the ip observer's
    // -9001/-9002 events do: the interface's link state is written, the event record is filled
    // in and the observer code is posted to the OSPF module, which is what the root process's
    // FAILURE_OR_RECOVERY arc reacts to.
    void set_link_state(const std::string& a, std::int32_t a_if, const std::string& b, std::int32_t b_if,
                        bool up, double at) {
        mark_link(a, a_if, up, at);
        mark_link(b, b_if, up, at);
    }

    // The event is posted to the *ip* module with the interface encoded in the interrupt code, so
    // that ip fills `last_fail_rec` when the interrupt is delivered and force-relays it to its
    // registered clients inside the same event -- the way the real observer does. Writing a
    // shared `last_fail_rec` slot here instead would collapse two link events queued for the same
    // node into one, because the OSPF module only reads the slot at delivery time.
    void mark_link(const std::string& name, std::int32_t iface, bool up, double at) {
        const ipm::ModuleData* md = ip_data(name);
        if (md == nullptr || !md->ifaces.valid(iface)) return;
        (void)ipm::post_iface_event(*net_, nodes_.at(name).ip, iface, !up, SimTime::from_seconds(at));
    }

    OspfModuleData* data(const std::string& name) {
        ProcessorModule* m = net_->module(nodes_.at(name).ospf);
        if (m == nullptr) return nullptr;
        return static_cast<OspfModuleData*>(m->modmem());
    }
    OspfRouter* router(const std::string& name, std::size_t index = 0) {
        OspfModuleData* md = data(name);
        return md == nullptr ? nullptr : md->router_at(index);
    }
    const ipm::ModuleData* ip_data(const std::string& name) {
        const ProcessorModule* m = net_->module(nodes_.at(name).ip);
        if (m == nullptr) return nullptr;
        return static_cast<const ipm::ModuleData*>(m->modmem());
    }

    // Enables a trace tag on every node (before the run, or at any time).
    void enable_trace(std::string_view tag) {
        for (auto& [name, h] : nodes_) {
            if (OspfModuleData* md = data(name); md != nullptr) md->journal.enable_trace(tag);
        }
    }

    std::vector<Sample> stat(const std::string& name, std::string_view stat_name_, int index = kStatIndexNone) {
        const auto* s = net_->local_stat(nodes_.at(name).ospf, stat_name_, index);
        return s == nullptr ? std::vector<Sample>{} : *s;
    }

private:
    std::unique_ptr<Network> net_;
    std::map<std::string, NodeHandles> nodes_;
    std::vector<Link> links_;
    std::map<std::pair<std::string, std::int32_t>, Ipv4Address> segment_address_;
    HubPortsPtr hub_ports_;
};

// ---- shorthands --------------------------------------------------------------------------------
inline NodeSpec p2p_router(std::string name, std::vector<std::pair<std::string, std::string>> ifaces,
                           std::string router_id = {}) {
    NodeSpec s;
    s.name = std::move(name);
    s.ifaces = std::move(ifaces);
    s.type = InterfaceType::PtToPt;
    s.router_id = std::move(router_id);
    return s;
}

inline NodeSpec bcast_router(std::string name, std::vector<std::pair<std::string, std::string>> ifaces,
                             std::string router_id = {}, int priority = 1) {
    NodeSpec s;
    s.name = std::move(name);
    s.ifaces = std::move(ifaces);
    s.type = InterfaceType::Broadcast;
    s.router_id = std::move(router_id);
    s.priorities.assign(s.ifaces.size(), priority);
    return s;
}

// The number of neighbours of `router` in a given state, over every interface.
inline std::size_t count_neighbors(const OspfRouter& r, NeighborState st) {
    std::size_t n = 0;
    for (const auto& i : r.interfaces) n += i->count_state(st);
    return n;
}

// Every LSA of one type in one area, in list order.
inline const std::vector<LsaRef>* lsas(OspfRouter& r, Ipv4Address area_id, LsaType t) {
    OspfArea* a = r.find_area(area_id);
    return a == nullptr ? nullptr : a->list_for(t);
}

}  // namespace netlab::ospf::testing
