#include "netlab/rtesupport/processes.hpp"

#include <algorithm>
#include <format>
#include <mutex>

namespace netlab::rtesupport {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

std::mutex& setup_mutex() {
    static std::mutex m;
    return m;
}
std::map<ObjId, CoreSetup>& setups() {
    static std::map<ObjId, CoreSetup> m;
    return m;
}
std::map<ObjId, RoutingCore*>& cores() {
    static std::map<ObjId, RoutingCore*> m;
    return m;
}
std::map<ObjId, DistribSetup>& distrib_setups() {
    static std::map<ObjId, DistribSetup> m;
    return m;
}
std::map<ObjId, DistribShared*>& distribs() {
    static std::map<ObjId, DistribShared*> m;
    return m;
}

std::int32_t read_int_attr(ObjId obj, std::string_view name, std::int32_t fallback) {
    int v = 0;
    if (auto r = op_ima_obj_attr_get(obj, name, v); !r) return fallback;
    return static_cast<std::int32_t>(v);
}
double read_dbl_attr(ObjId obj, std::string_view name, double fallback) {
    double v = 0;
    if (auto r = op_ima_obj_attr_get(obj, name, v); !r) return fallback;
    return v;
}

}  // namespace

void set_core_setup(ObjId module, CoreSetup setup) {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    setups()[module] = std::move(setup);
}

void clear_core_setups() {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    setups().clear();
    cores().clear();
    distrib_setups().clear();
    distribs().clear();
}

RoutingCore* core_of(ObjId module) {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    const auto it = cores().find(module);
    return it == cores().end() ? nullptr : it->second;
}

void set_distrib_setup(ObjId module, DistribSetup setup) {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    distrib_setups()[module] = std::move(setup);
}

DistribShared* distrib_of(ObjId module) {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    const auto it = distribs().find(module);
    return it == distribs().end() ? nullptr : it->second;
}

// ---- ip_rte_support ---------------------------------------------------------------------------

const FsmDef& RteSupport::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "init";
        // The phase structure of spec 4: the process advances through phases by scheduling self
        // interrupts at the current time, so that every node finishes phase k before any begins
        // phase k+1.
        d.states = {
            {"init", false, "init_enter", "phase1_exit", "registers in the process registry"},
            {"wait_2", false, "", "phase2_exit", "creates the route tables and publishes them"},
            {"cmn_rte_tbl", false, "", "phase3_exit",
             "inserts the connected, local, static and default routes and wakes the protocols"},
            {"idle", false, "idle_enter", "idle_exit", "the operational state: exports and link events"},
        };
        d.transitions = {
            // One conditional transition per phase: the phase interrupt is the only one a
            // phase state can receive, and an unexpected one must be loud, not silently looped.
            {"init", "wait_2", "phase1", "", "tr_0"},
            {"wait_2", "cmn_rte_tbl", "phase2", "", "tr_1"},
            {"cmn_rte_tbl", "idle", "phase3", "", "tr_2"},
            {"idle", "idle", "", "", "tr_3"},
        };
        d.attributes = {
            {"Multipath Routes Threshold", AttrValue{std::int64_t{-1}}, "", "-1 = Unlimited", {{"Unlimited", -1}}},
            {"Load Balancing Options",
             AttrValue{std::int64_t{1}},
             "",
             "0 = Packet-Based, 1 = Destination-Based",
             {{"Packet-Based", 0}, {"Destination-Based", 1}}},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::unique_ptr<RoutingCore> core_",
                        "process::ObjId node_, module_",
                        "std::vector<double> export_times_",
                        "bool export_open_"};
        d.intrpts.begsim = true;
        d.intrpts.endsim = true;
        d.doc = "the IP routing core's control-plane process (sim/docs/spec-ip-routing-core.md 4, 12, 16.2)";
        return d;
    }();
    return def;
}

void RteSupport::bind(Binder& b) {
    b.exec("init_enter", &RteSupport::init_enter);
    b.exec("phase1_exit", &RteSupport::phase1_exit);
    b.exec("phase2_exit", &RteSupport::phase2_exit);
    b.exec("phase3_exit", &RteSupport::phase3_exit);
    b.exec("idle_enter", &RteSupport::idle_enter);
    b.exec("idle_exit", &RteSupport::idle_exit);
    b.cond("phase1", &RteSupport::phase1);
    b.cond("phase2", &RteSupport::phase2);
    b.cond("phase3", &RteSupport::phase3);
}

bool RteSupport::phase1() const { return op_intrpt_code().value_or(-1) == kCodePhase1; }
bool RteSupport::phase2() const { return op_intrpt_code().value_or(-1) == kCodePhase2; }
bool RteSupport::phase3() const { return op_intrpt_code().value_or(-1) == kCodePhase3; }

void RteSupport::init_enter() {
    module_ = op_id_self().value_or(kInvalidObjId);
    node_ = op_id_parent(module_).value_or(kInvalidObjId);
    {
        const std::lock_guard<std::mutex> lock(setup_mutex());
        const auto it = setups().find(module_);
        CoreSetup setup = it == setups().end() ? CoreSetup{} : it->second;
        CommonRouteTable::Config cfg;
        cfg.ipv4_active = true;
        cfg.node_objid = node_;
        cfg.node_name = op_ima_obj_hname_get(node_).value_or(std::string("node"));
        cfg.created_at = op_sim_time().value_or(SimTime{});
        core_ = std::make_unique<RoutingCore>(cfg);
        core_->setup = std::move(setup);
        cores()[module_] = core_.get();
    }
    (void)op_pro_modmem_install(core_.get());

    // The registry record of spec 3.1. The routing protocols discover IP through it.
    (void)oms::oms_pr_process_register(node_, module_, self(), "ip");
    (void)oms::oms_pr_attr_set(self(), reg_attr::protocol, AttrValue{std::string("ip")});
    (void)oms::oms_pr_attr_set(self(), reg_attr::module_objid, AttrValue{static_cast<std::int64_t>(module_)});
    (void)oms::oms_pr_attr_set(self(), reg_attr::subnet, AttrValue{static_cast<std::int64_t>(node_)});
    (void)oms::oms_pr_attr_set(self(), reg_attr::module_data, AttrValue{static_cast<std::int64_t>(module_)});
    // `gateway node` is how a client decides whether the node routes (spec 3.1).
    if (core_->setup.gateway) {
        (void)oms::oms_pr_attr_set(self(), reg_attr::gateway_node, AttrValue{std::string("gateway")});
    }
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), kCodePhase1);
}

void RteSupport::phase1_exit() {
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), kCodePhase2);
}

void RteSupport::create_tables() {
    RoutingCore& c = *core_;
    c.table.set_clock([] { return op_sim_time().value_or(SimTime{}); });
    c.table.set_static_table(&c.statics);
    c.table.set_iface_view(make_iface_view(c.setup.ifaces));
    // The six statistics of spec 19 are registered here, when the table is created, in the
    // model's own order, and are local and un-dimensioned. Registering them on first write
    // instead would leave a statistic that never gets a sample out of the results altogether,
    // while the reference simulator always emits all six.
    for (const TableStat s : {TableStat::TotalUpdates, TableStat::RouteAdditions, TableStat::RouteDeletions,
                              TableStat::NextHopUpdates, TableStat::TimeBetweenUpdates, TableStat::Size}) {
        auto h = op_stat_reg(stat_name(s), OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        if (h) c.stat_handles[static_cast<std::size_t>(s)] = *h;
    }
    const bool history = c.setup.record_history;
    c.table.set_stat_sink([&c, history](TableStat s, double v) {
        if (history) c.stat_writes.emplace_back(s, v);
        const auto& h = c.stat_handles[static_cast<std::size_t>(s)];
        if (h.has_value()) (void)op_stat_write(*h, v);
    });
    c.table.set_log_sink([&c, history](const LogEntry& e) {
        if (history) c.logs.push_back(e);
        (void)op_sim_error(OPC_SIM_ERROR_WARNING, e.text, std::string(log_name(e.kind)));
    });
    c.table.set_error_sink([&c, history](std::string_view t) {
        if (history) c.errors.emplace_back(t);
        (void)op_sim_error(OPC_SIM_ERROR_RECOVER, t, "");
    });
    c.table.set_convergence_hook([&c, history](SimTime t, std::string_view reason) {
        if (history) c.convergence.emplace_back(t, std::string(reason));
    });
    c.table.set_route_info_lookup(make_registry_route_info_lookup(node_));
    auto injector = make_interrupt_injector();
    c.table.set_redist_injector([&c, injector](ProHandle target, std::unique_ptr<RedistInfoPayload> payload) {
        ++c.redist_injections;
        injector(target, std::move(payload));
    });
    c.table.set_import_in_progress(c.setup.import_table);
    // The static package registers its own route-map callbacks for protocol code 7, mirroring
    // what the route table does for code 0 (spec 11.4, 15.8).
    c.policy.register_protocol(static_cast<std::int32_t>(RouteProto::Static), default_match_proc(),
                               default_alter_proc(), default_print_proc());
}

void RteSupport::phase2_exit() {
    RoutingCore& c = *core_;
    create_tables();
    // Published now that the table exists, so a woken protocol finds it (spec 4 step 1).
    (void)oms::oms_pr_attr_set(self(), reg_attr::ip_route_table, AttrValue{static_cast<std::int64_t>(module_)});
    (void)oms::oms_pr_attr_set(self(), reg_attr::interface_information,
                               AttrValue{static_cast<std::int64_t>(module_)});
    if (c.setup.gateway) {
        // Both attributes are read into the table only on a gateway node (spec 6.2, 18.1).
        c.table.set_usage_threshold(
            read_int_attr(module_, "Multipath Routes Threshold", c.setup.multipath_threshold));
        c.table.set_load_type(read_int_attr(module_, "Load Balancing Options", c.setup.load_balancing));
        // Router ID and AS number are read only on a router (spec 18.2).
        if (c.setup.router_id_text != "Auto Assigned") {
            if (auto a = netaddr::Ipv4Address::parse(c.setup.router_id_text)) c.router_id = *a;
        } else {
            netaddr::Ipv4Address best{};
            for (const ip::Iface& f : c.setup.ifaces.all()) {
                if (f.has_address && best < f.primary.addr) best = f.primary.addr;
            }
            c.router_id = best;
        }
        c.as_number = c.setup.as_number;
    }
    if (c.setup.default_gateway_configured) {
        c.logs.push_back(LogEntry{LogKind::DefaultGatewayIgnored, LogCategory::ConfigWarning,
                                  "Default Gateway is configured and ignored"});
    }
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), kCodePhase3);
}

void RteSupport::parse_static_routes() {
    RoutingCore& c = *core_;
    for (const StaticRow& row : c.setup.static_routes) {
        if (row.dest.is_multicast()) continue;
        const unsigned len = row.prefix_length.value_or(row.dest.classful_prefix_length());
        const Prefix prefix = Prefix::v4(netaddr::Ipv4Prefix{row.dest, len});
        Address next_hop{};
        PortInfo port{};
        if (row.next_hop == "Null0") {
            port = PortInfo{kIfaceNull0, 0};
        } else if (auto a = netaddr::Ipv4Address::parse(row.next_hop)) {
            next_hop = Address::v4(*a);
            port = make_iface_view(c.setup.ifaces).local_network_lookup(next_hop);
        } else {
            // An interface name: the route is installed immediately with no resolution lookup.
            std::int32_t index = kIfaceInvalid;
            for (std::size_t k = 0; k < c.setup.ifaces.size(); ++k) {
                if (c.setup.ifaces.at(static_cast<std::int32_t>(k)).name == row.next_hop) {
                    index = static_cast<std::int32_t>(k);
                    break;
                }
            }
            if (index == kIfaceInvalid) {
                c.errors.push_back(std::format("static route next hop \"{}\" is invalid", row.next_hop));
                continue;
            }
            port = PortInfo{index, 0};
        }
        (void)c.table.static_route_add(prefix, next_hop, port, row.admin_weight);
    }
}

void RteSupport::parse_default_networks() {
    for (const netaddr::Ipv4Address a : core_->setup.default_networks) {
        (void)core_->table.default_network_add(a);
    }
}

void RteSupport::wake_routing_protocols() {
    RoutingCore& c = *core_;
    // The whole function runs only when the node is a gateway or a passive-RIP host (spec 4.1).
    if (!c.setup.gateway && !c.setup.passive_rip) return;
    std::uint32_t protos = node_routing_protocol_mask(c.setup.ifaces, c.setup.bgp_configured_on_node);
    c.protocol_mask = protos;
    // RIPng shares RIP's module: if the RIPng bit is set the RIP bit is set too, and only RIP is
    // woken.
    if ((protos & rte_bit::ripng) != 0) protos |= rte_bit::rip;
    const int code = c.setup.import_table ? kCodeWakeImport : kCodeWakeOperate;
    const SimTime at = op_sim_time().value_or(SimTime{});
    // Highest bit first: IS-IS, EIGRP, BGP, OSPF, IGRP, RIP.
    for (std::uint32_t bit = rte_bit::highest_woken + 1; bit-- > 0;) {
        if ((protos & (1u << bit)) == 0) continue;
        const std::string name(rte_bit::name_of_bit(bit));
        auto handles = oms::oms_pr_process_discover(node_, name,
                                                    {{std::string(reg_attr::protocol), AttrValue{name}}});
        if (!handles || handles->size() != 1) {
            // BGP is configured on the node, not on an interface, so a missing process is normal
            // there; for every other protocol it is a configuration fault (spec 4.1).
            if (name != "bgp") {
                c.logs.push_back(LogEntry{LogKind::MissingRoutingProcess, LogCategory::ProtocolWarning,
                                          std::format("no single process registered for \"{}\"", name)});
            }
            continue;
        }
        const ObjId target = op_pro_mod_objid(handles->front()).value_or(kInvalidObjId);
        c.wakeups.push_back(RoutingCore::WakeUp{name, code, target});
        (void)op_intrpt_schedule_remote(at, code, target);
    }
}

void RteSupport::seed_routes() {
    RoutingCore& c = *core_;
    if (c.setup.gateway || c.setup.passive_rip) {
        (void)insert_connected_routes(c.table, c.setup.ifaces, c.setup.manet);
    }
    if (c.setup.gateway || c.setup.manet) parse_static_routes();
    if (c.setup.gateway) parse_default_networks();
    // The static table's record is published on IP's own registry record, which is how the
    // promotion path of spec 8.3.1 reaches the static install procedure (spec 11.4).
    (void)publish_static_routing_information(self(), node_, c.statics.make_route_info());
    c.table.set_route_info(routeproc_id(RouteProto::Static), c.statics.make_route_info());
}

void RteSupport::phase3_exit() {
    RoutingCore& c = *core_;
    seed_routes();
    // Our chosen initialisation order (spec 26.8, test 70): the connected, local, static and
    // default routes exist before any protocol is woken, so a protocol's first invocation
    // always sees a seeded table.
    wake_routing_protocols();
    if (c.setup.import_table) {
        // The import runs in the phase after the protocols were woken (spec 16.7).
        c.logs.push_back(LogEntry{LogKind::ForwardingTableFromFile, LogCategory::ConfigWarning,
                                  "the forwarding table was read from a file"});
    }
    if (c.setup.gateway) {
        // Called once per router after the whole table has been seeded (spec 4).
        c.whole_table_rounds = c.table.redistribute_whole_table();
    }
    start_export();
}

void RteSupport::start_export() {
    RoutingCore& c = *core_;
    if (!c.setup.gateway && !c.setup.manet) return;
    export_times_ = c.setup.export_times;
    std::sort(export_times_.begin(), export_times_.end());
    if (export_times_.empty() && !c.setup.export_at_end) return;
    export_open_ = true;
    if (!export_times_.empty()) {
        (void)op_intrpt_schedule_self(export_times_.front(), kCodeExport);
    }
}

void RteSupport::write_export(std::optional<double> at) {
    RoutingCore& c = *core_;
    c.exports.push_back(export_forwarding_table(c.table, Family::Ipv4, at, &c.setup.ifaces));
    if (c.table.family_active(Family::Ipv6)) {
        c.exports.push_back(
            export_forwarding_table(c.table, Family::Ipv6, at.value_or(op_sim_time_sec().value_or(0)),
                                    &c.setup.ifaces));
    }
}

void RteSupport::handle_observer(int code) {
    RoutingCore& c = *core_;
    // The connected and local routes of the failed interface and of every sub-interface on it
    // are deleted, which runs the ordinary withdrawal path (spec 5.5).
    const bool up = code == kCodeLinkRecover || code == kCodeNodeRecover;
    const auto strm = op_intrpt_strm();
    const std::int32_t index = strm ? *strm : c.pending_event_iface;
    if (code == kCodeNodeFail || code == kCodeNodeRecover) {
        for (std::size_t k = 0; k < c.setup.ifaces.size(); ++k) {
            iface_link_event(c.table, c.setup.ifaces, static_cast<std::int32_t>(k), up, c.setup.manet);
        }
        return;
    }
    iface_link_event(c.table, c.setup.ifaces, index, up, c.setup.manet);
}

void RteSupport::idle_enter() {}

void RteSupport::idle_exit() {
    const auto type = op_intrpt_type().value_or(IntrptType::Invalid);
    const int code = op_intrpt_code().value_or(0);
    if (type == IntrptType::EndSim) {
        if (export_open_ || core_->setup.export_at_end) write_export(std::nullopt);
        return;
    }
    if (code == kCodeExport) {
        write_export(op_sim_time_sec().value_or(0));
        if (!export_times_.empty()) export_times_.erase(export_times_.begin());
        if (!export_times_.empty()) {
            (void)op_intrpt_schedule_self(export_times_.front(), kCodeExport);
        } else {
            export_open_ = core_->setup.export_at_end;
        }
        return;
    }
    // The observer window is (-9010, -9000), exclusive (spec 5.5).
    if (code > -9010 && code < -9000) handle_observer(code);
}

// ---- the slot-based CPUs (spec 17) -----------------------------------------------------------

void slot_forward(packet::Packet pk, std::size_t slot_index, DistribShared& shared) {
    if (slot_index >= shared.slot_handles.size()) return;
    const ProHandle target = shared.slot_handles[slot_index];
    if (shared.setup.backplane_rate < 0) {
        // `Not Used`: the hand-off is free AND synchronous -- a direct invocation inside the
        // same event, which is an observable difference in event ordering, not only in delay.
        (void)op_pro_invoke(target, &pk);
        return;
    }
    const double bits = static_cast<double>(op_pk_total_size_get(pk).value_or(0));
    const double delay = bits / shared.setup.backplane_rate;
    auto ici = op_ici_create(fmt_name::rte_slot);
    if (!ici) return;
    (void)op_ici_attr_set(*ici, ici_attr::slot_packet,
                          packet::Value{std::make_shared<const packet::Packet>(std::move(pk))});
    (void)op_ici_install(*ici);
    const SimTime now = op_sim_time().value_or(SimTime{});
    (void)op_intrpt_schedule_process(target, now + SimTime::from_seconds(delay), kCodeSlotHandoff);
    (void)op_ici_install(std::nullopt);
}

const FsmDef& RteSlot::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "init";
        d.states = {
            {"init", true, "init_enter", "", "reads the slot index and the shared memory"},
            {"idle", false, "", "", "waits for a packet from the backplane or a line card"},
            {"arrival", true, "arrival_enter", "", "counts and consumes the packet"},
        };
        d.transitions = {
            {"init", "idle", "", "", "tr_0"},
            {"idle", "arrival", "arrival", "", "tr_1"},
            {"idle", "idle", "default", "", "tr_2"},
            {"arrival", "idle", "", "", "tr_3"},
        };
        d.doc = "one line-card CPU (sim/docs/spec-ip-routing-core.md 17.1, 17.5)";
        return d;
    }();
    return def;
}

void RteSlot::bind(Binder& b) {
    b.exec("init_enter", &RteSlot::init_enter);
    b.exec("arrival_enter", &RteSlot::arrival_enter);
    b.cond("arrival", &RteSlot::arrival);
}

void RteSlot::init_enter() {
    shared_ = static_cast<DistribShared*>(parmem());
    if (shared_ != nullptr) index_ = shared_->pending_slot;
}

bool RteSlot::arrival() const {
    if (invoke_mode() == InvokeMode::Direct) return true;
    return op_intrpt_code().value_or(0) == kCodeSlotHandoff;
}

void RteSlot::arrival_enter() {
    ++received_;
    if (shared_ != nullptr && index_ < shared_->slot_received.size()) {
        ++shared_->slot_received[index_];
        shared_->slot_last_arrival[index_] = op_sim_time().value_or(SimTime{});
    }
    // The packet travels either in the ICI of the backplane interrupt or as the argument memory
    // of the direct invocation; it is consumed here.
    if (auto ici = op_intrpt_ici(); ici && *ici != nullptr) {
        (void)op_ici_attr_get(**ici, ici_attr::slot_packet);
    }
}

const FsmDef& RteDistribCpu::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "init";
        d.states = {
            // Forced, so the begsim invocation creates the slot children and falls through into
            // `idle`, where every later interrupt is handled by the exit executive.
            {"init", true, "init_enter", "", "reads the slot information and creates one child per slot"},
            {"idle", false, "", "idle_exit", "the backplane CPU's operational state"},
        };
        d.transitions = {
            {"init", "idle", "", "", "tr_0"},
            {"idle", "idle", "", "", "tr_1"},
        };
        d.attributes = {
            {"Processing Scheme", AttrValue{std::string("Slot Based Processing")}, "", "", {}},
            {"Backplane Transfer Rate", AttrValue{static_cast<double>(kBackplaneNotUsed)}, "bits/second",
             "Not Used = -1", {{"Not Used", kBackplaneNotUsed}}},
        };
        d.intrpts.begsim = true;
        d.doc = "the backplane CPU (sim/docs/spec-ip-routing-core.md 17.1, 17.2, 17.5)";
        return d;
    }();
    return def;
}

RteSupport::~RteSupport() {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    if (const auto it = cores().find(module_); it != cores().end() && it->second == core_.get()) cores().erase(it);
}

RteDistribCpu::~RteDistribCpu() {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    for (auto it = distribs().begin(); it != distribs().end();) {
        it = it->second == shared_ ? distribs().erase(it) : std::next(it);
    }
}

void RteDistribCpu::bind(Binder& b) {
    b.exec("init_enter", &RteDistribCpu::init_enter);
    b.exec("idle_exit", &RteDistribCpu::idle_exit);
}

void RteDistribCpu::init_enter() {
    const ObjId self_module = op_id_self().value_or(kInvalidObjId);
    {
        const std::lock_guard<std::mutex> lock(setup_mutex());
        const auto it = distrib_setups().find(self_module);
        auto shared = std::make_unique<DistribShared>();
        if (it != distrib_setups().end()) shared->setup = it->second;
        shared->setup.backplane_rate =
            read_dbl_attr(self_module, "Backplane Transfer Rate", shared->setup.backplane_rate);
        owned_ = std::move(shared);
        shared_ = owned_.get();
        distribs()[self_module] = shared_;
    }
    (void)op_pro_modmem_install(shared_);
    shared_->cpu = self();
    shared_->slot_received.assign(shared_->setup.slots.size(), 0);
    shared_->slot_last_arrival.assign(shared_->setup.slots.size(), SimTime{});
    // One `ip_rte_slot` child per slot with at least one connected interface (spec 17.1).
    for (std::size_t k = 0; k < shared_->setup.slots.size(); ++k) {
        shared_->pending_slot = k;
        if (auto h = op_pro_create(RteSlot::kModelName, shared_)) {
            (void)op_pro_tag_set(*h, std::format("slot {}", shared_->setup.slots[k].slot));
            shared_->slot_handles.push_back(*h);
            (void)op_pro_invoke(*h, nullptr);
        }
    }
    shared_->pending_slot = 0;
}

void RteDistribCpu::idle_exit() {
    // A packet arriving from a line card is handed to the slot that serves that stream, which is
    // where the backplane delay of spec 17.5 is applied.
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Stream) return;
    const auto strm = op_intrpt_strm();
    if (!strm) return;
    auto pk = op_pk_get(*strm);
    if (!pk) return;
    const auto index = static_cast<std::size_t>(*strm);
    const std::size_t slot =
        index < shared_->setup.stream_slot.size() ? shared_->setup.stream_slot[index] : index;
    slot_forward(std::move(*pk), slot, *shared_);
}

void register_models(ProcessModelRegistry& reg) {
    (void)reg.add<RteSupport>(std::string(RteSupport::kModelName));
    (void)reg.add<RteDistribCpu>(std::string(RteDistribCpu::kModelName));
    (void)reg.add<RteSlot>(std::string(RteSlot::kModelName));
}

}  // namespace netlab::rtesupport
