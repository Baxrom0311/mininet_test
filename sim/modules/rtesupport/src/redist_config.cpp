#include "netlab/rtesupport/redist_config.hpp"

namespace netlab::rtesupport {

std::string_view redist_source_name(RouteProto p) {
    switch (p) {
        case RouteProto::DirectlyConnected: return "Directly Connected";
        case RouteProto::Static: return "Static";
        case RouteProto::Igrp: return "IGRP";
        case RouteProto::Eigrp: return "EIGRP";
        case RouteProto::Isis: return "IS-IS";
        case RouteProto::Bgp: return "BGP";
        case RouteProto::Ospf: return "OSPF";
        case RouteProto::Rip: return "RIP";
        case RouteProto::Ripng: return "RIPng";
        default: return {};
    }
}

bool route_map_sets_metric(const PolicyEngine& policy, std::string_view label) {
    const RouteMapEntry* map = policy.maps().find(label);
    if (map == nullptr) return false;
    for (const RouteMapTerm& term : map->term_array) {
        for (const SetInfo& s : term.set_info) {
            if (s.attr == SetAttr::Metric || s.attr == SetAttr::CompositeMetric) return true;
        }
    }
    return false;
}

std::size_t configure_redistribution(CommonRouteTable& table, const PolicyEngine& policy, RouteProcId my_id,
                                     const RedistConfig& cfg, const VendorMetricTable& vendors) {
    if (!cfg.enabled) return 0;
    const RouteProto my_proto = proto_of(my_id);
    std::size_t installed = 0;

    // Custom protocols are accepted unconditionally, with my default metric (spec 14.2).
    for (const std::string& label : cfg.custom_sources) {
        (void)label;
        if (table.install_redist_matrix_entry(my_id, routeproc_id(RouteProto::Custom),
                                              cfg.default_metric.value_or(0.0), kBgpNotBgp, Family::Ipv4,
                                              nullptr)) {
            ++installed;
        }
    }

    for (const auto& [source, row_set] : cfg.rows) {
        // A protocol with a single process skips its own row entirely.
        if (source == my_proto && cfg.single_process) continue;
        if (redist_source_name(source).empty()) continue;  // the switch's default arm

        std::size_t num_rows = row_set.size();
        // Multiple source processes are only honoured for OSPF and EIGRP.
        if (num_rows > 1 && source != RouteProto::Eigrp && source != RouteProto::Ospf) num_rows = 1;

        for (std::size_t i = 0; i < num_rows; ++i) {
            const RedistPairConfig& row = row_set[i];
            if (!row.enabled) continue;
            std::uint32_t as_number = 0;
            if (source == RouteProto::Ospf) {
                as_number = row.process_tag;
            } else if (source == RouteProto::Eigrp) {
                as_number = row.as_number;
            }
            const RouteProcId from_id = routeproc_id(source, as_number);
            if (from_id == my_id) continue;  // a process never redistributes itself

            std::optional<double> metric = row.metric;
            if (!metric.has_value()) {
                std::optional<double> fallback = cfg.default_metric;
                if (!fallback.has_value()) {
                    // Neither level configured: the vendor/OS table decides. A cell holding one
                    // of the sentinels of 14.3 may turn redistribution off or name a route-table
                    // metric code; a cell holding a plain number IS the metric to use, which is
                    // what the matrix is for (spec 14.4).
                    const std::optional<double> cell =
                        vendors.lookup(source, my_proto, cfg.vendor, cfg.os_version);
                    if (!cell.has_value()) continue;  // no data file for this vendor: no pair
                    const MetricInterpretation interp = interpret_metric_cell(my_proto, *cell);
                    if (!interp.enabled) continue;
                    fallback = interp.metric;
                }
                metric = fallback;
            }

            const std::int8_t bgp_type = source == RouteProto::Bgp
                                             ? (table.config().vrf ? kBgpIbgpAndEbgp : row.bgp_redist_type)
                                             : kBgpNotBgp;
            const RouteMapEntry* map = row.route_map.empty() ? nullptr : policy.maps().find(row.route_map);

            if (*metric == static_cast<double>(static_cast<std::int32_t>(RteMetricCode::Invalid))) {
                // A route map with a `set metric` statement substitutes for a missing metric;
                // without one the pair is simply not installed (spec 14.2 rule 3).
                if (map == nullptr) continue;
                if (!route_map_sets_metric(policy, row.route_map)) continue;
            }
            if (table.install_redist_matrix_entry(my_id, from_id, *metric, bgp_type, Family::Ipv4, map)) {
                ++installed;
            }
        }
    }
    return installed;
}

}  // namespace netlab::rtesupport
