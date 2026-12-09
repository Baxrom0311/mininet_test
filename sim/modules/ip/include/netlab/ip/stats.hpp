#pragma once
// The statistic names of spec 17, spelled exactly as the real model registers them (verified
// against every op_stat_reg call site in the IP sources), and the registration helper.
#include <string_view>

#include "netlab/ip/module_data.hpp"

namespace netlab::ip::stat_name {

inline constexpr std::string_view traffic_sent = "IP.Traffic Sent (packets/sec)";
inline constexpr std::string_view mcast_sent = "IP.Multicast Traffic Sent (packets/sec)";
inline constexpr std::string_view bcast_sent = "IP.Broadcast Traffic Sent (packets/sec)";
inline constexpr std::string_view traffic_received = "IP.Traffic Received (packets/sec)";
inline constexpr std::string_view mcast_received = "IP.Multicast Traffic Received (packets/sec)";
inline constexpr std::string_view bcast_received = "IP.Broadcast Traffic Received (packets/sec)";
inline constexpr std::string_view traffic_dropped = "IP.Traffic Dropped (packets/sec)";
inline constexpr std::string_view mcast_dropped_pkts = "IP.Multicast Traffic Dropped (packets/sec)";
inline constexpr std::string_view mcast_dropped_bits = "IP.Multicast Traffic Dropped (bits/sec)";
inline constexpr std::string_view processing_delay = "IP.Processing Delay (sec)";
inline constexpr std::string_view hops_dest = "IP.Number of Hops <--";
inline constexpr std::string_view hops_src = "IP.Number of Hops -->";
inline constexpr std::string_view hops_global = "IP.Number of Hops";
inline constexpr std::string_view ete_delay = "IP.End-to-end Delay (sec)";
inline constexpr std::string_view ete_variation = "IP.End-to-end Delay Variation (sec)";
inline constexpr std::string_view packet_latency = "IP.Packet Latency (sec)";
inline constexpr std::string_view ping_requests_sent = "IP.Ping Requests Sent (packets)";
inline constexpr std::string_view ping_replies_received = "IP.Ping Replies Received (packets)";
inline constexpr std::string_view ping_response_time = "IP.Ping Response Time (sec)";

inline constexpr std::string_view car_in_pkts = "IP Interface.CAR Incoming Traffic Dropped (packets/sec)";
inline constexpr std::string_view car_in_bits = "IP Interface.CAR Incoming Traffic Dropped (bits/sec)";
inline constexpr std::string_view car_out_pkts = "IP Interface.CAR Outgoing Traffic Dropped (packets/sec)";
inline constexpr std::string_view car_out_bits = "IP Interface.CAR Outgoing Traffic Dropped (bits/sec)";

inline constexpr std::string_view rt_additions = "Route Table.Number of Route Additions";
inline constexpr std::string_view rt_deletions = "Route Table.Number of Route Deletions";
inline constexpr std::string_view rt_hop_updates = "Route Table.Number of Next Hop Updates";
inline constexpr std::string_view rt_total_updates = "Route Table.Total Number of Updates";
inline constexpr std::string_view rt_size = "Route Table.Size (number of entries)";
inline constexpr std::string_view rt_between = "Route Table.Time Between Updates (sec)";

inline constexpr std::string_view cpu_overflows = "IP Processor.Forwarding Memory Overflows";
inline constexpr std::string_view cpu_free_bytes = "IP Processor.Forwarding Memory Free Size (bytes)";
inline constexpr std::string_view cpu_queue_bytes = "IP Processor.Forwarding Memory Queue Size (bytes)";
inline constexpr std::string_view cpu_queue_pkts = "IP Processor.Forwarding Memory Queue Size (packets)";
inline constexpr std::string_view cpu_delay = "IP Processor.Forwarding Memory Queuing Delay";

// The per-queue statistics of spec 14.5 are registered lazily under this group with the label
// "<scheme> <stat> <interface> Q<label>".
inline constexpr std::string_view queue_group = "IP Interface.";

}  // namespace netlab::ip::stat_name

namespace netlab::ip {

// Registers every statistic of 17.1 through 17.4 into `md.stats`. Must run inside the
// `ip_dispatch` process (it uses op_stat_reg).
void register_statistics(ModuleData& md);
// Wires `md.fib`'s statistic sink to the `Route Table` handles.
void wire_fib_statistics(ModuleData& md);

}  // namespace netlab::ip
