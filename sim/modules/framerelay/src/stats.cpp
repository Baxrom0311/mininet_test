#include "netlab/framerelay/stats.hpp"

namespace netlab::framerelay::stat_name {

std::vector<std::string_view> pvc_names() {
    return {kPvcDelay,
            kPvcDelayVariance,
            kPvcLoadBits,
            kPvcLoadBitsSec,
            kPvcLoadPackets,
            kPvcLoadPacketsSec,
            kPvcThroughputBits,
            kPvcThroughputBitsSec,
            kPvcThroughputPackets,
            kPvcThroughputPacketsSec,
            kPvcOutboundUtilization,
            kPvcInboundUtilization,
            kPvcBecnStatus,
            kPvcFecnStatus,
            kPvcDeStatus,
            kPvcResidualErrorRate,
            kPvcBitUsageCounter};
}

std::vector<std::string_view> global_names() {
    return {kDelay,
            kDelayVariance,
            kLoadBits,
            kLoadBitsSec,
            kLoadPackets,
            kLoadPacketsSec,
            kThroughputBits,
            kThroughputBitsSec,
            kThroughputPackets,
            kThroughputPacketsSec,
            kNetworkCongestionStatus,
            kResidualErrorRate};
}

std::vector<std::string_view> cloud_names() {
    return {kCloudLatency,          kCloudDroppedPacketsSec,   kCloudReceivedBitsSec,
            kCloudForwardedBitsSec, kCloudReceivedPacketsSec,  kCloudForwardedPacketsSec};
}

}  // namespace netlab::framerelay::stat_name
