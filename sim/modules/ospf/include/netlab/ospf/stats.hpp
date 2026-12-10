#pragma once
// Statistics of the OSPF model: exact names, the "value then 0.0" rate convention, and the
// dimensioned per-process / per-area registration (spec-ospf.md section 14).
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/ospf/constants.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::ospf {

namespace stat_name {
// module-local (14.1)
inline constexpr std::string_view traffic_sent = "OSPF.Traffic Sent (bits/sec)";
inline constexpr std::string_view traffic_received = "OSPF.Traffic Received (bits/sec)";
// per process (14.2)
inline constexpr std::string_view proc_traffic_sent_bits = "OSPF Process.Traffic Sent (bits/sec)";
inline constexpr std::string_view proc_traffic_sent_pkts = "OSPF Process.Traffic Sent (pkts/sec)";
inline constexpr std::string_view proc_hello_bits = "OSPF Process.Hello Traffic Sent (bits/sec)";
inline constexpr std::string_view proc_hello_pkts = "OSPF Process.Hello Traffic Sent (pkts/sec)";
inline constexpr std::string_view proc_dd_bits = "OSPF Process.Database Description Traffic Sent (bits/sec)";
inline constexpr std::string_view proc_dd_pkts = "OSPF Process.Database Description Traffic Sent (pkts/sec)";
inline constexpr std::string_view proc_lsr_bits = "OSPF Process.Link State Request Traffic Sent (bits/sec)";
inline constexpr std::string_view proc_lsr_pkts = "OSPF Process.Link State Request Traffic Sent (pkts/sec)";
inline constexpr std::string_view proc_lsu_mcast_bits =
    "OSPF Process.Link State Update (Multicast) Traffic Sent (bits/sec)";
inline constexpr std::string_view proc_lsu_mcast_pkts =
    "OSPF Process.Link State Update (Multicast) Traffic Sent (pkts/sec)";
inline constexpr std::string_view proc_lsu_ucast_bits =
    "OSPF Process.Link State Update (Unicast) Traffic Sent (bits/sec)";
inline constexpr std::string_view proc_lsu_ucast_pkts =
    "OSPF Process.Link State Update (Unicast) Traffic Sent (pkts/sec)";
inline constexpr std::string_view proc_lsack_mcast_bits =
    "OSPF Process.Link State Acknowledgement (Multicast) Traffic Sent (bits/sec)";
inline constexpr std::string_view proc_lsack_mcast_pkts =
    "OSPF Process.Link State Acknowledgement (Multicast) Traffic Sent (pkts/sec)";
inline constexpr std::string_view proc_lsack_ucast_bits =
    "OSPF Process.Link State Acknowledgement (Unicast) Traffic Sent (bits/sec)";
inline constexpr std::string_view proc_lsack_ucast_pkts =
    "OSPF Process.Link State Acknowledgement (Unicast) Traffic Sent (pkts/sec)";
// global (14.3)
inline constexpr std::string_view total_sent_bits = "OSPF.Total OSPF Protocol Traffic Sent (bits/sec)";
inline constexpr std::string_view total_sent_pkts = "OSPF.Total OSPF Protocol Traffic Sent (pkts/sec)";
inline constexpr std::string_view adv_hello_bits = "OSPF Advanced.Hello Traffic Sent (bits/sec)";
inline constexpr std::string_view adv_hello_pkts = "OSPF Advanced.Hello Traffic Sent (pkts/sec)";
inline constexpr std::string_view adv_dd_bits = "OSPF Advanced.Database Description Traffic Sent (bits/sec)";
inline constexpr std::string_view adv_dd_pkts = "OSPF Advanced.Database Description Traffic Sent (pkts/sec)";
inline constexpr std::string_view adv_lsr_bits = "OSPF Advanced.Link State Request Traffic Sent (bits/sec)";
inline constexpr std::string_view adv_lsr_pkts = "OSPF Advanced.Link State Request Traffic Sent (pkts/sec)";
inline constexpr std::string_view adv_lsu_mcast_bits =
    "OSPF Advanced.Link State Update (Multicast) Traffic Sent (bits/sec)";
inline constexpr std::string_view adv_lsu_mcast_pkts =
    "OSPF Advanced.Link State Update (Multicast) Traffic Sent (pkts/sec)";
inline constexpr std::string_view adv_lsu_ucast_bits =
    "OSPF Advanced.Link State Update (Unicast) Traffic Sent (bits/sec)";
inline constexpr std::string_view adv_lsu_ucast_pkts =
    "OSPF Advanced.Link State Update (Unicast) Traffic Sent (pkts/sec)";
inline constexpr std::string_view adv_lsack_mcast_bits =
    "OSPF Advanced.Link State Acknowledgement (Multicast) Traffic Sent (bits/sec)";
inline constexpr std::string_view adv_lsack_mcast_pkts =
    "OSPF Advanced.Link State Acknowledgement (Multicast) Traffic Sent (pkts/sec)";
inline constexpr std::string_view adv_lsack_ucast_bits =
    "OSPF Advanced.Link State Acknowledgement (Unicast) Traffic Sent (bits/sec)";
inline constexpr std::string_view adv_lsack_ucast_pkts =
    "OSPF Advanced.Link State Acknowledgement (Unicast) Traffic Sent (pkts/sec)";
inline constexpr std::string_view adv_rxmt_bits = "OSPF Advanced.Retransmission Traffic Sent (bits/sec)";
inline constexpr std::string_view adv_rxmt_pkts = "OSPF Advanced.Retransmission Traffic Sent (pkts/sec)";
// per area (14.4)
inline constexpr std::string_view lsa_origination_rate = "OSPF Advanced.LSA Origination Rate";
inline constexpr std::string_view lsa_installation_rate = "OSPF Advanced.LSA Installation Rate";
inline constexpr std::string_view lsa_ack_rate = "OSPF Advanced.LSA Acknowledgement Rate";
inline constexpr std::string_view lsa_rxmt_rate = "OSPF Advanced.LSA Retransmission Rate";
// convergence (14.5)
inline constexpr std::string_view router_convergence_duration = "OSPF.Router Convergence Duration";
inline constexpr std::string_view router_convergence_activity = "OSPF.Router Convergence Activity";
inline constexpr std::string_view network_convergence_duration = "OSPF.Network Convergence Duration (sec)";
inline constexpr std::string_view network_convergence_activity = "OSPF.Network Convergence Activity";
}  // namespace stat_name

// The renamed per-process names of spec 14.2 (the `OSPF Process.` prefix is dropped).
std::string process_stat_rename(std::string_view base, std::int32_t tag);
// The annotation every other per-process statistic carries.
std::string process_stat_annotation(std::int32_t tag);
// The per-area statistics' annotation.
std::string area_stat_annotation(std::size_t area_index);

// Which packet kind a sent packet is accounted under (spec 14.2, 14.3).
enum class SentKind : std::uint8_t {
    Hello,
    DbaseDesc,
    LsRequest,
    LsUpdateUnicast,
    LsUpdateMulticast,
    LsAckUnicast,
    LsAckMulticast,
};

// The handles of one OSPF process's local statistics.
struct ProcessStats {
    process::Stathandle traffic_sent_bits{}, traffic_sent_pkts{};
    process::Stathandle hello_bits{}, hello_pkts{};
    process::Stathandle dd_bits{}, dd_pkts{};
    process::Stathandle lsr_bits{}, lsr_pkts{};
    process::Stathandle lsu_mcast_bits{}, lsu_mcast_pkts{};
    process::Stathandle lsu_ucast_bits{}, lsu_ucast_pkts{};
    process::Stathandle lsack_mcast_bits{}, lsack_mcast_pkts{};
    process::Stathandle lsack_ucast_bits{}, lsack_ucast_pkts{};
    bool registered = false;
};

// The module-local and global handles, registered once per module / once per simulation.
struct GlobalStats {
    process::Stathandle traffic_sent{}, traffic_received{};
    process::Stathandle total_sent_bits{}, total_sent_pkts{};
    process::Stathandle hello_bits{}, hello_pkts{};
    process::Stathandle dd_bits{}, dd_pkts{};
    process::Stathandle lsr_bits{}, lsr_pkts{};
    process::Stathandle lsu_mcast_bits{}, lsu_mcast_pkts{};
    process::Stathandle lsu_ucast_bits{}, lsu_ucast_pkts{};
    process::Stathandle lsack_mcast_bits{}, lsack_mcast_pkts{};
    process::Stathandle lsack_ucast_bits{}, lsack_ucast_pkts{};
    process::Stathandle rxmt_bits{}, rxmt_pkts{};
    // Per-area, dimensioned 0..kMaxAreaStat-1.
    std::array<process::Stathandle, kMaxAreaStat> lsa_origination{};
    std::array<process::Stathandle, kMaxAreaStat> lsa_installation{};
    std::array<process::Stathandle, kMaxAreaStat> lsa_ack{};
    std::array<process::Stathandle, kMaxAreaStat> lsa_rxmt{};
    bool registered = false;
};

// Writes `value` then 0.0 at the same simulated time: the rate convention every OSPF statistic
// follows (spec 14).
void write_rate(const process::Stathandle& h, double value);

// Registers the per-process statistics of spec 14.2 for `tag` at dimension `index`.
void register_process_stats(ProcessStats& out, std::int32_t tag, int index);
// Registers the module-local and global statistics of spec 14.1, 14.3 and 14.4.
void register_global_stats(GlobalStats& out);

// One sent packet: the per-process, module-local and global series of spec 14 (only when
// `op_sim_time() > 0`). With `rxmt` the packet is a resent copy of a Database Description or an
// LS Request: it lands in the per-process, module and global totals and in the Retransmission
// series instead of in `kind`'s own per-type series, which is where the reference model puts it
// (spec 14.3). `kind` is still used for the trace and for nothing else in that case.
void account_sent(ProcessStats& ps, GlobalStats& gs, SentKind kind, std::uint64_t bits, bool rxmt = false);
// A received packet: the module-local `OSPF.Traffic Received (bits/sec)` series.
void account_received(GlobalStats& gs, std::uint64_t bits);
// Spec 14.3's Retransmission series on their own.
void account_retransmission(GlobalStats& gs, std::uint64_t bits);

}  // namespace netlab::ospf
