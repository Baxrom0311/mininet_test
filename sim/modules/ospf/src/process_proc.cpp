// `ospf_process`: one child per OSPF process tag -- the start sequence, the receive dispatch,
// the redistribution cache, failure/recovery and the routing-table calculation
// (spec-ospf.md sections 4, 4.1, 10.7).
#include <utility>

#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

const FsmDef& OspfProcessModel::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "Init";
        d.states = {
            {"Init", false, "init_enter", "", "waits for the start interrupt; caches redistributions"},
            {"Idle", false, "", "", "the running OSPF process"},
        };
        d.transitions = {
            {"Init", "Idle", "OSPF_START", "start", "tr_start"},
            {"Init", "Init", "EXT_ROUTE", "store_intrpt_info", "tr_cache"},
            {"Init", "Init", "default", "", "tr_init_stay"},
            {"Idle", "Idle", "EXT_ROUTE", "ext_route", "tr_ext"},
            {"Idle", "Idle", "MESSAGE_RECEIVED", "message_received", "tr_msg"},
            {"Idle", "Idle", "FAILURE_OR_RECOVERY", "failure_recovery", "tr_fail"},
            {"Idle", "Idle", "ROUTING_TABLE_CALC", "routing_table_calc", "tr_spf"},
            {"Idle", "Idle", "default", "", "tr_idle_stay"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"OspfRouter* router_",
                        "OspfModuleData* md_",
                        "std::vector<CachedRedist> cache_"};
        d.doc = "One OSPF process (one AS): the router, its areas and the five message handlers.";
        return d;
    }();
    return def;
}

void OspfProcessModel::bind(Binder& b) {
    b.exec("init_enter", &OspfProcessModel::init_enter);
    b.exec("start", &OspfProcessModel::start_process);
    b.exec("store_intrpt_info", &OspfProcessModel::store_intrpt_info);
    b.exec("ext_route", &OspfProcessModel::ext_route);
    b.exec("message_received", &OspfProcessModel::message_received_action);
    b.exec("failure_recovery", &OspfProcessModel::failure_recovery);
    b.exec("routing_table_calc", &OspfProcessModel::routing_table_calc_action);
    b.cond("OSPF_START", &OspfProcessModel::ospf_start);
    b.cond("EXT_ROUTE", &OspfProcessModel::ext_route_cond);
    b.cond("MESSAGE_RECEIVED", &OspfProcessModel::message_received);
    b.cond("FAILURE_OR_RECOVERY", &OspfProcessModel::failure_or_recovery);
    b.cond("ROUTING_TABLE_CALC", &OspfProcessModel::routing_table_calc_cond);
}

// ---- conditions (spec 4) ----------------------------------------------------------------------
bool OspfProcessModel::ospf_start() const { return op_intrpt_code().value_or(0) == kStartCode; }

bool OspfProcessModel::ext_route_cond() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Process &&
           op_intrpt_code().value_or(0) == ip::kCodeRedistribute;
}

bool OspfProcessModel::message_received() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Stream;
}

bool OspfProcessModel::failure_or_recovery() const {
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    return t == IntrptType::Fail || t == IntrptType::Recover;
}

bool OspfProcessModel::routing_table_calc_cond() const {
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    return (t == IntrptType::Self || t == IntrptType::Process) && op_intrpt_code().value_or(0) == kSpfCalcCode;
}

// ---- executives -------------------------------------------------------------------------------
void OspfProcessModel::init_enter() {
    router_ = static_cast<OspfRouter*>(op_pro_parmem_access().value_or(nullptr));
    if (router_ != nullptr) md_ = router_->module_data;
}

void OspfProcessModel::store_intrpt_info() {
    // Spec 4: a redistribution that arrives before the process starts is cached, not dropped.
    ip::RedistInfo* p = ip::RouteApi::redist_info_of_current_interrupt();
    if (p == nullptr) return;
    CachedRedist c;
    c.prefix = p->rte_table_entry.prefix;
    c.metric = 20;
    c.withdraw = p->redist_type == ip::RedistAction::Withdraw;
    cache_.push_back(c);
    ip::Fib::redist_info_destroy(p);
}

void OspfProcessModel::start_process() {
    if (router_ == nullptr || md_ == nullptr) return;
    OspfRouter& router = *router_;
    OspfModuleData& md = *md_;
    if (router.started) return;  // a second start interrupt is ignored
    router.started = true;
    router.ospf_active = true;
    if (ospf_tracing(md, trace_tag::start)) {
        ospf_trace(md, trace_tag::start, msg::ospf_starting());
    }

    // The configured `External Route Information` rows are read with the rest of the attribute
    // tree, before any interface exists: they only fill the AS-external lists and set the ASBR
    // option bit, which is what puts the E bit into the first router-LSA (spec 10.7).
    external_routes_originate(router);

    const ip::IfaceTable* ifaces = md.ip.attached() ? &md.ip.interfaces() : nullptr;
    // The loopback interfaces of each area (spec 12.2), used by the router-LSA.
    for (const LoopbackConfig& lc : md.setup.loopbacks) {
        OspfArea* area = router.find_area(lc.area);
        if (area == nullptr) {
            ospf_config_warn(md, "ospfnl_loopback_intf_area_not_found",
                             msg::loopback_area_not_found(lc.name, lc.area.to_string()));
            continue;
        }
        if (ifaces == nullptr || !ifaces->valid(lc.iface_index)) continue;
        auto intf = std::make_unique<OspfInterface>();
        intf->router = &router;
        intf->parent_area = area;
        intf->interface_num = lc.iface_index;
        const ip::Iface& f = ifaces->at(lc.iface_index);
        intf->interface_address = f.primary.addr;
        intf->interface_mask = Ipv4Address{f.primary.prefix.length() == 0
                                              ? 0u
                                              : static_cast<std::uint32_t>(
                                                    0xFFFFFFFFull << (32u - f.primary.prefix.length()))};
        intf->cost = 1;
        OspfInterface* raw = intf.get();
        router.interfaces.push_back(std::move(intf));
        area->loopbacks.push_back(raw);
    }

    // The physical interfaces (spec 12.4). A row whose `Process Tag(s)` names another process is
    // skipped; only the first tag is used when several are configured.
    for (const InterfaceConfig& ic : md.setup.interfaces) {
        if (!ic.enabled) continue;
        OspfArea* area = router.find_area(ic.area);
        if (area == nullptr) {
            ospf_config_warn(md, "ospfnl_intf_area_id_invalid", msg::intf_area_id_invalid(ic.name));
            continue;
        }
        if (ifaces == nullptr || !ifaces->valid(ic.iface_index)) {
            ospf_config_warn(md, "ospf_intf_table_attr_log_write", msg::intf_table_rows_missing());
            continue;
        }
        auto intf = std::make_unique<OspfInterface>();
        intf->router = &router;
        intf->parent_area = area;
        intf->cfg = ic;
        if (ic.type == InterfaceType::Manet && router.ospf_version == 2) {
            // Spec 12.4: a MANET interface under a v2 process is rewritten to point-to-point.
            intf->cfg.type = InterfaceType::PtToPt;
            ospf_config_warn(md, "ospf_manet_with_v2_log_write",
                             msg::manet_with_v2(router.router_id.to_string(), ic.name));
        }
        OspfInterface* raw = intf.get();
        router.interfaces.push_back(std::move(intf));
        area->interfaces.push_back(raw);
        const ip::Iface& f = ifaces->at(ic.iface_index);
        (void)interface_process_create(*raw, &f, router.cfg.reference_bandwidth);
    }

    // The virtual links (spec 10.8): a virtual interface per configured row, on the backbone's
    // interface list, created in Down.
    for (std::size_t row = 0; row < router.cfg.virtual_links.size(); ++row) {
        const VirtualLinkConfig& vc = router.cfg.virtual_links[row];
        OspfArea* transit = router.find_area(vc.transit_area);
        OspfArea* backbone = router.backbone_area;
        if (transit == nullptr || backbone == nullptr || transit == backbone) {
            ospf_config_warn(md, "ospfnl_virtual_link_config_error",
                             msg::virtual_link_config_error("the transit area is unknown or the backbone",
                                                            row));
            continue;
        }
        auto vl = std::make_unique<VirtualLink>();
        vl->neighbor_router_id = vc.neighbor_router_id;
        vl->transit_area_id = vc.transit_area;
        vl->transit_area = transit;
        vl->cfg = vc;
        auto intf = std::make_unique<OspfInterface>();
        intf->router = &router;
        intf->parent_area = backbone;
        intf->interface_type = InterfaceType::VirtualLink;
        intf->hello_interval = vc.hello_interval;
        intf->router_dead_interval = vc.router_dead_interval;
        intf->retransmit_interval = vc.retransmit_interval;
        intf->interface_num = -1;
        intf->mtu = 1500;
        intf->vlink = vl.get();
        vl->virtual_intf = intf.get();
        OspfInterface* raw_intf = intf.get();
        VirtualLink* raw_vl = vl.get();
        router.interfaces.push_back(std::move(intf));
        router.vlinks.push_back(std::move(vl));
        backbone->interfaces.push_back(raw_intf);
        transit->virtual_links.push_back(raw_vl);
        (void)interface_process_create(*raw_intf, nullptr, router.cfg.reference_bandwidth);
    }

    // Register with IP: the route-installation interface and the failure/recovery observer.
    if (md.ip.attached()) {
        std::vector<ip::RouteProto> sources;
        for (const RedistributionConfig::Source& s : router.cfg.redistribution.sources) {
            sources.push_back(static_cast<ip::RouteProto>(s.proto_code));
        }
        (void)md.ip.register_routing_process(ip::RouteProto::Ospf, router.tag, sources);
        md.ip.subscribe_events(md.module);
    }

    // Spec 4 / 10.7: `ospf_start_processing` does exactly four things, in this order. The order
    // matters because it fixes the order in which this router's LSAs are created and therefore
    // every sequence number that follows.

    // 1. In periodic style the process drives the calculation itself (spec 9.6). A process with
    //    no area arms nothing.
    if (router.spf_calc_delay == -1 && !router.areas.empty()) {
        const double at = op_sim_time_sec().value_or(0.0) + router.spf_hold_time;
        (void)op_intrpt_schedule_self(at, kSpfCalcCode);
        router.table.next_sched_time = SimTime::from_seconds(at);
    }

    // 2. Bring every interface up.
    for (const auto& intf : router.interfaces) {
        if (intf->is_virtual()) continue;
        if (intf->parent_area == nullptr) continue;
        if (intf->proc_handle.valid()) interface_invoke(*intf, InterfaceEvent::IntfUp);
    }

    // 3. Replay the redistributions that arrived before `Start Time`.
    for (const CachedRedist& c : cache_) {
        redistributed_route(router, c.prefix, c.metric, c.type, c.withdraw);
    }
    cache_.clear();

    // 4. And only now the default route, which really does originate and flood a type-5 LSA.
    default_route_lsa_originate(router);
}

void OspfProcessModel::ext_route() {
    if (router_ == nullptr) return;
    ip::RedistInfo* p = ip::RouteApi::redist_info_of_current_interrupt();
    if (p == nullptr) return;
    const int metric = router_->cfg.redistribution.default_metric.value_or(20);
    ExternalMetricType type = ExternalMetricType::Type2;
    for (const RedistributionConfig::Source& s : router_->cfg.redistribution.sources) {
        if (static_cast<ip::RouteProto>(s.proto_code) == p->rte_table_entry.proto) type = s.metric_type;
    }
    redistributed_route(*router_, p->rte_table_entry.prefix, metric, type, p->redist_type == ip::RedistAction::Withdraw);
    ip::Fib::redist_info_destroy(p);
}

void OspfProcessModel::message_received_action() {
    if (router_ == nullptr || md_ == nullptr) return;
    auto pk = op_pk_get(kOspfInStrm);
    if (!pk) return;
    OspfModuleData& md = *md_;
    ++md.packets_received;
    account_received(md.stats, pk->size_bits());
    const auto type = packet_type(*pk);
    if (!type) {
        (void)op_pk_destroy(*pk);
        return;
    }
    const Ipv4Address rcv = md.pending_rcv_intf;
    const Ipv4Address src = md.pending_src;
    const bool is_mcast = md.pending_dest.is_multicast();
    switch (*type) {
        case MsgType::Hello: hello_message_rcvd(*router_, *pk, rcv, src); break;
        case MsgType::DbaseDesc: dbase_desc_message_rcvd(*router_, *pk, rcv, src); break;
        case MsgType::LsRequest: link_state_request_message_rcvd(*router_, *pk, rcv, src); break;
        case MsgType::LsUpdate: link_state_update_message_rcvd(*router_, *pk, rcv, src, is_mcast); break;
        case MsgType::LsAck: link_state_ack_message_rcvd(*router_, *pk, rcv, src); break;
    }
    (void)op_pk_destroy(*pk);
}

void OspfProcessModel::failure_recovery() {
    if (router_ == nullptr) return;
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    const bool up = t == IntrptType::Recover;
    router_->ospf_active = up;
    for (const auto& intf : router_->interfaces) {
        if (intf->is_virtual() || !intf->proc_handle.valid()) continue;
        interface_invoke(*intf, up ? InterfaceEvent::IntfUp : InterfaceEvent::IntfDown);
    }
}

void OspfProcessModel::routing_table_calc_action() {
    if (router_ == nullptr) return;
    routing_table_calc(*router_);
}

}  // namespace netlab::ospf
