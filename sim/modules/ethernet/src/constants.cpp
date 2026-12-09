#include "netlab/ethernet/constants.hpp"

#include <cmath>

#include "netlab/netmodel/pipeline.hpp"

namespace netlab::ethernet {

bool valid_link_rate(double rate) {
    return rate == kRate10M || rate == kRate100M || rate == kRate1G || rate == kRate10G;
}

SimTime bit_time(std::uint64_t bits, double rate) { return netmodel::stages::transmission_delay(bits, rate); }

std::string_view to_string(PortState s) {
    switch (s) {
        case PortState::Disabled: return "DISABLED";
        case PortState::Listening: return "LISTENING";
        case PortState::Learning: return "LEARNING";
        case PortState::Forwarding: return "FORWARDING";
        case PortState::Blocking: return "BLOCKING";
    }
    return "?";
}

std::string_view to_string(PortRole r) {
    switch (r) {
        case PortRole::Disabled: return "Disabled";
        case PortRole::Alternate: return "Alternate";
        case PortRole::Backup: return "Backup";
        case PortRole::Designated: return "Designated";
        case PortRole::Root: return "Root";
        case PortRole::Master: return "Master";
    }
    return "?";
}

int path_cost_for_rate(double rate_bps) {
    // 802.1D-1998 recommendations for the rates the model tabulates, then the power-of-5 formula
    // with C truncation towards zero and the [1, 65535] clamp.
    if (rate_bps == 4e6) return 250;
    if (rate_bps == kRate10M) return 100;
    if (rate_bps == 16e6) return 62;
    if (rate_bps == kRate100M) return 19;
    if (rate_bps == kRate1G) return 4;
    if (!(rate_bps > 0)) return kMaxPathCost;
    const double v = 100.0 / std::pow(5.0, std::log10(rate_bps / 1e7));
    int cost = static_cast<int>(v);  // truncation towards zero, as C does
    if (cost < kMinPathCost) cost = kMinPathCost;
    if (cost > kMaxPathCost) cost = kMaxPathCost;
    return cost;
}

}  // namespace netlab::ethernet
