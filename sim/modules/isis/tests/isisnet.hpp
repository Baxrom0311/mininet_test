#pragma once
// Test harness: builds IS-IS networks of router nodes, each with an `isis` module over
// `ip_encap` and `ip`, exactly the node layout of spec-isis.md section 21.2.
//
// A router is `ip` (ip_dispatch) + `ip_encap` + `isis`, with one bidirectional stream pair
// between `isis` and `ip_encap` and one pair per link between the two nodes' `ip` modules. The
// stream attributes carry which interface row a stream belongs to, which is how the `ip` module
// discovers its interfaces.
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/ip/config.hpp"
#include "netlab/ip/ip.hpp"
#include "netlab/ip/formats.hpp"
#include "netlab/isis/formats.hpp"
#include "netlab/isis/processes.hpp"
#include "netlab/isis/system.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"

namespace netlab::isis::testing {

using namespace netlab::process;
using netlab::SimTime;
namespace netaddr = netlab::netaddr;

inline SimTime sec(double s) { return SimTime::from_seconds(s); }
inline double secs(SimTime t) { return static_cast<double>(t.ps()) / 1e12; }
inline netaddr::Ipv4Address a4(std::string_view s) { return *netaddr::Ipv4Address::parse(s); }
inline netaddr::Ipv4Prefix p4(std::string_view s) { return *netaddr::Ipv4Prefix::parse(s); }

// One interface of a test router.
struct IfaceSpec {
    std::string address;              // dotted
    std::string mask = "255.255.255.0";
    IntfType type = IntfType::P2P;
    Level circuit_type = Level::L1L2;
    std::uint32_t metric_l1 = kDefaultMetric;
    std::uint32_t metric_l2 = kDefaultMetric;
    std::uint32_t priority_l1 = kDefaultPriority;
    std::uint32_t priority_l2 = kDefaultPriority;
    double hello_l1 = kDefaultHelloInterval;
    double hello_l2 = kDefaultHelloInterval;
    std::uint32_t multiplier_l1 = kDefaultHelloMultiplier;
    std::uint32_t multiplier_l2 = kDefaultHelloMultiplier;
    double csnp_l1 = kDefaultCsnpInterval;
    double csnp_l2 = kDefaultCsnpInterval;
    double retransmit = kDefaultRetransmitInterval;
    bool loopback = false;
    bool isis = true;  // false = an interface IS-IS does not run on
};



// ---- the LAN hub -------------------------------------------------------------------------------
// A shared medium: the `ip` module has exactly one input and one output stream per interface, so
// N routers on one LAN cannot be wired to each other directly. The hub is a module with one
// stream pair per member that copies every arriving packet to every other member, which is what
// a bus link does. The members keep one interface each, as they would on a real LAN.
class LanHub final : public Process {
public:
    LanHub() {
        def_.model = "isis_test_lan_hub";
        def_.initial = "init";
        // `init` is forced, so the begin-simulation invocation falls straight through into
        // `idle`; every later invocation is a packet arrival handled by `idle`'s exit executive.
        def_.states = {{"init", true, "", "", ""},
                       {"idle", false, "", "forward", "copy the packet to every other member"}};
        def_.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override { b.exec("forward", &LanHub::forward); }

private:
    void forward() {
        using namespace kp;
        if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Stream) return;
        const int in = op_intrpt_strm().value_or(-1);
        if (in < 0) return;
        const int max_out = op_strm_max_index_out().value_or(-1);
        // Drain the stream: an arrival that coincided with another one must not be left behind.
        while (!op_strm_empty(in).value_or(true)) {
            auto pk = op_pk_get(in);
            if (!pk) break;
            for (int out = 0; out <= max_out; ++out) {
                if (out == in) continue;
                auto copy = op_pk_copy(*pk);
                if (!copy) continue;
                (void)op_pk_send(std::move(*copy), out);
            }
            (void)op_pk_destroy(*pk);
        }
    }

    FsmDef def_;
};

// ---- the PDU injector --------------------------------------------------------------------------
// A module with no streams that delivers prepared PDUs into a node's `isis` module with an
// `ip_encap_ind_v4` ICI carrying the receiving interface index -- exactly what `ip_encap` does
// when a real datagram arrives. It is how a test plays the part of a router that is not there,
// or that behaves differently from ours.
struct InjectSpec {
    double at = 0;
    ObjId isis_module = kInvalidObjId;
    std::int32_t iface = 0;
    Pdu pdu;
};

// A route a test installs into (or withdraws from) IP's own table while the run is going, so
// that the FIB announces it to IS-IS as a redistribution candidate. Installing it before the run
// would be invisible: the FIB only announces changes, and IS-IS registers as a redistribution
// target when IP wakes it.
struct RouteSpec {
    double at = 0;
    ObjId node = kInvalidObjId;
    netaddr::Ipv4Prefix prefix{};
    netaddr::Ipv4Address next_hop{};
    std::int32_t iface = 0;
    bool withdraw = false;
};

struct InjectHooks {
    std::vector<InjectSpec> items;
    std::vector<RouteSpec> routes;
    std::size_t sent = 0;
    std::size_t routes_done = 0;
};

class Injector final : public Process {
public:
    static constexpr int kRouteCodeBase = 1'000'000;

    explicit Injector(std::shared_ptr<InjectHooks> h) : hooks_(std::move(h)) {
        def_.model = "isis_test_injector";
        def_.initial = "init";
        def_.states = {{"init", true, "init_enter", "", ""}, {"idle", false, "", "idle_exit", ""}};
        def_.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override {
        b.exec("init_enter", &Injector::init_enter);
        b.exec("idle_exit", &Injector::idle_exit);
    }

private:
    void init_enter() {
        using namespace kp;
        for (std::size_t k = 0; k < hooks_->items.size(); ++k) {
            (void)op_intrpt_schedule_self(SimTime::from_seconds(hooks_->items[k].at), static_cast<int>(k));
        }
        for (std::size_t k = 0; k < hooks_->routes.size(); ++k) {
            (void)op_intrpt_schedule_self(SimTime::from_seconds(hooks_->routes[k].at),
                                          kRouteCodeBase + static_cast<int>(k));
        }
    }
    void idle_exit() {
        using namespace kp;
        if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Self) return;
        const int code = op_intrpt_code().value_or(-1);
        if (code >= kRouteCodeBase) {
            const auto r = static_cast<std::size_t>(code - kRouteCodeBase);
            if (r >= hooks_->routes.size()) return;
            const RouteSpec& spec = hooks_->routes[r];
            ip::RouteApi api = ip::RouteApi::attach(spec.node);
            if (!api.attached()) return;
            if (spec.withdraw) {
                (void)api.withdraw(spec.prefix, ip::RouteProto::Static, 0);
            } else {
                ip::RouteSpec route;
                route.prefix = spec.prefix;
                route.next_hop = spec.next_hop;
                route.out_iface = spec.iface;
                route.proto = ip::RouteProto::Static;
                route.admin_distance = 1;
                route.indirect_next_hop = true;
                (void)api.install(route);
            }
            ++hooks_->routes_done;
            return;
        }
        const auto k = static_cast<std::size_t>(code);
        if (k >= hooks_->items.size()) return;
        const InjectSpec& spec = hooks_->items[k];
        auto pk = pdu_to_packet(spec.pdu);
        if (!pk) return;
        auto ici = op_ici_create(ip::fmt_name::encap_ind_v4);
        if (ici) {
            (void)op_ici_attr_set_int32(*ici, "incoming_intf_index", spec.iface);
            (void)op_ici_attr_set_int64(*ici, "interface_received", 0);
            (void)op_ici_install(std::move(*ici));
        }
        ++hooks_->sent;
        (void)op_pk_deliver(std::move(*pk), spec.isis_module, 0);
        (void)op_ici_install(std::nullopt);
    }

    std::shared_ptr<InjectHooks> hooks_;
    FsmDef def_;
};

// ---- PDU builders a test uses to play another router -------------------------------------------
inline Pdu make_ish(const Id& system_id, std::size_t id_len = 6) {
    Pdu p = pdu_create(PduType::P2PIsh, id_len, 3);
    p.source_id = system_id;
    return p;
}

inline Pdu make_p2p_iih(const Id& system_id, Level circuit, const std::vector<Id>& areas,
                        netaddr::Ipv4Address address, std::uint32_t holding_time = 30,
                        std::uint8_t circuit_id = 1) {
    Pdu p = pdu_create(PduType::P2PIih, system_id.len(), 3);
    p.source_id = system_id;
    p.circuit_type = circuit;
    p.holding_time = holding_time;
    p.circuit_id = circuit_id;
    p.append(TlvType::IihMt, MtInfo{IpSupport::Ipv4, IpSupport::None});
    p.append(TlvType::AreaAddresses, areas);
    p.append(TlvType::IpIntfAddresses, std::vector<netaddr::Ipv4Address>{address});
    return p;
}

// A LAN IIH. `neighbours` is the IS-Neighbours list, so passing the receiver's system id makes
// it a two-way hello and leaving it empty makes it a one-way one (spec 7.2).
inline Pdu make_lan_iih(const Id& system_id, Level level, Level circuit, const std::vector<Id>& areas,
                        netaddr::Ipv4Address address, const std::vector<Id>& neighbours,
                        std::uint32_t priority = kDefaultPriority, std::uint32_t holding_time = 30,
                        std::uint8_t circuit_id = 1) {
    Pdu p = pdu_create(lan_iih_of(level), system_id.len(), 3);
    p.source_id = system_id;
    p.circuit_type = circuit;
    p.holding_time = holding_time;
    p.priority = priority;
    p.lan_id = Id::lan_id(system_id, circuit_id);
    p.append(TlvType::IihMt, MtInfo{IpSupport::Ipv4, IpSupport::None});
    p.append(TlvType::AreaAddresses, areas);
    std::vector<SystemNeighbor> list;
    for (const Id& n : neighbours) {
        SystemNeighbor e;
        e.nbr_id = Id::nbr_id(n);
        e.metric = kInvalidMetric;
        list.push_back(e);
    }
    p.append(TlvType::IsNeighbors, std::move(list));
    p.append(TlvType::IsIpv6Neighbors, std::vector<SystemNeighbor>{});
    p.append(TlvType::IpIntfAddresses, std::vector<netaddr::Ipv4Address>{address});
    return p;
}

// A router LSP as another system would advertise it.
inline Pdu make_lsp(const Id& system_id, Level level, std::uint32_t seq, const std::vector<Id>& areas,
                    const std::vector<SystemNeighbor>& neighbours, const std::vector<IpReach>& reach,
                    std::uint16_t bits = 0) {
    Pdu p = pdu_create(lsp_of(level), system_id.len(), 3);
    p.lsp_id = Id::lsp_id(system_id, 0, 0);
    p.sequence_num = seq;
    p.remaining_life = 0;
    p.ip_support = IpSupport::Ipv4;
    p.lsp_bit_fields = bits != 0 ? bits : lsp_bits_of_system(level);
    p.append(TlvType::LspMt, MtInfo{IpSupport::Ipv4, IpSupport::None});
    p.append(TlvType::AreaAddresses, areas);
    p.append(TlvType::IsNeighbors, neighbours);
    p.append(TlvType::IpIntReachability, reach);
    return p;
}

inline Pdu make_csnp(const Id& system_id, Level level, const std::vector<LspEntry>& entries) {
    Pdu p = pdu_create(csnp_of(level), system_id.len(), 3);
    p.source_id = system_id;
    if (!entries.empty()) {
        p.start_lsp_id = entries.front().lsp_id;
        p.end_lsp_id = entries.back().lsp_id;
    }
    p.append(TlvType::LspEntries, entries);
    return p;
}

inline Pdu make_psnp(const Id& system_id, Level level, const std::vector<LspEntry>& entries) {
    Pdu p = pdu_create(psnp_of(level), system_id.len(), 3);
    p.source_id = system_id;
    p.append(TlvType::LspEntries, entries);
    return p;
}

struct RouterSpec {
    std::string system_id;                 // "1111.1111.1111"
    std::string area = "49.0001";          // the NET's area part
    Level system_type = Level::L1L2;
    std::vector<IfaceSpec> ifaces;
    std::vector<std::string> extra_nets;   // further NETs, written verbatim
    int metric_style_l1 = kMetricStyleWide;
    int metric_style_l2 = kMetricStyleWide;
    std::string start_time = "constant (0.0)";
    double spf_min_interval = kDefaultSpfMinInterval;
    bool write_traffic_stats = false;
    bool record_history = true;  // the tests read the per-PDU trace
    std::int64_t admin_weight = kDefaultAdminWeight;
    // `Administrative Weight (Prefix)` rows: (address, wildcard, weight).
    std::vector<ProcessConfig::PrefixWeight> prefix_weights;
    RedistConfig redist{};
    // Attributes the simulation does not read (spec 16.1), so that T-28 can set them.
    std::string overload_bit = "Disabled";
    std::string area_password = "<Not Set>";
    std::string domain_password = "<Not Set>";
    bool hello_padding = true;
    bool sticky_dr = false;
    double max_lifetime = 1200.0;
    double refresh_interval = 900.0;
    double zero_age_lifetime = 60.0;
    std::int64_t max_size = 1492;
    double min_generation_interval = kDefaultLspGenInterval;
    std::int64_t multipath_threshold = 6;
    std::string mesh_group = "None";
    double lsp_interval = 33.0;
    double retransmit_throttle = 33.0;
    std::string partition_handling = "No Special Handling";
    bool adjacency_check = true;
    bool ispf = false;
    std::string routes_propagation = "Level 1 to 2";
    bool import_routing_table = false;     // IP wakes the protocols with the import code
    bool node_up = true;                   // the node's `condition` attribute
    // When false, no `Interface Information` row is written for a loopback, which is the normal
    // shape of a reference configuration: loopbacks live in a separate sub-table there and the
    // model's row lookup is skipped for them entirely (spec 16.2, 24.16).
    bool loopback_attr_rows = true;
    kernel::PartitionId partition = 0;
};

struct Router {
    std::string name;
    ObjId node = kInvalidObjId;
    ObjId ip = kInvalidObjId;
    ObjId encap = kInvalidObjId;
    ObjId isis = kInvalidObjId;
    ObjId injector = kInvalidObjId;
    std::size_t iface_count = 0;
    RouterSpec spec;
};

class IsisNet {
public:
    explicit IsisNet(NetworkConfig cfg = {}) : net_(cfg) {
        ip::register_models(net_);
        isis::register_models(net_);
    }

    Network& net() { return net_; }

    Router& add(const std::string& name, const RouterSpec& spec) {
        Router r;
        r.name = name;
        r.spec = spec;
        r.node = *net_.add_node(name, spec.partition);
        if (!spec.node_up) net_.set_attr(r.node, kNodeConditionAttr, AttrValue{std::int64_t{0}});
        ModuleAttrs encap_attrs;
        encap_attrs.process_model = std::string(ip::kModelEncap);
        r.encap = *net_.add_module(r.node, "ip_encap", ModuleKind::Processor, encap_attrs);
        ModuleAttrs ip_attrs;
        ip_attrs.process_model = std::string(ip::kModelDispatch);
        r.ip = *net_.add_module(r.node, "ip", ModuleKind::Processor, ip_attrs);
        ModuleAttrs isis_attrs;
        isis_attrs.process_model = std::string(Isis::kModelName);
        r.isis = *net_.add_module(r.node, "isis", ModuleKind::Processor, isis_attrs);
        // The test injector: a module of its own, so that a crafted PDU enters the node exactly
        // as a real one does.
        auto hooks = std::make_shared<InjectHooks>();
        inject_hooks_[name] = hooks;
        const std::string injector_model = "isis_test_injector_" + name;
        (void)net_.models().add(injector_model,
                                [hooks] { return std::unique_ptr<Process>(std::make_unique<Injector>(hooks)); });
        ModuleAttrs inj_attrs;
        inj_attrs.process_model = injector_model;
        r.injector = *net_.add_module(r.node, "inject", ModuleKind::Processor, inj_attrs);

        // isis <-> ip_encap on stream 0 of both, ip_encap <-> ip on index 1 / 0.
        (void)net_.add_stream(r.isis, r.encap, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(r.encap, r.isis, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(r.encap, r.ip, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(r.ip, r.encap, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});

        // ---- the IP configuration ----
        ip::NodeIpConfig cfg;
        cfg.gateway = true;
        cfg.processing.forwarding_rate = -1;  // no CPU delay
        cfg.multipath_threshold = -1;
        cfg.import_routing_table = spec.import_routing_table;
        std::size_t k = 0;
        for (const IfaceSpec& f : spec.ifaces) {
            ip::IfaceConfig c;
            c.name = "IF" + std::to_string(k);
            c.address = f.address;
            c.subnet_mask = f.mask;
            c.status = f.loopback ? "Loopback" : "Active";
            c.routing_protocols = f.isis ? ip::rte_proto_bit::isis : 0u;
            if (f.loopback) {
                cfg.loopbacks.push_back(c);
            } else {
                cfg.interfaces.push_back(c);
            }
            ++k;
        }
        // Every router needs a loopback for IPv4 to be active; add the default one when the
        // configuration brought none.
        if (cfg.loopbacks.empty()) cfg.loopbacks.push_back(ip::default_loopback());
        r.iface_count = cfg.interfaces.size();
        ip::apply_config(net_, r.ip, cfg);

        // ---- the IS-IS configuration ----
        IsisConfig icfg;
        icfg.write_traffic_stats = spec.write_traffic_stats;
        icfg.record_history = spec.record_history;
        // An empty system id means "write no NET row at all", which is the zero-row case of
        // spec 3.2.
        if (!spec.system_id.empty()) icfg.process.nets.push_back(spec.area + "." + spec.system_id + ".00");
        for (const std::string& n : spec.extra_nets) icfg.process.nets.push_back(n);
        icfg.process.system_type = spec.system_type;
        icfg.process.metric_style[0] = spec.metric_style_l1;
        icfg.process.metric_style[1] = spec.metric_style_l2;
        icfg.process.start_time = spec.start_time;
        icfg.process.spf_min_interval[0] = spec.spf_min_interval;
        icfg.process.spf_min_interval[1] = spec.spf_min_interval;
        icfg.process.admin_weight = spec.admin_weight;
        icfg.process.prefix_weights = spec.prefix_weights;
        icfg.process.redist = spec.redist;
        icfg.process.overload_bit = spec.overload_bit;
        icfg.process.area_password = spec.area_password;
        icfg.process.domain_password = spec.domain_password;
        icfg.process.hello_padding = spec.hello_padding;
        icfg.process.sticky_dr = spec.sticky_dr;
        icfg.process.max_lifetime[0] = icfg.process.max_lifetime[1] = spec.max_lifetime;
        icfg.process.refresh_interval[0] = icfg.process.refresh_interval[1] = spec.refresh_interval;
        icfg.process.zero_age_lifetime = spec.zero_age_lifetime;
        icfg.process.max_size = spec.max_size;
        icfg.process.min_generation_interval = spec.min_generation_interval;
        icfg.process.multipath_threshold = spec.multipath_threshold;
        icfg.process.partition_handling = spec.partition_handling;
        icfg.process.adjacency_check = spec.adjacency_check;
        icfg.process.ispf[0] = icfg.process.ispf[1] = spec.ispf;
        icfg.process.routes_propagation = spec.routes_propagation;
        // The interface rows are matched by name, so they follow the IP interface table order:
        // the physical interfaces first, then the loopbacks (the order `ip` builds its table in).
        std::size_t index = 0;
        for (const IfaceSpec& f : spec.ifaces) {
            if (f.loopback) continue;
            icfg.interfaces.push_back(iface_row("IF" + std::to_string(index_of_spec(spec, index)), f,
                                                spec.mesh_group, spec.lsp_interval, spec.retransmit_throttle));
            ++index;
        }
        if (spec.loopback_attr_rows) {
            for (const IfaceSpec& f : spec.ifaces) {
                if (!f.loopback) continue;
                icfg.interfaces.push_back(iface_row(loopback_name(spec, f), f, spec.mesh_group,
                                                    spec.lsp_interval, spec.retransmit_throttle));
            }
        }
        apply_config(net_, r.isis, icfg);
        routers_[name] = r;
        return routers_[name];
    }

    // Connects interface `a_if` of `a` to interface `b_if` of `b`. The indices are indices into
    // the node's PHYSICAL interface list, which is what the IP interface table starts with.
    void connect(const std::string& a, std::int32_t a_if, const std::string& b, std::int32_t b_if,
                 SimTime delay = SimTime{}) {
        Router& ra = routers_.at(a);
        Router& rb = routers_.at(b);
        auto s1 = net_.add_stream(ra.ip, rb.ip, StreamAttrs{a_if + 1, b_if + 1, delay, IntrptMethod::Scheduled});
        auto s2 = net_.add_stream(rb.ip, ra.ip, StreamAttrs{b_if + 1, a_if + 1, delay, IntrptMethod::Scheduled});
        if (s1) net_.set_attr(*s1, "ip addr index", AttrValue{static_cast<std::int64_t>(a_if)});
        if (s2) net_.set_attr(*s2, "ip addr index", AttrValue{static_cast<std::int64_t>(b_if)});
        if (s1) net_.set_attr(*s1, "ip addr index dest", AttrValue{static_cast<std::int64_t>(b_if)});
        if (s2) net_.set_attr(*s2, "ip addr index dest", AttrValue{static_cast<std::int64_t>(a_if)});
    }

    // A LAN: every member keeps one interface and is wired to a hub node that copies each
    // packet to the other members, which is how a shared medium behaves.
    void lan(const std::vector<std::pair<std::string, std::int32_t>>& members, SimTime delay = SimTime{},
             kernel::PartitionId partition = 0) {
        const std::string name = "lan" + std::to_string(++lan_count_);
        const ObjId node = *net_.add_node(name, partition);
        (void)net_.models().add("isis_test_lan_hub",
                                [] { return std::unique_ptr<Process>(std::make_unique<LanHub>()); });
        ModuleAttrs attrs;
        attrs.process_model = "isis_test_lan_hub";
        const ObjId hub = *net_.add_module(node, "hub", ModuleKind::Processor, attrs);
        for (std::size_t k = 0; k < members.size(); ++k) {
            Router& r = routers_.at(members[k].first);
            const std::int32_t f = members[k].second;
            const auto index = static_cast<std::int32_t>(k);
            auto up = net_.add_stream(r.ip, hub, StreamAttrs{f + 1, index, delay, IntrptMethod::Scheduled});
            auto down = net_.add_stream(hub, r.ip, StreamAttrs{index, f + 1, delay, IntrptMethod::Scheduled});
            if (up) net_.set_attr(*up, "ip addr index", AttrValue{static_cast<std::int64_t>(f)});
            if (down) net_.set_attr(*down, "ip addr index dest", AttrValue{static_cast<std::int64_t>(f)});
        }
    }

    // Delivers `pdu` into `name`'s isis module at `at`, as if it had arrived on interface
    // `iface`. Must be called before the run starts.
    void inject(const std::string& name, std::int32_t iface, double at, Pdu pdu) {
        InjectSpec spec;
        spec.at = at;
        spec.isis_module = routers_.at(name).isis;
        spec.iface = iface;
        spec.pdu = std::move(pdu);
        inject_hooks_.at(name)->items.push_back(std::move(spec));
    }
    std::size_t injected(const std::string& name) const { return inject_hooks_.at(name)->sent; }

    // Installs a static route into `name`'s IP table at `at`, which is what makes it a
    // redistribution candidate IS-IS hears about (spec 15.4).
    void install_route(const std::string& name, double at, std::string_view prefix, std::string_view next_hop,
                       std::int32_t iface = 0) {
        RouteSpec r;
        r.at = at;
        r.node = routers_.at(name).node;
        r.prefix = p4(prefix);
        r.next_hop = a4(next_hop);
        r.iface = iface;
        inject_hooks_.at(name)->routes.push_back(r);
    }
    void withdraw_route(const std::string& name, double at, std::string_view prefix) {
        RouteSpec r;
        r.at = at;
        r.node = routers_.at(name).node;
        r.prefix = p4(prefix);
        r.withdraw = true;
        inject_hooks_.at(name)->routes.push_back(r);
    }

    KpStatus run(SimTime until, bool final = false) { return net_.run_until(until, final); }

    Router& router(const std::string& name) { return routers_.at(name); }
    const Router& router(const std::string& name) const { return routers_.at(name); }

    // The IS-IS system of a node, valid once the run has started.
    System* system(const std::string& name) {
        ProcessorModule* m = net_.module(routers_.at(name).isis);
        if (m == nullptr) return nullptr;
        return static_cast<System*>(m->modmem());
    }
    const System* system(const std::string& name) const {
        const ProcessorModule* m = net_.module(routers_.at(name).isis);
        if (m == nullptr) return nullptr;
        return static_cast<const System*>(m->modmem());
    }
    const ip::ModuleData* ip_data(const std::string& name) const {
        const ProcessorModule* m = net_.module(routers_.at(name).ip);
        if (m == nullptr) return nullptr;
        return static_cast<const ip::ModuleData*>(m->modmem());
    }

    // The IS-IS route-table entry for a prefix, or nullptr.
    const RteEntry* route(const std::string& name, std::string_view prefix) const {
        const System* s = system(name);
        if (s == nullptr) return nullptr;
        return s->rte_table.find(p4(prefix));
    }
    std::optional<std::uint64_t> cost(const std::string& name, std::string_view prefix) const {
        const RteEntry* e = route(name, prefix);
        if (e == nullptr) return std::nullopt;
        return e->cost;
    }
    // The interface FSM of one (node, interface index, level).
    IntfFsm* fsm(const std::string& name, std::int32_t iface, Level level) {
        System* s = system(name);
        if (s == nullptr) return nullptr;
        Interface* intf = s->interface(iface);
        return intf == nullptr ? nullptr : intf->fsm_of(level);
    }
    std::size_t lsp_count(const std::string& name, Level level) const {
        const System* s = system(name);
        return s == nullptr ? 0 : isis::lsp_count(*s, level);
    }
    const Pdu* lsp(const std::string& name, Level level, const Id& id) const {
        const System* s = system(name);
        return s == nullptr ? nullptr : lsp_lookup_const(*s, level, id);
    }
    std::vector<std::string> errors() const {
        std::vector<std::string> out;
        for (const RunError& e : net_.errors()) out.push_back(e.message);
        return out;
    }

    // Fails or recovers an interface's link, the way spec 21.4 maps OPNET's link failure.
    void fail_link(const std::string& name, std::int32_t iface, SimTime at) {
        (void)ip::post_iface_event(net_, routers_.at(name).ip, iface, true, at);
    }
    void recover_link(const std::string& name, std::int32_t iface, SimTime at) {
        (void)ip::post_iface_event(net_, routers_.at(name).ip, iface, false, at);
    }
    void fail_node(const std::string& name, SimTime at) { (void)net_.fail(routers_.at(name).node, at); }
    void recover_node(const std::string& name, SimTime at) { (void)net_.recover(routers_.at(name).node, at); }

    // ---- the PDU trace -----------------------------------------------------------------------
    const std::vector<PduTraceEntry>& trace(const std::string& name) const {
        static const std::vector<PduTraceEntry> empty;
        const System* s = system(name);
        return s == nullptr ? empty : s->pdu_trace;
    }
    // PDUs of `type` this node SENT in [from, to) seconds.
    std::size_t count_sent(const std::string& name, PduType type, double from = 0,
                           double to = 1e18) const {
        std::size_t n = 0;
        for (const PduTraceEntry& e : trace(name)) {
            if (!e.sent || e.type != type) continue;
            const double at = secs(e.time);
            if (at < from || at >= to) continue;
            ++n;
        }
        return n;
    }
    std::size_t count_received(const std::string& name, PduType type, double from = 0,
                               double to = 1e18) const {
        std::size_t n = 0;
        for (const PduTraceEntry& e : trace(name)) {
            if (e.sent || e.type != type) continue;
            const double at = secs(e.time);
            if (at < from || at >= to) continue;
            ++n;
        }
        return n;
    }
    std::vector<double> sent_times(const std::string& name, PduType type) const {
        std::vector<double> out;
        for (const PduTraceEntry& e : trace(name)) {
            if (e.sent && e.type == type) out.push_back(secs(e.time));
        }
        return out;
    }
    const Counters& counters(const std::string& name) const {
        static const Counters empty;
        const System* s = system(name);
        return s == nullptr ? empty : s->counters;
    }

    std::vector<Sample> stat(const std::string& name, std::string_view stat, int index = kStatIndexNone) const {
        const auto* s = net_.local_stat(routers_.at(name).isis, stat, index);
        if (s == nullptr) return {};
        return *s;
    }

    // A global statistic has no owning module: every router writes into the one series, merged by
    // (time, module, order).
    std::vector<Sample> global(std::string_view stat) const { return net_.global_stat(stat); }

private:
    static std::size_t index_of_spec(const RouterSpec& spec, std::size_t physical_index) {
        // The physical interfaces keep their position in the spec's list, which is also their
        // "IF<n>" name, so that a configuration reads naturally.
        std::size_t seen = 0;
        for (std::size_t i = 0; i < spec.ifaces.size(); ++i) {
            if (spec.ifaces[i].loopback) continue;
            if (seen == physical_index) return i;
            ++seen;
        }
        return physical_index;
    }
    static std::string loopback_name(const RouterSpec& spec, const IfaceSpec& f) {
        for (std::size_t i = 0; i < spec.ifaces.size(); ++i) {
            if (&spec.ifaces[i] == &f) return "IF" + std::to_string(i);
        }
        return "IF0";
    }
    static IfaceInfoConfig iface_row(const std::string& name, const IfaceSpec& f,
                                     const std::string& mesh_group = "None", double lsp_interval = 33.0,
                                     double retransmit_throttle = 33.0) {
        IfaceInfoConfig row;
        row.name = name;
        row.interface_type = f.type;
        row.circuit_type = f.circuit_type;
        row.levels[0].metric = f.metric_l1;
        row.levels[1].metric = f.metric_l2;
        row.levels[0].priority = f.priority_l1;
        row.levels[1].priority = f.priority_l2;
        row.levels[0].hello_interval = f.hello_l1;
        row.levels[1].hello_interval = f.hello_l2;
        row.levels[0].hello_multiplier = f.multiplier_l1;
        row.levels[1].hello_multiplier = f.multiplier_l2;
        row.levels[0].csnp_interval = f.csnp_l1;
        row.levels[1].csnp_interval = f.csnp_l2;
        row.retransmit_interval = f.retransmit;
        row.mesh_group = mesh_group;
        row.lsp_interval = lsp_interval;
        row.retransmit_throttle_interval = retransmit_throttle;
        return row;
    }

    Network net_;
    std::map<std::string, Router> routers_;
    std::map<std::string, std::shared_ptr<InjectHooks>> inject_hooks_;
    std::size_t lan_count_ = 0;
};

// ---- shorthands --------------------------------------------------------------------------------

inline IfaceSpec p2p(std::string_view address, std::string_view mask = "255.255.255.252",
                     Level circuit = Level::L1) {
    IfaceSpec f;
    f.address = std::string(address);
    f.mask = std::string(mask);
    f.type = IntfType::P2P;
    f.circuit_type = circuit;
    return f;
}

inline IfaceSpec bcast(std::string_view address, std::string_view mask = "255.255.255.0",
                       Level circuit = Level::L1) {
    IfaceSpec f;
    f.address = std::string(address);
    f.mask = std::string(mask);
    f.type = IntfType::Broadcast;
    f.circuit_type = circuit;
    return f;
}

inline RouterSpec router(std::string_view system_id, std::vector<IfaceSpec> ifaces,
                         Level system_type = Level::L1, std::string_view area = "49.0001") {
    RouterSpec s;
    s.system_id = std::string(system_id);
    s.area = std::string(area);
    s.system_type = system_type;
    s.ifaces = std::move(ifaces);
    return s;
}

inline Id sysid(std::string_view hex) { return *Id::from_hex(hex); }

}  // namespace netlab::isis::testing
