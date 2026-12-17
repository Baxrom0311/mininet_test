#include <algorithm>
#include <format>

#include "netlab/ip/processes.hpp"
#include "netlab/ip/routing_api.hpp"
#include "netlab/ip/stats.hpp"

namespace netlab::ip {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

netaddr::Ipv4Prefix prefix_from(std::string_view address, std::string_view mask) {
    auto a = netaddr::Ipv4Address::parse(address);
    if (!a) return netaddr::Ipv4Prefix{};
    if (mask == "Class Based" || mask.empty()) {
        return netaddr::Ipv4Prefix{*a, a->classful_prefix_length()};
    }
    if (auto m = netaddr::Ipv4Address::parse(mask)) {
        if (auto p = netaddr::Ipv4Prefix::from_mask(*a, *m)) return *p;
    }
    // "/len" form.
    if (mask.starts_with("/")) {
        const auto len = mask.substr(1);
        unsigned v = 0;
        for (char c : len) {
            if (c < '0' || c > '9') return netaddr::Ipv4Prefix{};
            v = v * 10 + static_cast<unsigned>(c - '0');
        }
        return netaddr::Ipv4Prefix{*a, v};
    }
    return netaddr::Ipv4Prefix{*a, a->classful_prefix_length()};
}

IfaceStatus status_from(std::string_view s) {
    if (s == "Shutdown") return IfaceStatus::Shutdown;
    if (s == "Loopback") return IfaceStatus::Loopback;
    if (s == "Tunnel") return IfaceStatus::Tunnel;
    if (s == "Unconnected") return IfaceStatus::Unconnected;
    if (s == "Group") return IfaceStatus::Group;
    return IfaceStatus::Active;
}

}  // namespace

// ---- FSM table (spec 6.1) ----------------------------------------------------------------------

const FsmDef& IpDispatch::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelDispatch);
        d.initial = "init";
        d.states = {
            {"init", false, "init", "", "phase-1 initialisation; schedules the next phase at the current time"},
            {"wait", false, "phase", "wait", "waits for the registrations of every other IP module"},
            {"wait_1", false, "phase", "", "phase barrier"},
            {"wait_2", false, "phase", "phase2", "phase-2 initialisation: the interface table and the FIB"},
            {"cmn_rte_tbl", false, "phase", "", "the common route table exists"},
            {"init_too", false, "phase", "init_too", "creates the QoS and routing children"},
            {"idle", false, "", "idle", "running: hands packets between the children and the higher layer"},
            {"inactive", false, "inactive", "inactive_drop", "the node has no active interface"},
        };
        d.transitions = {
            {"init", "wait", "SELF_NOTIFICATION", "", "tr_init"},
            {"wait", "wait_1", "SELF_NOTIFICATION", "", "tr_wait"},
            {"wait_1", "wait_2", "SELF_NOTIFICATION", "", "tr_wait_1"},
            {"wait_2", "cmn_rte_tbl", "SELF_NOTIFICATION", "", "tr_wait_2"},
            {"cmn_rte_tbl", "inactive", "INACTIVE", "", "tr_inactive"},
            {"cmn_rte_tbl", "init_too", "SELF_NOTIFICATION", "distribute", "tr_cmn_rte_tbl"},
            {"init_too", "idle", "SELF_NOTIFICATION", "", "tr_init_too"},
            {"idle", "idle", "", "", "tr_idle"},
            {"inactive", "inactive", "", "", "tr_dead"},
        };
        d.attributes = {
            {"gateway", AttrValue{std::int64_t{0}}, "", "IP Gateway Function: enables routing", {}},
            {"lan node", AttrValue{std::int64_t{0}}, "", "the node is a LAN object (forces forwarding)", {}},
            {"strict ping pattern key", AttrValue{std::int64_t{0}}, "",
             "reproduce OPNET's unreachable ping fallback pattern (spec 20.20)", {}},
            {"rfc icmp errors", AttrValue{std::int64_t{0}}, "",
             "generate the ICMP errors the RFCs require; OPNET generates none (spec 20.1)", {}},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::unique_ptr<ModuleData> md_",
                        "NodeIpConfig cfg_",
                        "std::vector<std::pair<std::int32_t, std::int32_t>> iface_streams_",
                        "int phase_"};
        d.intrpts.begsim = true;
        d.intrpts.failure = FailMode::LocalOnly;
        d.intrpts.recovery = FailMode::LocalOnly;
        d.doc = "Root IP process: interface table, FIB, children, delivery to the higher layer.";
        return d;
    }();
    return def;
}

void IpDispatch::bind(Binder& b) {
    b.exec("init", &IpDispatch::init_enter);
    b.exec("phase", &IpDispatch::phase_schedule);
    b.exec("wait", &IpDispatch::wait_exit);
    b.exec("phase2", &IpDispatch::phase2_exit);
    b.exec("distribute", &IpDispatch::distribute_routing_info);
    b.exec("init_too", &IpDispatch::init_too_exit);
    b.exec("idle", &IpDispatch::idle_exit);
    b.exec("inactive", &IpDispatch::inactive_enter);
    b.exec("inactive_drop", &IpDispatch::inactive_default);
    b.cond("SELF_NOTIFICATION", &IpDispatch::self_notification);
    b.cond("INACTIVE", &IpDispatch::is_inactive);
}

bool IpDispatch::self_notification() const { return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self; }

bool IpDispatch::is_inactive() const { return md_ == nullptr || md_->ifaces.empty(); }

bool IpDispatch::child_invocation() const { return invoke_mode() == InvokeMode::Direct && argmem() != nullptr; }

bool IpDispatch::stream_interrupt() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Stream;
}

bool IpDispatch::fail_rec() const {
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Fail || t == IntrptType::Recover) return true;
    if (t != IntrptType::Remote) return false;
    const int code = op_intrpt_code().value_or(0);
    return is_observer_code(code) || is_iface_event_code(code);
}

bool IpDispatch::reassembly_flush_due() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Process &&
           op_intrpt_code().value_or(0) == kCodeReassemblyFlush;
}

// ---- initialisation ----------------------------------------------------------------------------

void IpDispatch::phase_schedule() {
    // Every phase advances through a self interrupt at the current time, so that all IP modules
    // of the network finish a phase before any starts the next (spec 6.1).
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), ++phase_);
}

void IpDispatch::init_enter() {
    md_ = std::make_unique<ModuleData>();
    ModuleData& md = *md_;
    md.module = op_id_self().value_or(kInvalidObjId);
    md.node = op_id_parent(md.module).value_or(kInvalidObjId);
    md.node_name = op_ima_obj_hname_get(md.node).value_or(std::string{});
    md.root = self();
    (void)op_pro_modmem_install(&md);

    cfg_ = read_config(md.module);
    md.gateway = cfg_.gateway;
    md.passive_rip = cfg_.passive_rip;
    md.lan_node = cfg_.lan_node;
    md.compat = cfg_.compat;
    md.processing = cfg_.processing;
    md.qos_profiles = cfg_.qos_profiles;

    register_statistics(md);
    wire_fib_statistics(md);
    publish_registry();
    phase_schedule();
}

void IpDispatch::publish_registry() {
    ModuleData& md = *md_;
    (void)oms::oms_pr_process_register(md.node, md.module, self(), "ip");
    (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{std::string("ip")});
    (void)oms::oms_pr_attr_set(self(), "module objid", AttrValue{static_cast<std::int64_t>(md.module)});
    (void)oms::oms_pr_attr_set(self(), "subnet", AttrValue{static_cast<std::int64_t>(md.node)});
    if (md.gateway) {
        (void)oms::oms_pr_attr_set(self(), "gateway node", AttrValue{std::string("gateway")});
    }
    // The route table and the module data are published as pointers so the routing protocols of
    // wave 4 can reach them (spec 6.6); RouteApi wraps them.
    (void)oms::oms_pr_attr_set(self(), "module data", AttrValue{static_cast<std::int64_t>(md.module)});
}

void IpDispatch::wait_exit() {
    // "wait for registrations": with no attribute-configuration node in the network the fallback
    // ping pattern is registered here (spec 6.2 / 15.2). In strict-compatibility mode the
    // fallback is registered under the key the ICMP process never reads, which is OPNET's
    // behaviour, so no pattern is registered at all.
    ModuleData& md = *md_;
    for (const PingPatternConfig& p : cfg_.ping_patterns) {
        PingPattern pat;
        pat.name = p.name;
        pat.interval = p.interval;
        pat.packet_size = p.packet_size;
        pat.count = p.count;
        pat.timeout = p.timeout;
        pat.record_route = p.record_route;
        md.ping_patterns.push_back(pat);
    }
    for (const PingDemandConfig& dem : cfg_.ping_demands) {
        PingDemand p;
        p.pattern = dem.pattern;
        p.start_time = dem.start_time;
        p.tos = dem.tos;
        if (auto a = netaddr::Ipv4Address::parse(dem.destination)) p.dest = *a;
        if (auto a = netaddr::Ipv4Address::parse(dem.source)) p.src = *a;
        p.max_repetitions = dem.max_repetitions;
        p.inter_repetition_time = dem.inter_repetition_time;
        p.dest_node_name = dem.destination_node;
        p.source_node_name = md.node_name;
        md.ping_demands.push_back(p);
    }
    const bool have_default =
        std::any_of(md.ping_patterns.begin(), md.ping_patterns.end(), [](const PingPattern& p) {
            return p.name == "Default";
        });
    if (!have_default && !md.compat.strict_ping_pattern_key) md.ping_patterns.push_back(PingPattern{});
}

void IpDispatch::build_interface_table(const NodeIpConfig& cfg) {
    ModuleData& md = *md_;
    std::int32_t addr_index = 0;
    auto add_rows = [&](const std::vector<IfaceConfig>& rows, bool logical) {
        std::int32_t row_index = -1;
        for (const IfaceConfig& c : rows) {
            ++row_index;
            Iface f;
            f.config_row = logical ? -1 : row_index;
            f.name = c.name;
            f.status = logical ? IfaceStatus::Loopback : status_from(c.status);
            f.mtu = std::max(c.mtu, kMinMtu);
            f.lower = c.lower;
            f.type = c.type;
            f.addr_index = addr_index++;
            f.in_strm = c.in_stream;
            f.out_strm = c.out_stream;
            if (static_cast<std::size_t>(f.addr_index) < iface_streams_.size()) {
                const auto& [in_strm, out_strm] = iface_streams_[static_cast<std::size_t>(f.addr_index)];
                if (f.in_strm == kPortNumInvalid) f.in_strm = in_strm;
                if (f.out_strm == kPortNumInvalid) f.out_strm = out_strm;
            }
            f.link_bandwidth = c.speed;
            f.routing_protocols = c.routing_protocols;
            f.qos.scheme = c.qos_scheme;
            f.qos.profile = c.qos_profile;
            f.qos.buffer_size = c.buffer_size;
            f.qos.hold_queue_capacity = c.hold_queue_capacity;
            f.qos.reserved_bandwidth_type = c.reserved_bandwidth_type;
            f.qos.max_reserved_bandwidth = c.max_reserved_bandwidth;
            if (c.address == "No IP Address" || c.address == "Auto Assigned" || c.address.empty()) {
                f.has_address = false;
                // "No IP Address" becomes 0.0.0.0/255.255.255.255 (spec 6.3).
                f.primary = AddressRange{netaddr::Ipv4Address::unspecified(),
                                         netaddr::Ipv4Prefix::host(netaddr::Ipv4Address::unspecified())};
            } else if (auto a = netaddr::Ipv4Address::parse(c.address)) {
                f.has_address = true;
                f.primary = AddressRange{*a, prefix_from(c.address, c.subnet_mask)};
            } else {
                (void)op_sim_error(OPC_SIM_ERROR_WARNING,
                                   std::format("{}: interface {} has an invalid address \"{}\"", md.node_name,
                                               c.name, c.address),
                                   "");
                continue;
            }
            // An Active physical interface with no usable stream is Unconnected (spec 6.3).
            if (!logical && f.status == IfaceStatus::Active && f.out_strm == kPortNumInvalid) {
                f.status = IfaceStatus::Unconnected;
            }
            (void)md.ifaces.add(std::move(f));
        }
    };
    add_rows(cfg.interfaces, false);
    add_rows(cfg.loopbacks, true);
}

void IpDispatch::discover_streams() {
    ModuleData& md = *md_;
    // The stream that reaches an interface carries the `ip addr index` extended attribute, which
    // names the `Interface Information` row it serves (spec 3.1); everything else that is not an
    // interface stream is the single `ip_encap` neighbour (spec 2).
    const int in_count = op_topo_assoc_count(md.module, OPC_TOPO_ASSOC_IN, OPC_OBJTYPE_STRM).value_or(0);
    for (int k = 0; k < in_count; ++k) {
        auto strm = op_topo_assoc(md.module, OPC_TOPO_ASSOC_IN, OPC_OBJTYPE_STRM, k);
        if (!strm) continue;
        auto index = op_ima_obj_attr_get_int32(*strm, "dest stream");
        if (!index) continue;
        // The receiving end of a stream names its row in `ip addr index dest` when the two ends
        // belong to different interface tables (a stream between two IP modules); inside one
        // node the single `ip addr index` attribute serves both ends.
        const bool tagged = op_ima_obj_attr_exists(*strm, "ip addr index dest").value_or(false) ||
                            op_ima_obj_attr_exists(*strm, "ip addr index").value_or(false);
        if (tagged) {
            const auto row = op_ima_obj_attr_get_int32(*strm, "ip addr index dest")
                                 .value_or(op_ima_obj_attr_get_int32(*strm, "ip addr index").value_or(-1));
            if (row >= 0) {
                if (static_cast<std::size_t>(row) >= iface_streams_.size()) {
                    iface_streams_.resize(static_cast<std::size_t>(row) + 1,
                                          {kPortNumInvalid, kPortNumInvalid});
                }
                iface_streams_[static_cast<std::size_t>(row)].first = *index;
            }
            continue;
        }
        if (md.instrm_from_ip_encap == kPortNumInvalid) md.instrm_from_ip_encap = *index;
    }
    const int out_count = op_topo_assoc_count(md.module, OPC_TOPO_ASSOC_OUT, OPC_OBJTYPE_STRM).value_or(0);
    for (int k = 0; k < out_count; ++k) {
        auto strm = op_topo_assoc(md.module, OPC_TOPO_ASSOC_OUT, OPC_OBJTYPE_STRM, k);
        if (!strm) continue;
        auto index = op_ima_obj_attr_get_int32(*strm, "src stream");
        if (!index) continue;
        if (op_ima_obj_attr_exists(*strm, "ip addr index").value_or(false)) {
            const auto row = op_ima_obj_attr_get_int32(*strm, "ip addr index").value_or(-1);
            if (row >= 0) {
                if (static_cast<std::size_t>(row) >= iface_streams_.size()) {
                    iface_streams_.resize(static_cast<std::size_t>(row) + 1,
                                          {kPortNumInvalid, kPortNumInvalid});
                }
                iface_streams_[static_cast<std::size_t>(row)].second = *index;
            }
            continue;
        }
        if (md.outstrm_to_ip_encap == kPortNumInvalid) md.outstrm_to_ip_encap = *index;
    }
}

void IpDispatch::phase2_exit() {
    ModuleData& md = *md_;
    discover_streams();
    build_interface_table(cfg_);
    ModuleData* p = md_.get();
    md.fib.set_port_resolver([p](netaddr::Ipv4Address a) {
        PortInfo info;
        const std::int32_t index = p->ifaces.containing(a);
        if (index != kIfaceInvalid && !p->ifaces.at(index).is_loopback()) {
            info.iface = index;
            info.minor_port = 0;
        }
        return info;
    });
    // Redistribution reaches a routing process as a process interrupt carrying an `ip_ext_route`
    // ICI, not as a callback inside the installing protocol's own call
    // (spec-ip-routing-core.md 13.6).
    md.fib.set_redist_delivery([](const RoutingProcess& target, std::unique_ptr<RedistInfo> info) {
        if (!target.handle.valid() || !op_pro_valid(target.handle)) return;
        auto ici = op_ici_create(fmt_name::ext_route);
        if (!ici) return;
        (void)op_ici_attr_set_ptr(*ici, "redist info", info.get());
        (void)op_ici_install(*ici);
        const SimTime at = op_sim_time().value_or(SimTime{});
        const auto ev = op_intrpt_schedule_process(target.handle, at, kCodeRedistribute);
        (void)op_ici_install(std::nullopt);
        if (ev) (void)info.release();  // the receiving protocol frees it
    });
    // The table is created with threshold 1 and the router then overwrites it (spec 13.1).
    md.fib.set_usage_threshold(md.gateway ? cfg_.multipath_threshold : 1);
    md.fib.set_load_type(cfg_.load_balancing);
    // CAR profiles the interfaces name. The profile is looked up by the CONFIGURATION ROW the
    // record came from: a row whose address does not parse contributes no record, so the table
    // index and the row index part company after it.
    for (std::size_t k = 0; k < md.ifaces.size(); ++k) {
        const auto index = static_cast<std::int32_t>(k);
        const std::int32_t row = md.ifaces.at(index).config_row;
        if (row < 0 || static_cast<std::size_t>(row) >= cfg_.interfaces.size()) continue;
        const IfaceConfig& c = cfg_.interfaces[static_cast<std::size_t>(row)];
        auto find_profile = [this](std::string_view name) -> std::optional<CarProfile> {
            for (const CarProfile& pr : cfg_.car_profiles) {
                if (pr.name == name) return pr;
            }
            if (name == "All Traffic Limit") return builtin_car_all_traffic();
            if (name == "HTTP Traffic Limit") return builtin_car_http();
            return std::nullopt;
        };
        if (!c.car_inbound.empty()) {
            if (auto pr = find_profile(c.car_inbound)) md.car_in[index].configure(*pr);
        }
        if (!c.car_outbound.empty()) {
            if (auto pr = find_profile(c.car_outbound)) md.car_out[index].configure(*pr);
        }
    }
}

void IpDispatch::insert_connected_routes() {
    for (std::size_t k = 0; k < md_->ifaces.size(); ++k) add_connected_routes(static_cast<std::int32_t>(k));
}

void IpDispatch::add_connected_routes(std::int32_t index) {
    ModuleData& md = *md_;
    const Iface& f = md.ifaces.at(index);
    if (f.status == IfaceStatus::Shutdown || !f.link_up || !f.has_address || f.unnumbered) return;
    auto insert = [&](const AddressRange& r) {
        NextHop hop;
        hop.addr = r.addr;
        hop.port = PortInfo{index, 0};
        hop.metric = 0;
        AddOptions opt;
        opt.indirect_next_hop = true;
        (void)md.fib.add(r.prefix, hop, RouteProto::DirectlyConnected, 0, 0, opt);
        if (r.prefix.length() != 32) {
            (void)md.fib.add(netaddr::Ipv4Prefix::host(r.addr), hop, RouteProto::Local, 0, 0, opt);
        }
    };
    insert(f.primary);
    for (const AddressRange& r : f.secondary) insert(r);
}

void IpDispatch::remove_connected_routes(std::int32_t index) {
    ModuleData& md = *md_;
    const Iface& f = md.ifaces.at(index);
    if (!f.has_address) return;
    auto drop = [&](const AddressRange& r) {
        // The connected entry of a prefix can carry one next hop per interface in that subnet
        // (`Fib::add` merges them), so only this interface's hop is withdrawn; `entry_delete`
        // removes the entry itself once it was the last hop (spec 13.6).
        (void)md.fib.entry_delete(r.prefix, r.addr, RouteProto::DirectlyConnected, 0);
        if (r.prefix.length() != 32) (void)md.fib.route_delete(netaddr::Ipv4Prefix::host(r.addr), RouteProto::Local, 0);
    };
    drop(f.primary);
    for (const AddressRange& r : f.secondary) drop(r);
}

void IpDispatch::parse_static_routes(const NodeIpConfig& cfg) {
    ModuleData& md = *md_;
    // The static table publishes an install procedure so a static route can come back when a
    // better protocol's route disappears (spec 13.4). It is re-installed with metric 1.
    std::vector<StaticRouteConfig> rows = cfg.static_routes;
    ModuleData* p = md_.get();
    md.fib.register_install_hook(RouteProto::Static, 0, [p, rows](netaddr::Ipv4Prefix prefix) {
        for (const StaticRouteConfig& s : rows) {
            const netaddr::Ipv4Prefix sp = prefix_from(s.destination, s.subnet_mask);
            if (sp != prefix) continue;
            NextHop hop;
            if (s.next_hop == "Null0") {
                hop.port = PortInfo{kIfaceNull0, 0};
            } else if (auto a = netaddr::Ipv4Address::parse(s.next_hop)) {
                hop.addr = *a;
            } else {
                continue;
            }
            hop.metric = 1;  // re-installed from a backup
            AddOptions opt;
            opt.indirect_next_hop = s.next_hop == "Null0";
            return p->fib.add(prefix, hop, RouteProto::Static, s.admin_weight, 0, opt).outcome !=
                   AddOutcome::Rejected;
        }
        return false;
    });

    for (const StaticRouteConfig& s : rows) {
        const netaddr::Ipv4Prefix prefix = prefix_from(s.destination, s.subnet_mask);
        auto dest = netaddr::Ipv4Address::parse(s.destination);
        if (!dest || dest->is_multicast()) {
            (void)op_sim_error(OPC_SIM_ERROR_WARNING,
                               std::format("{}: static route destination \"{}\" is invalid", md.node_name,
                                           s.destination),
                               "");
            continue;
        }
        NextHop hop;
        AddOptions opt;
        if (s.next_hop == "Null0") {
            hop.port = PortInfo{kIfaceNull0, 0};
            opt.indirect_next_hop = true;
        } else if (auto a = netaddr::Ipv4Address::parse(s.next_hop)) {
            hop.addr = *a;
        } else {
            (void)op_sim_error(OPC_SIM_ERROR_WARNING,
                               std::format("{}: static route next hop \"{}\" is invalid", md.node_name, s.next_hop),
                               "");
            continue;
        }
        hop.metric = 0;
        (void)md.fib.add(prefix, hop, RouteProto::Static, s.admin_weight, 0, opt);
    }
}

void IpDispatch::process_default_route(const NodeIpConfig& cfg) {
    ModuleData& md = *md_;
    if (cfg.default_route == "Auto Assigned" || cfg.default_route.empty()) return;
    auto a = netaddr::Ipv4Address::parse(cfg.default_route);
    if (!a) {
        (void)op_sim_error(OPC_SIM_ERROR_WARNING,
                           std::format("{}: default route \"{}\" is invalid", md.node_name, cfg.default_route), "");
        return;
    }
    const std::int32_t index = md.ifaces.containing(*a);
    if (index == kIfaceInvalid || md.ifaces.at(index).is_loopback()) {
        (void)op_sim_error(OPC_SIM_ERROR_WARNING,
                           std::format("{}: default route {} is not directly connected and is ignored",
                                       md.node_name, a->to_string()),
                           "");
        return;
    }
    NextHop hop;
    hop.addr = *a;
    hop.port = PortInfo{index, 0};
    md.host_default_route = hop;
    if (md.gateway) {
        AddOptions opt;
        (void)md.fib.add(netaddr::Ipv4Prefix::default_route(), hop, RouteProto::Static, 1, 0, opt);
    }
}

void IpDispatch::wake_routing_protocols() {
    ModuleData& md = *md_;
    // Only a router (or a passive-RIP host) runs routing protocols (spec 6.5).
    if (!md.gateway && !md.passive_rip) return;
    std::uint32_t protos = 0;
    for (const Iface& f : md.ifaces.all()) protos |= f.routing_protocols;
    // RIPng lives in the RIP module, so enabling it wakes RIP.
    if ((protos & rte_proto_bit::ripng) != 0) protos |= rte_proto_bit::rip;
    const int code = cfg_.import_routing_table ? kCodeRoutingWakeImport : kCodeRoutingWakeOperate;
    const SimTime now = op_sim_time().value_or(SimTime{});
    // Highest bit first: IS-IS, EIGRP, BGP, OSPF, IGRP, RIP.
    for (std::uint32_t bit = rte_proto_bit::highest_woken + 1; bit-- > 0;) {
        if ((protos & (1u << bit)) == 0) continue;
        const std::string name(rte_proto_bit::name_of_bit(bit));
        auto handles = oms::oms_pr_process_discover(md.node, name, {{"protocol", AttrValue{name}}});
        if (!handles || handles->size() != 1) {
            // BGP is configured on the node, not on an interface, so a missing process is
            // normal there; for every other protocol it is a configuration error.
            if (name != "bgp") {
                (void)op_sim_error(
                    OPC_SIM_ERROR_WARNING,
                    std::format("{}: no single process registered for routing protocol \"{}\"",
                                md.node_name, name),
                    "");
            }
            continue;
        }
        md.woken_routing_protocols.push_back(name);
        (void)op_intrpt_schedule_remote(now, code, handles->front().module);
    }
}

void IpDispatch::distribute_routing_info() {
    ModuleData& md = *md_;
    if (md.gateway || md.passive_rip) insert_connected_routes();
    process_default_route(cfg_);
    if (md.gateway) parse_static_routes(cfg_);
    // The route table and the stream to ip_encap are published now that they exist, so a woken
    // protocol finds them in the registry (spec 6.6).
    (void)oms::oms_pr_attr_set(self(), "ip route table", AttrValue{static_cast<std::int64_t>(md.module)});
    // The static table's {table handle, install procedure} record, published under the name the
    // route table's backup-promotion path looks it up by (spec-ip-routing-core.md 3.1, 11.4).
    // The record itself is the FIB's install hook for `Static`, registered by
    // `parse_static_routes` just above.
    (void)oms::oms_pr_attr_set(self(), "routing information", AttrValue{static_cast<std::int64_t>(md.module)});
    (void)oms::oms_pr_attr_set(self(), "instrm from ip_encap",
                               AttrValue{static_cast<std::int64_t>(md.instrm_from_ip_encap)});
    // The interface table and the connected and static routes now exist, which is the moment the
    // routing protocols are told they may run (spec 6.5).
    wake_routing_protocols();
    // The ICMP child is created here, after the routing information exists (spec 6.4).
    if (auto h = op_pro_create(kModelIcmp, md_.get())) {
        md.icmp_child = *h;
        (void)op_pro_invoke(*h, nullptr);
    }
}

void IpDispatch::init_too_exit() { create_children(); }

void IpDispatch::create_children() {
    ModuleData& md = *md_;
    // One output process per interface with a queuing scheme (spec 14.1).
    for (std::size_t k = 0; k < md.ifaces.size(); ++k) {
        const auto index = static_cast<std::int32_t>(k);
        if (md.ifaces.at(index).qos.scheme == QueueScheme::None) continue;
        md.pending_output_iface = index;
        if (auto h = op_pro_create(kModelOutputIface, md_.get())) {
            (void)op_pro_tag_set(*h, std::format("iface {}", index));
            md.output_ifaces[index] = *h;
            // The first invocation runs the child's init state, which reads the index.
            (void)op_pro_invoke(*h, nullptr);
        }
        md.pending_output_iface = kIfaceInvalid;
    }
    if (auto h = op_pro_create(kModelCentralCpu, md_.get())) {
        md.routing_child = *h;
        (void)op_pro_invoke(*h, nullptr);
    }
}

void IpDispatch::inactive_enter() {
    (void)op_sim_message(std::format("{}: IP has no active interfaces", md_ ? md_->node_name : std::string{}));
}

void IpDispatch::inactive_default() {
    const int strm = op_intrpt_strm().value_or(-1);
    if (strm < 0) return;
    if (auto pk = op_pk_get(strm)) (void)op_pk_destroy(*pk);
}

// ---- running -----------------------------------------------------------------------------------

void IpDispatch::idle_exit() {
    if (md_ == nullptr) return;
    if (reassembly_flush_due()) {
        (void)fwd::reassembly_flush(*md_);
        return;
    }
    if (fail_rec()) {
        handle_fail_rec();
        return;
    }
    if (child_invocation()) {
        auto* arg = static_cast<ChildArg*>(argmem());
        if (arg == nullptr || arg->pk == nullptr || !arg->pk->valid()) return;
        packet::Packet pk = std::move(*arg->pk);
        // A packet from the ICMP child is an injection: hand it to the routing child.
        const bool from_icmp = md_->icmp_child.valid() && invoker() == md_->icmp_child;
        if (from_icmp) {
            forward_packet(std::move(pk));
        } else {
            deliver_up(std::move(pk));
        }
        return;
    }
    if (stream_interrupt()) {
        handle_stream(op_intrpt_strm().value_or(-1));
        return;
    }
}

void IpDispatch::handle_stream(int instrm) {
    ModuleData& md = *md_;
    if (instrm < 0) return;
    auto pk = op_pk_get(instrm);
    if (!pk) return;
    const auto strm = static_cast<std::int32_t>(instrm);
    const bool known = strm == md.instrm_from_ip_encap || md.ifaces.by_in_stream(strm) != kIfaceInvalid;
    if (!known || !md.routing_child.valid()) {
        (void)op_sim_message(std::format("{}: IP destroyed a packet from unknown input stream {}", md.node_name,
                                         instrm));
        ++md.dropped_packets;
        ++md.drops_by_reason[DropReason::UnknownInputStream];
        (void)op_pk_destroy(*pk);
        return;
    }
    packet::Packet handed = std::move(*pk);
    ChildArg arg{&handed, strm};
    (void)op_pro_invoke(md.routing_child, &arg);
    if (handed.valid()) (void)op_pk_destroy(handed);
}

void IpDispatch::forward_packet(packet::Packet pk) {
    ModuleData& md = *md_;
    if (!md.routing_child.valid()) {
        (void)op_pk_destroy(pk);
        return;
    }
    packet::Packet handed = std::move(pk);
    ChildArg arg{&handed, kPortNumInvalid};
    (void)op_pro_invoke(md.routing_child, &arg);
    if (handed.valid()) (void)op_pk_destroy(handed);
}

void IpDispatch::deliver_up(packet::Packet pk) { fwd::deliver_to_higher_layer(*md_, std::move(pk)); }

void IpDispatch::handle_fail_rec() {
    ModuleData& md = *md_;
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    int code = op_intrpt_code().value_or(0);
    std::int32_t iface = kIfaceInvalid;
    if (t == IntrptType::Fail) {
        code = kCodeNodeFail;
    } else if (t == IntrptType::Recover) {
        code = kCodeNodeRecover;
    } else if (is_iface_event_code(code)) {
        iface = iface_of_event_code(code);
        code = is_fail_event_code(code) ? kCodeLinkFail : kCodeLinkRecover;
    }
    md.last_fail_rec = FailRecEvent{code, iface, op_intrpt_source().value_or(kInvalidObjId),
                                     op_sim_time().value_or(SimTime{})};

    if (code == kCodeLinkFail && md.ifaces.valid(iface)) {
        md.ifaces.at(iface).link_up = false;
        remove_connected_routes(iface);
    } else if (code == kCodeLinkRecover && md.ifaces.valid(iface)) {
        md.ifaces.at(iface).link_up = true;
        add_connected_routes(iface);
    } else if (code == kCodeNodeFail) {
        for (std::size_t k = 0; k < md.ifaces.size(); ++k) {
            const auto index = static_cast<std::int32_t>(k);
            if (md.ifaces.at(index).is_loopback()) continue;
            md.ifaces.at(index).link_up = false;
            remove_connected_routes(index);
        }
    } else if (code == kCodeNodeRecover) {
        for (std::size_t k = 0; k < md.ifaces.size(); ++k) {
            const auto index = static_cast<std::int32_t>(k);
            if (md.ifaces.at(index).is_loopback()) continue;
            md.ifaces.at(index).link_up = true;
            add_connected_routes(index);
            // Node recovery flushes the input streams (spec 13.9).
            if (md.ifaces.at(index).in_strm != kPortNumInvalid) {
                (void)op_strm_flush(md.ifaces.at(index).in_strm);
            }
        }
    }
    // The observer relays the event to every registered client as a forced remote interrupt,
    // so the clients' handlers run inside this event (spec 12.4, 20.21).
    for (ObjId client : md.fail_rec_clients) {
        (void)op_intrpt_force_remote(code, client);
    }
}

}  // namespace netlab::ip
