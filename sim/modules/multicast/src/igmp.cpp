#include "netlab/multicast/igmp.hpp"

#include <string>
#include <utility>

namespace netlab::multicast {

using namespace netlab::process;
using namespace netlab::process::kp;

bool woken_by_kernel(const Process& p) { return p.invoke_mode() == InvokeMode::Indirect; }
bool invoked_by_parent(const Process& p) { return p.invoke_mode() == InvokeMode::Direct; }

namespace {

SimTime now_time() { return op_sim_time().value_or(SimTime{}); }
double now_sec() { return op_sim_time_sec().value_or(0.0); }
ProId own_id(const Process& p) { return op_pro_id(p.self()).value_or(kInvalidProId); }

// A failed node's modules are disabled, so it neither sends nor receives (spec 20.1, correction
// 29.11): the reference kernel does that for every module of the node at once. The dispatch
// already drops every arrival and every outgoing datagram, and PIM-SM cancels its own timers;
// the three IGMP models ask this before they build a message, write a statistic or notify
// PIM-SM, so a self interrupt that fires while the node is down does nothing observable, and a
// periodic timer re-arms instead of being lost.
bool node_down(const McastNode* n) { return n != nullptr && n->node_failed; }

}  // namespace

// =================================================================================================
// ip_igmp_host (spec 10)
// =================================================================================================
const FsmDef& IgmpHost::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelIgmpHost);
        d.initial = "INIT";
        d.states = {
            {"INIT", true, "init_enter", "", "initialise; register the protocol name igmp"},
            {"IDLE", false, "", "idle_exit", "the only blocking state; decodes the event"},
            {"JOIN", true, "join_enter", "", "an application joined a group"},
            {"QUERY", true, "query_enter", "", "a membership query arrived"},
            {"TIMER", true, "timer_enter", "", "a report delay timer expired"},
            {"REPORT", true, "report_enter", "", "another host reported: report suppression"},
            {"LEAVE", true, "leave_enter", "", "an application left a group"},
            // OPNET has no default transition out of IDLE and ends the simulation from the exit
            // executive instead; a state makes that reachable without an engine error.
            {"ERROR", true, "error_enter", "", "an invalid event has occurred"},
        };
        d.transitions = {
            {"INIT", "IDLE", "", "", "tr_0"},
            {"IDLE", "JOIN", "is_join", "", "JOIN_GROUP"},
            {"IDLE", "LEAVE", "is_leave", "", "LEAVE_GROUP"},
            {"IDLE", "QUERY", "is_query", "", "QUERY_RECVD"},
            {"IDLE", "REPORT", "is_report", "", "REPORT_RECVD"},
            {"IDLE", "TIMER", "is_timer", "", "DELAY_TIMER_EXPD"},
            {"IDLE", "ERROR", "default", "", "tr_invalid"},
            {"JOIN", "IDLE", "", "", "tr_1"},
            {"QUERY", "IDLE", "", "", "tr_2"},
            {"TIMER", "IDLE", "", "", "tr_3"},
            {"REPORT", "IDLE", "", "", "tr_4"},
            {"LEAVE", "IDLE", "", "", "tr_5"},
            {"ERROR", "IDLE", "", "", "tr_6"},
        };
        // Spec 9.2 and 9.3: `IGMP Parameters` plus the `IGMP Sim Efficiency` simulation
        // attribute, the only attribute interface the reference's `ip_igmp_host.pr.m` declares.
        // `apply_attribute_overrides` (src/igmp_attrs.cpp) is what reads them into `McastSetup`.
        d.attributes = igmp_host_attribute_defs();
        d.doc = "the IGMP host side: group memberships, reports, leaves and query answers";
        return d;
    }();
    return def;
}

void IgmpHost::bind(Binder& b) {
    b.exec("init_enter", &IgmpHost::init_enter);
    b.exec("idle_exit", &IgmpHost::idle_exit);
    b.exec("join_enter", &IgmpHost::join_enter);
    b.exec("query_enter", &IgmpHost::query_enter);
    b.exec("timer_enter", &IgmpHost::timer_enter);
    b.exec("report_enter", &IgmpHost::report_enter);
    b.exec("leave_enter", &IgmpHost::leave_enter);
    b.exec("error_enter", &IgmpHost::error_enter);
    b.cond("is_join", &IgmpHost::is_join);
    b.cond("is_leave", &IgmpHost::is_leave);
    b.cond("is_query", &IgmpHost::is_query);
    b.cond("is_report", &IgmpHost::is_report);
    b.cond("is_timer", &IgmpHost::is_timer);
}

void IgmpHost::init_enter() {
    node_ = static_cast<McastNode*>(parmem());
    if (node_ == nullptr) {
        (void)op_sim_end("ip_igmp_host: no parent-to-child memory was installed");
        return;
    }
    stats_.sent_bits =
        op_stat_reg(stat_name::igmp_host_sent_bits, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    stats_.sent_pkts =
        op_stat_reg(stat_name::igmp_host_sent_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    stats_.rcvd_bits =
        op_stat_reg(stat_name::igmp_host_rcvd_bits, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    stats_.rcvd_pkts =
        op_stat_reg(stat_name::igmp_host_rcvd_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    grps_.assign(node_->iface_count(), {});
    (void)op_pro_registry_register("igmp");
    (void)op_pro_registry_attr_set(self(), "protocol", AttrValue{std::string("igmp")});
}

void IgmpHost::idle_exit() {
    code_ = Code::Invalid;
    msg_.reset();
    if (node_ == nullptr) return;
    if (woken_by_kernel(*this)) {
        if (intrpt().type == IntrptType::Self) code_ = Code::DelayTimerExpd;
        return;
    }
    McastPtc& ptc = node_->ptc;
    switch (ptc.type) {
        case McastPtcType::AppJoin:
            req_group_ = ptc.ip_grp_addr;
            req_iface_ = ptc.major_port;
            code_ = Code::JoinGroup;
            return;
        case McastPtcType::AppLeave:
            req_group_ = ptc.ip_grp_addr;
            req_iface_ = ptc.major_port;
            code_ = Code::LeaveGroup;
            return;
        case McastPtcType::IgmpMessage: break;
    }
    if (!ptc.child_pkptr.has_value()) return;
    packet::Packet dgram = std::move(*ptc.child_pkptr);
    ptc.child_pkptr.reset();
    arrival_iface_ = ptc.major_port;
    auto inner = dgram.decapsulate();
    (void)op_pk_destroy(dgram);  // the datagram is discarded here (spec 10.2)
    if (!inner.has_value()) return;
    // The two received statistics are written in the decoder, before the type is even known.
    write_rate(stats_.rcvd_bits, static_cast<double>(inner->size_bits()));
    write_rate(stats_.rcvd_pkts, 1);
    const auto m = igmp_get(*inner);
    (void)op_pk_destroy(*inner);
    if (!m.has_value()) return;
    msg_ = *m;
    if (m->is_query()) {
        code_ = Code::QueryRecvd;
    } else if (m->type == IgmpType::MembershipReport) {
        code_ = Code::ReportRecvd;
    }
    // A leave-group message received by a host leaves the code invalid, which is fatal.
}

void IgmpHost::error_enter() {
    (void)op_sim_end("ip_igmp_host: an invalid event has occurred", node_ != nullptr ? node_->setup.node_name : "");
}

const IgmpHostGrp* IgmpHost::find(netaddr::Ipv4Address group, std::int32_t iface) const {
    if (iface < 0 || static_cast<std::size_t>(iface) >= grps_.size()) return nullptr;
    for (const IgmpHostGrp& e : grps_[static_cast<std::size_t>(iface)])
        if (e.group == group) return &e;
    return nullptr;
}

IgmpHostGrp* IgmpHost::find_mut(netaddr::Ipv4Address group, std::int32_t iface) {
    if (iface < 0 || static_cast<std::size_t>(iface) >= grps_.size()) return nullptr;
    for (IgmpHostGrp& e : grps_[static_cast<std::size_t>(iface)])
        if (e.group == group) return &e;
    return nullptr;
}

void IgmpHost::join_enter() { join_group(req_group_, req_iface_); }
void IgmpHost::leave_enter() { leave_group(req_group_, req_iface_); }

void IgmpHost::join_group(netaddr::Ipv4Address group, std::int32_t iface) {
    if (iface < 0 || static_cast<std::size_t>(iface) >= grps_.size()) {
        log_internal("a join named interface " + std::to_string(iface) + ", which this node does not have");
        return;
    }
    if (IgmpHostGrp* e = find_mut(group, iface); e != nullptr) {
        ++e->num_of_apps;  // nothing is sent
        return;
    }
    IgmpHostGrp fresh;
    fresh.group = group;
    fresh.iface = iface;
    fresh.num_of_apps = 1;
    fresh.delay_timer_id = next_timer_id_++;
    fresh.unsolicited_count = node_->setup.igmp_host.robustness - 1;
    fresh.report_sent = true;
    fresh.timer_on = false;
    if (!node_->setup.igmp_sim_efficiency) {
        fresh.timer_on = true;
        const auto ev = op_intrpt_schedule_self(now_sec() + node_->setup.igmp_host.unsolicited_report_interval,
                                                fresh.delay_timer_id);
        if (ev) fresh.delay_timer = *ev;
    } else {
        // With simulation efficiency on, exactly one unsolicited report is sent.
        fresh.unsolicited_count = 0;
    }
    grps_[static_cast<std::size_t>(iface)].push_back(fresh);
    send_report(grps_[static_cast<std::size_t>(iface)].back());
}

void IgmpHost::leave_group(netaddr::Ipv4Address group, std::int32_t iface) {
    if (iface < 0 || static_cast<std::size_t>(iface) >= grps_.size()) {
        log_internal("a leave named interface " + std::to_string(iface) + ", which this node does not have");
        return;
    }
    auto& list = grps_[static_cast<std::size_t>(iface)];
    for (auto it = list.begin(); it != list.end(); ++it) {
        if (it->group != group) continue;
        --it->num_of_apps;
        if (it->num_of_apps > 0) return;
        IgmpHostGrp copy = *it;
        if (copy.timer_on) (void)op_ev_cancel_if_pending(it->delay_timer);
        list.erase(it);
        // A leave is sent ONLY if this host sent the most recent report for the group.
        if (copy.report_sent) send_leave(copy);
        return;
    }
    log_internal("a leave named group " + group.to_string() + " on interface " + std::to_string(iface) +
                 ", which this node has no record of: ignored");
}

void IgmpHost::query_enter() {
    if (!msg_.has_value()) return;
    const double max_resp = msg_->max_resp_seconds();
    if (msg_->is_group_specific_query()) {
        // OPNET dereferences a null record for a group it has not joined; we ignore the query.
        if (IgmpHostGrp* e = find_mut(msg_->group, arrival_iface_); e != nullptr) start_delay_timer(*e, max_resp);
        return;
    }
    if (arrival_iface_ < 0 || static_cast<std::size_t>(arrival_iface_) >= grps_.size()) return;
    for (IgmpHostGrp& e : grps_[static_cast<std::size_t>(arrival_iface_)]) start_delay_timer(e, max_resp);
}

void IgmpHost::start_delay_timer(IgmpHostGrp& e, double max_resp) {
    // Exactly one draw per group per query, written as `max_resp - uniform(max_resp)` so the
    // result lies in (0, max_resp] and is never 0 (spec 10.5.1).
    const double u = op_dist_uniform(max_resp).value_or(0.0);
    const double t = max_resp - u;
    if (e.timer_on) {
        const double remaining = (op_ev_time(e.delay_timer) - now_time()).seconds();
        if (remaining <= t) return;  // leave the running timer alone
        (void)op_ev_cancel_if_pending(e.delay_timer);
    }
    e.timer_on = true;
    const auto ev = op_intrpt_schedule_self(now_sec() + t, e.delay_timer_id);
    if (ev) e.delay_timer = *ev;
}

void IgmpHost::cancel_delay_timer(IgmpHostGrp& e) {
    if (!e.timer_on) return;
    (void)op_ev_cancel_if_pending(e.delay_timer);
    e.timer_on = false;
}

void IgmpHost::timer_enter() {
    const int code = op_intrpt_code().value_or(-1);
    for (std::size_t i = 0; i < grps_.size(); ++i) {
        for (IgmpHostGrp& e : grps_[i]) {
            if (e.delay_timer_id != code) continue;
            e.timer_on = false;
            if (node_down(node_)) {
                // A response to a query that arrived before the failure; nothing can go out and
                // the query is long gone, so the repeat count is dropped with it.
                e.unsolicited_count = 0;
                return;
            }
            if (e.unsolicited_count > 0) {
                --e.unsolicited_count;
                if (e.unsolicited_count > 0) {
                    e.timer_on = true;
                    const auto ev = op_intrpt_schedule_self(
                        now_sec() + node_->setup.igmp_host.unsolicited_report_interval, e.delay_timer_id);
                    if (ev) e.delay_timer = *ev;
                }
            }
            e.report_sent = true;
            send_report(e);
            return;
        }
    }
    log_internal("a delay timer expired but no group record carries that timer id: ignored");
}

void IgmpHost::report_enter() {
    if (!msg_.has_value()) return;
    IgmpHostGrp* e = find_mut(msg_->group, arrival_iface_);
    if (e == nullptr) {
        log_internal("a report named group " + msg_->group.to_string() + " on interface " +
                     std::to_string(arrival_iface_) + ", which this node has no record of: ignored");
        return;
    }
    cancel_delay_timer(*e);
    e->report_sent = false;
    // Deliberate: once any other host has reported, this host gives up its unsolicited repeats.
    e->unsolicited_count = 0;
}

void IgmpHost::send_report(const IgmpHostGrp& e) {
    IgmpMsg m;
    m.type = IgmpType::MembershipReport;
    m.max_resp_time = 0;
    m.group = e.group;
    send_message(m, e.group, e.iface);
    ++reports_sent_;
}

void IgmpHost::send_leave(const IgmpHostGrp& e) {
    IgmpMsg m;
    m.type = IgmpType::LeaveGroup;
    m.max_resp_time = 0;
    m.group = e.group;
    send_message(m, kAllRouters, e.iface);
    ++leaves_sent_;
}

void IgmpHost::send_message(const IgmpMsg& m, netaddr::Ipv4Address dest, std::int32_t iface) {
    if (node_down(node_)) return;  // a failed node sends nothing and counts nothing
    write_rate(stats_.sent_bits, static_cast<double>(kIgmpMsgBits));
    write_rate(stats_.sent_pkts, 1);
    auto dgram = build_igmp_dgram(m, dest);
    if (!dgram.has_value()) return;
    child_send_dgram(*node_, own_id(*this), std::move(*dgram), iface);
}

void IgmpHost::log_internal(std::string text) {
    if (node_ != nullptr) node_->log.write(LogKind::IgmpHostInternalError, now_time(), std::move(text));
}

// =================================================================================================
// ip_igmp_rte_intf (spec 11)
// =================================================================================================
const FsmDef& IgmpRouterIface::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelIgmpRteIntf);
        d.initial = "INIT";
        d.states = {
            {"INIT", true, "init_enter", "init_exit", "read the IGMP attributes of this interface"},
            {"START", false, "", "start_exit", "waits for the multicast start time"},
            {"QUERIER", false, "", "querier_exit", "this interface is the querier"},
            {"NON-QUERIER", false, "", "non_querier_exit", "another router is the querier"},
            {"REPORT_RECVD", true, "report_recvd_enter", "", "find or create the per-group child"},
            {"QUERY_RECVD", true, "query_recvd_enter", "", "become a non-querier"},
        };
        d.transitions = {
            {"INIT", "START", "", "", "tr_0"},
            {"START", "QUERIER", "is_start", "", "START_INTERRUPT"},
            {"START", "START", "default", "", "tr_1"},
            {"QUERIER", "REPORT_RECVD", "is_report", "", "REPORT_RECVD"},
            {"QUERIER", "QUERY_RECVD", "is_query_lower", "", "QUERY_FRM_RTE_WITH_LOWER_ADDR"},
            {"QUERIER", "QUERIER", "is_query_timer", "query_timer_expired", "QUERY_TIMER_EXPD"},
            {"QUERIER", "QUERIER", "is_leave", "leave_received", "LEAVE_RECVD"},
            {"QUERIER", "QUERIER", "default", "", "tr_2"},
            {"NON-QUERIER", "REPORT_RECVD", "is_report", "", "REPORT_RECVD"},
            {"NON-QUERIER", "QUERY_RECVD", "is_query_lower", "", "QUERY_FRM_RTE_WITH_LOWER_ADDR"},
            {"NON-QUERIER", "QUERIER", "is_other_querier_timer", "", "OTHER_QUERIER_PRES_TIMER_EXPD"},
            {"NON-QUERIER", "NON-QUERIER", "is_gs_query", "gs_query_received", "GS_QUERY_RECVD"},
            {"NON-QUERIER", "NON-QUERIER", "default", "", "tr_3"},
            {"REPORT_RECVD", "QUERIER", "prev_querier", "", "PREV_STATE_QUERIER"},
            {"REPORT_RECVD", "NON-QUERIER", "prev_non_querier", "", "PREV_STATE_NON_QUERIER"},
            {"QUERY_RECVD", "NON-QUERIER", "", "", "tr_4"},
        };
        d.doc = "the per-interface IGMP router side: querier election, queries, demultiplexing";
        return d;
    }();
    return def;
}

void IgmpRouterIface::bind(Binder& b) {
    b.exec("init_enter", &IgmpRouterIface::init_enter);
    b.exec("init_exit", &IgmpRouterIface::init_exit);
    b.exec("start_exit", &IgmpRouterIface::start_exit);
    b.exec("querier_exit", &IgmpRouterIface::querier_exit);
    b.exec("non_querier_exit", &IgmpRouterIface::non_querier_exit);
    b.exec("query_recvd_enter", &IgmpRouterIface::query_recvd_enter);
    b.exec("report_recvd_enter", &IgmpRouterIface::report_recvd_enter);
    b.exec("query_timer_expired", &IgmpRouterIface::query_timer_expired);
    b.exec("leave_received", &IgmpRouterIface::leave_received);
    b.exec("gs_query_received", &IgmpRouterIface::gs_query_received);
    b.cond("is_start", &IgmpRouterIface::is_start);
    b.cond("is_report", &IgmpRouterIface::is_report);
    b.cond("is_leave", &IgmpRouterIface::is_leave);
    b.cond("is_gs_query", &IgmpRouterIface::is_gs_query);
    b.cond("is_query_lower", &IgmpRouterIface::is_query_lower);
    b.cond("is_query_timer", &IgmpRouterIface::is_query_timer);
    b.cond("is_other_querier_timer", &IgmpRouterIface::is_other_querier_timer);
    b.cond("prev_querier", &IgmpRouterIface::prev_querier);
    b.cond("prev_non_querier", &IgmpRouterIface::prev_non_querier);
}

void IgmpRouterIface::init_enter() {
    node_ = static_cast<McastNode*>(parmem());
    void* am = argmem();
    if (node_ == nullptr || am == nullptr) {
        (void)op_sim_end("ip_igmp_rte_intf: no argument memory was passed by the parent");
        return;
    }
    arg_ = *static_cast<const IgmpIfaceArg*>(am);
    const IgmpSubifaceRow* sub = nullptr;
    const IgmpIfaceRow* row = find_igmp_row(node_->setup.igmp_router, arg_.intf_name, &sub);
    timers_ = resolve_igmp_timers(node_->setup.igmp_router.router_wide, row, sub);
    if (timers_.response_time_clamped) {
        node_->log.write(LogKind::IgmpRouterConfigWarning, now_time(),
                         "Query Response Time exceeds Query Interval on " + arg_.intf_name +
                             "; the query interval value is used instead");
    }
    initial_query_msg_count_ = timers_.startup_query_count;
    stats_.sent_bits =
        op_stat_reg(stat_name::igmp_rte_sent_bits, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    stats_.sent_pkts =
        op_stat_reg(stat_name::igmp_rte_sent_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    stats_.rcvd_bits =
        op_stat_reg(stat_name::igmp_rte_rcvd_bits, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    stats_.rcvd_pkts =
        op_stat_reg(stat_name::igmp_rte_rcvd_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    (void)op_pro_registry_register("igmp");
    (void)op_pro_registry_attr_set(self(), "protocol", AttrValue{std::string("igmp")});
}

void IgmpRouterIface::init_exit() {
    (void)op_intrpt_schedule_self(now_sec() + arg_.start_time, kCodeIgmpQueryTimer);
}

void IgmpRouterIface::start_exit() {
    if (woken_by_kernel(*this)) {
        code_ = Code::StartInterrupt;
        // Every interface process starts as the querier and immediately sends a general query.
        send_query();
        --initial_query_msg_count_;
        if (!node_->setup.igmp_sim_efficiency)
            start_timer(kCodeIgmpQueryTimer, static_cast<double>(timers_.startup_query_interval));
        (void)op_pro_tag_set(self(), "igmp " + arg_.address.to_string());
        notify_pim_static_groups();
        querier_ = true;
        prev_querier_ = true;
        return;
    }
    code_ = Code::Default;
    // Before the start time an indirect invocation means IP handed over an IGMP datagram.
    if (node_->ptc.child_pkptr.has_value()) {
        packet::Packet dgram = std::move(*node_->ptc.child_pkptr);
        node_->ptc.child_pkptr.reset();
        (void)op_pk_destroy(dgram);
    }
    if (!start_drop_logged_) {
        start_drop_logged_ = true;
        node_->log.write(LogKind::IpNotification, now_time(),
                         "an IGMP datagram arrived on " + arg_.intf_name + " before the multicast start time " +
                             std::to_string(arg_.start_time) + " s and was dropped");
    }
}

void IgmpRouterIface::decode() {
    code_ = Code::Default;
    msg_.reset();
    msg_pk_.reset();
    if (woken_by_kernel(*this)) {
        if (intrpt().type != IntrptType::Self) return;
        const int c = op_intrpt_code().value_or(-1);
        if (c == kCodeIgmpQueryTimer) code_ = Code::QueryTimerExpd;
        if (c == kCodeIgmpOtherQuerierTimer) code_ = Code::OtherQuerierPresTimerExpd;
        return;
    }
    McastPtc& ptc = node_->ptc;
    if (!ptc.child_pkptr.has_value()) return;
    packet::Packet dgram = std::move(*ptc.child_pkptr);
    ptc.child_pkptr.reset();
    auto inner = dgram.decapsulate();
    const auto d = ip::dgram_get(dgram);
    const netaddr::Ipv4Address src = d ? d->src : netaddr::Ipv4Address{};
    (void)op_pk_destroy(dgram);
    if (!inner.has_value()) return;
    write_rate(stats_.rcvd_bits, static_cast<double>(inner->size_bits()));
    write_rate(stats_.rcvd_pkts, 1);
    const auto m = igmp_get(*inner);
    if (!m.has_value()) {
        (void)op_pk_destroy(*inner);
        return;
    }
    msg_ = *m;
    switch (m->type) {
        case IgmpType::MembershipQuery:
            if (m->is_group_specific_query()) {
                // A group-specific query from a higher address is ignored.
                if (compare_fast(arg_.address, src) < 0) {
                    log_internal("a group-specific query arrived from the higher address " + src.to_string() +
                                 ": ignored");
                    (void)op_pk_destroy(*inner);
                    break;
                }
                code_ = Code::GsQueryRecvd;
                msg_pk_ = std::move(*inner);
                break;
            }
            if (compare_fast(arg_.address, src) > 0) code_ = Code::QueryFromLowerAddr;
            (void)op_pk_destroy(*inner);  // a query carries no further state
            break;
        case IgmpType::MembershipReport:
            code_ = Code::ReportRecvd;
            msg_pk_ = std::move(*inner);
            break;
        case IgmpType::LeaveGroup:
            code_ = Code::LeaveRecvd;
            msg_pk_ = std::move(*inner);
            break;
        case IgmpType::Invalid: (void)op_pk_destroy(*inner); break;
    }
}

void IgmpRouterIface::querier_exit() {
    prev_querier_ = true;
    querier_ = true;
    decode();
    // A leave is acted on only here; a group-specific query only in NON-QUERIER (spec 11.1).
}

void IgmpRouterIface::non_querier_exit() {
    prev_querier_ = false;
    querier_ = false;
    decode();
    if (code_ != Code::OtherQuerierPresTimerExpd) return;
    // The work happens here, before the transition back to QUERIER (spec 11.3).
    send_query();
    initial_query_msg_count_ = 0;
    if (!node_->setup.igmp_sim_efficiency)
        start_timer(kCodeIgmpQueryTimer, static_cast<double>(timers_.query_interval));
    querier_ = true;
}

void IgmpRouterIface::query_recvd_enter() {
    if (query_timer_on_ || other_querier_timer_on_) {
        (void)op_ev_cancel_if_pending(timer_);
        query_timer_on_ = false;
        other_querier_timer_on_ = false;
    }
    // With IGMP Sim Efficiency enabled the other-querier-present timer is never started, so a
    // router that has once heard a lower-addressed querier stays a non-querier for the run.
    if (!node_->setup.igmp_sim_efficiency)
        start_timer(kCodeIgmpOtherQuerierTimer, static_cast<double>(timers_.querier_timeout));
    querier_ = false;
}

void IgmpRouterIface::query_timer_expired() {
    if (node_down(node_)) {
        // Nothing goes out and no startup query is consumed; the timer is re-armed so the
        // process is querying again once the node recovers.
        start_timer(kCodeIgmpQueryTimer, static_cast<double>(initial_query_msg_count_ > 0
                                                                 ? timers_.startup_query_interval
                                                                 : timers_.query_interval));
        return;
    }
    send_query();
    --initial_query_msg_count_;
    if (initial_query_msg_count_ > 0) {
        start_timer(kCodeIgmpQueryTimer, static_cast<double>(timers_.startup_query_interval));
    } else {
        start_timer(kCodeIgmpQueryTimer, static_cast<double>(timers_.query_interval));
    }
}

void IgmpRouterIface::start_timer(int code, double seconds) {
    (void)op_ev_cancel_if_pending(timer_);
    query_timer_on_ = false;
    other_querier_timer_on_ = false;
    const auto ev = op_intrpt_schedule_self(now_sec() + seconds, code);
    if (!ev) return;
    timer_ = *ev;
    if (code == kCodeIgmpQueryTimer) {
        query_timer_on_ = true;
    } else {
        other_querier_timer_on_ = true;
    }
}

void IgmpRouterIface::send_query() {
    if (node_down(node_)) return;  // a failed node sends nothing and counts nothing
    IgmpMsg m;
    m.type = IgmpType::MembershipQuery;
    // The unit defect of spec 11.4: `Query Response Time` is written in SECONDS into a field the
    // host reads as tenths of a second, so the hosts' report spread is one tenth of it.
    m.max_resp_time = timers_.query_response_time;
    m.group = netaddr::Ipv4Address{};  // a general query
    write_rate(stats_.sent_bits, static_cast<double>(kIgmpMsgBits));
    write_rate(stats_.sent_pkts, 1);
    auto dgram = build_igmp_dgram(m, kAllSystems);
    if (!dgram.has_value()) return;
    ++general_queries_;
    child_send_dgram(*node_, own_id(*this), std::move(*dgram), arg_.iface);
}

void IgmpRouterIface::notify_pim_static_groups() {
    if (!arg_.pim_sm.valid()) return;
    for (const netaddr::Ipv4Address g : timers_.membership_groups) {
        PimArg arg;
        arg.kind = PimArg::Kind::Notify;
        arg.notify.type = MemberChange::Plus;
        arg.notify.grp_addr = g;
        arg.notify.intf_num = kLocalGroupIface;
        (void)op_pro_invoke(arg_.pim_sm, &arg);
    }
}

IgmpGrpElem* IgmpRouterIface::find_child(netaddr::Ipv4Address group) {
    for (IgmpGrpElem& e : children_)
        if (e.group == group) return &e;
    return nullptr;
}

void IgmpRouterIface::invoke_child(IgmpGrpElem& e, packet::Packet msg) {
    node_->ptc.child_pkptr = std::move(msg);
    (void)op_pro_invoke(e.child, nullptr);
    if (node_->ptc.child_pkptr.has_value()) {
        packet::Packet left = std::move(*node_->ptc.child_pkptr);
        node_->ptc.child_pkptr.reset();
        (void)op_pk_destroy(left);
    }
}

void IgmpRouterIface::report_recvd_enter() {
    if (!msg_.has_value() || !msg_pk_.has_value()) return;
    const netaddr::Ipv4Address group = msg_->group;
    if (IgmpGrpElem* e = find_child(group); e != nullptr) {
        packet::Packet msg = std::move(*msg_pk_);
        msg_pk_.reset();
        invoke_child(*e, std::move(msg));
        return;
    }
    const auto h = op_pro_create(kModelIgmpRteGrp, node_);
    if (!h) {
        packet::Packet msg = std::move(*msg_pk_);
        msg_pk_.reset();
        (void)op_pk_destroy(msg);
        return;
    }
    IgmpGroupArg garg;
    garg.group = group;
    garg.iface = arg_.iface;
    garg.pim_sm = arg_.pim_sm;
    garg.timers = timers_;
    garg.sim_efficiency = node_->setup.igmp_sim_efficiency;
    garg.stats = stats_;
    garg.parent_list = &children_;
    node_->ptc.child_pkptr = std::move(*msg_pk_);
    msg_pk_.reset();
    (void)op_pro_invoke(*h, &garg);
    if (node_->ptc.child_pkptr.has_value()) {
        packet::Packet left = std::move(*node_->ptc.child_pkptr);
        node_->ptc.child_pkptr.reset();
        (void)op_pk_destroy(left);
    }
    children_.push_back(IgmpGrpElem{group, *h});
}

void IgmpRouterIface::leave_received() {
    if (!msg_.has_value() || !msg_pk_.has_value()) return;
    IgmpGrpElem* e = find_child(msg_->group);
    packet::Packet msg = std::move(*msg_pk_);
    msg_pk_.reset();
    if (e == nullptr) {
        log_internal("a leave named group " + msg_->group.to_string() + ", which this interface has no child for: "
                     "ignored");
        (void)op_pk_destroy(msg);
        return;
    }
    invoke_child(*e, std::move(msg));
}

void IgmpRouterIface::gs_query_received() {
    if (!msg_.has_value() || !msg_pk_.has_value()) return;
    IgmpGrpElem* e = find_child(msg_->group);
    packet::Packet msg = std::move(*msg_pk_);
    msg_pk_.reset();
    if (e == nullptr) {
        log_internal("a group-specific query named group " + msg_->group.to_string() +
                     ", which this interface has no child for: ignored");
        (void)op_pk_destroy(msg);
        return;
    }
    invoke_child(*e, std::move(msg));
}

void IgmpRouterIface::log_internal(std::string text) {
    if (node_ != nullptr) node_->log.write(LogKind::IgmpRouterInternalError, now_time(), std::move(text));
}

// =================================================================================================
// ip_igmp_rte_grp (spec 12)
// =================================================================================================
const FsmDef& IgmpRouterGroup::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelIgmpRteGrp);
        d.initial = "INIT";
        d.states = {
            {"INIT", true, "init_enter", "init_exit", "read the argument memory; compute timer*"},
            {"MEMBERS PRESENT", false, "", "members_present_exit", "the group has members on this interface"},
            {"CHECKING MEMBERS", false, "", "checking_members_exit", "the last-member query procedure runs"},
            {"REXMT_TIMER_EXPD", true, "rexmt_enter", "", "retransmit the group-specific query"},
            {"LEAVE_RECVD", true, "leave_enter", "", "start the last-member query procedure"},
            {"GS_QUERY_RECVD", true, "gs_query_enter", "", "the querier asked about this group"},
            {"REPORT_RECVD", true, "report_enter", "", "a member answered"},
        };
        d.transitions = {
            {"INIT", "MEMBERS PRESENT", "", "", "tr_0"},
            {"MEMBERS PRESENT", "REPORT_RECVD", "is_report", "", "REPORT_RECVD"},
            {"MEMBERS PRESENT", "LEAVE_RECVD", "is_leave", "", "LEAVE_RECVD"},
            {"MEMBERS PRESENT", "GS_QUERY_RECVD", "is_gs_query", "", "GS_QUERY_RECVD"},
            // OPNET has no default here and ends the simulation instead; we ignore the event and
            // write a log entry (deviation 26.4m).
            {"MEMBERS PRESENT", "MEMBERS PRESENT", "default", "", "tr_ignored_1"},
            {"CHECKING MEMBERS", "REXMT_TIMER_EXPD", "is_rexmt", "", "REXMT_TIMER_EXPD"},
            {"CHECKING MEMBERS", "REPORT_RECVD", "is_report", "", "REPORT_RECVD"},
            {"CHECKING MEMBERS", "CHECKING MEMBERS", "default", "", "tr_ignored_2"},
            {"REXMT_TIMER_EXPD", "CHECKING MEMBERS", "", "", "tr_1"},
            {"LEAVE_RECVD", "CHECKING MEMBERS", "", "", "tr_2"},
            {"GS_QUERY_RECVD", "CHECKING MEMBERS", "", "", "tr_3"},
            {"REPORT_RECVD", "MEMBERS PRESENT", "", "", "tr_4"},
        };
        d.doc = "the per-(interface, group) IGMP membership state machine";
        return d;
    }();
    return def;
}

void IgmpRouterGroup::bind(Binder& b) {
    b.exec("init_enter", &IgmpRouterGroup::init_enter);
    b.exec("init_exit", &IgmpRouterGroup::init_exit);
    b.exec("members_present_exit", &IgmpRouterGroup::members_present_exit);
    b.exec("checking_members_exit", &IgmpRouterGroup::checking_members_exit);
    b.exec("rexmt_enter", &IgmpRouterGroup::rexmt_enter);
    b.exec("leave_enter", &IgmpRouterGroup::leave_enter);
    b.exec("gs_query_enter", &IgmpRouterGroup::gs_query_enter);
    b.exec("report_enter", &IgmpRouterGroup::report_enter);
    b.cond("is_report", &IgmpRouterGroup::is_report);
    b.cond("is_leave", &IgmpRouterGroup::is_leave);
    b.cond("is_gs_query", &IgmpRouterGroup::is_gs_query);
    b.cond("is_rexmt", &IgmpRouterGroup::is_rexmt);
}

void IgmpRouterGroup::init_enter() {
    node_ = static_cast<McastNode*>(parmem());
    void* am = argmem();
    if (node_ == nullptr || am == nullptr) {
        (void)op_sim_end("ip_igmp_rte_grp: no argument memory was passed by the parent");
        return;
    }
    arg_ = *static_cast<const IgmpGroupArg*>(am);
    timer_star_ = arg_.timers.timer_star();
}

void IgmpRouterGroup::init_exit() {
    // This is where the FIRST report is actually processed (spec 12.1).
    notify_router(MemberChange::Plus);
    if (!arg_.sim_efficiency) start_group_timer(static_cast<double>(arg_.timers.group_membership_interval));
    (void)op_pro_tag_set(self(), "igmp group " + arg_.group.to_string());
    if (node_->ptc.child_pkptr.has_value()) {
        packet::Packet msg = std::move(*node_->ptc.child_pkptr);
        node_->ptc.child_pkptr.reset();
        (void)op_pk_destroy(msg);
    }
}

void IgmpRouterGroup::decode() {
    code_ = Code::Invalid;
    max_resp_ = 0;
    if (woken_by_kernel(*this)) {
        if (intrpt().type != IntrptType::Self) return;
        const int c = op_intrpt_code().value_or(-1);
        if (c == kCodeIgmpGroupTimer) code_ = Code::GroupTimerExpd;
        if (c == kCodeIgmpRexmtTimer) code_ = Code::RexmtTimerExpd;
        return;
    }
    if (!node_->ptc.child_pkptr.has_value()) return;
    packet::Packet pk = std::move(*node_->ptc.child_pkptr);
    node_->ptc.child_pkptr.reset();
    if (const auto m = igmp_get(pk); m.has_value()) {
        if (m->is_query()) {
            if (m->is_group_specific_query()) {
                max_resp_ = m->max_resp_time;
                code_ = Code::GsQueryRecvd;
            }
        } else if (m->type == IgmpType::MembershipReport) {
            code_ = Code::ReportRecvd;
        } else if (m->type == IgmpType::LeaveGroup) {
            code_ = Code::LeaveRecvd;
        }
    }
    (void)op_pk_destroy(pk);
}

bool IgmpRouterGroup::handle_destroy_paths(bool in_checking_members) {
    const bool immediate_leave = !in_checking_members && arg_.sim_efficiency && code_ == Code::LeaveRecvd;
    if (code_ != Code::GroupTimerExpd && !immediate_leave) return false;
    if (node_down(node_)) {
        // The membership of a node that is down must not expire: the reference kernel would not
        // have delivered this interrupt at all. The timer is re-armed instead of being lost, so
        // the child is alive again when the node recovers.
        start_group_timer(static_cast<double>(arg_.timers.group_membership_interval));
        return true;
    }
    notify_router(MemberChange::Minus);
    if (arg_.parent_list != nullptr) {
        auto& list = *arg_.parent_list;
        for (auto it = list.begin(); it != list.end(); ++it) {
            if (it->group != arg_.group) continue;
            list.erase(it);
            break;
        }
    }
    cancel_rexmt_timer();
    destroy_self();
    return true;
}

void IgmpRouterGroup::members_present_exit() {
    decode();
    if (handle_destroy_paths(false)) return;
    if (code_ == Code::ReportRecvd || code_ == Code::LeaveRecvd || code_ == Code::GsQueryRecvd) return;
    log_internal("an unexpected event in MEMBERS PRESENT for group " + arg_.group.to_string() + " was ignored");
}

void IgmpRouterGroup::checking_members_exit() {
    decode();
    if (handle_destroy_paths(true)) return;
    if (code_ == Code::ReportRecvd || code_ == Code::RexmtTimerExpd) return;
    log_internal("an unexpected event in CHECKING MEMBERS for group " + arg_.group.to_string() + " was ignored");
}

void IgmpRouterGroup::rexmt_enter() {
    start_rexmt_timer();
    send_gs_query();
}

void IgmpRouterGroup::leave_enter() {
    start_group_timer(timer_star_);
    start_rexmt_timer();
    send_gs_query();
}

void IgmpRouterGroup::gs_query_enter() {
    if (arg_.sim_efficiency) return;
    const double seconds = (static_cast<double>(max_resp_) / 10.0) * static_cast<double>(arg_.timers.last_member_query_count);
    start_group_timer(seconds);
}

void IgmpRouterGroup::report_enter() {
    if (!arg_.sim_efficiency) start_group_timer(static_cast<double>(arg_.timers.group_membership_interval));
    cancel_rexmt_timer();
}

void IgmpRouterGroup::start_group_timer(double seconds) {
    if (group_timer_on_) {
        (void)op_ev_cancel_if_pending(group_timer_);
        group_timer_on_ = false;
    }
    const auto ev = op_intrpt_schedule_self(now_sec() + seconds, kCodeIgmpGroupTimer);
    if (!ev) return;
    group_timer_ = *ev;
    group_timer_on_ = true;
}

void IgmpRouterGroup::start_rexmt_timer() {
    if (rexmt_timer_on_) {
        (void)op_ev_cancel_if_pending(rexmt_timer_);
        rexmt_timer_on_ = false;
    }
    const auto ev = op_intrpt_schedule_self(now_sec() + arg_.timers.last_member_query_seconds(), kCodeIgmpRexmtTimer);
    if (!ev) return;
    rexmt_timer_ = *ev;
    rexmt_timer_on_ = true;
}

void IgmpRouterGroup::cancel_rexmt_timer() {
    if (!rexmt_timer_on_) return;
    (void)op_ev_cancel_if_pending(rexmt_timer_);
    rexmt_timer_on_ = false;
}

void IgmpRouterGroup::send_gs_query() {
    if (node_down(node_)) return;  // a failed node sends nothing and counts nothing
    IgmpMsg m;
    m.type = IgmpType::MembershipQuery;
    // `Last Member Query Interval` (milliseconds) written into a tenths-of-a-second field; the
    // receiving host reads it back as 100 s (spec 12.3).
    m.max_resp_time = arg_.timers.last_member_query_interval;
    m.group = arg_.group;
    write_rate(arg_.stats.sent_bits, static_cast<double>(kIgmpMsgBits));
    write_rate(arg_.stats.sent_pkts, 1);
    auto dgram = build_igmp_dgram(m, arg_.group);
    if (!dgram.has_value()) return;
    ++gs_queries_;
    child_send_dgram(*node_, own_id(*this), std::move(*dgram), arg_.iface);
}

void IgmpRouterGroup::notify_router(MemberChange type) {
    if (node_down(node_)) return;  // PIM-SM is down too, and it has cleared its table
    if (!arg_.pim_sm.valid()) return;
    PimArg arg;
    arg.kind = PimArg::Kind::Notify;
    arg.notify.type = type;
    arg.notify.grp_addr = arg_.group;
    arg.notify.intf_num = arg_.iface;
    (void)op_pro_invoke(arg_.pim_sm, &arg);
}

void IgmpRouterGroup::destroy_self() {
    if (destroyed_) return;
    destroyed_ = true;
    if (group_timer_on_) {
        (void)op_ev_cancel_if_pending(group_timer_);
        group_timer_on_ = false;
    }
    (void)op_pro_destroy(self());
}

void IgmpRouterGroup::log_internal(std::string text) {
    if (node_ != nullptr) node_->log.write(LogKind::IgmpRouterInternalError, now_time(), std::move(text));
}

}  // namespace netlab::multicast
