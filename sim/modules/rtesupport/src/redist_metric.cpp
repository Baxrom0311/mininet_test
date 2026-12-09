// Metric translation per protocol pair: the sentinel sets and the per-target-protocol switch
// (spec 14.3-14.5).
#include "netlab/rtesupport/redist.hpp"

namespace netlab::rtesupport {

std::optional<DciProtocol> dci_protocol_of(RouteProto p) {
    switch (p) {
        case RouteProto::Bgp:
        case RouteProto::Ibgp: return DciProtocol::Bgp;
        case RouteProto::Eigrp:
        case RouteProto::ExternalEigrp: return DciProtocol::Eigrp;
        case RouteProto::Igrp: return DciProtocol::Igrp;
        case RouteProto::Isis: return DciProtocol::Isis;
        case RouteProto::Ospf: return DciProtocol::Ospf;
        case RouteProto::Rip:
        case RouteProto::Ripng: return DciProtocol::Rip;
        case RouteProto::DirectlyConnected: return DciProtocol::Connected;
        case RouteProto::Static: return DciProtocol::Static;
        default: return std::nullopt;
    }
}

MetricInterpretation interpret_metric(RouteProto target, DciMetricCode code) {
    using C = DciMetricCode;
    auto off = [] { return MetricInterpretation{false, 0}; };
    auto as = [](RteMetricCode c) {
        return MetricInterpretation{true, static_cast<double>(static_cast<std::int32_t>(c))};
    };
    switch (target) {
        case RouteProto::Bgp:
        case RouteProto::Ibgp:
            switch (code) {
                case C::UseIgpMetric:
                case C::UseRedistProtoMetric: return as(RteMetricCode::UseIgpMetric);
                case C::UseRouteMap: return as(RteMetricCode::Invalid);
                default: return off();
            }
        case RouteProto::Ospf:
        case RouteProto::Isis:
        case RouteProto::Rip:
        case RouteProto::Ripng:
            switch (code) {
                case C::UseIgpMetric:
                case C::UseRedistProtoMetric: return as(RteMetricCode::UseRedistProtoMetric);
                case C::UseRouteMap: return as(RteMetricCode::Invalid);
                default: return off();
            }
        case RouteProto::Eigrp:
        case RouteProto::ExternalEigrp:
        case RouteProto::Igrp:
            switch (code) {
                // The real model deliberately substitutes the interface-info metric for the
                // native metric, because native metric configuration is not implemented.
                case C::NativeMetric:
                case C::UseInterfaceInfo: return as(RteMetricCode::UseInterfaceInfo);
                case C::UseRouteMap: return as(RteMetricCode::Invalid);
                default: return off();
            }
        case RouteProto::DirectlyConnected:
        case RouteProto::Static:
            // No translation: the code is passed through.
            return MetricInterpretation{true, static_cast<double>(static_cast<std::int32_t>(code))};
        default: return off();
    }
}

MetricInterpretation interpret_metric_cell(RouteProto target, double cell) {
    // The sentinel band. Everything outside it is an ordinary metric that the real switches leave
    // untouched through their `default: break`, with redistribution still enabled (spec 14.4).
    if (cell < 0 && cell >= -7 && cell == static_cast<double>(static_cast<std::int32_t>(cell))) {
        return interpret_metric(target, static_cast<DciMetricCode>(static_cast<std::int32_t>(cell)));
    }
    return MetricInterpretation{true, cell};
}

DciMetricCode VendorMetricTable::lookup_code(RouteProto source, RouteProto target, std::string_view vendor,
                                             double os_version) const {
    auto value = lookup(source, target, vendor, os_version);
    if (!value.has_value()) return DciMetricCode::NoRedistribution;
    const double v = *value;
    if (v < 0 && v >= -7) return static_cast<DciMetricCode>(static_cast<std::int32_t>(v));
    return DciMetricCode::Error;
}

std::optional<double> VendorMetricTable::lookup(RouteProto source, RouteProto target, std::string_view vendor,
                                                double os_version) const {
    const auto s = dci_protocol_of(source);
    const auto t = dci_protocol_of(target);
    if (!s.has_value() || !t.has_value()) return std::nullopt;
    const auto ti = static_cast<std::size_t>(*t);
    if (ti >= kDciTargetProtocols) return std::nullopt;
    const std::size_t cell = static_cast<std::size_t>(*s) * kDciTargetProtocols + ti;
    // An unknown vendor is treated as Cisco (spec 14.3).
    for (int pass = 0; pass < 2; ++pass) {
        const std::string_view want = pass == 0 ? vendor : kDefaultVendor;
        for (const Range& r : ranges_) {
            if (r.vendor != want) continue;
            if (os_version < r.min_os_version || os_version > r.max_os_version) continue;
            if (cell >= r.cells.size()) continue;
            return r.cells[cell];
        }
    }
    return std::nullopt;
}

}  // namespace netlab::rtesupport
