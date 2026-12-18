#pragma once
// The PIM-SM process model (spec 15-20): one process per multicast router, three states and
// fourteen self-loops, holding everything PIM-SM knows -- the multicast route table, the
// neighbour list, the DR array, the per-interface array and the merged RP list.
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"
#include "netlab/multicast/mroute.hpp"
#include "netlab/multicast/node.hpp"
#include "netlab/multicast/pim_nbr.hpp"
#include "netlab/multicast/rp.hpp"

namespace netlab::multicast {

// ---- the per-interface record (spec 14.6) ----------------------------------------------------
struct PimIntf {
    bool pim_sm_status = false;
    double hello_period = 30.0;     // seconds
    double hello_holdtime = 105.0;  // seconds, or kInfiniteHoldtime
    process::Evhandle hello_ev{};
    process::Stathandle rcvd_pkts{}, rcvd_bits{}, sent_pkts{}, sent_bits{};
};

// ---- the node-wide timer record (spec 14.7) --------------------------------------------------
struct PimTimerInfo {
    double join_prune_period = 60.0;
    double join_prune_holdtime = 210.0;
    double data_timeout = 210.0;
    double rpf_update_period = kInfiniteHoldtime;
    process::Evhandle join_prune_ev{}, rpf_update_ev{}, data_rate_ev{};
};

// What `determine_join_prune_parameters` answers (spec 18.5).
struct JoinPruneDecision {
    bool send = false;
    bool wc = false;
    bool rpt = false;
    netaddr::Ipv4Address next_hop{};
    std::int32_t next_hop_intf = kIfaceUndef;
    bool join = false;
    // "send an (S,G)RPT prune towards the RP as well"; honoured only by the periodic sender.
    bool also_rpt_prune = false;
};

class PimSm final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    // ---- diagnostics the tests read ---------------------------------------------------------
    MrouteTable& routes() { return routes_; }
    const MrouteTable& routes() const { return routes_; }
    PimNeighbours& neighbours() { return nbrs_; }
    const PimNeighbours& neighbours() const { return nbrs_; }
    DrArray& drs() { return drs_; }
    const DrArray& drs() const { return drs_; }
    RpTable& rp_table() { return rp_; }
    const RpTable& rp_table() const { return rp_; }
    const std::vector<PimIntf>& interfaces() const { return intf_; }
    const PimTimerInfo& timers() const { return timer_info_; }
    double source_threshold() const { return source_threshold_; }
    double rate_interval() const { return interval_; }
    bool data_rate_disabled() const { return data_rate_disabled_; }
    bool efficiency() const { return efficiency_; }
    bool started() const { return started_; }

    std::uint64_t hellos_sent() const { return hellos_sent_; }
    std::uint64_t join_prunes_sent() const { return join_prunes_sent_; }
    std::uint64_t registers_sent() const { return registers_sent_; }
    std::uint64_t register_stops_sent() const { return register_stops_sent_; }
    std::uint64_t spt_switchovers() const { return spt_switchovers_; }
    std::uint64_t data_forwarded() const { return data_forwarded_; }
    std::uint64_t data_copies() const { return data_copies_; }
    std::uint64_t rpf_updates() const { return rpf_updates_; }
    std::uint64_t data_rate_ticks() const { return data_rate_ticks_; }
    std::uint64_t convergence_events() const { return convergence_events_; }
    // The join/prune messages this router put on the wire, for packet-level assertions. Only
    // recorded while `McastSetup::trace_sends` is set; see there.
    struct SentJoinPrune {
        SimTime time{};
        std::int32_t iface = kIfaceUndef;
        netaddr::Ipv4Address upstream{};
        double hold_time = 0;
        std::uint64_t bits = 0;
        std::vector<JoinPruneGroup> groups;
    };
    const std::vector<SentJoinPrune>& sent_join_prunes() const { return sent_jp_; }
    // The group-to-RP and multicast-group tables of spec 20.6, the content of
    // `show ip pim rp-mapping` and `show ip mroute`.
    struct RpMappingRow {
        std::string group;
        std::string acl;
        netaddr::Ipv4Address rp{};
        bool overwrite = false;
        RpSource source = RpSource::Invalid;
    };
    std::vector<RpMappingRow> rp_mapping_table() const;
    struct MrouteRow {
        netaddr::Ipv4Address group{};
        netaddr::Ipv4Address rp{};
        netaddr::Ipv4Address source{};
        EntryType type = EntryType::Invalid;
        std::int32_t in_intf = kIfaceUndef;
        std::vector<std::int32_t> out_intfs;
    };
    std::vector<MrouteRow> mroute_table() const;

private:
    enum class Code : std::uint8_t {
        Invalid,
        RtePlus,
        JoinPruneMsg,
        DataPkt,
        RegisterMsg,
        HelloMsg,
        RteMinus,
        DataRateTimerExpd,
        RegisterStopMsg,
        RpfUpdate,
        DrTimeout,
        SendJoinPruneMsg,
        SendHelloMsg,
        FailureRecovery,
        EndSim,
    };

    // ---- FSM ---------------------------------------------------------------------------------
    void init_exit();
    void start_exit();
    void idle_exit();
    bool started_cond() const { return start_fired_; }
    bool is_rte_plus() const { return code_ == Code::RtePlus; }
    bool is_join_prune() const { return code_ == Code::JoinPruneMsg; }
    bool is_data_pkt() const { return code_ == Code::DataPkt; }
    bool is_register() const { return code_ == Code::RegisterMsg; }
    bool is_hello() const { return code_ == Code::HelloMsg; }
    bool is_rte_minus() const { return code_ == Code::RteMinus; }
    bool is_data_rate_timer() const { return code_ == Code::DataRateTimerExpd; }
    bool is_register_stop() const { return code_ == Code::RegisterStopMsg; }
    bool is_rpf_update() const { return code_ == Code::RpfUpdate; }
    bool is_dr_timeout() const { return code_ == Code::DrTimeout; }
    bool is_send_join_prune() const { return code_ == Code::SendJoinPruneMsg; }
    bool is_send_hello() const { return code_ == Code::SendHelloMsg; }
    bool is_fail_rec() const { return code_ == Code::FailureRecovery; }
    bool is_end_sim() const { return code_ == Code::EndSim; }
    void pim_error();

    void do_init();
    void sv_init();
    void intf_init();
    void dr_array_init();
    void read_timer_attrs();
    void determine_efficiency_status();
    void merge_rp_lists();
    void transition_code_get();

    // ---- hello / DR (spec 16) ---------------------------------------------------------------
    void send_hello_msg(std::int32_t arg);
    void hello_msg();
    void dr_timeout();

    // ---- membership notifications (spec 18.1, 18.2) -----------------------------------------
    void rte_plus();
    void rte_minus();

    // ---- join/prune (spec 18.3-18.6) --------------------------------------------------------
    void all_spt_entries_oif_add(RteEntry& st, std::int32_t iface, netaddr::Ipv4Address addr, double hold_time,
                                 bool local, const std::vector<JoinPruneSource>* prune_srcs);
    void all_spt_entries_oif_remove(netaddr::Ipv4Address grp, std::int32_t iface, bool local);
    bool compare_with_wc_entry_and_remove_similar_rpt(RteEntry*& e);
    void join_prune_msg();
    JoinPruneDecision determine_join_prune_parameters(RteEntry& e, bool set_iif_info);
    void rpf_intf_calc(RteEntry& e, bool set_iif_info, netaddr::Ipv4Address dest, netaddr::Ipv4Address& next_hop,
                       std::int32_t& next_hop_intf);
    void send_join_prune_msg(RteEntry& e, bool set_iif_info);
    void send_periodic_join_prune_msg();
    void create_and_send_join_prune_msg(JoinPruneBody body, std::int32_t iface);

    // ---- oif expiry, data timeout (spec 18.7) -----------------------------------------------
    void schedule_oif_timeout(RteEntry& e, OifEntry& o);
    void cancel_oif_timeout(OifEntry& o);
    void oif_entry_expire(RteId entry, std::int32_t iface);
    void reset_data_timer(RteEntry& e);
    void data_timeout(RteId entry);

    // ---- data forwarding, register, SPT (spec 19) -------------------------------------------
    void data_pkt();
    void mcast_pkt_forward(RteEntry& e, packet::Packet pk, netaddr::Ipv4Address src);
    // Counts one datagram against the interface it leaves on. Every datagram PIM-SM hands to IP
    // with a real interface index goes through this, forwarded data copies included; see G1.
    void write_intf_sent(std::int32_t out_intf, std::uint64_t bits);
    void send_register_msg(netaddr::Ipv4Address rp, const packet::Packet& data);
    void register_msg();
    void send_register_stop_msg(netaddr::Ipv4Address src, netaddr::Ipv4Address grp, netaddr::Ipv4Address dest);
    void register_stop_msg();
    void spt_setup(RteEntry& st, netaddr::Ipv4Address src);
    void data_rate_timer_expired();
    double register_suppression_draw(netaddr::Ipv4Address grp, netaddr::Ipv4Address src);

    // ---- failure / recovery, RPF update (spec 20.1, 20.2) -----------------------------------
    void fail_recover();
    void node_fail();
    void node_recover();
    void link_fail(std::int32_t iface);
    void link_recover(std::int32_t iface);
    bool entry_should_be_removed_due_to_failure(const RteEntry& e) const;
    void rpf_update();

    // ---- helpers -----------------------------------------------------------------------------
    bool pim_enabled(std::int32_t iface) const;
    bool i_am_rp(netaddr::Ipv4Address rp) const;
    netaddr::Ipv4Address rp_for(netaddr::Ipv4Address grp);
    void log_rp_unknown(netaddr::Ipv4Address grp);
    void send_pkt(packet::Packet pim_pk, std::uint64_t bits, std::int32_t ttl, netaddr::Ipv4Address dest,
                  std::int32_t out_intf, std::uint32_t tos, bool register_message);
    void discard(packet::Packet& pk, DiscardReason reason);
    void trigger_convergence(netaddr::Ipv4Address grp);
    void flush_convergence();

    McastNode* node_ = nullptr;
    MrouteTable routes_;
    PimNeighbours nbrs_;
    DrArray drs_;
    RpTable rp_;
    std::vector<PimIntf> intf_;
    PimTimerInfo timer_info_{};
    double start_time_ = kMinStartTime;
    double source_threshold_ = 0.0;
    double interval_ = 1.0;
    bool data_rate_timer_flag_ = false;
    // `PIM-SM Interval` was `Infinity`, or not a positive finite number of seconds: nothing is
    // counted and the data-rate timer never runs (correction 29.15).
    bool data_rate_disabled_ = false;
    bool efficiency_ = true;
    bool start_fired_ = false;
    bool started_ = false;
    bool pkt_destroyed_in_start_logged_ = false;
    bool failed_ = false;  // the node is down

    // the current event
    Code code_ = Code::Invalid;
    std::optional<packet::Packet> dgram_;      // the datagram IP handed over
    std::optional<packet::Packet> pim_pk_;     // its PIM payload
    std::optional<ip::Dgram> dgram_fields_;
    std::int32_t pkt_recvd_intf_ = kIfaceUndef;
    PimNotify notify_{};
    FailRecEvent observer_{};

    // statistics
    process::Stathandle ctrl_sent_bits_{}, ctrl_sent_pkts_{}, ctrl_rcvd_bits_{}, ctrl_rcvd_pkts_{};
    process::Stathandle reg_sent_bits_{}, reg_sent_pkts_{}, reg_rcvd_bits_{}, reg_rcvd_pkts_{};
    process::Stathandle g_ctrl_sent_bits_{}, g_ctrl_sent_pkts_{}, g_ctrl_rcvd_bits_{}, g_ctrl_rcvd_pkts_{};
    process::Stathandle g_reg_sent_bits_{}, g_reg_sent_pkts_{}, g_reg_rcvd_bits_{}, g_reg_rcvd_pkts_{};
    // Routing convergence, dimensioned per group: the index is assigned per node at first use.
    struct Convergence {
        std::int32_t index = 0;
        SimTime first{};
        SimTime last{};
        std::uint64_t events = 0;
        process::Stathandle activity{};
        process::Stathandle duration{};
    };
    std::map<std::uint32_t, Convergence> convg_;

    // counters
    std::uint64_t hellos_sent_ = 0;
    std::uint64_t join_prunes_sent_ = 0;
    std::uint64_t registers_sent_ = 0;
    std::uint64_t register_stops_sent_ = 0;
    std::uint64_t spt_switchovers_ = 0;
    std::uint64_t data_forwarded_ = 0;
    std::uint64_t data_copies_ = 0;
    std::uint64_t rpf_updates_ = 0;
    std::uint64_t data_rate_ticks_ = 0;
    std::uint64_t convergence_events_ = 0;
    std::vector<SentJoinPrune> sent_jp_;
    // One draw counter per (G, S) so the register-suppression jitter comes from a named stream
    // that advances, and never from an image-wide one (deviation 26.7).
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint64_t> reg_draws_;
};

}  // namespace netlab::multicast
