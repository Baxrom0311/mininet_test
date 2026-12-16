#pragma once
// The `IS-IS Parameters` attribute tree (spec-isis.md section 16), with a writer and a reader so
// that a configuration round-trips through the attribute store exactly as the model sees it.
//
// The tree the code walks is
//
//   IS-IS Parameters                       (1 row)
//   |-- Processes                          (1 row; the model only ever reads row 0)
//   |   |-- Process Tag                    (string, no simulation effect)
//   |   `-- Process Parameters             (1 row)  <- everything else lives here
//   `-- Interface Information              (one row per IP interface, matched by name)
//
// Attributes the simulation does not read are kept here too, with their exact names and
// defaults: T-28 asserts that setting them changes nothing, which is only a test if they exist.
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/isis/const.hpp"
#include "netlab/process/module.hpp"

namespace netlab::isis {

// ---- per (interface, level) --------------------------------------------------------------------
struct IfaceLevelConfig {
    std::uint32_t priority = kDefaultPriority;          // `Priority.Level-N`
    std::uint32_t metric = kDefaultMetric;              // `Metrics.Level-N`
    double csnp_interval = kDefaultCsnpInterval;        // `Timers.CSNP Interval.Level-N`
    double hello_interval = kDefaultHelloInterval;      // `Timers.Hello Interval.Level-N`
    std::uint32_t hello_multiplier = kDefaultHelloMultiplier;  // `Timers.Hello Multiplier.Level-N`
    // Read by nothing (spec 16.2): kept so that T-28 can set them.
    std::string te_metric = "IGP Metric";               // `TE Metrics.Level-N`
    std::string hello_padding = "Enabled";              // `Hello Padding.Level-N`
    std::int32_t fastflood_threshold = 10;              // `Fastflood Threshold.Level-N`
    std::string ldp_synchronization = "Disabled";       // `LDP Synchronization.Level-N`
    std::string password = "<Not Set>";                 // `Authentication.Level-N Password`
};

// ---- one `Interface Information` row ----------------------------------------------------------
struct IfaceInfoConfig {
    std::string name = "IF0";               // `Name`, how the row is matched to an interface
    bool enabled = true;                    // `Status`; in the real model set from IP
    IntfType interface_type = IntfType::P2P;  // `Interface Type`
    Level circuit_type = Level::L1L2;         // `Circuit Type`
    std::array<IfaceLevelConfig, kIntfLevelMax> levels{};
    double retransmit_interval = kDefaultRetransmitInterval;  // `Timers.Retransmit Interval`
    // Unread (spec 16.2).
    bool silent_mode = false;
    double lsp_interval = 33.0;                 // milliseconds
    double retransmit_throttle_interval = 33.0;  // milliseconds
    std::string mesh_group = "None";
    std::int64_t tag = 0;                        // 0 = None
};

// ---- redistribution (spec 15.3, 16.1) ---------------------------------------------------------
// One `Redistribution.Routing Protocols.<proto>` row.
struct RedistProtoConfig {
    std::string protocol;              // "Directly Connected", "Static", "BGP", ...
    bool enabled = false;              // `Redistribution`
    double metric = -1;                // `Metric`; -1 = `Use Default Metric`
    std::string route_map = "None";    // `Route Map / Route Policy`
    // Unread (spec 16.1): the target level and the metric type.
    Level target_level = Level::L2;
    std::string metric_type = "Internal";
    // BGP only; EIGRP's `AS Number` and OSPF's `Process Tag` identify the source instance.
    bool ibgp_and_ebgp = false;
    std::int64_t as_number = -1;
    std::string process_tag;
    // `Route Filter` -- unread; the name of a prefix list.
    std::string route_filter = "None";
};

struct RedistConfig {
    bool enabled = false;              // `Redistribution`
    double default_metric = -1;        // `Default Metric`; -1 = `Not Configured`
    std::vector<RedistProtoConfig> protocols;
    // `Redistribution Limit` -- unread.
    std::int64_t max_prefixes = 1000;
    std::int64_t threshold_percent = 75;
    bool warning_only = false;  // `Redistribution Limit.Warning Only`
    bool withdraw = false;      // `Redistribution Limit.Withdraw`
};

// ---- `Process Parameters` ----------------------------------------------------------------------
// One `Address Summarization` row (spec 16.1): unread by the simulation.
struct SummaryConfig {
    std::string address;
    std::string subnet_mask = "255.255.255.0";
    std::int64_t metric = -1;  // -1 = `Default`
    Level level = Level::L2;
};

// One `SPF Calculation Parameters.Level-N.Prefix Priority` row (spec 16.1): unread.
struct PrefixPriorityConfig {
    std::string priority = "Default";
    std::string access_list = "None";
    std::int64_t tag = 0;
};

// One `Routing Policies` row (spec 16.1): unread.
struct RoutingPolicyConfig {
    std::string route_map = "<Not Set>";
    std::string direction = "In";
};

struct ProcessConfig {
    std::string process_tag;           // `Process Tag`, no simulation effect
    // `Startup Parameters`
    std::string start_time = "constant (0.0)";  // a distribution spec, clamped up to 10 s
    std::string overload_bit = "Disabled";
    std::string overload_timeout = "N/A";
    std::string overload_suppress = "None";
    // `Network Entity Titles`
    std::vector<std::string> nets;
    Level system_type = Level::L1L2;             // `System Type`
    std::array<int, kIntfLevelMax> metric_style{kMetricStyleWide, kMetricStyleWide};
    std::int64_t admin_weight = kDefaultAdminWeight;
    // `Administrative Weight (Prefix)` rows: (weight, prefix).
    struct PrefixWeight {
        std::string address;
        std::string wildcard = "0.0.0.0";
        std::int64_t admin_weight = kDefaultAdminWeight;
    };
    std::vector<PrefixWeight> prefix_weights;
    // `SPF Calculation Parameters.Level-N`
    std::array<double, kIntfLevelMax> spf_min_interval{kDefaultSpfMinInterval, kDefaultSpfMinInterval};
    std::array<double, kIntfLevelMax> spf_initial_wait{5000.0, 5000.0};   // milliseconds, unread
    std::array<double, kIntfLevelMax> spf_wait_increment{5000.0, 5000.0};  // milliseconds, unread
    bool hello_padding = true;         // `Hello Padding`: an option bit nothing tests
    bool sticky_dr = false;            // `Sticky DR`: likewise
    std::string partition_handling = "No Special Handling";
    // `LS PDU Parameters`
    std::array<double, kIntfLevelMax> max_lifetime{1200.0, 1200.0};   // unread
    double zero_age_lifetime = 60.0;                                   // unread
    double min_generation_interval = kDefaultLspGenInterval;           // parsed, never used
    std::array<double, kIntfLevelMax> refresh_interval{900.0, 900.0};  // unread
    std::int64_t max_size = 1492;                                      // unread
    std::array<std::string, kIntfLevelMax> lsp_password{std::string("<Not Set>"), std::string("<Not Set>")};
    std::int64_t multipath_threshold = 6;   // `Multipath Routes Threshold`, unread
    std::size_t system_id_len = kDefaultSystemIdLen;
    std::uint8_t max_area_addrs = static_cast<std::uint8_t>(kDefaultMaxAreaAddrs);
    RedistConfig redist;
    // `Authentication` / `Nonstop Forwarding` / `Address Family Parameters` -- all unread.
    std::string area_password = "<Not Set>";
    std::string domain_password = "<Not Set>";
    std::string nsf_type = "Cisco";
    double nsf_interface_timer = 10.0;
    std::string nsf_interface_expires = "3 resends";
    double nsf_lifetime = 60.0;
    std::string address_family = "IPv4 - Unicast";
    bool adjacency_check = true;
    bool default_information_originate = false;
    std::array<bool, kIntfLevelMax> ispf{false, false};
    std::string routes_propagation = "Level 1 to 2";
    std::string os_type = "IOS XR";
    // `Routes Propagation.Distribute Access List`, `Route Filters`, `Dynamic Hostname`,
    // `Address Summarization`, `Prefix Priority` and `Routing Policies` -- all configurable and
    // all unread (spec 16.1).
    std::string distribute_access_list = "None";
    std::string send_filter = "None";
    std::string receive_filter = "None";
    std::string dynamic_hostname = "Disabled";
    std::vector<SummaryConfig> address_summarization;
    std::array<std::vector<PrefixPriorityConfig>, kIntfLevelMax> prefix_priority{};
    std::vector<RoutingPolicyConfig> routing_policies;
};

struct IsisConfig {
    ProcessConfig process;
    std::vector<IfaceInfoConfig> interfaces;
    // Our own module attribute (spec 18.3): the four traffic statistics are written only when
    // this is on, so that a default run matches a reference capture sample for sample.
    bool write_traffic_stats = false;
    // Test-only: keep a per-PDU history in the system. Off for a simulation run.
    bool record_history = false;
};

// ---- simulation-wide attributes (spec 16.3) ---------------------------------------------------
struct SimAttrs {
    bool sim_efficiency = false;  // `Isis_Sim_Efficiency`
    double stop_time = 0;         // `Isis_Stop_Time`
    int conf_log_limit = kLogLimitDefault;
    int proto_log_limit = kLogLimitDefault;
    int results_log_limit = kLogLimitDefault;
    int low_lev_log_limit = kLogLimitDefault;
};

// Writes `cfg` into `net`'s attribute store for the `isis` module. Call before the run.
void apply_config(process::Network& net, process::ObjId isis_module, const IsisConfig& cfg);
// Reads the configuration back the way `isis_sv_init` does (op_ima_obj_attr_get). Must run
// inside a process invocation of that module.
IsisConfig read_config(process::ObjId isis_module);
// Reads the simulation-wide attributes, reproducing the copy-paste defect of spec 16.3: the
// results and low-level limits take the CONFIGURATION limit's value whenever their own
// attribute is present.
SimAttrs read_sim_attrs();

// The attribute interface of the `isis` process model: `FsmDef::attributes`, which is what the
// CLI (`netlab info`) and the process editor read. Every default here is the value `read_config`
// and `read_sim_attrs` fall back to when the attribute is absent, so seeding the declared
// defaults onto a module changes nothing about a run.
//
// `AttrDef` is flat where the tree above is nested, so a leaf is declared under the dotted path
// `read_config` reads it by (`Timers.Hello Interval.Level-1`), and `Name`, the row-identity
// column, is left out. `isis_interface_fsm` and `isis_neighbor_fsm` declare nothing, which is
// also what their `.pr.m` files do.
const std::vector<process::AttrDef>& attribute_defs();

// `Level-1` / `Level-2` / `Level-1-2` <-> Level, as the attribute's symbol map has it.
std::string_view level_attr_name(Level l);
Level level_from_attr(std::string_view s, Level fallback = Level::L1L2);
std::string_view metric_style_name(int style);
int metric_style_from_attr(std::string_view s);

}  // namespace netlab::isis
