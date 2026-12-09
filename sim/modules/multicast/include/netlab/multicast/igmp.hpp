#pragma once
// The three IGMP process models (spec 10, 11, 12), written on netlab::process exactly as OPNET
// writes them: a static FSM table plus executives bound by name, talking to the kernel only
// through the op_* KP layer.
//
//   ip_igmp_host      one per node that is NOT a multicast router
//   ip_igmp_rte_intf  one per IP interface with IGMP enabled, on a multicast router
//   ip_igmp_rte_grp   one per (interface, group) a report has been seen for
//
// A naming note that matters for every executive here (spec correction 29.4). The reference
// `op_pro_invoker` reports `OPC_PROINV_DIRECT` when the Simulation Kernel delivered the interrupt
// -- "invoked DIRECTLY by the kernel" -- and `OPC_PROINV_INDIRECT` when another process called
// `op_pro_invoke` -- "invoked INDIRECTLY, by the parent IP process". `netlab::process`'s
// enumerator names are the reverse of those constant names: it delivers a kernel interrupt as
// `InvokeMode::Indirect` and an `op_pro_invoke` as `InvokeMode::Direct`, and its KP aliases
// `OPC_PROINV_DIRECT`/`OPC_PROINV_INDIRECT` follow its own enumerators, not the reference's
// meaning. The helpers `woken_by_kernel()` and `invoked_by_parent()` below are therefore written
// against `netlab::process`'s enumerators and are what every executive uses, so no executive has
// to think about either naming again.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"
#include "netlab/multicast/igmp_attrs.hpp"
#include "netlab/multicast/node.hpp"

namespace netlab::multicast {

// `true` when the kernel delivered an interrupt to this process (OPNET's OPC_PROINV_INDIRECT).
bool woken_by_kernel(const process::Process& p);
// `true` when another process called op_pro_invoke on it (OPNET's OPC_PROINV_DIRECT).
bool invoked_by_parent(const process::Process& p);

// The four IGMP statistic handles; the per-group children share their interface process's set,
// so a group-specific query is counted on the same `IGMP Router.*` series (spec 13.1).
struct IgmpStats {
    process::Stathandle sent_bits{}, sent_pkts{}, rcvd_bits{}, rcvd_pkts{};
};

// ---- ip_igmp_host (spec 10) ------------------------------------------------------------------
// One record per (group, interface) the node has joined (spec 10.3).
struct IgmpHostGrp {
    netaddr::Ipv4Address group{};
    std::int32_t iface = kIfaceUndef;
    process::Evhandle delay_timer{};
    int delay_timer_id = 0;  // process-wide, unique, and what the self interrupt's code carries
    bool timer_on = false;
    std::int32_t unsolicited_count = 0;
    bool report_sent = true;  // this node sent the last report for the group
    std::int32_t num_of_apps = 0;
};

class IgmpHost final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    // diagnostics
    const std::vector<std::vector<IgmpHostGrp>>& groups() const { return grps_; }
    const IgmpHostGrp* find(netaddr::Ipv4Address group, std::int32_t iface) const;
    std::uint64_t reports_sent() const { return reports_sent_; }
    std::uint64_t leaves_sent() const { return leaves_sent_; }

private:
    enum class Code : std::uint8_t { Invalid, JoinGroup, LeaveGroup, QueryRecvd, ReportRecvd, DelayTimerExpd };

    void init_enter();
    void idle_exit();
    void join_enter();
    void query_enter();
    void timer_enter();
    void report_enter();
    void leave_enter();
    void error_enter();
    bool is_join() const { return code_ == Code::JoinGroup; }
    bool is_leave() const { return code_ == Code::LeaveGroup; }
    bool is_query() const { return code_ == Code::QueryRecvd; }
    bool is_report() const { return code_ == Code::ReportRecvd; }
    bool is_timer() const { return code_ == Code::DelayTimerExpd; }

    IgmpHostGrp* find_mut(netaddr::Ipv4Address group, std::int32_t iface);
    void join_group(netaddr::Ipv4Address group, std::int32_t iface);
    void leave_group(netaddr::Ipv4Address group, std::int32_t iface);
    void start_delay_timer(IgmpHostGrp& e, double max_resp);
    void cancel_delay_timer(IgmpHostGrp& e);
    void send_report(const IgmpHostGrp& e);
    void send_leave(const IgmpHostGrp& e);
    void send_message(const IgmpMsg& m, netaddr::Ipv4Address dest, std::int32_t iface);
    void log_internal(std::string text);

    McastNode* node_ = nullptr;
    IgmpStats stats_{};
    // A list per IP interface, created at initialisation (spec 10.3).
    std::vector<std::vector<IgmpHostGrp>> grps_;
    int next_timer_id_ = 1;
    Code code_ = Code::Invalid;
    // Latched from the single-slot shared memory at decode time.
    netaddr::Ipv4Address req_group_{};
    std::int32_t req_iface_ = kIfaceUndef;
    std::int32_t arrival_iface_ = kIfaceUndef;
    std::optional<IgmpMsg> msg_;
    std::uint64_t reports_sent_ = 0;
    std::uint64_t leaves_sent_ = 0;
};

// ---- ip_igmp_rte_intf (spec 11) --------------------------------------------------------------
// The argument memory `ip_dispatch` hands to each interface process (spec 3).
struct IgmpIfaceArg {
    std::int32_t iface = kIfaceUndef;
    netaddr::Ipv4Address address{};
    std::string intf_name;
    process::ProHandle pim_sm{};
    double start_time = kMinStartTime;
};

// One entry of the interface process's child list; the lookup is by group address only, because
// the process serves exactly one interface (spec 11.7).
struct IgmpGrpElem {
    netaddr::Ipv4Address group{};
    process::ProHandle child{};
};

// The argument memory of the first invocation of a per-group child (spec 11.7).
struct IgmpGroupArg {
    netaddr::Ipv4Address group{};
    std::int32_t iface = kIfaceUndef;
    process::ProHandle pim_sm{};
    IgmpTimers timers{};
    bool sim_efficiency = true;
    IgmpStats stats{};
    std::vector<IgmpGrpElem>* parent_list = nullptr;
};

class IgmpRouterIface final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    // diagnostics
    std::int32_t iface() const { return arg_.iface; }
    const IgmpTimers& timers() const { return timers_; }
    bool is_querier() const { return querier_; }
    std::uint64_t general_queries_sent() const { return general_queries_; }
    const std::vector<IgmpGrpElem>& children() const { return children_; }
    std::int32_t startup_count() const { return initial_query_msg_count_; }

private:
    enum class Code : std::uint8_t {
        Default,
        ReportRecvd,
        LeaveRecvd,
        GsQueryRecvd,
        QueryFromLowerAddr,
        QueryTimerExpd,
        OtherQuerierPresTimerExpd,
        StartInterrupt,
    };

    void init_enter();
    void init_exit();
    void start_exit();
    void querier_exit();
    void non_querier_exit();
    void query_recvd_enter();
    void report_recvd_enter();
    void query_timer_expired();
    void leave_received();
    void gs_query_received();
    bool is_start() const { return code_ == Code::StartInterrupt; }
    bool is_report() const { return code_ == Code::ReportRecvd; }
    bool is_leave() const { return code_ == Code::LeaveRecvd; }
    bool is_gs_query() const { return code_ == Code::GsQueryRecvd; }
    bool is_query_lower() const { return code_ == Code::QueryFromLowerAddr; }
    bool is_query_timer() const { return code_ == Code::QueryTimerExpd; }
    bool is_other_querier_timer() const { return code_ == Code::OtherQuerierPresTimerExpd; }
    bool prev_querier() const { return prev_querier_; }
    bool prev_non_querier() const { return !prev_querier_; }

    void decode();
    void send_query();
    void start_timer(int code, double seconds);
    void notify_pim_static_groups();
    IgmpGrpElem* find_child(netaddr::Ipv4Address group);
    void invoke_child(IgmpGrpElem& e, packet::Packet msg);
    void log_internal(std::string text);

    McastNode* node_ = nullptr;
    IgmpIfaceArg arg_{};
    IgmpTimers timers_{};
    IgmpStats stats_{};
    std::vector<IgmpGrpElem> children_;
    process::Evhandle timer_{};
    bool query_timer_on_ = false;
    bool other_querier_timer_on_ = false;
    std::int32_t initial_query_msg_count_ = 0;
    Code code_ = Code::Default;
    bool prev_querier_ = true;
    bool querier_ = true;
    bool start_drop_logged_ = false;
    std::uint64_t general_queries_ = 0;
    std::optional<packet::Packet> msg_pk_;  // the IGMP message handed to a child
    std::optional<IgmpMsg> msg_;
};

// ---- ip_igmp_rte_grp (spec 12) ---------------------------------------------------------------
class IgmpRouterGroup final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    // diagnostics
    netaddr::Ipv4Address group() const { return arg_.group; }
    std::uint64_t gs_queries_sent() const { return gs_queries_; }
    double timer_star() const { return timer_star_; }

private:
    enum class Code : std::uint8_t { Invalid, ReportRecvd, LeaveRecvd, GsQueryRecvd, GroupTimerExpd, RexmtTimerExpd };

    void init_enter();
    void init_exit();
    void members_present_exit();
    void checking_members_exit();
    void rexmt_enter();
    void leave_enter();
    void gs_query_enter();
    void report_enter();
    bool is_report() const { return code_ == Code::ReportRecvd; }
    bool is_leave() const { return code_ == Code::LeaveRecvd; }
    bool is_gs_query() const { return code_ == Code::GsQueryRecvd; }
    bool is_rexmt() const { return code_ == Code::RexmtTimerExpd; }

    void decode();
    bool handle_destroy_paths(bool in_checking_members);
    void notify_router(MemberChange type);
    void send_gs_query();
    void start_group_timer(double seconds);
    void start_rexmt_timer();
    void cancel_rexmt_timer();
    void destroy_self();
    void log_internal(std::string text);

    McastNode* node_ = nullptr;
    IgmpGroupArg arg_{};
    double timer_star_ = 2.0;
    process::Evhandle group_timer_{};
    process::Evhandle rexmt_timer_{};
    bool group_timer_on_ = false;
    bool rexmt_timer_on_ = false;
    Code code_ = Code::Invalid;
    std::int32_t max_resp_ = 0;  // the max-response-time field of a group-specific query
    std::uint64_t gs_queries_ = 0;
    bool destroyed_ = false;
};

}  // namespace netlab::multicast
