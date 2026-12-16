#pragma once
// Every attribute name, symbol and default of spec-mpls.md section 18.
//
// The names are the reference model's, because a scenario built for one has to configure the
// other. Each default is the one the specification records as read out of the model files, with
// the two traps it calls out kept as they are: the `Lifetime Multiplier` symbol `4` maps to 3.0,
// and the two LDP session timers arrive as -1.0 rather than 0.0 because their defaults are
// symbols whose mapped value is negative.
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/mpls/cspf.hpp"
#include "netlab/process/fsm.hpp"
#include "netlab/process/types.hpp"
#include "netlab/mpls/ldp.hpp"
#include "netlab/mpls/types.hpp"

namespace netlab::mpls::attr {

// ---- 18.1 the MPLS_Config node ---------------------------------------------------------------
inline constexpr std::string_view exp_drop_precedence = "EXP <--> Drop Precedence";
inline constexpr std::string_view exp_phb = "EXP <--> PHB";
inline constexpr std::string_view fec_specifications = "FEC Specifications";
inline constexpr std::string_view lsp_specification_file = "LSP Specification File";
// Promoted under a different name than the local one, deliberately.
inline constexpr std::string_view traffic_trunk_profiles = "Traffic Trunk Profiles";
inline constexpr std::string_view traffic_trunk_definitions = "Traffic Trunk Definitions";
inline constexpr std::string_view standard_mappings = "Standard Mappings";
inline constexpr std::string_view none = "None";
inline constexpr std::string_view not_used = "Not Used";
inline constexpr std::string_view machine_type_utilities = "Utilities";

// ---- 18.2 the simulation attributes ----------------------------------------------------------
inline constexpr std::string_view sim_ldp_discovery_start = "LDP Discovery Start Time";
inline constexpr std::string_view sim_ldp_discovery_end = "LDP Discovery End Time";
inline constexpr std::string_view sim_lsp_start = "LSP Start Time";
inline constexpr std::string_view sim_cspf_retry = "CSPF Retry Timer";
inline constexpr std::string_view sim_lsp_signaling_protocol = "LSP Signaling Protocol";
inline constexpr std::string_view sim_config_log_limit = "MPLS Configuration Log Message Limit";
inline constexpr std::string_view sim_ldp_log_limit = "MPLS LDP Log Message Limit";

struct SimulationDefaults {
    double ldp_discovery_start_time = -1.0;  // negative: do not start LDP discovery at all
    double ldp_discovery_end_time = 250.0;
    double lsp_start_time = 150.0;
    double cspf_retry_timer = 45.0;
    std::int32_t lsp_signaling_protocol = MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP;  // 0 = CR-LDP
    std::int32_t config_log_limit = 64;
    std::int32_t ldp_log_limit = 128;
};

// ---- 18.3 the node attribute `MPLS Parameters` ------------------------------------------------
inline constexpr std::string_view mpls_parameters = "MPLS Parameters";
inline constexpr std::string_view mpls_status = "Status";
inline constexpr std::string_view label_space_allocation = "Label Space Allocation";
inline constexpr std::string_view fast_reroute_status = "Fast Reroute Status";
inline constexpr std::string_view traffic_mapping_configuration = "Traffic Mapping Configuration";
inline constexpr std::string_view interface_information = "Interface Information";
inline constexpr std::string_view resource_class_configuration = "Resource Class Configuration";
inline constexpr std::string_view announce_igp_shortcuts = "Announce IGP Shortcuts";
inline constexpr std::string_view traffic_engineering_configuration = "Traffic Engineering Configuration";
inline constexpr std::string_view diffserv_te_parameters = "DiffServ TE Parameters";
inline constexpr std::string_view revert_timer = "Revert Timer";
inline constexpr std::string_view traffic_engineering = "Traffic Engineering";
inline constexpr std::string_view reoptimization_parameters = "Reoptimization Parameters";
inline constexpr std::string_view retry_timer_attr = "Retry Timer";
inline constexpr std::string_view layer_2_switching = "Layer 2 Switching";
// The two `Label Space Allocation` symbols.
inline constexpr std::string_view label_space_global = "Global (GLA)";
inline constexpr std::string_view label_space_interface = "Interface Specific";
// The three `Fast Reroute Status` symbols.
inline constexpr std::string_view frr_enabled = "Enabled";
inline constexpr std::string_view frr_disabled = "Disabled";
inline constexpr std::string_view frr_use_lsp = "Use LSP Configuration";
// The per-interface rows.
inline constexpr std::string_view iface_name = "Name";
inline constexpr std::string_view iface_te_link_cost = "TE Link Cost";
inline constexpr std::string_view iface_supported_resource_classes = "Supported Resource Classes";
inline constexpr std::string_view iface_bypass_tunnel_configuration = "Bypass Tunnel Configuration";
inline constexpr std::string_view iface_srlg_membership = "SRLG Membership";
inline constexpr std::string_view iface_passive_interface = "Passive Interface";
inline constexpr std::string_view iface_flooding_thresholds = "Flooding Thresholds";
inline constexpr std::string_view iface_subinterface_information = "Subinterface Information";
inline constexpr std::string_view unspecified = "Unspecified";

struct MplsParametersDefaults {
    bool status = false;                        // Disabled
    bool global_label_space = true;             // `Global (GLA)`
    std::int32_t fast_reroute_status = FRR_STATUS_PER_LSP_CONFIG;  // `Use LSP Configuration`
    double retry_timer = 120.0;                 // range 30..600
    double reoptimization_time = 3600.0;
    double reoptimization_cleanup_delay = 20.0;
    double reoptimization_installation_delay = 20.0;
    std::size_t resource_class_rows = 32;       // Resource_Class_0 .. Resource_Class_31
    // Per-interface defaults.
    bool iface_status = false;                  // Disabled
    bool iface_te_link_cost_specified = false;  // Unspecified
    bool iface_resource_classes_specified = false;  // Unspecified
    std::size_t iface_bypass_tunnel_rows = 0;   // `Not Used`, up to five rows when configured
    std::size_t iface_max_bypass_tunnel_rows = 5;
};

// ---- 18.4 the node attribute `LDP Parameters` -------------------------------------------------
inline constexpr std::string_view ldp_parameters = "LDP Parameters";
inline constexpr std::string_view ldp_router_id = "Router ID";
inline constexpr std::string_view ldp_discovery_configuration = "Discovery Configuration";
inline constexpr std::string_view ldp_link_hellos = "Link Hellos";
inline constexpr std::string_view ldp_link_hello_interval = "Link Hello Message Interval";
inline constexpr std::string_view ldp_link_hello_hold_time = "Link Hello Hold Time";
inline constexpr std::string_view ldp_targeted_hellos = "Targeted Hellos";
inline constexpr std::string_view ldp_targeted_hello_interval = "Targeted Hello Message Interval";
inline constexpr std::string_view ldp_targeted_hello_hold_time = "Targeted Hello Hold Time";
inline constexpr std::string_view ldp_targeted_hello_receive_filters = "Targeted Hello Receive Filters";
inline constexpr std::string_view ldp_backoff_delay = "Backoff Delay";
inline constexpr std::string_view ldp_session_configuration = "Session Configuration";
inline constexpr std::string_view ldp_keepalive_interval = "Keepalive Interval";
inline constexpr std::string_view ldp_hold_time = "Hold Time/Timeout";
inline constexpr std::string_view ldp_protection = "Protection";
inline constexpr std::string_view ldp_recovery_configuration = "Recovery Configuration";
inline constexpr std::string_view ldp_link_failure_detection = "Link Failure Detection";
inline constexpr std::string_view ldp_node_failure_detection = "Node Failure Detection";
inline constexpr std::string_view ldp_label_configuration = "Label Configuration";
inline constexpr std::string_view ldp_advertisement_policies = "Advertisement Policies";
inline constexpr std::string_view ldp_target_lsr_name = "Target LSR Name";
inline constexpr std::string_view ldp_hello_mode = "Hello Mode";
// The two symbols whose mapped value is negative.
inline constexpr std::string_view symbol_no_keepalive_messages = "No Keepalive Messages";
inline constexpr std::string_view symbol_none = "None";
inline constexpr std::string_view symbol_through_loss_of_signal = "Through Loss of Signal";
inline constexpr std::string_view symbol_through_keepalives = "Through Keepalives";
inline constexpr std::string_view symbol_immediate = "Immediate";

struct LdpParametersDefaults {
    bool status = false;                 // Disabled
    DiscoveryConfig discovery{};         // link hellos on, 20.0 s, 1000000.0 s, targeted off
    SessionConfig session{};             // both -1.0, from the two symbols
    double targeted_hello_interval = 0.0;
    double targeted_hello_hold_time = 0.0;
    double backoff_initial_delay = 15.0;
    double backoff_maximum_delay = 120.0;
    double protection_duration_hours = 24.0;
    bool link_failure_through_keepalives = false;  // `Through Loss of Signal`
    bool node_failure_through_keepalives = false;  // `Immediate`
};

// ---- 18.5 the module attribute `RSVP Protocol Parameters` -------------------------------------
inline constexpr std::string_view rsvp_protocol_parameters = "RSVP Protocol Parameters";
inline constexpr std::string_view rsvp_waiting_time = "Waiting Time";
inline constexpr std::string_view rsvp_refresh_interval = "Refresh Interval";
inline constexpr std::string_view rsvp_lifetime_multiplier = "Lifetime Multiplier";
inline constexpr std::string_view rsvp_blockade_multiplier = "Blockade Multiplier";
inline constexpr std::string_view rsvp_preemption = "Preemption";
inline constexpr std::string_view rsvp_authentication = "Authentication";
inline constexpr std::string_view rsvp_neighbor_configuration = "Neighbor Configuration";
inline constexpr std::string_view rsvp_graceful_restart = "Graceful Restart";
inline constexpr std::string_view rsvp_prefix_filtering = "Prefix Filtering";
inline constexpr std::string_view rsvp_iface_status = "RSVP Status";
inline constexpr std::string_view rsvp_max_reservable_bw = "Maximum Reservable BW";
inline constexpr std::string_view rsvp_max_bandwidth_per_flow = "Maximum Bandwidth Per Flow";

struct RsvpParametersDefaults {
    double waiting_time = 1.0;
    double refresh_interval = 30.0;
    double lifetime_multiplier = 3.0;
    double blockade_multiplier = 1.0;
    bool iface_rsvp_status = false;  // Disabled on every interface
    // A string, parsed at run time: the shipped default is 100 %, not the 75 % the attribute's
    // own description recommends.
    std::string_view max_reservable_bw = "100%";
    std::string_view max_bandwidth_per_flow = "-1";  // shown as `Maximum Reservable Bandwidth`
    double authentication_life_time = 1800.0;
    double graceful_restart_time = 120.0;
    double graceful_refresh_interval_ms = 5000.0;
    std::int32_t graceful_refresh_misses = 3;
};

// The four `Lifetime Multiplier` symbols. The symbol `4` is stored with the value 3.0, so a user
// who selects 4 gets a lifetime multiplier of 3.
inline constexpr std::array<std::pair<std::string_view, double>, 4> kLifetimeMultiplierSymbols{
    {{"1", 1.0}, {"2", 2.0}, {"3", 3.0}, {"4", 3.0}}};
double lifetime_multiplier_from_symbol(std::string_view symbol);

// The five `Refresh Interval` and four `Waiting Time` choices.
inline constexpr std::array<double, 5> kRefreshIntervalSymbols{10, 20, 30, 40, 50};
inline constexpr std::array<double, 4> kWaitingTimeSymbols{0.5, 1.0, 2.0, 5.0};
inline constexpr std::array<double, 6> kBlockadeMultiplierSymbols{0.1, 0.2, 0.5, 1.0, 2.0, 3.0};

// ---- 18.6 the LSP path object's attributes ----------------------------------------------------
// The names the reference code reads. Their defaults are not stored in any process model file
// (open item 26.5), so none is asserted here.
inline constexpr std::array<std::string_view, 30> kLspAttributeNames{
    "LSP Type",          "LSP Tag",            "LSP Metric",        "Start Time",
    "End Time",          "Path Details",       "Configured Paths",  "Explicit Routes",
    "Setup Parameters",  "Recovery Parameters", "Traffic Information", "TE Parameters",
    "Primary LSPs",      "Backup LSPs",        "Weight",            "Fast Reroute Status",
    "Bypass Tunnel Configuration",             "Traffic Mapping Configuration",
    "Address - Source",  "Address - Destination", "FEC/Destination Prefix", "A -> B",
    "Bit Number",        "Value",              "Type",              "LSP",
    "LSP Name",          "Node Name",          "Interface In",      "Label Operation"};

// The `Fast Reroute Configuration` row of `Recovery Parameters`.
inline constexpr std::string_view lsp_recovery_parameters = "Recovery Parameters";
inline constexpr std::string_view lsp_fast_reroute_configuration = "Fast Reroute Configuration";
inline constexpr std::string_view lsp_protection_scheme = "Protection Scheme";
inline constexpr std::string_view lsp_manytoone_backup_scheme = "Many-to-one Backup Scheme";

// ---- this port's own two module attributes ----------------------------------------------------
// Neither exists in the reference: `rsvp jitter` switches the 0.5 + uniform(0,1) refresh scaling
// of spec 13.5, and `rsvp sim efficiency` silences the periodic refreshes the way the other
// protocol modules' efficiency switches do.
inline constexpr std::string_view rsvp_jitter = "rsvp jitter";
inline constexpr std::string_view rsvp_sim_efficiency = "rsvp sim efficiency";

// ---- the published attribute interfaces (spec 18) ---------------------------------------------
// `FsmDef::attributes` of the four MPLS models that carry an attribute interface in the
// reference, one function each:
//
//   `mpls_mgr`      `MPLS Parameters` (18.3) and the seven simulation attributes (18.2). The
//                   simulation attributes are declared on the manager because the reference
//                   declares them in no model file at all -- they are read through
//                   `op_ima_sim_attr_get` from shared support code -- and the manager is this
//                   module's root process, which is where the other protocol modules declare
//                   theirs.
//   `mpls_config`   the `MPLS_Config` node's own attributes (18.1).
//   `mpls_ldp_mgr`  `LDP Parameters` (18.4).
//   `rsvp`          `RSVP Protocol Parameters` (18.5) and this port's own two switches.
//
// The other four models -- `mpls_discovery_mgr`, `mpls_session_mgr`, `mpls_lsp_mgr` and
// `mpls_ldp_topo` -- declare nothing, and neither do their `.pr.m` files, so an empty list there
// is the parity-correct answer and not a gap.
//
// `AttrDef` is flat where the tree is nested, so a leaf is declared under the dotted path spec 18
// names it by, and `Name`, the row-identity column, is left out.
const std::vector<process::AttrDef>& mgr_attribute_defs();
const std::vector<process::AttrDef>& config_attribute_defs();
const std::vector<process::AttrDef>& ldp_attribute_defs();
const std::vector<process::AttrDef>& rsvp_attribute_defs();

// `apply_attribute_overrides`, the seam between these four interfaces and `MplsSetup`, is
// declared beside that struct in processes.hpp.

}  // namespace netlab::mpls::attr
