// `rsvp`, the RSVP-TE process (spec-mpls.md sections 13, 15 and 16).
//
// Three states; all the work happens on self-loops out of `idle`, and LSP setup is driven by
// scheduled calls rather than by an FSM arc, exactly as the reference model drives it.
#include <algorithm>
#include <format>

#include "netlab/ip/routing_api.hpp"
#include "netlab/mpls/log.hpp"
#include "netlab/mpls/processes.hpp"

namespace netlab::mpls {

std::vector<std::pair<std::string, double>> decode_dynamic_lsps(std::string_view encoded);

using namespace netlab::process::kp;
namespace r = netlab::mpls::rsvp;

const process::FsmDef& Rsvp::fsm() const {
    static const process::FsmDef def = [] {
        process::FsmDef d;
        d.model = std::string(model::rsvp);
        d.initial = "init1";
        d.states = {
            {"init1", true, "init1", "", "state variables and the registry record"},
            {"init2", false, "", "init2_exit", "wait for the IP or MPLS notification"},
            {"idle", false, "", "idle", "every event is a self-loop out of here"},
        };
        // The nine `idle` conditions are evaluated in exactly this order and there is no default
        // arc, so an event matching none of them is an engine-level error (spec 13.1).
        d.transitions = {
            {"init1", "init2", "default", "", "tr_0"},
            {"init2", "idle", "IP_OR_MPLS_NOTIF", "", "tr_1"},
            {"init2", "init2", "default", "", "tr_2"},
            {"idle", "idle", "PATH", "process_path_msg", "tr_3"},
            {"idle", "idle", "RESV", "process_resv_msg", "tr_4"},
            {"idle", "idle", "WAIT", "", "tr_5"},
            {"idle", "idle", "SEND_LABEL", "send_label", "tr_6"},
            {"idle", "idle", "FAIL_REC", "lsp_fail_rec", "tr_7"},
            {"idle", "idle", "REFRESH", "send_refresh_msg", "tr_8"},
            {"idle", "idle", "ERR_CONFIRM", "process_err_con_msg", "tr_9"},
            {"idle", "idle", "SENDER", "sender_start_session", "tr_10"},
            {"idle", "idle", "TEAR", "process_tear_msg", "tr_11"},
        };
        d.intrpts.begsim = true;
        d.intrpts.failure = process::FailMode::NetworkWide;
        d.intrpts.recovery = process::FailMode::NetworkWide;
        d.doc = "RSVP and RSVP-TE: path and resv state, admission control, refresh and LSP setup.";
        return d;
    }();
    return def;
}

void Rsvp::bind(process::Binder& b) {
    b.exec("init1", &Rsvp::init1_enter);
    b.exec("init2_exit", &Rsvp::init2_exit);
    b.exec("idle", &Rsvp::idle_exit);
    b.cond("IP_OR_MPLS_NOTIF", &Rsvp::cond_ip_or_mpls_notif);
    b.cond("PATH", &Rsvp::cond_path);
    b.cond("RESV", &Rsvp::cond_resv);
    b.cond("WAIT", &Rsvp::cond_wait);
    b.cond("SEND_LABEL", &Rsvp::cond_send_label);
    b.cond("FAIL_REC", &Rsvp::cond_fail_rec);
    b.cond("REFRESH", &Rsvp::cond_refresh);
    b.cond("ERR_CONFIRM", &Rsvp::cond_err_confirm);
    b.cond("SENDER", &Rsvp::cond_sender);
    b.cond("TEAR", &Rsvp::cond_tear);
    b.exec("process_path_msg", &Rsvp::act_process_path_msg);
    b.exec("process_resv_msg", &Rsvp::act_process_resv_msg);
    b.exec("send_label", &Rsvp::act_send_label);
    b.exec("lsp_fail_rec", &Rsvp::act_lsp_fail_rec);
    b.exec("send_refresh_msg", &Rsvp::act_send_refresh_msg);
    b.exec("process_err_con_msg", &Rsvp::act_process_err_con_msg);
    b.exec("sender_start_session", &Rsvp::act_sender_start_session);
    b.exec("process_tear_msg", &Rsvp::act_process_tear_msg);
}

// ---- 13.5 initialisation ---------------------------------------------------------------------
void Rsvp::init1_enter() {
    setup_ = setup_of(module().objid());
    if (setup_ != nullptr) nd_ = setup_->data;
    rsvp_status_ = false;
    fmt_ = module().network().formats().find(r::kRsvpFormat);
    (void)process::oms::oms_pr_process_register(module().node(), module().objid(), self(), "rsvp");
    (void)process::oms::oms_pr_attr_set(self(), "protocol", std::string("rsvp"));
    (void)process::oms::oms_pr_attr_set(self(), "module id", static_cast<std::int64_t>(module().objid()));
    (void)process::oms::oms_pr_attr_set(self(), "RSVP Status", static_cast<std::int64_t>(0));
}

void Rsvp::sv_init() {
    rsvp_status_ = true;
    if (setup_ == nullptr) return;
    lifetime_multiplier_ = setup_->rsvp_lifetime_multiplier;
    blockade_multiplier_ = setup_->rsvp_blockade_multiplier;
    waiting_time_ = setup_->rsvp_waiting_time;
    refresh_timer_ = setup_->rsvp_refresh_interval;
    // One uniform(0,1) per node at initialisation, drawn at a fixed point in the initialisation
    // order, so every node's refresh phase is decorrelated but constant for the run (RFC 2205
    // section 3.7 jitter, spec 13.5 and 24.5 item 2).
    if (setup_->rsvp_jitter) refresh_timer_ = (0.5 + rng().uniform01()) * setup_->rsvp_refresh_interval;

    for (std::string_view name : stat::rsvp_local_statistics) {
        auto h = op_stat_reg(name, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        if (h) stats_[std::string(name)] = *h;
    }
    for (std::string_view name : stat::rsvp_global_statistics) {
        auto h = op_stat_reg(name, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL);
        if (h) stats_[std::string(name)] = *h;
    }
    // Only the path-state and resv-state counters are written to 0 at initialisation; the
    // blockade counter is not, so its first sample appears at the first refresh (spec 19.3).
    auto write = [this](std::string_view name, double v) {
        auto it = stats_.find(name);
        if (it != stats_.end()) (void)op_stat_write(it->second, v);
    };
    write(stat::rsvp_path_states, 0);
    write(stat::rsvp_resv_states, 0);

    lsps_exist_ = setup_->lsp_signaling_protocol == MPLSC_LSP_SIGNALING_PROTOCOL_RSVP && nd_ != nullptr &&
                  nd_->paths != nullptr && nd_->paths->any_dynamic();
    ingress_ler_ = false;
}

void Rsvp::refresh_schedule() {
    // The refresh self interrupt is only scheduled when the simulation-efficiency mode is off.
    if (setup_ != nullptr && setup_->rsvp_sim_efficiency) return;
    (void)op_intrpt_schedule_self(module().now() + SimTime::from_seconds(refresh_timer_),
                                  static_cast<int>(r::IntrptCode::RsvpC_State_Refresh));
}

void Rsvp::init2_exit() {
    if (!cond_ip_or_mpls_notif()) return;
    if (rsvp_status_) return;
    // 1..6: register with IP, take the table pointers, finish the state variables and the logs.
    sv_init();
    // 7. Schedule the first refresh.
    refresh_schedule();
}

// ---- 13.2 the transition conditions ----------------------------------------------------------
bool Rsvp::cond_ip_or_mpls_notif() {
    const process::Interrupt& in = intrpt();
    return in.type == process::IntrptType::Remote &&
           (in.code == static_cast<int>(r::IntrptCode::RsvpC_Ip_Notif) ||
            in.code == static_cast<int>(r::IntrptCode::RsvpC_Mpls_Notif));
}

bool Rsvp::cond_path() {
    return intrpt().type == process::IntrptType::Stream && message_type_ == r::MessageType::RsvpC_Path;
}

bool Rsvp::cond_resv() {
    return intrpt().type == process::IntrptType::Stream && message_type_ == r::MessageType::RsvpC_Resv;
}

bool Rsvp::cond_wait() {
    return event_code_ == static_cast<int>(r::IntrptCode::RsvpC_Wait);
}

bool Rsvp::cond_send_label() {
    const process::Interrupt& in = intrpt();
    return in.type == process::IntrptType::Self && in.code == static_cast<int>(r::IntrptCode::RsvpC_Send_Label);
}

bool Rsvp::cond_fail_rec() {
    const process::Interrupt& in = intrpt();
    return in.type == process::IntrptType::Fail || in.type == process::IntrptType::Recover;
}

bool Rsvp::cond_refresh() {
    const process::Interrupt& in = intrpt();
    return in.type == process::IntrptType::Self && in.code == static_cast<int>(r::IntrptCode::RsvpC_State_Refresh);
}

bool Rsvp::cond_err_confirm() {
    if (intrpt().type != process::IntrptType::Stream) return false;
    return message_type_ == r::MessageType::RsvpC_Resv_Error || message_type_ == r::MessageType::RsvpC_Resv_Conf;
}

bool Rsvp::cond_sender() {
    const process::Interrupt& in = intrpt();
    // Suppressed on a node that is an ingress LER, so a node signalling LSPs ignores classical
    // application sender requests.
    return in.type == process::IntrptType::Remote &&
           in.code == static_cast<int>(r::IntrptCode::RsvpC_Sender) && !ingress_ler_;
}

bool Rsvp::cond_tear() {
    if (intrpt().type == process::IntrptType::Stream) {
        return message_type_ == r::MessageType::RsvpC_Path_Tear ||
               message_type_ == r::MessageType::RsvpC_Resv_Tear;
    }
    const int code = intrpt().code;
    return intrpt().type == process::IntrptType::Remote &&
           (code == static_cast<int>(r::IntrptCode::RsvpC_Path_Release) ||
            code == static_cast<int>(r::IntrptCode::RsvpC_Resv_Release));
}

// ---- 13.6 event classification ---------------------------------------------------------------
void Rsvp::idle_exit() {
    message_type_.reset();
    fields_ = r::MessageFields{};
    in_interface_ = kNoOutgoingInterface;
    const process::Interrupt& in = intrpt();
    event_code_ = in.code;
    switch (in.type) {
        case process::IntrptType::Remote: {
            if (in.code == static_cast<int>(r::IntrptCode::RsvpC_Mpls_Ingress_Ler_Notif)) {
                // The MPLS manager says this node is an ingress LER and hands over its LSPs.
                ingress_ler_ = true;
                if (in.ici.has_value()) {
                    if (auto encoded = op_ici_attr_get_str(*in.ici, "dynamic_lsps")) {
                        for (const auto& [name, weight] : decode_dynamic_lsps(*encoded)) {
                            if (nd_ != nullptr && nd_->paths != nullptr) {
                                if (PathObject* p = nd_->paths->by_name(name)) p->attrs.weight = weight;
                            }
                        }
                    }
                }
                lsps_sort_and_schedule();
                message_type_ = r::MessageType::RsvpC_Set_LSP;
                // Rewritten so the WAIT arc absorbs this event.
                event_code_ = static_cast<int>(r::IntrptCode::RsvpC_Wait);
                return;
            }
            if (in.code == static_cast<int>(r::IntrptCode::RsvpC_Ip_Notif) ||
                in.code == static_cast<int>(r::IntrptCode::RsvpC_Mpls_Notif)) {
                // A late notification is absorbed without re-initialising.
                event_code_ = static_cast<int>(r::IntrptCode::RsvpC_Wait);
            }
            return;
        }
        case process::IntrptType::Stream: {
            auto pk = op_pk_get(in.strm);
            if (!pk) return;
            message_type_ = r::message_type(*pk);
            fields_ = r::fields_get(*pk);
            if (setup_ != nullptr) {
                for (const LdpLink& l : setup_->ldp_links) {
                    if (l.in_strm == in.strm) in_interface_ = l.iface;
                }
            }
            (void)op_pk_destroy(*pk);
            auto bump = [this](std::string_view name) {
                auto it = stats_.find(name);
                if (it != stats_.end()) (void)op_stat_write(it->second, 1.0);
            };
            bump(stat::rsvp_total_received);
            bump(stat::rsvp_control_received);
            if (message_type_ == r::MessageType::RsvpC_Path) bump(stat::rsvp_path_received);
            if (message_type_ == r::MessageType::RsvpC_Resv) bump(stat::rsvp_resv_received);
            return;
        }
        default:
            return;
    }
}

// ---- 15.1 the ingress ------------------------------------------------------------------------
void Rsvp::lsps_sort_and_schedule() {
    if (nd_ == nullptr || nd_->paths == nullptr) return;
    for (PathObject& p : nd_->paths->all()) {
        if (!p.starts_at(nd_->node_name)) continue;
        if (!MPLS_IS_DYNAMIC_LSP(p.attrs.lsp_type)) continue;
        // A bypass tunnel is signalled only when a primary LSP asks for it.
        if (p.attrs.tunnel_type == TunnelType::MplsC_Bypass_Tunnel) continue;
        const process::ObjId objid = p.objid;
        (void)op_intrpt_schedule_call(SimTime::from_seconds(p.attrs.start_time),
                                      static_cast<int>(r::IntrptCode::RsvpC_Setup_Lsp),
                                      [this, objid](void*) {
                                          send_label_request(objid, r::IntrptCode::RsvpC_Setup_Lsp);
                                      },
                                      nullptr);
        if (p.attrs.end_time >= 0.0) {
            (void)op_intrpt_schedule_call(SimTime::from_seconds(p.attrs.end_time),
                                          static_cast<int>(r::IntrptCode::RsvpC_Lsp_End),
                                          [this, objid](void*) {
                                              if (nd_ == nullptr || nd_->paths == nullptr) return;
                                              if (PathObject* lsp = nd_->paths->by_objid(objid)) {
                                                  lsp->attrs.lsp_active = false;
                                              }
                                          },
                                          nullptr);
        }
    }
}

bool Rsvp::path_state_build(PathState& ps, const PathObject& lsp) {
    ps.session.dest_address = lsp.attrs.dest_address;
    ps.session.dest_port = 0;
    ps.session.protocol_id = 0;
    ps.session.lsp_id = r::LspIdentifier{lsp.lsp_name, lsp.objid};
    r::fast_reroute_flags_in_session_set(ps.session, nd_ != nullptr ? nd_->node_frr_status : FRR_STATUS_DISABLED,
                                         lsp.attrs);
    ps.sender.sender_addr = lsp.attrs.source_address;
    ps.sender.lsp_id = ps.session.lsp_id;
    ps.tspec.bucket_rate = lsp.attrs.constraints.bandwidth;
    ps.tspec.bucket_size = lsp.attrs.constraints.bandwidth;
    ps.label_request = r::LabelRequest{0, 0x0800};
    ps.lsp_name = lsp.lsp_name;
    ps.lsp_objid = lsp.objid;
    // The explicit route: the highest-priority configured route whose hops are all valid, with
    // this node's own hops dropped. A strict hop is taken as given and never run through CSPF.
    const std::vector<StaticHopInfo>* hops = nullptr;
    if (!lsp.routes.empty()) {
        std::size_t best = 0;
        for (std::size_t i = 1; i < lsp.routes.size(); ++i) {
            if (lsp.routes[i].priority < lsp.routes[best].priority) best = i;
        }
        const std::size_t pick = std::min(lsp.attrs.next_attempt_rte, lsp.routes.size() - 1);
        (void)best;
        hops = &lsp.routes[pick].path_details;
    } else {
        hops = &lsp.hops;
    }
    for (const StaticHopInfo& h : *hops) {
        if (nd_ != nullptr && h.node_name == nd_->node_name) continue;  // our own address
        r::RouteHop hop;
        hop.L = h.hop_type == MPLSC_Node_Specification_Loose ? r::LOOSE_HOP : r::STRICT_HOP;
        hop.hop_address = h.hop_ip_address;
        hop.node_name = h.node_name;
        ps.explicit_route.hops.push_back(hop);
    }
    return !ps.explicit_route.hops.empty();
}

void Rsvp::send_label_request(process::ObjId lsp_objid, r::IntrptCode code) {
    if (nd_ == nullptr || nd_->paths == nullptr) return;
    PathObject* lsp = nd_->paths->by_objid(lsp_objid);
    if (lsp == nullptr) return;
    if (code == r::IntrptCode::RsvpC_Wait) return;  // the start time has not arrived yet
    if (!mpls_initialized_) mpls_initialized_ = true;
    ++setup_attempts_;

    PathState ps;
    PathAttrs& attrs = lsp->attrs;
    attrs.lsp_active = false;
    if (attrs.estab_start_time == 0) attrs.fail_time = 0.0;
    attrs.estab_start_time = module().now().seconds();
    const bool have_route = path_state_build(ps, *lsp);
    // While the LSP is being set up the state's expiry is ONE refresh interval, not
    // refresh * lifetime_multiplier (spec 15.2).
    ps.exp_time = module().now().seconds() + refresh_timer_;
    if (code == r::IntrptCode::RsvpC_Setup_Bypass_Tunnel) ps.mpls_tunnel_type = TunnelType::MplsC_Bypass_Tunnel;
    if (attrs.tunnel_type == TunnelType::MplsC_VPN_Tunnel) ps.mpls_tunnel_type = TunnelType::MplsC_VPN_Tunnel;

    if (!have_route) {
        start_lsp_switchover(lsp_objid, r::RSVPC_LSP_RETRY_BEFORE_TIMER_EXPIRY);
        return;
    }
    const r::RouteHop& hop = ps.explicit_route.hops.front();
    const LdpLink* link = nullptr;
    if (setup_ != nullptr) {
        for (const LdpLink& l : setup_->ldp_links) {
            if (l.peer_name == hop.node_name || l.peer_addr == hop.hop_address) link = &l;
        }
    }
    if (link == nullptr) {
        MplsLog log;
        log.open(kMplsSignalingLog);
        (void)rsvp_log_route_not_found(log, hop.hop_address.to_string(), "");
        return;
    }
    ps.out_intf_list = {{link->iface, link->peer_addr}};
    // The state goes in at the HEAD of the list.
    path_states_.insert(path_states_.begin(), ps);

    // The resource-class check is applied to EVERY first hop, strict or loose.
    std::uint32_t iface_rc = 0;
    if (nd_ != nullptr) {
        auto it = nd_->ifaces.find(link->iface);
        if (it != nd_->ifaces.end()) iface_rc = it->second.supported_resource_classes;
    }
    if (!rc_constraint_conformance_check(iface_rc, attrs.constraints.include_rc_bit_stream,
                                         attrs.constraints.exclude_rc_bit_stream, attrs.constraints.include_all)) {
        MplsLog log;
        log.open(kMplsSignalingLog);
        (void)rsvp_log_route_not_found(log, hop.hop_address.to_string(),
                                       "the outgoing interface's resource class does not match the LSP's");
        path_states_.erase(path_states_.begin());
        return;
    }

    r::MessageFields f;
    f.session = ps.session;
    f.hop = link->local_addr;
    f.time_values = refresh_timer_;
    f.explicit_route = ps.explicit_route;
    f.label_request = ps.label_request;
    r::SenderDescr d;
    d.traff_spec = ps.tspec;
    d.senders = {ps.sender};
    d.record_route = r::RecordRoute{};
    f.sender_descrs = {d};
    f.sender_nd_objid = module().node();
    msg_send(r::MessageType::RsvpC_Path, f, link->iface, link->peer_addr);

    (void)op_intrpt_schedule_call(module().now() + SimTime::from_seconds(attrs.retry_timer),
                                  r::RSVPC_LSP_RETRY_ON_TIMER_EXPIRY,
                                  [this, lsp_objid](void*) {
                                      start_lsp_switchover(lsp_objid, r::RSVPC_LSP_RETRY_ON_TIMER_EXPIRY);
                                  },
                                  nullptr);
}

// ---- 15.9 make before break, retry and reroute ------------------------------------------------
void Rsvp::start_lsp_switchover(process::ObjId lsp_objid, int reason) {
    if (nd_ == nullptr || nd_->paths == nullptr) return;
    PathObject* lsp = nd_->paths->by_objid(lsp_objid);
    if (lsp == nullptr) return;
    PathAttrs& attrs = lsp->attrs;
    // Remove the local state of the FAILED LSP and tear it downstream.
    std::erase_if(path_states_, [&](const PathState& ps) { return ps.lsp_objid == lsp_objid; });

    MplsLog log;
    log.open(kMplsSignalingLog);
    const double next_attempt = reason == r::RSVPC_LSP_RETRY_ON_TIMER_EXPIRY || attrs.next_attempt_rte != 0
                                    ? module().now().seconds()
                                    : module().now().seconds() + attrs.retry_timer;
    (void)lsp_setup_failed(log, nd_->node_name, lsp->lsp_name, next_attempt, attrs.max_attempts);
    switchover_log_.push_back(std::format("{}@{:.6g}", lsp->lsp_name, module().now().seconds()));

    if (attrs.max_attempts <= 0) return;
    // Walk the configured routes in priority order, immediately; when the list wraps, wait one
    // retry timer and decrement the remaining attempt count.
    if (!lsp->routes.empty()) {
        attrs.next_attempt_rte = (attrs.next_attempt_rte + 1) % lsp->routes.size();
    }
    if (attrs.next_attempt_rte != 0 || reason == r::RSVPC_LSP_RETRY_ON_TIMER_EXPIRY) {
        attrs.start_time = module().now().seconds();
    } else {
        attrs.start_time = module().now().seconds() + attrs.retry_timer;
    }
    (void)op_intrpt_schedule_call(SimTime::from_seconds(attrs.start_time),
                                  static_cast<int>(r::IntrptCode::RsvpC_Reroute_LSP),
                                  [this, lsp_objid](void*) {
                                      send_label_request(lsp_objid, r::IntrptCode::RsvpC_Reroute_LSP);
                                  },
                                  nullptr);
    if (attrs.next_attempt_rte == 0) --attrs.max_attempts;
}

void Rsvp::msg_send(r::MessageType type, const r::MessageFields& f, std::int32_t iface,
                    netaddr::Ipv4Address next_hop) {
    (void)next_hop;
    if (fmt_ == nullptr || setup_ == nullptr) return;
    const LdpLink* link = nullptr;
    for (const LdpLink& l : setup_->ldp_links) {
        if (l.iface == iface) link = &l;
    }
    if (link == nullptr || link->out_strm < 0) return;
    packet::Packet pk =
        r::msg_packet_create(module().network().packet_ids(module().partition()), module().now(), fmt_, type, f);
    if (!op_pk_send(std::move(pk), link->out_strm)) return;
    auto bump = [this](std::string_view name, double v) {
        auto it = stats_.find(name);
        if (it != stats_.end()) (void)op_stat_write(it->second, v);
    };
    bump(stat::rsvp_total_sent, 1.0);
    bump(stat::rsvp_control_sent, 1.0);
    switch (type) {
        case r::MessageType::RsvpC_Path:
            ++path_sent_;
            bump(stat::rsvp_path_sent, 1.0);
            break;
        case r::MessageType::RsvpC_Resv:
            ++resv_sent_;
            bump(stat::rsvp_resv_sent, 1.0);
            break;
        case r::MessageType::RsvpC_Resv_Error:
            ++resv_err_sent_;
            break;
        case r::MessageType::RsvpC_Resv_Conf:
            bump(stat::rsvp_resv_conf_sent, 1.0);
            break;
        default:
            break;
    }
}

// ---- 15.3 / the transit and egress path handling ----------------------------------------------
void Rsvp::act_process_path_msg() {
    if (!fields_.session) return;
    PathState ps;
    ps.session = *fields_.session;
    if (!fields_.sender_descrs.empty()) {
        if (!fields_.sender_descrs[0].senders.empty()) ps.sender = fields_.sender_descrs[0].senders[0];
        if (fields_.sender_descrs[0].traff_spec) ps.tspec = *fields_.sender_descrs[0].traff_spec;
        if (fields_.sender_descrs[0].record_route) ps.record_route = fields_.sender_descrs[0].record_route;
    }
    ps.previous_hop = fields_.hop;
    ps.in_intf = in_interface_;
    ps.label_request = fields_.label_request;
    if (fields_.explicit_route) ps.explicit_route = *fields_.explicit_route;
    if (ps.session.lsp_id) {
        ps.lsp_name = ps.session.lsp_id->lsp_name;
        ps.lsp_objid = ps.session.lsp_id->lsp_objid;
    }
    // A path state created from a received Path lives for time_values * lifetime_multiplier.
    ps.exp_time = module().now().seconds() + fields_.time_values * lifetime_multiplier_;

    // Each hop removes itself from the head of the explicit route before forwarding, so the last
    // router receives an empty list and knows it is the egress.
    if (!ps.explicit_route.hops.empty() && nd_ != nullptr &&
        ps.explicit_route.hops.front().node_name == nd_->node_name) {
        ps.explicit_route.hops.erase(ps.explicit_route.hops.begin());
    }
    if (ps.record_route) {
        r::RouteHop me;
        me.node_name = nd_ != nullptr ? nd_->node_name : std::string{};
        me.hop_address = fields_.hop;
        ps.record_route->hops.push_back(me);
    }

    // A Path for a session this node already has state for REFRESHES that state; only a new one
    // is forwarded on at once, because the node's own refresh pass is what re-sends it
    // afterwards (spec 15.7). Without that rule a chain would multiply every refresh.
    auto existing = std::find_if(path_states_.begin(), path_states_.end(),
                                 [&](const PathState& old) { return old.lsp_name == ps.lsp_name; });
    if (existing != path_states_.end()) {
        ps.out_intf_list = existing->out_intf_list;
        *existing = ps;
        return;
    }
    path_states_.insert(path_states_.begin(), ps);

    if (ps.explicit_route.hops.empty()) {
        // We are the egress: answer with a label on the next event.
        (void)op_intrpt_schedule_self(module().now(), static_cast<int>(r::IntrptCode::RsvpC_Send_Label));
        return;
    }
    // A transit LSR forwards the Path towards the next hop of the explicit route.
    const r::RouteHop& hop = ps.explicit_route.hops.front();
    const LdpLink* link = nullptr;
    if (setup_ != nullptr) {
        for (const LdpLink& l : setup_->ldp_links) {
            if (l.peer_name == hop.node_name || l.peer_addr == hop.hop_address) link = &l;
        }
    }
    if (link == nullptr) {
        MplsLog log;
        log.open(kMplsSignalingLog);
        (void)rsvp_log_route_not_found(log, hop.hop_address.to_string(), "");
        return;
    }
    path_states_.front().out_intf_list = {{link->iface, link->peer_addr}};
    r::MessageFields f = fields_;
    f.hop = link->local_addr;
    f.time_values = refresh_timer_;
    f.explicit_route = ps.explicit_route;
    if (!f.sender_descrs.empty() && ps.record_route) f.sender_descrs[0].record_route = ps.record_route;
    msg_send(r::MessageType::RsvpC_Path, f, link->iface, link->peer_addr);
}

// ---- 15.4 the egress answer ------------------------------------------------------------------
void Rsvp::act_send_label() {
    if (path_states_.empty()) return;
    // The state the Path message just created is at the TAIL of the list in the reference model's
    // ordering; ours inserts at the head, so the newest state is the head.
    PathState& ps = path_states_.front();
    // The egress answers a session once; a refreshed Path only extends the state.
    for (ResvState& rs : resv_states_) {
        if (rs.lsp_name != ps.lsp_name) continue;
        rs.exp_time = module().now().seconds() + refresh_timer_ * lifetime_multiplier_;
        return;
    }
    ResvState rs;
    rs.session = ps.session;
    rs.sender = ps.sender;
    rs.next_hop = ps.previous_hop;
    rs.resv_interface = ps.in_intf;
    rs.lsp_name = ps.lsp_name;
    rs.lsp_objid = ps.lsp_objid;
    // The egress builds NO ILM entry: label 3 tells the penultimate hop to pop.
    rs.lsp_label = static_cast<std::uint32_t>(MPLSC_NULL_LABEL);
    rs.flowspec = ps.tspec;
    rs.flowspec.lsp_label = rs.lsp_label;
    rs.exp_time = module().now().seconds() + refresh_timer_ * lifetime_multiplier_;
    resv_states_.insert(resv_states_.begin(), rs);

    r::MessageFields f;
    f.session = ps.session;
    f.hop = ps.previous_hop;
    f.time_values = refresh_timer_;
    f.style = r::Style::RsvpC_Fixed_Filter;
    r::SenderDescr d;
    d.traff_spec = rs.flowspec;
    d.senders = {ps.sender};
    if (ps.record_route) d.record_route = ps.record_route;
    f.sender_descrs = {d};
    f.downstream_nd_objid = module().node();
    f.route_data = ps.route_data;
    msg_send(r::MessageType::RsvpC_Resv, f, ps.in_intf, ps.previous_hop);
}

// ---- 15.5 / 15.6 the transit and ingress label handling ---------------------------------------
void Rsvp::act_process_resv_msg() {
    if (!fields_.session || fields_.sender_descrs.empty()) return;
    const r::SenderDescr& d = fields_.sender_descrs.front();
    const std::uint32_t outgoing_label = d.traff_spec ? d.traff_spec->lsp_label : 0;
    // The path state of this session.
    auto it = std::find_if(path_states_.begin(), path_states_.end(), [&](const PathState& ps) {
        return ps.session.lsp_id.has_value() && fields_.session->lsp_id.has_value() &&
               ps.session.lsp_id->lsp_name == fields_.session->lsp_id->lsp_name;
    });
    if (it == path_states_.end()) return;
    PathState& ps = *it;
    const std::int32_t out_iface = in_interface_;  // the interface the Resv arrived on
    if (nd_ == nullptr) return;

    // Admission control: a single scalar bandwidth check per interface.
    const double bandwidth = ps.tspec.bucket_rate;
    auto bump = [this](std::string_view name, double v) {
        auto st = stats_.find(name);
        if (st != stats_.end()) (void)op_stat_write(st->second, v);
    };
    if (bandwidth > 0 && !nd_->te.reserve(out_iface, bandwidth)) {
        ++number_reject_resv_;
        bump(stat::rsvp_rejected, static_cast<double>(number_reject_resv_));
        r::MessageFields err = fields_;
        r::ErrorSpec spec;
        spec.node_address = ps.previous_hop;
        spec.error_code = r::ErrorCode::RsvpC_Err_Admis_Cntrl_Fail;
        spec.in_place_flag = true;
        err.error_spec = spec;
        msg_send(r::MessageType::RsvpC_Resv_Error, err, out_iface, ps.previous_hop);
        return;
    }
    ++number_success_resv_;
    bump(stat::rsvp_successful, static_cast<double>(number_success_resv_));

    const bool ingress = ps.previous_hop.is_unspecified();
    PathObject* lsp = nd_->paths != nullptr ? nd_->paths->by_name(ps.lsp_name) : nullptr;
    for (ResvState& rs : resv_states_) {
        if (rs.lsp_name != ps.lsp_name) continue;
        rs.exp_time = module().now().seconds() + refresh_timer_ * lifetime_multiplier_;
        if (ingress) return;  // the head end installs its forwarding state exactly once
    }

    if (ingress) {
        // The head end: build the push NHLFE and the FTN entries. The outgoing interface is the
        // one the Resv arrived on, which is the same physical interface the Path left by.
        Nhlfe nhlfe;
        nhlfe.outgoing_label = static_cast<std::int32_t>(outgoing_label);
        nhlfe.outgoing_interface = out_iface;
        nhlfe.label_operation = LabelOperation::Label_Operation_Push;
        nhlfe.lsp_name = ps.lsp_name;
        nhlfe.lsp_objid = ps.lsp_objid;
        nhlfe.lsp_type = MplsC_Lsp_Type_Dyn_Elsp;
        nhlfe.bw = bandwidth;
        if (!ps.out_intf_list.empty()) nhlfe.next_hop_address = ps.out_intf_list.front().second;
        LabelSpace& ls = nd_->spaces.handle_get(0);
        const std::int32_t index = ls.nhlfe_add(nhlfe);
        if (lsp != nullptr) {
            for (std::size_t i = 0; i < lsp->state.bindings.size(); ++i) {
                const double weight = i < lsp->state.weights.size() ? lsp->state.weights[i] : 1.0;
                ftn_build(nd_->spaces, lsp->state.bindings[i], index, weight, lsp->objid, lsp->lsp_name);
            }
            if (lsp->state.bindings.empty()) {
                ftn_build(nd_->spaces, lsp->binding, index, lsp->attrs.weight, lsp->objid, lsp->lsp_name);
            }
            lsp->attrs.lsp_active = true;
            LspStatHandles* h = nd_->lsp_stats.find(lsp->objid);
            if (h != nullptr && op_stat_valid(h->setup_time)) {
                (void)op_stat_write(h->setup_time, module().now().seconds() - lsp->attrs.estab_start_time);
            }
        }
        ResvState rs;
        rs.session = ps.session;
        rs.sender = ps.sender;
        rs.flowspec = ps.tspec;
        rs.lsp_label = outgoing_label;
        rs.resv_interface = out_iface;
        rs.lsp_name = ps.lsp_name;
        rs.lsp_objid = ps.lsp_objid;
        rs.exp_time = module().now().seconds() + refresh_timer_ * lifetime_multiplier_;
        resv_states_.insert(resv_states_.begin(), rs);
        return;
    }

    // A transit LSR: allocate the label the upstream hop will use, build the NHLFE and the ILM.
    const std::int32_t in_iface = ps.in_intf;
    LabelSpace& ls = nd_->spaces.handle_get(in_iface >= 0 ? in_iface : 0);
    const bool have_state = std::any_of(resv_states_.begin(), resv_states_.end(),
                                        [&](const ResvState& rs) { return rs.lsp_name == ps.lsp_name; });
    std::uint32_t my_label = 0;
    if (!have_state) {
        my_label = static_cast<std::uint32_t>(ls.allocate_new_label());
        Nhlfe nhlfe;
        nhlfe.outgoing_label = static_cast<std::int32_t>(outgoing_label);
        nhlfe.outgoing_interface = out_iface;
        nhlfe.label_operation = outgoing_label == static_cast<std::uint32_t>(MPLSC_NULL_LABEL)
                                    ? LabelOperation::Label_Operation_Pop
                                    : LabelOperation::Label_Operation_Swap;
        nhlfe.lsp_name = ps.lsp_name;
        nhlfe.lsp_objid = ps.lsp_objid;
        nhlfe.lsp_type = MplsC_Lsp_Type_Dyn_Elsp;
        nhlfe.bw = bandwidth;
        if (!ps.out_intf_list.empty()) nhlfe.next_hop_address = ps.out_intf_list.front().second;
        const std::int32_t index = ls.nhlfe_add(nhlfe);
        NhlfeInfo binding;
        binding.nhlfe_index = index;
        binding.weight = 1.0;
        binding.original_weight = 1.0;
        binding.lsp_name = ps.lsp_name;
        binding.lsp_objid = ps.lsp_objid;
        ls.bind_nhlfe_to_label(static_cast<std::int32_t>(my_label), binding);

        ResvState rs;
        rs.session = ps.session;
        rs.sender = ps.sender;
        rs.flowspec = ps.tspec;
        rs.flowspec.lsp_label = my_label;
        rs.lsp_label = my_label;
        rs.next_hop = ps.previous_hop;
        rs.resv_interface = in_iface;
        rs.lsp_name = ps.lsp_name;
        rs.lsp_objid = ps.lsp_objid;
        rs.exp_time = module().now().seconds() + refresh_timer_ * lifetime_multiplier_;
        resv_states_.insert(resv_states_.begin(), rs);
        if (lsp != nullptr) {
            if (auto index_of = lsp->hop_index_of(nd_->node_name)) {
                lsp->hops[*index_of].recorded_in_label = static_cast<std::int32_t>(my_label);
            }
        }
    } else {
        // The Resv direction of an LSP state is refreshed implicitly by the expiry reset of the
        // refresh pass, never by a message (spec 15.7, 23 item 28), so a repeated Resv for a
        // session this node already answered is absorbed here.
        for (ResvState& rs : resv_states_) {
            if (rs.lsp_name != ps.lsp_name) continue;
            my_label = rs.lsp_label;
            rs.exp_time = module().now().seconds() + refresh_timer_ * lifetime_multiplier_;
        }
        return;
    }

    // Forward the Resv upstream with our own label.
    r::MessageFields f = fields_;
    f.hop = ps.previous_hop;
    f.time_values = refresh_timer_;
    if (!f.sender_descrs.empty() && f.sender_descrs[0].traff_spec) {
        f.sender_descrs[0].traff_spec->lsp_label = my_label;
    }
    msg_send(r::MessageType::RsvpC_Resv, f, in_iface, ps.previous_hop);
}

// ---- 15.7 refresh and cleanup ----------------------------------------------------------------
void Rsvp::act_send_refresh_msg() {
    const double now = module().now().seconds();

    // A. Path states.
    std::vector<PathState> kept;
    kept.reserve(path_states_.size());
    for (PathState& ps : path_states_) {
        if (ps.exp_time < now) continue;  // expired: deleted
        if (!ps.local_only_flag) {
            if (ps.label_request.has_value()) {
                // A state created to signal an LSP is kept alive by the refresh itself.
                ps.exp_time = now + refresh_timer_ * lifetime_multiplier_;
            }
            if (!ps.out_intf_list.empty()) {
                r::MessageFields f;
                f.session = ps.session;
                f.hop = ps.previous_hop;
                f.time_values = refresh_timer_;
                f.explicit_route = ps.explicit_route;
                f.label_request = ps.label_request;
                r::SenderDescr d;
                d.traff_spec = ps.tspec;
                d.senders = {ps.sender};
                f.sender_descrs = {d};
                msg_send(r::MessageType::RsvpC_Path, f, ps.out_intf_list.front().first,
                         ps.out_intf_list.front().second);
            }
        }
        kept.push_back(ps);
    }
    path_states_ = std::move(kept);

    // B. Blockade states.
    std::erase_if(blockade_states_, [&](const BlockadeState& bs) { return bs.exp_time < now; });

    // C. Resv states. A router deletes the expired ones and extends the LSP ones; the Resv
    //    direction of an LSP state is refreshed implicitly by that reset, never by a message
    //    (spec 15.7, 23 item 28).
    std::erase_if(resv_states_, [&](const ResvState& rs) { return rs.exp_time < now; });
    for (ResvState& rs : resv_states_) {
        for (const PathState& ps : path_states_) {
            if (ps.lsp_name == rs.lsp_name && ps.label_request.has_value()) {
                rs.exp_time = now + refresh_timer_ * lifetime_multiplier_;
            }
        }
    }

    // D. Reschedule and write the three counters.
    refresh_schedule();
    write_state_counters();
}

void Rsvp::write_state_counters() {
    auto write = [this](std::string_view name, double v) {
        auto it = stats_.find(name);
        if (it != stats_.end()) (void)op_stat_write(it->second, v);
    };
    write(stat::rsvp_path_states, static_cast<double>(path_states_.size()));
    write(stat::rsvp_resv_states, static_cast<double>(resv_states_.size()));
    write(stat::rsvp_blockade_states, static_cast<double>(blockade_states_.size()));
}

// ---- 15.8 tear and error messages -------------------------------------------------------------
void Rsvp::act_process_err_con_msg() {
    if (!fields_.error_spec) return;
    if (fields_.error_spec->error_code == r::ErrorCode::RsvpC_Err_Admis_Cntrl_Fail) {
        BlockadeState bs;
        if (fields_.session) bs.session = *fields_.session;
        if (!fields_.sender_descrs.empty() && !fields_.sender_descrs[0].senders.empty()) {
            bs.sender = fields_.sender_descrs[0].senders[0];
        }
        bs.exp_time = module().now().seconds() + refresh_timer_ * blockade_multiplier_;
        blockade_states_.push_back(bs);
    }
}

void Rsvp::act_process_tear_msg() {
    if (!fields_.session || !fields_.session->lsp_id) return;
    const std::string& name = fields_.session->lsp_id->lsp_name;
    if (message_type_ == r::MessageType::RsvpC_Path_Tear ||
        event_code_ == static_cast<int>(r::IntrptCode::RsvpC_Path_Release)) {
        std::erase_if(path_states_, [&](const PathState& ps) { return ps.lsp_name == name; });
        return;
    }
    std::erase_if(resv_states_, [&](const ResvState& rs) { return rs.lsp_name == name; });
}

void Rsvp::act_sender_start_session() {}

void Rsvp::act_lsp_fail_rec() {
    if (nd_ == nullptr) return;
    const bool recovery = intrpt().type == process::IntrptType::Recover;
    ip::RouteApi api = ip::RouteApi::attach(module().node());
    std::int32_t iface = kNoOutgoingInterface;
    if (api.attached()) iface = api.last_event().iface_index;
    for (PathState& ps : path_states_) {
        if (ps.out_intf_list.empty()) continue;
        if (iface != kNoOutgoingInterface && ps.out_intf_list.front().first != iface) continue;
        if (recovery) continue;
        // At the head end a failure ends in a switchover.
        const process::ObjId objid = ps.lsp_objid;
        (void)op_intrpt_schedule_call(module().now(), r::RSVPC_LSP_RETRY_BEFORE_TIMER_EXPIRY,
                                      [this, objid](void*) {
                                          start_lsp_switchover(objid, r::RSVPC_LSP_RETRY_BEFORE_TIMER_EXPIRY);
                                      },
                                      nullptr);
        break;
    }
}

}  // namespace netlab::mpls
