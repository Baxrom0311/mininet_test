#pragma once
// The OSPF attribute tree: exact attribute names, exact defaults, and the configuration structs
// the processes read (spec-ospf.md section 12 and 13).
//
// As in sim/modules/rtesupport, the configuration is handed to a module as a value before the
// run (`set_ospf_setup`) instead of being parsed out of the node's attribute tree: the names and
// defaults below are the contract, and `default_*()` returns exactly the reference model's
// defaults so that a test can assert them.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/ospf/constants.hpp"
#include "netlab/ospf/log.hpp"
#include "netlab/process/fsm.hpp"
#include "netlab/process/types.hpp"

namespace netlab::ospf {

using netaddr::Ipv4Address;

// ---- attribute names (spec 12) ----------------------------------------------------------------
namespace attr {
// simulation attributes (12.1)
inline constexpr std::string_view sim_efficiency = "OSPF Sim Efficiency";
inline constexpr std::string_view stop_time = "OSPF Stop Time";
inline constexpr std::string_view rte_table_export_import = "IP Routing Table Export/Import";
inline constexpr std::string_view lsp_routing_protocol = "LSP Routing Protocol";
inline constexpr std::string_view conf_log_limit = "OSPF Configuration Log Message Limit";
inline constexpr std::string_view protocol_log_limit = "OSPF Protocol Log Message Limit";
inline constexpr std::string_view results_log_limit = "OSPF Results Log Message Limit";
inline constexpr std::string_view lowlevel_log_limit = "OSPF Low-Level Log Message Limit";
// Read by the shared routing-convergence package rather than by OSPF itself (spec 14.5).
inline constexpr std::string_view routing_activity_idle_timer = "Routing Activity Idle Timer";
// module attribute (12.2)
inline constexpr std::string_view parameters = "OSPF Parameters";
inline constexpr std::string_view processes = "Processes";
inline constexpr std::string_view interface_information = "Interface Information";
inline constexpr std::string_view loopback_interfaces = "Loopback Interfaces";
inline constexpr std::string_view process_tag = "Process Tag";
inline constexpr std::string_view instance_id = "Instance ID";
inline constexpr std::string_view vrf_name = "VRF Name";
inline constexpr std::string_view version = "Version";
inline constexpr std::string_view process_parameters = "Process Parameters";
// process parameters (12.3)
inline constexpr std::string_view router_id = "Router ID";
inline constexpr std::string_view start_time = "Start Time";
inline constexpr std::string_view admin_intra_area = "Administrative Weight (Intra-Area)";
inline constexpr std::string_view admin_inter_area = "Administrative Weight (Inter-Area)";
inline constexpr std::string_view admin_external = "Administrative Weight (External)";
inline constexpr std::string_view admin_prefix = "Administrative Weight (Prefix)";
inline constexpr std::string_view reference_bandwidth = "Reference Bandwidth";
inline constexpr std::string_view spf_style = "SPF Calculation Parameters.Style";
inline constexpr std::string_view spf_delay = "SPF Calculation Parameters.Delay";
inline constexpr std::string_view spf_hold_time = "SPF Calculation Parameters.Hold Time";
inline constexpr std::string_view area_information = "Area Information";
inline constexpr std::string_view area_summarization = "Area Summarization";
inline constexpr std::string_view virtual_links = "Virtual Links";
inline constexpr std::string_view default_route_status = "Default Route Information.Status";
inline constexpr std::string_view default_route_metric = "Default Route Information.Metric";
inline constexpr std::string_view default_route_metric_type = "Default Route Information.Metric Type";
inline constexpr std::string_view external_route_information = "External Route Information";
inline constexpr std::string_view redistribution = "Redistribution";
inline constexpr std::string_view redistribution_default_metric = "Redistribution.Default Metric";
inline constexpr std::string_view network_information = "Network Information";
// interface information row (12.4)
inline constexpr std::string_view intf_name = "Name";
inline constexpr std::string_view intf_status = "Status";
inline constexpr std::string_view silent_mode = "Silent Mode";
inline constexpr std::string_view intf_type = "Type";
inline constexpr std::string_view router_priority = "Router Priority";
inline constexpr std::string_view area_id = "Area ID";
inline constexpr std::string_view process_tags = "Process Tag(s)";
inline constexpr std::string_view cost = "Cost";
inline constexpr std::string_view te_metric = "TE Metric";
inline constexpr std::string_view transmission_delay = "Timers.Interface Transmission Delay";
inline constexpr std::string_view hello_interval = "Timers.Hello Interval";
inline constexpr std::string_view router_dead_interval = "Timers.Router Dead Interval";
inline constexpr std::string_view retransmission_interval = "Timers.Retransmission Interval";
inline constexpr std::string_view neighbor_list = "Neighbor List";
// area information row (12.5)
inline constexpr std::string_view area_type = "Area Type";
inline constexpr std::string_view area_default_metric = "Default Route Information.Metric";
// external route information row (12.6)
inline constexpr std::string_view dest_address = "Destination Address";
inline constexpr std::string_view dest_mask = "Destination Mask";
inline constexpr std::string_view metric_type = "Metric Type";
inline constexpr std::string_view forwarding_address = "Forwarding Address";
// virtual link row (10.8)
inline constexpr std::string_view transit_area = "Transit Area";
inline constexpr std::string_view neighbor_router_id = "Neighbor Router ID";
}  // namespace attr

// ---- per-interface configuration (spec 12.4, 5.11) -------------------------------------------
// The defaults below are the hard-coded fall-backs of spec 5.11, which are also the declared
// attribute defaults except for `Area ID` (0.0.0.0) and `Type` (Point To Point).
struct InterfaceConfig {
    std::string name;
    std::int32_t iface_index = 0;  // row of the IP interface table
    Ipv4Address area = Ipv4Address{};
    double hello_interval = 10.0;
    double router_dead_interval = 40.0;
    double transmit_delay = 1.0;
    double retransmit_interval = 5.0;
    int cost = kCostAutoCalculate;  // -1 = Auto Calculate
    int router_priority = 1;
    InterfaceType type = InterfaceType::PtToPt;
    bool passive_mode = false;  // `Silent Mode`
    bool enabled = true;        // `Status`, driven by IP's `Routing Protocol(s)`
    // Statically configured neighbours of an NBMA / point-to-multipoint interface.
    struct StaticNeighbor {
        Ipv4Address address{};
        // Carried for the attribute tree's sake and deliberately NOT read: the reference model
        // reads only `Neighbor Address` from a `Neighbor List` row and hard-codes the static
        // neighbour's router priority to 1 (spec 12.4).
        int priority = 1;
    };
    std::vector<StaticNeighbor> neighbors;
};

// ---- per-loopback configuration (spec 12.2) ---------------------------------------------------
struct LoopbackConfig {
    std::string name;
    std::int32_t iface_index = -1;
    Ipv4Address area = Ipv4Address{};
};

// ---- per-area configuration (spec 12.5) -------------------------------------------------------
struct AreaConfig {
    Ipv4Address area_id{};
    AreaType type = AreaType::Normal;
    int default_cost = 1;  // `Default Route Information.Metric`
};

// One `Area Summarization` row (spec 10.4).
struct SummaryRange {
    Ipv4Address area_id{};
    netaddr::Ipv4Prefix range{};
    bool advertise = true;  // `Status`: advertise the aggregate, or hide the range
};

// One `Virtual Links` row (spec 10.8).
struct VirtualLinkConfig {
    Ipv4Address transit_area{};
    Ipv4Address neighbor_router_id{};
    double hello_interval = 10.0;
    double router_dead_interval = 40.0;
    double retransmit_interval = 5.0;
};

// One `External Route Information` row (spec 12.6).
struct ExternalRouteConfig {
    netaddr::Ipv4Prefix prefix{};
    int cost = 1;
    ExternalMetricType metric_type = ExternalMetricType::Type2;
    Ipv4Address forwarding_address{};  // `None` = 0.0.0.0
};

// `Default Route Information` of a process (spec 10.7).
struct DefaultRouteConfig {
    int status = kDefaultRouteDoNotOriginate;
    int metric = 1;
    ExternalMetricType metric_type = ExternalMetricType::Type2;
};

// `Redistribution` of a process (spec 10.7 item 2).
struct RedistributionConfig {
    bool enabled = false;
    // `Not Configured` is the default; the `Enabled` shorthand means metric 20.
    std::optional<int> default_metric;
    struct Source {
        std::int32_t proto_code = 0;  // rtesupport RouteProto code
        int metric = 20;
        ExternalMetricType metric_type = ExternalMetricType::Type2;
    };
    std::vector<Source> sources;
};

// ---- per-process configuration (spec 12.3) ----------------------------------------------------
struct ProcessConfig {
    std::int32_t tag = 1;
    std::uint8_t instance_id = 0;
    std::string vrf_name = "None";
    int version = 2;
    std::string router_id_text = "Auto Assigned";
    // `Start Time` default: uniform (5.0, 10.0). Drawn once per process at init.
    std::string start_time_spec = "uniform (5.0, 10.0)";
    std::optional<double> start_time_fixed;  // tests pin the draw
    std::int64_t admin_intra_area = 110;
    std::int64_t admin_inter_area = 110;
    std::int64_t admin_external = 110;
    double reference_bandwidth = 1e8;  // 100 Mbps
    bool spf_lsa_driven = true;        // `Style` = LSA Driven
    double spf_delay = 5.0;
    double spf_hold_time = 10.0;
    std::vector<AreaConfig> areas;
    std::vector<SummaryRange> summaries;
    std::vector<VirtualLinkConfig> virtual_links;
    DefaultRouteConfig default_route{};
    std::vector<ExternalRouteConfig> external_routes;
    RedistributionConfig redistribution{};
};

// ---- the module's `OSPF Parameters` (spec 12.2) ------------------------------------------------
struct OspfSetup {
    std::vector<ProcessConfig> processes{ProcessConfig{}};
    std::vector<InterfaceConfig> interfaces;
    std::vector<LoopbackConfig> loopbacks;
    // Simulation attributes (spec 12.1). The model's own fall-backs are efficiency ON with a
    // 260 s stop time; a scenario that wants OSPF to run to the end sets `sim_efficiency` false.
    bool sim_efficiency = kSimEffDefault;
    double stop_time = kStopTimeDefault;
    bool import_rte_table = false;
    // `Routing Activity Idle Timer`, the simulation attribute the shared routing-convergence
    // package reads; its fall-back value is 5 s (spec 14.5, convergence.hpp).
    double routing_activity_idle_timer = kRoutingActivityIdleTimerDefault;
    // The four notification-log limits of spec 12.1 / 15.1. Until they were attributes nothing
    // could move them off `kDefaultLogLimit`, which is still what they are.
    int conf_log_limit = kDefaultLogLimit;
    int protocol_log_limit = kDefaultLogLimit;
    int results_log_limit = kDefaultLogLimit;
    int lowlevel_log_limit = kDefaultLogLimit;
    // `vendor_name` of the IP module: the loopback stub link costs 0 for exactly this string.
    std::string vendor_name;
    // Keeps a bounded in-memory history of state changes, log entries and sent packets for the
    // tests. Off in a simulation run.
    bool record_history = false;
};

// ---- the published attribute interface (spec 12) ----------------------------------------------
// `FsmDef::attributes` of `ospf_v2`: every name above with its type, default, units, doc string
// and symbol map, which is what the CLI (`netlab info`) and the process editor read. The four
// child models -- `ospf_process`, `ospf_interface_v2`, `ospf_neighbor_v2` and
// `ospf_virtual_interface_v2` -- declare nothing, and neither do their `.pr.m` files, so an empty
// list there is the parity-correct answer and not a gap.
//
// `AttrDef` is flat where the tree is nested, so a leaf is declared under the dotted path the
// specification names it by (`SPF Calculation Parameters.Delay`), and `Name`, the row-identity
// column, is left out.
const std::vector<process::AttrDef>& attribute_defs();

// The seam between that interface and `OspfSetup`, applied once by the root process when it
// initialises. An attribute whose value differs from its declared default wins over the field
// `set_ospf_setup` installed; an absent attribute, or one still at its declared default, leaves
// the setup alone -- so a scenario configured in C++ behaves exactly as it did before, and one
// configured from the CLI or the interface is obeyed. Idempotent.
//
// Only the module-wide and process-wide scalars are read: the per-interface, per-area,
// per-virtual-link and per-external-route tables are declared so that a tool can see them, and
// are still installed through `OspfSetup`'s own vectors (sim/docs/ospf.md).
void apply_attribute_overrides(process::ObjId module, OspfSetup& setup);

// The declared defaults, so a test can assert them without building a node.
InterfaceConfig default_interface_config();
ProcessConfig default_process_config();
AreaConfig default_area_config();

// `Area Type` symbol -> enum. NSSA and NSSA Totally Stub have no enumerant in the reference
// model (spec 10.3); we refuse them outright instead of reproducing the half-configured state.
std::optional<AreaType> area_type_from_symbol(std::string_view s);
// `Type` symbol -> interface type.
std::optional<InterfaceType> interface_type_from_symbol(std::string_view s);

// The auto cost of spec 5.11 / 9.10: clamp(1, 65535, floor(reference / bandwidth)).
int auto_cost(double reference_bandwidth_bps, double iface_bandwidth_bps);

}  // namespace netlab::ospf
