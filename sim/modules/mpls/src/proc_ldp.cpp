// The five LDP process models (spec-mpls.md sections 7 to 11): the manager, the discovery child,
// the session child, the per-LSP child and the topology-driven child.
#include <algorithm>
#include <format>

#include "netlab/ip/routing_api.hpp"
#include "netlab/mpls/attributes.hpp"
#include "netlab/mpls/log.hpp"
#include "netlab/mpls/processes.hpp"

namespace netlab::mpls {

std::vector<std::pair<std::string, double>> decode_dynamic_lsps(std::string_view encoded);

using namespace netlab::process::kp;

namespace {

// Sends a PDU on the link of `iface`. The reference children send to TPAL, which picks the UDP
// or TCP connection; the adjacency's interface is what picks it here.
bool send_on_iface(const LdpShared& s, std::int32_t iface, packet::Packet pk) {
    const LdpLink* link = s.link_of_iface(iface);
    if (link == nullptr || link->out_strm < 0) {
        (void)op_pk_destroy(pk);
        return false;
    }
    return op_pk_send(std::move(pk), link->out_strm).has_value();
}

}  // namespace

// ==============================================================================================
// mpls_ldp_mgr
// ==============================================================================================
const process::FsmDef& MplsLdpMgr::fsm() const {
    static const process::FsmDef def = [] {
        process::FsmDef d;
        d.model = std::string(model::mpls_ldp_mgr);
        d.initial = "init";
        // Spec 18.4 `LDP Parameters`.
        d.attributes = attr::ldp_attribute_defs();
        d.states = {
            {"init", true, "init", "", "initialise state variables"},
            {"init1", false, "init1", "", "six lower-layer-init interrupts, then the registry record"},
            {"init2", false, "init2", "init2_exit", "open the service, discovery and the children"},
            {"wait", false, "", "wait", "the dispatcher"},
        };
        d.transitions = {
            {"init", "init1", "default", "", "tr_0"},
            {"init1", "init2", "INIT_COMPLETE", "", "tr_1"},
            {"init1", "init1", "default", "", "tr_2"},
            {"init2", "wait", "MPLS_MGR_COMPLETE", "", "tr_3"},
            {"init2", "init2", "default", "", "tr_4"},
            {"wait", "wait", "OPEN_IND", "OPEN_PASSIVE", "tr_5"},
            {"wait", "wait", "SIM_END", "END_PROCESS", "tr_6"},
            {"wait", "wait", "FAIL_REC", "CHECK_SOURCE", "tr_7"},
            {"wait", "wait", "default", "", "tr_8"},
        };
        d.intrpts.begsim = true;
        d.intrpts.endsim = true;
        d.intrpts.failure = process::FailMode::NetworkWide;
        d.intrpts.recovery = process::FailMode::NetworkWide;
        d.doc = "LDP and CR-LDP manager: discovery, sessions, per-LSP children and topology LDP.";
        return d;
    }();
    return def;
}

void MplsLdpMgr::bind(process::Binder& b) {
    b.exec("init", &MplsLdpMgr::init_enter);
    b.exec("init1", &MplsLdpMgr::init1_enter);
    b.exec("init2", &MplsLdpMgr::init2_enter);
    b.exec("init2_exit", &MplsLdpMgr::init2_exit);
    b.exec("wait", &MplsLdpMgr::wait_exit);
    b.cond("INIT_COMPLETE", &MplsLdpMgr::cond_init_complete);
    b.cond("MPLS_MGR_COMPLETE", &MplsLdpMgr::cond_mpls_mgr_complete);
    b.cond("OPEN_IND", &MplsLdpMgr::cond_open_ind);
    b.cond("SIM_END", &MplsLdpMgr::cond_sim_end);
    b.cond("FAIL_REC", &MplsLdpMgr::cond_fail_rec);
    b.exec("OPEN_PASSIVE", &MplsLdpMgr::act_open_passive);
    b.exec("END_PROCESS", &MplsLdpMgr::act_end_process);
    b.exec("CHECK_SOURCE", &MplsLdpMgr::act_check_source);
}

void MplsLdpMgr::init_enter() {
    setup_ = setup_of(module().objid());
    // Spec 18: this module's own attribute interface, read over its own copy of the setup.
    if (setup_ != nullptr) attr::apply_attribute_overrides(module().objid(), *setup_);
    shared_ = std::make_unique<LdpShared>();
    shared_->module = module().objid();
    shared_->setup = setup_;
    if (setup_ != nullptr) {
        shared_->nd = setup_->data;
        discovery_ = setup_->discovery;
        session_ = setup_->session;
    }
    shared_->node_name = module().network().object(module().node()).name;
    shared_->pdu_fmt = module().network().formats().find(kLdpPduFormat);
    // The children reach this through their parent memory, and anything outside the node reaches
    // it through the manager process itself: there is deliberately no process-wide registry of
    // it, because a global container written at begsim is written by every partition at once.
    (void)op_pro_modmem_install(shared_.get());
}

void MplsLdpMgr::init1_enter() {
    if (lower_layer_inits_ < MPLSC_LOWER_LAYER_INIT_INTRPT_COUNT) {
        // The reference call is `op_intrpt_schedule_self (0.0, ...)`, an absolute time, which
        // only works because all of this happens at time 0.
        auto ev = op_intrpt_schedule_self(SimTime{}, MPLSC_LOWER_LAYER_INIT_WAIT);
        if (!ev) {
            (void)op_sim_error(process::SimErrorKind::Recover, "LDP could not schedule its lower-layer init");
            return;
        }
        ++lower_layer_inits_;
        return;
    }
    // The activation after the sixth: register in the process registry, once.
    if (!registered_) {
        (void)process::oms::oms_pr_process_register(module().node(), module().objid(), self(), "ldp");
        (void)process::oms::oms_pr_attr_set(self(), "protocol", std::string("ldp"));
        registered_ = true;
    }
    // Failure and recovery interrupts are disabled until init2 has run.
    (void)op_intrpt_disable(OPC_INTRPT_FAIL, -1);
    (void)op_intrpt_disable(OPC_INTRPT_RECOVER, -1);
}

void MplsLdpMgr::init2_enter() {
    if (init2_done_) return;
    if (shared_ == nullptr || shared_->nd == nullptr || setup_ == nullptr) return;
    // Fast reroute with CR-LDP protects nothing, and the model says so with a log message rather
    // than refusing the configuration.
    if (shared_->nd->node_frr_status != FRR_STATUS_DISABLED &&
        setup_->lsp_signaling_protocol == MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP) {
        MplsLog warn;
        warn.open(kMplsConfigLog, setup_->mpls_config_log_limit);
        (void)notify_fast_reroute_with_ldp(warn);
    }
    const bool ingress_ler =
        shared_->nd->paths != nullptr && shared_->nd->paths->count_starting_at(shared_->node_name) > 0;
    // If the node is not an ingress LER, or the protocol is not CR-LDP, the manager wakes itself;
    // otherwise it waits for the remote interrupt from `mpls_mgr`.
    if (!ingress_ler || setup_->lsp_signaling_protocol != MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP) {
        (void)op_intrpt_schedule_self(module().now(), MPLSC_SELF_INIT2_START);
    }
}

void MplsLdpMgr::init2_exit() {
    if (!cond_mpls_mgr_complete()) return;
    if (init2_done_ || shared_ == nullptr || setup_ == nullptr) return;
    init2_done_ = true;

    // 1. State the manager owns (spec 7.4).
    shared_->local_lsp_id = 0;
    shared_->lsp_id_counter = 0;
    shared_->node_fail_status = false;
    clamp_session_config(session_);
    clamp_discovery_config(discovery_);

    // 2. A remote interrupt from `mpls_mgr` carries the dynamic LSPs that start at this node.
    const process::Interrupt& in = intrpt();
    if (in.type == process::IntrptType::Remote && in.ici.has_value()) {
        if (auto encoded = op_ici_attr_get_str(*in.ici, "dynamic_lsps")) {
            for (const auto& [name, weight] : decode_dynamic_lsps(*encoded)) {
                // Into this node's own runtime record, not back into the shared path object.
                if (shared_->nd == nullptr || shared_->nd->paths == nullptr) continue;
                if (const PathObject* p = shared_->nd->paths->by_name(name)) {
                    LspRuntime& rt = shared_->nd->lsp_rt(p->objid);
                    rt.weight = weight;
                    rt.has_weight = true;
                }
            }
        }
        start_lsps();
    }

    // 3. The LDP service: the reference manager registers it with TPAL twice, once for "udp"
    //    (discovery) and once for "tcp" (sessions), both on port 646.
    // 4. Discovery initialisation.
    discovery_init();
    // 5. One spare passive session manager with a null local and remote identifier.
    (void)session_start(SessionRole::LDP_Session_Passive, nullptr, nullptr, kNoOutgoingInterface);
    // 6. The topology child, when topology LDP is enabled and at least one interface has LDP on.
    if (shared_->nd != nullptr && shared_->nd->ldp_topo_enabled && shared_->nd->any_ldp_iface()) {
        ldp_topo_start();
    }
    // 7. Failure and recovery interrupts are enabled again.
    (void)op_intrpt_enable(OPC_INTRPT_FAIL, -1);
    (void)op_intrpt_enable(OPC_INTRPT_RECOVER, -1);
}

bool MplsLdpMgr::cond_init_complete() {
    const process::Interrupt& in = intrpt();
    return in.type == process::IntrptType::Remote && in.code == MplsC_LDP_Invoke_Intrpt;
}

bool MplsLdpMgr::cond_mpls_mgr_complete() {
    const process::Interrupt& in = intrpt();
    if (in.type == process::IntrptType::Remote && in.code == MplsC_Ingress_Ler_Intrpt) return true;
    return in.type == process::IntrptType::Self && in.code == MPLSC_SELF_INIT2_START;
}

bool MplsLdpMgr::cond_open_ind() { return false; }  // TPAL open indications have no analogue yet

bool MplsLdpMgr::cond_sim_end() { return intrpt().type == process::IntrptType::EndSim; }

bool MplsLdpMgr::cond_fail_rec() {
    const process::Interrupt& in = intrpt();
    return in.type == process::IntrptType::Fail || in.type == process::IntrptType::Recover;
}

void MplsLdpMgr::act_open_passive() {
    // The listener is re-armed so that there is always exactly one spare passive session manager.
    (void)session_start(SessionRole::LDP_Session_Passive, nullptr, nullptr, kNoOutgoingInterface);
}

void MplsLdpMgr::act_end_process() {}

void MplsLdpMgr::act_check_source() {
    if (shared_ == nullptr) return;
    shared_->node_fail_status = intrpt().type == process::IntrptType::Fail;
}

void MplsLdpMgr::wait_exit() {
    const process::Interrupt& in = intrpt();
    switch (in.type) {
        case process::IntrptType::Stream:
            incoming_packet_process();
            break;
        case process::IntrptType::Self:
            // The hello and keepalive hold timers both land here, and both tear the adjacency
            // down (spec 17, `mpls_ldp_mgr_timer_expires`).
            if (in.code == MPLSC_LDP_SESSION_ESTABLISHED || in.code == MplsC_Keepalive_Expire) timer_expires();
            break;
        default:
            break;
    }
}

void MplsLdpMgr::timer_expires() {
    if (shared_ == nullptr) return;
    const process::Evhandle current = module().current_evhandle();
    for (HelloAdjacency& adj : shared_->adjacencies.all()) {
        const bool mine = op_ev_equal(adj.hello_timer, current) || op_ev_equal(adj.keepalive_timer, current);
        if (!mine) continue;
        // Our port marks the adjacency down and destroys its session manager. The reference model
        // also removes it from the five key spaces; ours keeps the record so that a later hello
        // from the same peer refreshes it rather than building a second one (see the open items
        // in sim/docs/mpls.md).
        adj.session_up = false;
        if (op_pro_valid(adj.session_mgr_prohandle)) {
            LdpSessionInfo destroy;
            destroy.shared = shared_.get();
            destroy.command = LdpMgrCommand::MplsC_LDP_Mgr_Internal_Destroy;
            (void)op_pro_invoke(adj.session_mgr_prohandle, &destroy);
            adj.session_mgr_prohandle = {};
        }
        ++shared_->adjacencies_torn_down;
        return;
    }
}

void MplsLdpMgr::discovery_init() {
    if (shared_ == nullptr || setup_ == nullptr || shared_->nd == nullptr) return;
    // Nothing at all happens when MPLS is disabled on the node.
    if (!setup_->mpls_status) return;

    std::vector<std::int32_t> ifaces;
    for (const LdpLink& l : setup_->ldp_links) {
        if (shared_->nd->ldp_enabled_on(l.iface)) ifaces.push_back(l.iface);
    }
    if (setup_->ldp_discovery_start_time < 0) return;  // negative means "do not start at all"

    if (discovery_.link_hellos) {
        LdpDiscoveryInfo info;
        info.shared = shared_.get();
        info.interval_time = discovery_.link_hello_interval;
        info.hold_time = discovery_.link_hello_hold_time;
        info.start_time = setup_->ldp_discovery_start_time;
        info.end_time = setup_->ldp_discovery_end_time;
        info.hello_mode = MplsC_LDP_No_Targeted_Hellos;
        info.ifaces = ifaces;
        auto h = op_pro_create(model::mpls_discovery_mgr, shared_.get());
        if (h) {
            ++shared_->discovery_children;
            (void)op_pro_invoke(*h, &info);
        }
    }
    // One child per configured targeted-hello row. With the shipped 14.5 configuration the
    // attribute is an Enabled/Disabled toggle with no rows, so this loop finds none (spec 18.4,
    // open item 26.2).
    for (const DiscoveryConfig::Targeted& t : discovery_.targets) {
        LdpDiscoveryInfo info;
        info.shared = shared_.get();
        info.interval_time = discovery_.link_hello_interval;
        info.hold_time = discovery_.link_hello_hold_time;
        info.start_time = setup_->ldp_discovery_start_time;
        info.end_time = setup_->ldp_discovery_end_time;
        info.hello_mode = t.hello_mode;
        info.remote_name = t.target_lsr_name;
        if (const LdpLink* l = shared_->link_of_peer(t.target_lsr_name)) info.ifaces = {l->iface};
        auto h = op_pro_create(model::mpls_discovery_mgr, shared_.get());
        if (h) {
            ++shared_->discovery_children;
            ++shared_->targeted_children;
            (void)op_pro_invoke(*h, &info);
        }
    }
}

void MplsLdpMgr::start_lsps() {
    if (shared_ == nullptr || shared_->nd == nullptr || shared_->nd->paths == nullptr) return;
    for (PathObject& p : shared_->nd->paths->all()) {
        if (!p.starts_at(shared_->node_name)) continue;
        if (!MPLS_IS_DYNAMIC_LSP(p.attrs.lsp_type)) continue;
        // Each LSP is signalled at its own start time, which defaults to the scenario's
        // `LSP Start Time`; by then LDP discovery has had time to build the adjacencies the
        // label request needs (spec 7.4, 17).
        double start = p.attrs.start_time;
        if (start <= 0 && setup_ != nullptr) start = setup_->lsp_start_time;
        const SimTime at = std::max(module().now(), SimTime::from_seconds(start));
        const process::ObjId objid = p.objid;
        (void)op_intrpt_schedule_call(at, MPLSC_LDP_START_LSPS, [this, objid](void*) { start_lsp(objid); },
                                      nullptr);
    }
}

void MplsLdpMgr::start_lsp(process::ObjId lsp_objid) {
    if (shared_ == nullptr || shared_->nd == nullptr || shared_->nd->paths == nullptr) return;
    PathObject* path = shared_->nd->paths->by_objid(lsp_objid);
    if (path == nullptr) return;
    {
        PathObject& p = *path;
        LspManagerInfo info;
        info.shared = shared_.get();
        info.lsp_id.router_name = shared_->node_name;
        info.lsp_id.lsp_id = shared_->local_lsp_id++;
        info.lsp_id.lsp_name = p.lsp_name;
        info.lsp_id.lsp_objid = p.objid;
        info.ldp_request = MPLSC_NON_EGRESS_ROUTER_REQUEST;
        info.weight = shared_->nd->lsp_weight(p.objid, p.attrs.weight);
        info.end_time = p.attrs.end_time;
        info.bandwidth = p.attrs.constraints.bandwidth;
        info.command = LdpMgrCommand::MplsC_LDP_Mgr_Internal_Init;
        // The explicit route: every configured hop after this node.
        const std::vector<StaticHopInfo>& hops =
            p.routes.empty()
                ? p.hops
                : p.routes[std::min(shared_->nd->lsp_next_rte(p.objid, p.attrs.next_attempt_rte),
                                    p.routes.size() - 1)]
                      .path_details;
        bool past_self = false;
        for (const StaticHopInfo& h : hops) {
            if (!past_self) {
                if (h.node_name == shared_->node_name) past_self = true;
                continue;
            }
            TlvErHop er;
            er.L = h.hop_type;
            er.hop_address = h.node_name;
            er.hop_ip_address = h.hop_ip_address;
            er.link_name = h.link_name;
            info.explicit_route.routes.push_back(std::move(er));
        }
        for (const FecInfo& f : p.binding.bound_fecs) info.advertised_fecs.push_back(f.fec_name);
        LspInfo rec;
        rec.lsp_id = info.lsp_id;
        rec.request_type = info.ldp_request;
        rec.weight = info.weight;
        rec.end_time = info.end_time;
        rec.er = info.explicit_route;
        auto h = op_pro_create(model::mpls_lsp_mgr, shared_.get());
        if (!h) return;
        rec.lsp_mgr_prohandle = *h;
        shared_->lsps[info.lsp_id.key()] = rec;
        ++shared_->lsp_children;
        (void)op_pro_invoke(*h, &info);
    }
}

void MplsLdpMgr::incoming_packet_process() {
    if (shared_ == nullptr) return;
    const int instrm = intrpt().strm;
    auto pk = op_pk_get(instrm);
    if (!pk) return;
    const LdpLink* link = shared_->link_of_instrm(instrm);
    const std::int32_t iface = link != nullptr ? link->iface : kNoOutgoingInterface;
    auto type = ldp_message_type(*pk);
    if (!type) {
        (void)op_pk_destroy(*pk);
        return;
    }
    shared_->count_received(*type);
    const bool cr_ldp = ldp_packet_is_cr_ldp(*pk);
    switch (*type) {
        case LdpMessageType::MplsC_Ldp_Hello:
            hello_packet_process(*pk, iface);
            break;
        case LdpMessageType::MplsC_Ldp_Initialization: {
            auto id = ldp_identifier_get(*pk);
            HelloAdjacency* adj = id ? shared_->adjacencies.find_by_ldp_id(*id) : nullptr;
            process::ProHandle target =
                adj != nullptr && adj->session_mgr_prohandle.valid() ? adj->session_mgr_prohandle : passive_session_;
            if (!op_pro_valid(target)) {
                (void)op_pk_destroy(*pk);
                break;
            }
            LdpSessionInfo info;
            info.shared = shared_.get();
            info.command = LdpMgrCommand::MplsC_LDP_Mgr_Incoming_Packet;
            info.iface = iface;
            info.incoming = &*pk;
            (void)op_pro_invoke(target, &info);
            if (pk->valid()) (void)op_pk_destroy(*pk);
            break;
        }
        case LdpMessageType::MplsC_Ldp_KeepAlive: {
            keepalive_packet_process(*pk);
            auto id = ldp_identifier_get(*pk);
            HelloAdjacency* adj = id ? shared_->adjacencies.find_by_ldp_id(*id) : nullptr;
            if (adj == nullptr || !op_pro_valid(adj->session_mgr_prohandle)) {
                (void)op_pk_destroy(*pk);
                break;
            }
            LdpSessionInfo info;
            info.shared = shared_.get();
            info.command = LdpMgrCommand::MplsC_LDP_Mgr_Incoming_Packet;
            info.iface = iface;
            info.incoming = &*pk;
            (void)op_pro_invoke(adj->session_mgr_prohandle, &info);
            if (pk->valid()) (void)op_pk_destroy(*pk);
            break;
        }
        case LdpMessageType::MplsC_Ldp_Label_Request:
            if (cr_ldp) {
                label_request_packet_process(*pk, iface);
            } else {
                relay_to_topo(LdpTopoEvent::MplsC_LDP_Topo_Ev_Label_Request, &*pk, nullptr);
            }
            if (pk->valid()) (void)op_pk_destroy(*pk);
            break;
        case LdpMessageType::MplsC_Ldp_Label_Mapping:
            if (cr_ldp) {
                label_mapping_packet_process(*pk, iface);
            } else {
                relay_to_topo(LdpTopoEvent::MplsC_LDP_Topo_Ev_Label_Mapping, &*pk, nullptr);
            }
            if (pk->valid()) (void)op_pk_destroy(*pk);
            break;
        case LdpMessageType::MplsC_Ldp_Label_Release:
            label_release_packet_process(*pk, iface);
            if (pk->valid()) (void)op_pk_destroy(*pk);
            break;
        case LdpMessageType::MplsC_Ldp_Notification:
            notification_packet_process(*pk);
            if (pk->valid()) (void)op_pk_destroy(*pk);
            break;
        case LdpMessageType::MplsC_Ldp_Label_Withdraw:
        case LdpMessageType::MplsC_Ldp_Label_Abort_Request:
            // Received and silently discarded: label withdrawal is not modelled (spec 23 item 12).
            ++shared_->discarded_withdraws;
            (void)op_pk_destroy(*pk);
            break;
        default:
            ++shared_->unknown_message_types;
            (void)op_sim_error(process::SimErrorKind::Recover, "Unknown LDP message type");
            (void)op_pk_destroy(*pk);
            break;
    }
}

void MplsLdpMgr::hello_packet_process(packet::Packet& pk, std::int32_t iface) {
    auto rid = ldp_identifier_get(pk);
    const LdpPdu pdu = ldp_pdu_get(pk);
    if (!rid || !pdu.hello) {
        (void)op_pk_destroy(pk);
        return;
    }
    const std::string session_identifier = rid->key();
    const double resolved_hold = hello_hold_time_resolve(discovery_.link_hello_hold_time, pdu.hello->hello_hold_time);

    HelloAdjacency* adj = shared_->adjacencies.find_by_ldp_id(*rid);
    if (adj == nullptr) {
        HelloAdjacency fresh;
        fresh.remote_ldp_identifier = *rid;
        // The local identifier's label space id is the receiving IP interface index.
        fresh.local_ldp_identifier = LdpIdentifier{shared_->node_name, iface};
        const LdpLink* link = shared_->link_of_iface(iface);
        if (link == nullptr || link->link_name.empty()) {
            // No link on that interface: a /32 address misconfiguration in the reference model.
            (void)op_pk_destroy(pk);
            return;
        }
        fresh.link_name = link->link_name;
        fresh.session_identifier = session_identifier;
        fresh.iface_index = iface;
        const std::size_t index = shared_->adjacencies.add(std::move(fresh));
        adj = shared_->adjacencies.at(index);
        auto ev = op_intrpt_schedule_self(module().now() + SimTime::from_seconds(resolved_hold),
                                          MPLSC_LDP_SESSION_ESTABLISHED);
        if (ev) adj->hello_timer = *ev;
        // A peer that asked us to answer gets a targeted-hello child of its own.
        if (pdu.hello->T == 1 && pdu.hello->R == 1) {
            LdpDiscoveryInfo info;
            info.shared = shared_.get();
            info.interval_time = discovery_.link_hello_interval;
            info.hold_time = discovery_.link_hello_hold_time;
            info.start_time = 0;
            info.end_time = setup_ != nullptr ? setup_->ldp_discovery_end_time : 250.0;
            info.hello_mode = MplsC_LDP_Send_Targeted_Hellos;
            info.remote_name = rid->router_name;
            info.ifaces = {iface};
            auto h = op_pro_create(model::mpls_discovery_mgr, shared_.get());
            if (h) {
                ++shared_->discovery_children;
                ++shared_->targeted_children;
                (void)op_pro_invoke(*h, &info);
            }
        }
        // The role is decided by a plain string comparison of the two router names.
        if (session_role_determine(rid->router_name, shared_->node_name) == SessionRole::LDP_Session_Active) {
            adj->session_mgr_prohandle =
                session_start(SessionRole::LDP_Session_Active, &adj->local_ldp_identifier,
                              &adj->remote_ldp_identifier, iface);
        }
    } else {
        if (op_ev_valid(adj->hello_timer)) (void)op_ev_cancel_if_pending(adj->hello_timer);
        auto ev = op_intrpt_schedule_self(module().now() + SimTime::from_seconds(resolved_hold),
                                          MPLSC_LDP_SESSION_ESTABLISHED);
        if (ev) adj->hello_timer = *ev;
    }
    (void)op_pk_destroy(pk);
}

void MplsLdpMgr::keepalive_packet_process(packet::Packet& pk) {
    auto rid = ldp_identifier_get(pk);
    if (!rid) return;
    HelloAdjacency* adj = shared_->adjacencies.find(LdpSearchType::MplsC_LDP_Search_By_LDP_ID_String, rid->key());
    if (adj == nullptr) adj = shared_->adjacencies.find_by_ldp_id(*rid);
    if (adj == nullptr) return;
    // Note the asymmetric guards: a hold time of exactly 0 cancels the old timer and schedules
    // no new one, so the adjacency is left without a keepalive timeout (spec 8.5).
    if (session_.hold_time >= 0 && op_ev_valid(adj->keepalive_timer)) {
        (void)op_ev_cancel_if_pending(adj->keepalive_timer);
    }
    if (session_.hold_time > 0) {
        auto ev = op_intrpt_schedule_self(module().now() + SimTime::from_seconds(session_.hold_time),
                                          MplsC_Keepalive_Expire);
        if (ev) adj->keepalive_timer = *ev;
    }
}

void MplsLdpMgr::label_request_packet_process(packet::Packet& pk, std::int32_t iface) {
    const LdpPdu pdu = ldp_pdu_get(pk);
    auto ldp_id = ldp_identifier_get(pk);
    if (!pdu.lsp_id) return;
    const std::string key = pdu.lsp_id->key();
    if (shared_->lsps.find(key) != shared_->lsps.end()) return;  // a duplicate request

    LspManagerInfo info;
    info.shared = shared_.get();
    info.lsp_id = *pdu.lsp_id;
    if (ldp_id) info.ldp_id = *ldp_id;
    if (pdu.er) info.explicit_route = *pdu.er;
    if (pdu.fec) info.advertised_fecs = pdu.fec->fecs;
    // An EMPTY explicit-route TLV is the signal "you are the egress".
    info.ldp_request = info.explicit_route.routes.empty() ? MPLSC_EGRESS_ROUTER_REQUEST
                                                          : MPLSC_NON_EGRESS_ROUTER_REQUEST;
    info.weight = 0;
    info.end_time = -1.0;
    info.from_core_lsr = true;
    info.upstream_iface = iface;
    info.command = LdpMgrCommand::MplsC_LDP_Mgr_Label_Request;
    if (shared_->nd != nullptr && shared_->nd->paths != nullptr) {
        if (const PathObject* p = shared_->nd->paths->by_name(info.lsp_id.lsp_name)) {
            info.bandwidth = p->attrs.constraints.bandwidth;
            if (p->attrs.tunnel_type == TunnelType::MplsC_VPN_Tunnel) info.weight = VPNs_LSP;
        }
    }
    LspInfo rec;
    rec.lsp_id = info.lsp_id;
    rec.request_type = info.ldp_request;
    rec.er = info.explicit_route;
    auto h = op_pro_create(model::mpls_lsp_mgr, shared_.get());
    if (!h) return;
    rec.lsp_mgr_prohandle = *h;
    shared_->lsps[key] = rec;
    ++shared_->lsp_children;
    (void)op_pro_invoke(*h, &info);
}

void MplsLdpMgr::label_mapping_packet_process(packet::Packet& pk, std::int32_t iface) {
    const LdpPdu pdu = ldp_pdu_get(pk);
    if (!pdu.opt_lsp_id || !pdu.label) return;
    auto it = shared_->lsps.find(pdu.opt_lsp_id->key());
    if (it == shared_->lsps.end() || !op_pro_valid(it->second.lsp_mgr_prohandle)) return;
    LspManagerInfo info;
    info.shared = shared_.get();
    info.command = LdpMgrCommand::MplsC_LDP_Mgr_Label_Mapping;
    info.downstream_label = *pdu.label;
    info.downstream_iface = iface;
    if (pdu.fec) info.advertised_fecs = pdu.fec->fecs;
    info.lsp_id = *pdu.opt_lsp_id;
    (void)op_pro_invoke(it->second.lsp_mgr_prohandle, &info);
}

void MplsLdpMgr::label_release_packet_process(packet::Packet& pk, std::int32_t iface) {
    const LdpPdu pdu = ldp_pdu_get(pk);
    if (!pdu.opt_lsp_id) return;
    auto it = shared_->lsps.find(pdu.opt_lsp_id->key());
    if (it == shared_->lsps.end() || !op_pro_valid(it->second.lsp_mgr_prohandle)) return;
    LspManagerInfo info;
    info.shared = shared_.get();
    info.command = LdpMgrCommand::MplsC_LDP_Mgr_Label_Release;
    info.downstream_iface = iface;
    info.lsp_id = *pdu.opt_lsp_id;
    (void)op_pro_invoke(it->second.lsp_mgr_prohandle, &info);
}

void MplsLdpMgr::notification_packet_process(packet::Packet& pk) {
    const LdpPdu pdu = ldp_pdu_get(pk);
    if (!pdu.status || !pdu.opt_lsp_id) return;
    auto it = shared_->lsps.find(pdu.opt_lsp_id->key());
    if (it == shared_->lsps.end() || !op_pro_valid(it->second.lsp_mgr_prohandle)) return;
    LspManagerInfo info;
    info.shared = shared_.get();
    info.command = LdpMgrCommand::MplsC_LDP_Mgr_Ingress_Notification;
    info.lsp_id = *pdu.opt_lsp_id;
    (void)op_pro_invoke(it->second.lsp_mgr_prohandle, &info);
}

process::ProHandle MplsLdpMgr::session_start(SessionRole role, const LdpIdentifier* local,
                                             const LdpIdentifier* remote, std::int32_t iface) {
    LdpSessionInfo info;
    info.shared = shared_.get();
    info.role = role;
    info.keepalive_interval = session_.keepalive_interval;
    info.hold_time = session_.hold_time;
    info.command = LdpMgrCommand::MplsC_LDP_Mgr_Internal_Init;
    info.iface = iface;
    if (role == SessionRole::LDP_Session_Active) {
        // The active child opens the TCP connection itself.
        if (local != nullptr) info.local_id = *local;
        if (remote != nullptr) info.remote_id = *remote;
    }
    auto h = op_pro_create(model::mpls_session_mgr, shared_.get());
    if (!h) return {};
    ++shared_->session_children;
    if (role == SessionRole::LDP_Session_Passive) passive_session_ = *h;
    (void)op_pro_invoke(*h, &info);
    return *h;
}

void MplsLdpMgr::ldp_topo_start() {
    LdpTopoInfo info;
    info.shared = shared_.get();
    auto h = op_pro_create(model::mpls_ldp_topo, shared_.get());
    if (!h) return;
    shared_->ldp_topo_prohandle = *h;
    (void)op_pro_invoke(*h, &info);
}

void MplsLdpMgr::relay_to_topo(LdpTopoEvent ev, packet::Packet* pk, HelloAdjacency* adj) {
    if (shared_ == nullptr || !op_pro_valid(shared_->ldp_topo_prohandle)) return;
    LdpTopoEventArg arg;
    arg.ev_type = ev;
    arg.incoming_packet = pk;
    if (adj == nullptr && pk != nullptr) {
        const int instrm = intrpt().strm;
        const LdpLink* link = shared_->link_of_instrm(instrm);
        if (link != nullptr) adj = shared_->adjacencies.find_by_iface(link->iface);
    }
    arg.local_adj = adj;
    (void)op_pro_invoke(shared_->ldp_topo_prohandle, &arg);
}

// ==============================================================================================
// mpls_discovery_mgr
// ==============================================================================================
const process::FsmDef& MplsDiscoveryMgr::fsm() const {
    static const process::FsmDef def = [] {
        process::FsmDef d;
        d.model = std::string(model::mpls_discovery_mgr);
        d.initial = "init";
        d.states = {
            // `init` is UNFORCED: the process reads its parameters, schedules the start and then
            // blocks. The UDP session is therefore opened when the start interrupt arrives, not
            // at creation time (spec 8.2).
            {"init", false, "init", "", "read the parameters and schedule the start"},
            {"open", false, "open", "open_exit", "open the UDP session on the start interrupt"},
            {"wait", false, "", "", "send hellos"},
        };
        d.transitions = {
            {"init", "open", "default", "", "tr_0"},
            {"open", "wait", "ESTAB", "", "tr_1"},
            {"wait", "wait", "HELLO_SEND", "HELLO_SEND_ACT", "tr_2"},
            {"wait", "wait", "default", "", "tr_3"},
        };
        d.doc = "LDP discovery: link and targeted hellos.";
        return d;
    }();
    return def;
}

void MplsDiscoveryMgr::bind(process::Binder& b) {
    b.exec("init", &MplsDiscoveryMgr::init_enter);
    b.exec("open", &MplsDiscoveryMgr::open_enter);
    b.exec("open_exit", &MplsDiscoveryMgr::open_exit);
    b.cond("ESTAB", &MplsDiscoveryMgr::cond_estab);
    b.cond("HELLO_SEND", &MplsDiscoveryMgr::cond_hello_send);
    b.exec("HELLO_SEND_ACT", &MplsDiscoveryMgr::act_hello_send);
}

void MplsDiscoveryMgr::init_enter() {
    common_tlv_index_ = -1;
    if (const auto* info = static_cast<const LdpDiscoveryInfo*>(argmem())) info_ = *info;
    // The start interrupt is scheduled here and the process then WAITS in `init` for it, because
    // `init` is unforced. A negative start time schedules nothing, which is what the default of
    // -1.0 relies on to send no hello at all.
    (void)op_intrpt_schedule_self(module().now() + SimTime::from_seconds(info_.start_time), Send_Hello_Message);
}

void MplsDiscoveryMgr::open_enter() {
    // The active UDP open, on the start interrupt: `init` blocks until then, so the session does
    // not exist before the discovery start time (spec 8.2). The open completes one event later,
    // which is what carries the process on into `wait`.
    session_estab_ = true;
    (void)op_intrpt_schedule_self(module().now(), Send_Hello_Message);
}

void MplsDiscoveryMgr::open_exit() {
    // The start interrupt arrived: read the session status and schedule the first hello now.
    if (session_estab_) (void)op_intrpt_schedule_self(module().now(), Send_Hello_Message);
}

bool MplsDiscoveryMgr::cond_estab() { return session_estab_; }

bool MplsDiscoveryMgr::cond_hello_send() {
    const process::Interrupt& in = intrpt();
    return in.type == process::IntrptType::Self && in.code == Send_Hello_Message;
}

void MplsDiscoveryMgr::act_hello_send() {
    LdpShared* s = info_.shared;
    if (s == nullptr || s->pdu_fmt == nullptr) return;
    const bool targeted = !info_.remote_name.empty();
    for (std::int32_t iface : info_.ifaces) {
        LdpIdentifier local{s->node_name, targeted ? 0 : iface};
        // A targeted hello always advertises label space 0, because the outgoing interface is
        // not known at that point. A link hello sets no identifier in the reference child; ours
        // sets it, because the receiver reads the field unconditionally (open item 26.10) and
        // leaving it unset would mean relying on uninitialised data.
        packet::Packet pk = ldp_packet_create(module().network().packet_ids(module().partition()), module().now(),
                                              s->pdu_fmt, LdpMessageType::MplsC_Ldp_Hello, MPLSC_LDP_TYPE_CR_LDP,
                                              &local, s->next_message_id());
        LdpPdu pdu;
        TlvHelloMand tlv;
        // T is set to 1 for a link hello as well, although RFC 5036 defines T = 1 as "targeted"
        // (spec 8.3, 23 item 22).
        tlv.T = 1;
        tlv.R = (targeted && info_.hello_mode == MplsC_LDP_Send_And_Rcv_Targeted_Hellos) ? 1 : 0;
        tlv.hello_hold_time = info_.hold_time;
        pdu.hello = tlv;
        (void)ldp_pdu_set(pk, pdu, LdpMessageType::MplsC_Ldp_Hello, true);
        s->count_sent(LdpMessageType::MplsC_Ldp_Hello);
        (void)send_on_iface(*s, iface, std::move(pk));
    }
    // Hellos stop when the NEXT send time would be at or after the end time, so the last hello
    // goes out strictly before it.
    const double t = module().now().seconds() + info_.interval_time;
    if (t < info_.end_time) {
        (void)op_intrpt_schedule_self(SimTime::from_seconds(t), Send_Hello_Message);
    }
}

// ==============================================================================================
// mpls_session_mgr
// ==============================================================================================
const process::FsmDef& MplsSessionMgr::fsm() const {
    static const process::FsmDef def = [] {
        process::FsmDef d;
        d.model = std::string(model::mpls_session_mgr);
        d.initial = "init";
        d.states = {
            {"init", true, "init", "", "read the parameters the manager passed"},
            {"nonexist", false, "nonexist", "nonexist_exit", "the TCP connect happens here"},
            {"initialized", false, "initialized", "initialized_exit", ""},
            {"opensent", false, "", "opensent_exit", ""},
            {"openrec", false, "", "openrec_exit", ""},
            {"operational", false, "operational", "", ""},
        };
        d.transitions = {
            {"init", "nonexist", "default", "", "tr_0"},
            {"nonexist", "initialized", "SESSION_ESTAB", "", "tr_1"},
            {"nonexist", "nonexist", "default", "", "tr_2"},
            {"initialized", "nonexist", "ERROR", "", "tr_3"},
            {"initialized", "openrec", "PASSIVE_ROLE", "", "tr_4"},
            {"initialized", "opensent", "ACTIVE_ROLE", "", "tr_5"},
            {"openrec", "operational", "RCV_KEEPALIVE", "", "tr_6"},
            {"openrec", "nonexist", "ERROR", "", "tr_7"},
            {"opensent", "openrec", "ACCEPT_INIT", "", "tr_8"},
            {"opensent", "nonexist", "ERROR", "", "tr_9"},
            {"operational", "nonexist", "ERROR", "", "tr_10"},
            {"operational", "operational", "KEEPALIVE", "SEND_KEEPALIVE", "tr_11"},
            {"operational", "operational", "default", "", "tr_12"},
        };
        d.doc = "The LDP session state machine of RFC 5036 over TCP.";
        return d;
    }();
    return def;
}

void MplsSessionMgr::bind(process::Binder& b) {
    b.exec("init", &MplsSessionMgr::init_enter);
    b.exec("nonexist", &MplsSessionMgr::nonexist_enter);
    b.exec("nonexist_exit", &MplsSessionMgr::nonexist_exit);
    b.exec("initialized", &MplsSessionMgr::initialized_enter);
    b.exec("initialized_exit", &MplsSessionMgr::initialized_exit);
    b.exec("opensent_exit", &MplsSessionMgr::opensent_exit);
    b.exec("openrec_exit", &MplsSessionMgr::openrec_exit);
    b.exec("operational", &MplsSessionMgr::operational_enter);
    b.cond("SESSION_ESTAB", &MplsSessionMgr::cond_session_estab);
    b.cond("ERROR", &MplsSessionMgr::cond_error);
    b.cond("ACCEPT_INIT", &MplsSessionMgr::cond_accept_init);
    b.cond("RCV_KEEPALIVE", &MplsSessionMgr::cond_rcv_keepalive);
    b.cond("PASSIVE_ROLE", &MplsSessionMgr::cond_passive_role);
    b.cond("ACTIVE_ROLE", &MplsSessionMgr::cond_active_role);
    b.cond("KEEPALIVE", &MplsSessionMgr::cond_keepalive);
    b.exec("SEND_KEEPALIVE", &MplsSessionMgr::act_send_keepalive);
}

packet::Packet* MplsSessionMgr::relayed() {
    auto* info = static_cast<LdpSessionInfo*>(argmem());
    if (info == nullptr) return nullptr;
    if (info->command != LdpMgrCommand::MplsC_LDP_Mgr_Incoming_Packet) return nullptr;
    return info->incoming;
}

void MplsSessionMgr::init_enter() {
    if (const auto* info = static_cast<const LdpSessionInfo*>(argmem())) info_ = *info;
    if (info_.local_id) loc_id_ = *info_.local_id;
    if (info_.remote_id) dest_id_ = *info_.remote_id;
}

void MplsSessionMgr::nonexist_enter() {
    if (info_.role != SessionRole::LDP_Session_Active) return;
    // Open an active TCP session to the peer on port 646. The connect completes at once here, so
    // the session status is reported with a zero-delay self interrupt.
    session_estab_ = true;
    (void)op_intrpt_schedule_self(module().now(), MPLSC_LDP_SESSION_ESTABLISHED);
}

void MplsSessionMgr::nonexist_exit() {
    // The passive side has no connect: the manager already opened the listener, and TPAL reports
    // the session established when the peer's Initialization arrives. The reference model gets
    // that as its own event and the Initialization as the next one; ours reads the message here
    // and answers it one activation later, which is the same split.
    if (info_.role != SessionRole::LDP_Session_Passive) return;
    packet::Packet* pk = relayed();
    if (pk == nullptr || !pk->valid()) return;
    session_estab_ = true;
    auto type = ldp_message_type(*pk);
    auto id = ldp_identifier_get(*pk);
    (void)op_pk_destroy(*pk);
    if (!type || *type != LdpMessageType::MplsC_Ldp_Initialization || !id) {
        error_transition_ = true;
        return;
    }
    pending_init_id_ = *id;
}

void MplsSessionMgr::initialized_enter() {
    if (info_.role == SessionRole::LDP_Session_Active) {
        init_msg_send();
        self_woken_ = false;
        (void)op_intrpt_schedule_self(module().now(), MPLSC_LDP_SESSION_ESTABLISHED);
        return;
    }
    // The passive side still has to answer the Initialization that brought it here.
    (void)op_intrpt_schedule_self(module().now(), MPLSC_LDP_SESSION_ESTABLISHED);
}

void MplsSessionMgr::initialized_exit() {
    self_woken_ = intrpt().type == process::IntrptType::Self;
    if (info_.role != SessionRole::LDP_Session_Passive) return;
    if (pending_init_id_.router_name.empty()) return;
    LdpShared* s = info_.shared;
    HelloAdjacency* adj = nullptr;
    if (s != nullptr) {
        adj = s->adjacencies.find(LdpSearchType::MplsC_LDP_Search_By_LDP_ID_String, pending_init_id_.key());
        if (adj == nullptr) adj = s->adjacencies.find_by_ldp_id(pending_init_id_);
    }
    if (adj == nullptr) {
        // An Initialization is only accepted if the sender already has a hello adjacency in this
        // node's table: that is the single acceptance criterion, and the rejection path writes a
        // diagnostic line and sets the error flag -- no Notification is ever sent (spec 9.2).
        (void)op_sim_message("LDP rejected an Initialization from a peer with no hello adjacency",
                             pending_init_id_.key());
        error_transition_ = true;
        pending_init_id_ = {};
        return;
    }
    adj->session_mgr_prohandle = self();
    loc_id_ = adj->local_ldp_identifier;
    dest_id_ = adj->remote_ldp_identifier;
    info_.iface = adj->iface_index;
    // The two answers go out back to back in one executive, which is why the active side reaches
    // `operational` first (spec 9.2).
    init_msg_send();
    keepalive_msg_send();
    pending_init_id_ = {};
}

void MplsSessionMgr::opensent_exit() {
    packet::Packet* pk = relayed();
    if (pk == nullptr || !pk->valid()) return;
    auto type = ldp_message_type(*pk);
    if (type && *type == LdpMessageType::MplsC_Ldp_Initialization) {
        keepalive_msg_send();
        accept_init_message_ = true;
    } else {
        error_transition_ = true;
    }
    (void)op_pk_destroy(*pk);
}

void MplsSessionMgr::openrec_exit() {
    packet::Packet* pk = relayed();
    if (pk == nullptr || !pk->valid()) return;
    auto type = ldp_message_type(*pk);
    if (type && *type == LdpMessageType::MplsC_Ldp_KeepAlive) {
        rcvd_keepalive_message_ = true;
        hello_adjacency_update();
        keepalive_schedule();
    } else {
        error_transition_ = true;
    }
    (void)op_pk_destroy(*pk);
}

void MplsSessionMgr::operational_enter() {
    if (info_.shared == nullptr) return;
    ++info_.shared->operational_sessions;
    info_.shared->operational_order.push_back(
        std::format("{}:{}", info_.shared->node_name,
                    info_.role == SessionRole::LDP_Session_Active ? "active" : "passive"));
}

bool MplsSessionMgr::cond_session_estab() { return session_estab_; }
bool MplsSessionMgr::cond_error() {
    if (error_transition_) return true;
    const auto* info = static_cast<const LdpSessionInfo*>(argmem());
    return info != nullptr && info->command == LdpMgrCommand::MplsC_LDP_Mgr_Internal_Destroy;
}
bool MplsSessionMgr::cond_accept_init() { return accept_init_message_; }
bool MplsSessionMgr::cond_rcv_keepalive() { return rcvd_keepalive_message_; }
bool MplsSessionMgr::cond_passive_role() { return info_.role == SessionRole::LDP_Session_Passive; }
bool MplsSessionMgr::cond_active_role() {
    return self_woken_ && info_.role == SessionRole::LDP_Session_Active;
}
bool MplsSessionMgr::cond_keepalive() {
    const process::Interrupt& in = intrpt();
    return in.type == process::IntrptType::Self && in.code == MplsC_Keepalive_Send;
}
void MplsSessionMgr::act_send_keepalive() { keepalive_schedule(); }

void MplsSessionMgr::init_msg_send() {
    LdpShared* s = info_.shared;
    if (s == nullptr || s->pdu_fmt == nullptr) return;
    packet::Packet pk = ldp_packet_create(module().network().packet_ids(module().partition()), module().now(),
                                          s->pdu_fmt, LdpMessageType::MplsC_Ldp_Initialization,
                                          MPLSC_LDP_TYPE_CR_LDP, &loc_id_, s->next_message_id());
    LdpPdu pdu;
    TlvInitMand init;
    // Only two members are assigned: a hard-coded keepalive time of 100 and A = 1, i.e. always
    // downstream on demand. Nothing else is written and the receiver reads none of it.
    init.keep_alive_time = 100;
    init.A = 1;
    pdu.init = init;
    (void)ldp_pdu_set(pk, pdu, LdpMessageType::MplsC_Ldp_Initialization, true);
    s->count_sent(LdpMessageType::MplsC_Ldp_Initialization);
    const std::int32_t iface = info_.iface != kNoOutgoingInterface ? info_.iface : loc_id_.label_space_id;
    (void)send_on_iface(*s, iface, std::move(pk));
}

void MplsSessionMgr::keepalive_msg_send() {
    LdpShared* s = info_.shared;
    if (s == nullptr || s->pdu_fmt == nullptr) return;
    packet::Packet pk = ldp_packet_create(module().network().packet_ids(module().partition()), module().now(),
                                          s->pdu_fmt, LdpMessageType::MplsC_Ldp_KeepAlive, MPLSC_LDP_TYPE_CR_LDP,
                                          &loc_id_, s->next_message_id());
    LdpPdu pdu;  // a KeepAlive carries no TLV at all
    (void)ldp_pdu_set(pk, pdu, LdpMessageType::MplsC_Ldp_KeepAlive, true);
    s->count_sent(LdpMessageType::MplsC_Ldp_KeepAlive);
    const std::int32_t iface = info_.iface != kNoOutgoingInterface ? info_.iface : loc_id_.label_space_id;
    (void)send_on_iface(*s, iface, std::move(pk));
}

void MplsSessionMgr::keepalive_schedule() {
    // A negative interval -- which is what a configured 0 becomes -- stops keepalives entirely.
    if (info_.keepalive_interval < 0) return;
    keepalive_msg_send();
    (void)op_intrpt_schedule_self(module().now() + SimTime::from_seconds(info_.keepalive_interval),
                                  MplsC_Keepalive_Send);
}

void MplsSessionMgr::hello_adjacency_update() {
    LdpShared* s = info_.shared;
    if (s == nullptr) return;
    HelloAdjacency* adj = s->adjacencies.find(LdpSearchType::MplsC_LDP_Search_By_LDP_ID_String, dest_id_.key());
    if (adj == nullptr) adj = s->adjacencies.find_by_ldp_id(dest_id_);
    if (adj == nullptr) return;
    adj->session_up = true;
    adj->session_mgr_prohandle = self();
    // Tell the topology child the adjacency is up, so it can drain its pending requests.
    if (op_pro_valid(s->ldp_topo_prohandle)) {
        LdpTopoEventArg ev;
        ev.ev_type = LdpTopoEvent::MplsC_LDP_Topo_Ev_Adjacency_Up;
        ev.local_adj = adj;
        (void)op_pro_invoke(s->ldp_topo_prohandle, &ev);
    }
}

}  // namespace netlab::mpls
