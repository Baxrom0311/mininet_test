#pragma once
// The `Redistribution` configuration every routing protocol shares, and the algorithm each one
// runs once per source protocol to install its matrix rows (spec section 14.1 and 14.2).
//
// The attribute names and defaults are in `attributes.hpp`; this header is the parsed form plus
// the algorithm, which lives in the routing core because every protocol runs exactly the same
// one.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "netlab/rtesupport/policy.hpp"
#include "netlab/rtesupport/redist.hpp"
#include "netlab/rtesupport/table.hpp"

namespace netlab::rtesupport {

// One row of ` Routing Protocols`: the per-pair compound of spec 14.1.
struct RedistPairConfig {
    bool enabled = true;                 // `Redistribution` inside an edited row
    std::optional<double> metric;        // nullopt = `Use Default Metric`
    std::string route_filter;            // `Route Filter`, a prefix-list name ("" = None)
    std::string route_map;               // `Route Map / Route Policy` ("" = None)
    bool subnet_redistribution = true;   // OSPF only
    std::int32_t metric_type = kOspfExtMetricType2;  // OSPF only
    std::uint32_t process_tag = 0;       // OSPF only: which OSPF process is the source
    std::uint32_t as_number = 0;         // EIGRP only: which EIGRP process is the source
    std::int8_t bgp_redist_type = kBgpNotBgp;  // BGP as the source only
};

// The `Redistribution` sub-tree of one protocol.
struct RedistConfig {
    bool enabled = false;                       // `Redistribution`, default Disabled
    std::optional<double> default_metric;       // ` Default Metric`, default Not Configured
    std::optional<std::int64_t> redistribution_limit;  // OSPF, EIGRP and IS-IS only
    // One row set per source protocol; only OSPF and EIGRP honour more than one row.
    std::map<RouteProto, std::vector<RedistPairConfig>> rows;
    // Custom protocols are accepted unconditionally, by label.
    std::vector<std::string> custom_sources;
    bool single_process = true;  // does my protocol support only one process?
    std::string vendor;          // "" = unknown, which is treated as Cisco
    double os_version = 0;
};

// Spec 14.2. Installs one matrix row per configured (source, target) pair and returns how many
// it installed. `policy` is consulted for the `set metric` substitution of rule 3.
std::size_t configure_redistribution(CommonRouteTable& table, const PolicyEngine& policy, RouteProcId my_id,
                                     const RedistConfig& cfg, const VendorMetricTable& vendors = {});

// True when the named route map carries at least one `set metric` statement, which is what lets
// it substitute for a missing metric (spec 14.2 rule 3).
bool route_map_sets_metric(const PolicyEngine& policy, std::string_view label);

// The configuration-tree name of a source protocol (spec 14.2), or "" when the protocol is not
// one of the seven the switch names.
std::string_view redist_source_name(RouteProto p);

}  // namespace netlab::rtesupport
