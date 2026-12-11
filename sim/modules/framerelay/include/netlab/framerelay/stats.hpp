#pragma once
// Statistic names, character for character as the reference registers them.
//
// These names are the join key of a comparison against the reference simulator, so they are
// copied exactly - including the inconsistent spellings. Each one below was read off an
// `op_stat_reg` call site (or the macro it names) in the reference's own sources (fact F7).
//
// What is NOT here matters as much as what is. The reference's per-PVC set has no "dropped"
// statistic, no DE-tagged count, no FECN/BECN *count* and no queue size: congestion is reported
// as three 0/1 *status* series (`BECN Status`, `FECN Status`, `DE Status`) and loss only as the
// network-wide `Residual Error Rate` = frames destroyed / frames sent. A per-DLCI drop count
// exists nowhere. The only "dropped" name in the whole library belongs to the cloud model
// (`Frame Relay Cloud.Traffic Dropped (packets/sec)`), which is a whole cloud in one node.
// sim/docs/framerelay.md section 7 says what we expose instead, and why.
#include <cstdint>
#include <string_view>
#include <vector>

#include "netlab/process/module.hpp"

namespace netlab::framerelay::stat_name {

// Per-PVC local statistics of the access (FRAD) module, dimensioned by PVC index.
inline constexpr std::string_view kPvcDelay = "Frame Relay PVC.Delay (sec)";
inline constexpr std::string_view kPvcDelayVariance = "Frame Relay PVC.Delay Variance";
inline constexpr std::string_view kPvcLoadBits = "Frame Relay PVC.Load (bits)";
inline constexpr std::string_view kPvcLoadBitsSec = "Frame Relay PVC.Load (bits/sec)";
inline constexpr std::string_view kPvcLoadPackets = "Frame Relay PVC.Load (packets)";
inline constexpr std::string_view kPvcLoadPacketsSec = "Frame Relay PVC.Load (packets/sec)";
inline constexpr std::string_view kPvcThroughputBits = "Frame Relay PVC.Throughput (bits)";
inline constexpr std::string_view kPvcThroughputBitsSec = "Frame Relay PVC.Throughput (bits/sec)";
inline constexpr std::string_view kPvcThroughputPackets = "Frame Relay PVC.Throughput (packets)";
inline constexpr std::string_view kPvcThroughputPacketsSec = "Frame Relay PVC.Throughput (packets/sec)";
inline constexpr std::string_view kPvcOutboundUtilization = "Frame Relay PVC.Outbound Utilization";
inline constexpr std::string_view kPvcInboundUtilization = "Frame Relay PVC.Inbound Utilization";
inline constexpr std::string_view kPvcBecnStatus = "Frame Relay PVC.BECN Status";
inline constexpr std::string_view kPvcFecnStatus = "Frame Relay PVC.FECN Status";
inline constexpr std::string_view kPvcDeStatus = "Frame Relay PVC.DE Status";
inline constexpr std::string_view kPvcResidualErrorRate = "Frame Relay PVC.Residual Error Rate";
inline constexpr std::string_view kPvcBitUsageCounter = "Frame Relay PVC.Bit Usage Counter";

// Network-wide (global) statistics. `Delay (sec)` is spelled with `sec`, the variance has no
// unit suffix at all, and the congestion series is a status rather than a count - all three are
// the reference's own spellings.
inline constexpr std::string_view kDelay = "Frame Relay.Delay (sec)";
inline constexpr std::string_view kDelayVariance = "Frame Relay.Delay Variance";
inline constexpr std::string_view kLoadBits = "Frame Relay.Load (bits)";
inline constexpr std::string_view kLoadBitsSec = "Frame Relay.Load (bits/sec)";
inline constexpr std::string_view kLoadPackets = "Frame Relay.Load (packets)";
inline constexpr std::string_view kLoadPacketsSec = "Frame Relay.Load (packets/sec)";
inline constexpr std::string_view kThroughputBits = "Frame Relay.Throughput (bits)";
inline constexpr std::string_view kThroughputBitsSec = "Frame Relay.Throughput (bits/sec)";
inline constexpr std::string_view kThroughputPackets = "Frame Relay.Throughput (packets)";
inline constexpr std::string_view kThroughputPacketsSec = "Frame Relay.Throughput (packets/sec)";
inline constexpr std::string_view kNetworkCongestionStatus = "Frame Relay.Network Congestion Status";
inline constexpr std::string_view kResidualErrorRate = "Frame Relay.Residual Error Rate";

// The cloud model's local set: a whole Frame Relay cloud collapsed into one node. These are the
// only names in the library that report latency and loss for the network rather than for a PVC,
// and our switch registers them so a switch can be read the way a cloud is.
inline constexpr std::string_view kCloudLatency = "Frame Relay Cloud.Packet Latency (sec)";
inline constexpr std::string_view kCloudDroppedPacketsSec = "Frame Relay Cloud.Traffic Dropped (packets/sec)";
inline constexpr std::string_view kCloudReceivedBitsSec = "Frame Relay Cloud.Traffic Received (bits/sec)";
inline constexpr std::string_view kCloudForwardedBitsSec = "Frame Relay Cloud.Traffic Forwarded (bits/sec)";
inline constexpr std::string_view kCloudReceivedPacketsSec = "Frame Relay Cloud.Traffic Received (packets/sec)";
inline constexpr std::string_view kCloudForwardedPacketsSec = "Frame Relay Cloud.Traffic Forwarded (packets/sec)";

// Every per-PVC name, in registration order.
std::vector<std::string_view> pvc_names();
// Every global name, in registration order.
std::vector<std::string_view> global_names();
// Every cloud name, in registration order.
std::vector<std::string_view> cloud_names();

}  // namespace netlab::framerelay::stat_name
