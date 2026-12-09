#include "netlab/ospf/config.hpp"

#include <cmath>

namespace netlab::ospf {

InterfaceConfig default_interface_config() { return InterfaceConfig{}; }
ProcessConfig default_process_config() { return ProcessConfig{}; }
AreaConfig default_area_config() { return AreaConfig{}; }

std::optional<AreaType> area_type_from_symbol(std::string_view s) {
    if (s == "Normal") return AreaType::Normal;
    if (s == "Stub Area") return AreaType::Stub;
    if (s == "Totally Stub Area") return AreaType::TotallyStub;
    // "Not-So-Stubby-Area (NSSA)" and "NSSA Totally Stub Area" exist in the GUI and have no
    // enumerant in the model (spec 10.3): refused rather than half-configured.
    return std::nullopt;
}

std::optional<InterfaceType> interface_type_from_symbol(std::string_view s) {
    if (s == "Point To Point") return InterfaceType::PtToPt;
    if (s == "Broadcast") return InterfaceType::Broadcast;
    if (s == "Non-Broadcast") return InterfaceType::NonBroadcast;
    if (s == "Point To Multipoint") return InterfaceType::PtToMultiPt;
    if (s == "MANET") return InterfaceType::Manet;
    return std::nullopt;
}

int auto_cost(double reference_bandwidth_bps, double iface_bandwidth_bps) {
    if (!(iface_bandwidth_bps > 0.0)) return 1;
    const double raw = std::floor(reference_bandwidth_bps / iface_bandwidth_bps);
    if (!(raw > 0.0)) return 1;
    if (raw > static_cast<double>(kMaxLinkMetric)) return kMaxLinkMetric;
    return static_cast<int>(raw);
}

}  // namespace netlab::ospf
