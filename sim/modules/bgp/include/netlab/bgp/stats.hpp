#pragma once
// spec-bgp.md section 16: the statistics.
//
// Two registered names carry four indices each and the per-message-type indices are then renamed
// (16.1), so the on-disk family is a four-element vector per direction with element 0 the total.
// Every count-style write is a value followed immediately by 0.0 at the same simulated time
// (16.5): the pulse is what turns a point event into a rate series, and it doubles the sample
// count, so it has to be reproduced exactly.
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "netlab/bgp/constants.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::bgp {

// 16.1: the indices of the two `(packets/sec)` families.
inline constexpr int BGPC_TRAF_STAT_INDEX_TOTAL = 0;
inline constexpr int BGPC_TRAF_STAT_INDEX_UPDATES = 1;
inline constexpr int BGPC_TRAF_STAT_INDEX_NOTIFS = 2;
inline constexpr int BGPC_TRAF_STAT_INDEX_KEEPALIVES = 3;
inline constexpr std::size_t kTrafStatIndexCount = 4;

namespace stat_name {
inline constexpr std::string_view traffic_sent_bits = "BGP.Traffic Sent (bits/sec)";
inline constexpr std::string_view traffic_rcvd_bits = "BGP.Traffic Received (bits/sec)";
inline constexpr std::string_view traffic_sent_pkts = "BGP.Traffic Sent (packets/sec)";
inline constexpr std::string_view traffic_rcvd_pkts = "BGP.Traffic Received (packets/sec)";
inline constexpr std::string_view policy_discards = "BGP.Policy Discards";
// 16.3: the two name sets BGP hands the convergence package.
inline constexpr std::string_view router_convergence_duration = "BGP.Router Convergence Duration";
inline constexpr std::string_view router_convergence_activity = "BGP.Router Convergence Activity";
inline constexpr std::string_view network_convergence_duration = "BGP.Network Convergence Duration (sec)";
inline constexpr std::string_view network_convergence_activity = "BGP.Network Convergence Activity";
}  // namespace stat_name

// One row of `bgp_stats_register`. `display` is empty when the statistic keeps its registered
// name (16.1).
struct StatRegistration {
    std::string_view name;
    int index = process::kStatIndexNone;
    process::StatScope scope = process::StatScope::Local;
    std::string_view display;
};

// The complete registration table, as data, so acceptance test 69 can assert it literally.
std::span<const StatRegistration> stat_registrations();

// `BgpT_Stat_Handle`. Note what is NOT here: no route-count statistic (16.4) and no per-type
// statistic for OPEN messages, which is counted only in the totals (16.1).
class Stats {
public:
    // Registers every statistic of `stat_registrations()` and applies the renames. Must run
    // inside a process invocation.
    process::KpStatus register_all();
    bool registered() const { return registered_; }

    // Every message sent / received: the bit count on both bits/sec statistics (local and
    // global) and a packet pulse on index 0 plus, for UPDATE / NOTIFICATION / KEEPALIVE, on the
    // matching per-type index.
    void traffic_sent(std::uint64_t bits, PacketType type);
    void traffic_received(std::uint64_t bits, PacketType type);
    // 13.8: one 1.0-then-0.0 pulse per route a policy rejected, inbound or outbound.
    void policy_discard();

    // How many samples this object has written, for the acceptance tests of 20.11.
    std::size_t writes() const { return writes_; }

private:
    void pulse(const std::optional<process::Stathandle>& h, double v);
    static int index_of(PacketType t);

    std::optional<process::Stathandle> sent_bits_;
    std::optional<process::Stathandle> rcvd_bits_;
    std::array<std::optional<process::Stathandle>, kTrafStatIndexCount> sent_pkts_{};
    std::array<std::optional<process::Stathandle>, kTrafStatIndexCount> rcvd_pkts_{};
    std::optional<process::Stathandle> policy_discards_;
    std::optional<process::Stathandle> global_sent_bits_;
    std::optional<process::Stathandle> global_rcvd_bits_;
    std::size_t writes_ = 0;
    bool registered_ = false;
};

}  // namespace netlab::bgp
