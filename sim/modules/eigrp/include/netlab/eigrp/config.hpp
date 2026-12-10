#pragma once
// The attribute tree of sim/docs/spec-eigrp.md section 16, as configuration structures with the
// reference's names and defaults. The 51 names the reference code actually reads are the ones
// spelled out in `attr` below; the attributes it stores nowhere are carried here too (so a
// configuration round-trips) and marked inert.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/eigrp/constants.hpp"
#include "netlab/eigrp/deviations.hpp"
#include "netlab/eigrp/metric.hpp"
#include "netlab/netaddr/ipv4.hpp"

namespace netlab::eigrp {

using netaddr::Ipv4Address;
using netaddr::Ipv4Prefix;

// ---- attribute names (spec 16.1) -------------------------------------------------------------
namespace attr {
inline constexpr std::string_view parameters = "EIGRP Parameters";
inline constexpr std::string_view process_parameters = "Process Parameters";
inline constexpr std::string_view process_id = "Process ID";
inline constexpr std::string_view address_family_parameters = "Address Family Parameters";
inline constexpr std::string_view address_family = "Address Family";
inline constexpr std::string_view vrf_name = "VRF Name";
inline constexpr std::string_view network_information = "Network Information";
inline constexpr std::string_view network = "Network";
inline constexpr std::string_view router_id = "Router ID";
inline constexpr std::string_view start_time = "Start Time";
inline constexpr std::string_view autonomous_system = "Autonomous System";
inline constexpr std::string_view auto_summary = "Auto Summary";
inline constexpr std::string_view active_time = "Active Time";
inline constexpr std::string_view variance = "Variance";
inline constexpr std::string_view traffic_share = "Traffic Share";
inline constexpr std::string_view passive_interfaces = "Passive Interfaces";
inline constexpr std::string_view interface_name = "Interface Name";
inline constexpr std::string_view multipath_routes_threshold = "Multipath Routes Threshold";
inline constexpr std::string_view metric_parameters = "Metric Parameters";
inline constexpr std::string_view holddown = "Holddown";
inline constexpr std::string_view maximum_hops = "Maximum Hops";
inline constexpr std::string_view type_of_service = "Type of Service";
inline constexpr std::string_view k1 = "K1";
inline constexpr std::string_view k2 = "K2";
inline constexpr std::string_view k3 = "K3";
inline constexpr std::string_view k4 = "K4";
inline constexpr std::string_view k5 = "K5";
inline constexpr std::string_view neighbors = "Neighbors";
inline constexpr std::string_view ip_address = "IP Address";
inline constexpr std::string_view interface = "Interface";
inline constexpr std::string_view stub = "Stub";
inline constexpr std::string_view default_information = "Default Information";
inline constexpr std::string_view redistribution = "Redistribution";
inline constexpr std::string_view admin_weight_internal = "Administrative Weight (Internal)";
inline constexpr std::string_view admin_weight_external = "Administrative Weight (External)";
inline constexpr std::string_view admin_weight_prefix = "Administrative Weight (Prefix)";
inline constexpr std::string_view route_filters = "Route Filters";
inline constexpr std::string_view route_filter = "Route Filter";
inline constexpr std::string_view offset_lists = "Offset Lists";
inline constexpr std::string_view access_list = "Access List";
inline constexpr std::string_view direction = "Direction";
inline constexpr std::string_view offset = "Offset";
inline constexpr std::string_view interface_information = "Interface Information";
inline constexpr std::string_view name = "Name";
inline constexpr std::string_view status = "Status";
inline constexpr std::string_view hello_interval = "Hello Interval";
inline constexpr std::string_view hold_time = "Hold Time";
inline constexpr std::string_view bandwidth_percent = "Bandwidth Percent";
inline constexpr std::string_view split_horizon = "Split Horizon";
inline constexpr std::string_view summary_addresses = "Summary Addresses";
inline constexpr std::string_view address = "Address";
inline constexpr std::string_view mask = "Mask";
inline constexpr std::string_view as = "AS";
inline constexpr std::string_view ases = "AS(es)";
inline constexpr std::string_view as_number = "AS Number";
inline constexpr std::string_view authentication = "Authentication";
inline constexpr std::string_view mode = "Mode";
inline constexpr std::string_view key_chain = "Key Chain";
inline constexpr std::string_view next_hop_self = "Next Hop Self";
inline constexpr std::string_view subinterface_information = "Subinterface Information";
inline constexpr std::string_view aggregate_interfaces = "Aggregate Interfaces";
inline constexpr std::string_view loopback_interfaces = "Loopback Interfaces";
inline constexpr std::string_view tunnel_interfaces = "Tunnel Interfaces";
inline constexpr std::string_view redistribution_type = "Redistribution Type";
inline constexpr std::string_view default_metric = "Default Metric";
inline constexpr std::string_view metric = "Metric";
inline constexpr std::string_view bandwidth = "Bandwidth";
inline constexpr std::string_view delay = "Delay";
inline constexpr std::string_view reliability = "Reliability";
inline constexpr std::string_view load = "Load";
inline constexpr std::string_view mtu = "MTU";
inline constexpr std::string_view process_tag = "Process Tag";
inline constexpr std::string_view route_map = "Route Map / Route Policy";
inline constexpr std::string_view routing_protocols = "Routing Protocols";
}  // namespace attr

// ---- simulation attributes (spec 16.3) -------------------------------------------------------
namespace sim_attr {
inline constexpr std::string_view sim_efficiency = "EIGRP Sim Efficiency";
inline constexpr std::string_view stop_time = "EIGRP Stop Time";
inline constexpr std::string_view metric_file = "EIGRP Metric Component Specification File";
inline constexpr std::string_view conf_log_limit = "EIGRP Configuration Log Message Limit";
inline constexpr std::string_view protocol_log_limit = "EIGRP Protocol Log Message Limit";
inline constexpr std::string_view results_log_limit = "EIGRP Results Log Message Limit";
inline constexpr std::string_view low_level_log_limit = "EIGRP Low-Level Log Message Limit";
inline constexpr std::string_view export_import = "IP Routing Table Export/Import";
inline constexpr std::string_view default_metric_file = "eigrp_metric_compute_support";
}  // namespace sim_attr

// A route filter / access list, as the `Route Filters` and `Offset Lists` attributes name one.
// The routing core's policy engine owns the full prefix-list machinery; EIGRP only needs
// "does this prefix pass", so a filter here is an ordered list of permit/deny prefixes with an
// implicit deny at the end, which is how an access list applied to routes behaves.
struct RouteFilterRule {
    Ipv4Prefix prefix{};
    bool exact = false;  // match this prefix only, rather than everything inside it
    bool permit = true;
};

struct RouteFilter {
    std::string name;
    std::vector<RouteFilterRule> rules;
    bool implicit_permit = false;  // what an unmatched prefix gets; an access list denies
    bool permits(const Ipv4Prefix& p) const;
    bool matches(const Ipv4Prefix& p) const;  // "the access list applies to this prefix"
};

// One row of `Summary Addresses` (spec 11.5).
struct SummaryAddressRow {
    std::int32_t as = kInvalidAs;  // kInvalidAs = every AS of this interface
    Ipv4Prefix prefix{};
};

// One row of `Interface Information`, resolved for one AS (spec 16.2).
struct IfaceConfig {
    std::string name;
    bool runs_eigrp = false;              // from IP's per-interface `Routing Protocol(s)` bits
    double hello_interval = kDefaultHelloInterval;
    // `Hold Time`: kHoldTimeThreeHelloTimes (-1) is the symbol "3 Hello Times".
    double hold_time = kHoldTimeThreeHelloTimes;
    bool split_horizon = true;
    // Each of those three attributes is its own table indexed by AS number in the reference
    // (spec 16.2), so one interface can serve several ASes with different timers and each
    // attribute falls back -- and logs -- on its own when it has no row for an AS. A non-empty
    // list here is that table: `(AS number, value)` rows, resolved independently of the other
    // two and of `AS(es)`. An empty list means the single value above applies to every AS of
    // this interface, which is all a one-process node needs.
    std::vector<std::pair<std::int32_t, double>> hello_interval_rows;
    std::vector<std::pair<std::int32_t, double>> hold_time_rows;
    std::vector<std::pair<std::int32_t, bool>> split_horizon_rows;
    bool passive = false;
    std::vector<SummaryAddressRow> summary_addresses;
    std::string send_filter;     // `Route Filters`.`Send Filter`
    std::string receive_filter;  // `Route Filters`.`Receive Filter`
    OffsetTable offsets;
    std::vector<std::int32_t> ases;  // `AS(es)`: which ASes send updates on this interface
    // Interface metric inputs. A value of -1 means "Default", which sends the delay to the
    // table of spec 7.5 and the bandwidth to the interface's data rate.
    double user_delay = -1.0;        // units of 10 us
    double user_bandwidth = -1.0;    // kbit/s
    double user_load = -1.0;         // 0..255
    double user_reliability = -1.0;  // 0..255
    // Inert, stored so that a configuration round-trips (19.23, 19.24).
    double bandwidth_percent = 50.0;
    bool next_hop_self = true;
    bool authentication_enabled = false;
    std::string authentication_mode = "None";
    std::string authentication_key_chain = "None";
};

// One source protocol of `Redistribution` (spec 12.5).
struct RedistSource {
    std::string protocol;  // "rip", "ospf", "bgp", "isis", "static", "connected", "eigrp", "igrp"
    bool enabled = false;
    std::string process_tag;
    std::int32_t as_number = kInvalidAs;
    std::string redistribution_type;  // BGP only
    std::string route_map;
    std::string route_filter;
    // `Metric`: each component is `Not Configured` unless set.
    std::optional<double> bandwidth, delay, reliability, load, mtu;
    bool has_metric() const {
        return bandwidth || delay || reliability || load || mtu;
    }
};

struct RedistConfig {
    bool enabled = false;
    // `Default Metric`, all five `Not Configured` by default.
    std::optional<double> def_bandwidth, def_delay, def_reliability, def_load, def_mtu;
    std::vector<RedistSource> sources;
    bool default_metric_configured() const {
        return def_bandwidth || def_delay || def_reliability || def_load || def_mtu;
    }
    const RedistSource* source(std::string_view protocol) const;
};

// One address family of one EIGRP process: `EigrpT_AS_Params` plus the attributes the reference
// keeps elsewhere (spec 16.1).
struct AsConfig {
    std::int32_t process_id = kDefaultProcessId;
    std::int32_t as_id = kAsIdSameAsProcessId;  // the sentinel means "same as the process id"
    std::string vrf_name = "None";
    std::string address_family = "IPv4 - Any";
    std::string router_id_text = "Auto Assigned";
    Ipv4Address router_id{};
    std::string start_time_dist = "constant (5)";
    double start_time = kDefaultStartTime;  // the sampled outcome; <= 0 is replaced by 5 s
    bool auto_summary = true;
    int variance = kDefaultVariance;
    TrafficShare traffic_share = TrafficShare::Balanced;
    std::uint32_t admin_internal = kDefaultAdminInternal;
    std::uint32_t admin_external = kDefaultAdminExternal;
    KValues k{};
    OffsetTable offsets;             // the process-level `Offset Lists`
    std::string filter_in;           // the process-level `Route Filters`
    std::string filter_out;
    std::vector<std::string> passive_interfaces;
    RedistConfig redist;
    // Inert (19.24, 19.25): stored, read by nothing.
    std::string active_time = "Disabled";
    std::string multipath_routes_threshold = "Unlimited";
    std::string holddown = "Disabled";
    std::string maximum_hops;
    std::string type_of_service;
    std::string default_information = "Not Configured";
    std::vector<Ipv4Prefix> network_information;
    std::uint32_t stub_flags = 0;  // `Stub`, inert unless `Deviations::stub_routing`
    bool stub = false;
    struct NeighborRow {
        Ipv4Address address{};
        std::string interface;
        bool stub = true;
    };
    std::vector<NeighborRow> neighbors;
    // Per-prefix administrative-distance overrides (`Administrative Weight (Prefix)`).
    std::vector<std::pair<Ipv4Prefix, std::uint32_t>> prefix_admin_weights;
    // The named filters and access lists `Route Filters` and `Offset Lists` refer to.
    std::vector<RouteFilter> filters;
    const RouteFilter* filter(std::string_view name) const;

    // The AS number the process runs under, resolving the sentinel.
    std::int32_t effective_as() const { return as_id == kAsIdSameAsProcessId ? process_id : as_id; }
    std::uint32_t admin_for(const Ipv4Prefix& p, bool external) const;
};

// The whole `EIGRP Parameters` subtree of one node.
struct NodeConfig {
    std::vector<AsConfig> processes;              // one entry per address-family row
    std::vector<IfaceConfig> interfaces;          // index-parallel with IP's interface table
    SimEffMode sim_efficiency = SimEffMode::Enabled;
    double stop_time = kDefaultStopTime;
    std::string metric_file{sim_attr::default_metric_file};
    int conf_log_limit = kDefaultConfLogLimit;
    int protocol_log_limit = kDefaultProtocolLogLimit;
    int results_log_limit = kDefaultResultsLogLimit;
    int low_level_log_limit = kDefaultLowLevelLogLimit;
    std::string export_import = "None";
    Deviations deviations{};
    // The data-rate -> delay table; empty means "use the shipped one" (spec 7.5).
    MetricComponentTable metric_table{};
};

// spec 16.2: resolve one interface row for one AS, applying every documented fallback. `log`
// receives the configuration log entries the resolution produces, in order.
struct ResolvedIface {
    double hello_period = kDefaultHelloInterval;
    double hold_time = kDefaultHoldTime;
    bool split_horizon = true;
};
enum class ConfigLog : std::uint8_t {
    IntfTableAttr,        // no `Interface Information` row at all: defaults used
    NoConfForAs,          // the row has no sub-row for this AS
    HelloGreaterThanHold, // the hello interval is not smaller than the hold time
    InvalidPassiveName,   // a `Passive Interfaces` row names an unknown interface
    NegStartTime,         // the sampled start time was <= 0 and became 5 s
    StopTimeChange,       // the configured stop time was raised to start + 125 s
    SimEff,               // "EIGRP will be silent after ..."
};
std::string_view to_string(ConfigLog l);

// Resolves `hello_period`, `hold_time` and `split_horizon` for one AS, writing the log kinds it
// produces (with the attribute each is about) into `log`.
ResolvedIface resolve_iface(const IfaceConfig* row, std::int32_t as_id, bool loopback,
                            std::vector<std::pair<ConfigLog, AttrKind>>& log);

}  // namespace netlab::eigrp
