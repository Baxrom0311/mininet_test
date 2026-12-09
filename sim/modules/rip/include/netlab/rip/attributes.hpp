#pragma once
// RIP's attribute tree (sim/docs/spec-rip.md section 14): every attribute name, its symbol map
// and its default, with a writer and a reader so that a configuration round-trips through the
// attribute store exactly as `rip_v3` sees it. The process model itself only ever reads
// attributes, through `read_config`.
//
// Deviation from the reference attribute layout, recorded in sim/docs/rip.md: the attributes
// with no simulation effect (`Address Family`, `Network Information`,
// `Default Information Originate`, `Offset Lists`, the per-protocol `Route Filter`, `Name`,
// `Status`, `Holddown`) are declared and round-trip, but nothing reads them - which is exactly
// what spec 14.2/14.3 say the reference does with them.
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "netlab/process/module.hpp"
#include "netlab/rip/constants.hpp"

namespace netlab::rip {

// ---- attribute names ---------------------------------------------------------------------------
namespace attr {
inline constexpr std::string_view rip_parameters = "RIP Parameters";
inline constexpr std::string_view process_parameters = "Process Parameters";
inline constexpr std::string_view address_family = "Address Family";
inline constexpr std::string_view vrf_name = "Routing Instance / VRF Name";
inline constexpr std::string_view start_time = "Start Time";
inline constexpr std::string_view timers = "Timers";
inline constexpr std::string_view update_interval = "Update Interval";
inline constexpr std::string_view route_invalid = "Route Invalid";
inline constexpr std::string_view flush = "Flush";
inline constexpr std::string_view holddown = "Holddown";
inline constexpr std::string_view failure_impact = "Failure Impact";
inline constexpr std::string_view network_information = "Network Information";
inline constexpr std::string_view version = "Version";
inline constexpr std::string_view auto_summary = "Auto Summary";
inline constexpr std::string_view default_information_originate = "Default Information Originate";
inline constexpr std::string_view send_style = "Send Style";
inline constexpr std::string_view redistribution = "Redistribution";
inline constexpr std::string_view default_metric = "Default Metric";
inline constexpr std::string_view routing_protocols = "Routing Protocols";
inline constexpr std::string_view metric = "Metric";
inline constexpr std::string_view route_map = "Route Map / Route Policy";
inline constexpr std::string_view route_filter = "Route Filter";
inline constexpr std::string_view redistribution_type = "Redistribution Type";
inline constexpr std::string_view as_number = "AS Number";
inline constexpr std::string_view process_tag = "Process Tag";
inline constexpr std::string_view route_filters = "Route Filters";
inline constexpr std::string_view send_filter = "Send Filter";
inline constexpr std::string_view receive_filter = "Receive Filter";
inline constexpr std::string_view routing_policies = "Routing Policies";
inline constexpr std::string_view applicable_direction = "Applicable Direction";
inline constexpr std::string_view offset_lists = "Offset Lists";
inline constexpr std::string_view admin_weight = "Administrative Weight";
inline constexpr std::string_view admin_weight_prefix = "Administrative Weight (Prefix)";
// The four interface tables (spec 14.1). There is no loopback table.
inline constexpr std::string_view interface_information = "Interface Information";
inline constexpr std::string_view subinterface_information = "Subinterface Information";
inline constexpr std::string_view aggregate_interfaces = "Aggregate Interfaces";
inline constexpr std::string_view tunnel_interfaces = "Tunnel Interfaces";
// Interface columns (spec 14.3).
inline constexpr std::string_view name = "Name";
inline constexpr std::string_view status = "Status";
inline constexpr std::string_view silent_mode = "Silent Mode";
inline constexpr std::string_view advertisement_mode = "Advertisement Mode";
inline constexpr std::string_view cost = "Cost";
inline constexpr std::string_view send_version = "Send Version";
inline constexpr std::string_view receive_version = "Receive Version";
inline constexpr std::string_view triggered_extension = "Triggered Extension";
}  // namespace attr

// ---- defaults (spec 14.2, 14.3) ----------------------------------------------------------------
inline constexpr double kUpdateIntervalDefault = 30.0;
inline constexpr double kRouteInvalidDefault = 180.0;
inline constexpr double kFlushDefault = 240.0;
inline constexpr double kHolddownDefault = 180.0;
inline constexpr std::int64_t kAdminWeightDefault = 120;
inline constexpr int kDefaultMetricNotConfigured = -1;
inline constexpr std::string_view kStartTimeDefault = "uniform (5, 10)";
inline constexpr std::string_view kVrfNameGlobal = "Global";
inline constexpr int kCostDefault = 1;

// Symbol maps, as pairs of (display string, number a model reads). They are per attribute, never
// global (spec 14.2, 14.3).
const std::vector<std::pair<std::string, double>>& symbols_version();
const std::vector<std::pair<std::string, double>>& symbols_send_style();
const std::vector<std::pair<std::string, double>>& symbols_failure_impact();
const std::vector<std::pair<std::string, double>>& symbols_auto_summary();
const std::vector<std::pair<std::string, double>>& symbols_interface_version();
const std::vector<std::pair<std::string, double>>& symbols_advertisement_mode();
const std::vector<std::pair<std::string, double>>& symbols_silent_mode();
const std::vector<std::pair<std::string, double>>& symbols_route_invalid();
const std::vector<std::pair<std::string, double>>& symbols_flush();
const std::vector<std::pair<std::string, double>>& symbols_sim_efficiency();
const std::vector<std::pair<std::string, double>>& symbols_stop_time();

// ---- the configuration -------------------------------------------------------------------------
struct TimersConfig {
    double update_interval = kUpdateIntervalDefault;
    double route_invalid = kRouteInvalidDefault;
    double flush = kFlushDefault;
    double holddown = kHolddownDefault;  // no simulation effect (spec 18.9)
};

// One row under `Routing Protocols`. `protocol` is the attribute name of the row
// (`Directly Connected`, `Static`, `BGP`, `EIGRP`, `IGRP`, `IS-IS`, `OSPF`), which is also the
// source protocol it configures (spec 12.1).
struct RedistRowConfig {
    std::string protocol;
    bool enabled = false;
    int metric = kDefaultMetricNotConfigured;  // `Use Default Metric` = -1
    std::string route_map = "None";
    std::string route_filter = "None";  // no simulation effect
    int bgp_type = 0;                   // `EBGP Only`
    std::int64_t as_number = -1;
    std::string process_tag;
};

struct RedistConfig {
    int default_metric = kDefaultMetricNotConfigured;
    std::vector<RedistRowConfig> rows;
};

struct ProcessConfig {
    std::string address_family = "IPv4 - Any";  // no simulation effect
    std::string vrf_name{kVrfNameGlobal};
    std::string start_time{kStartTimeDefault};
    TimersConfig timers{};
    bool failure_impact_clear = false;  // `Retain Route Table`
    int version = static_cast<int>(VersionMode::RIPv1);
    bool auto_summary = true;
    int send_style = static_cast<int>(Compat::Bcast);
    RedistConfig redistribution{};
    std::int64_t admin_weight = kAdminWeightDefault;
    std::string send_filter = "None";
    std::string receive_filter = "None";
};

struct IfaceRowConfig {
    std::string name = "N/A";
    bool status = false;  // read-only mirror of IP's `Routing Protocol(s)`; no effect
    bool silent_mode = false;
    int advertisement_mode = static_cast<int>(AdvertiseMode::SplitHorizonWithPoisonReverse);
    int cost = kCostDefault;
    int send_version = static_cast<int>(VersionMode::Default);
    int receive_version = static_cast<int>(VersionMode::Default);
    bool triggered_extension = false;
};

struct RipConfig {
    std::vector<ProcessConfig> processes{ProcessConfig{}};
    std::vector<IfaceRowConfig> interfaces;
    std::vector<IfaceRowConfig> subinterfaces;
    std::vector<IfaceRowConfig> aggregates;
    std::vector<IfaceRowConfig> tunnels;
    Deviations deviations{};
};

// Writes `cfg` into `net`'s attribute store for the `rip` module. Call before the run.
void apply_config(process::Network& net, process::ObjId rip_module, const RipConfig& cfg);
// Reads it back the way `rip_v3` does (op_ima_obj_attr_get). Must run inside an invocation.
RipConfig read_config(process::ObjId rip_module);

// Writes the two simulation attributes `rip_v3` declares with their shipped defaults
// (`RIP Sim Efficiency` = Enabled, `RIP Stop Time` = 65.0) plus the four log-message limits with
// their code defaults, so a scenario starts from the configuration the reference ships
// (spec 14.4, acceptance test 0).
void apply_sim_attr_defaults(process::Network& net);
// `RIP Sim Efficiency` = Disabled, which is what every timing test of spec 20 assumes.
void disable_sim_efficiency(process::Network& net);

// The attribute definitions `rip_v3` declares, i.e. what a model's attribute interface shows.
const std::vector<process::AttrDef>& attribute_defs();

}  // namespace netlab::rip
