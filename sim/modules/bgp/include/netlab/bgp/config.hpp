#pragma once
// spec-bgp.md section 15: the attribute tree as plain structs, with the reference's exact
// attribute names and decoded defaults.
//
// The structs are the seam the way `rtesupport::CoreSetup` is: a scenario fills them in, and
// `declare_attributes()` publishes the same names, defaults and symbol maps on the process
// model so a node's attribute tree can override them. Attributes the discrete-event model never
// reads (15.1.1) are published too, because a port must accept and ignore them.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/bgp/constants.hpp"
#include "netlab/bgp/policy.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/fsm.hpp"

namespace netlab::bgp {

namespace attr_name {
// 15.1 router-wide, under the module attribute `bgp parameters` (lower case).
inline constexpr std::string_view root = "bgp parameters";
inline constexpr std::string_view status = "Status";
inline constexpr std::string_view start_time = "Start Time";
inline constexpr std::string_view as_number = "AS Number";
inline constexpr std::string_view scan_time = "Scan Time";
inline constexpr std::string_view hold_timer = "Hold Timer";
inline constexpr std::string_view keep_alive_timer = "Keep Alive Timer";
inline constexpr std::string_view connect_retry_timer = "Connect Retry Timer";
inline constexpr std::string_view mrai = "Min Route Advertisement Interval";
inline constexpr std::string_view confed_id = "Confederation ID";
inline constexpr std::string_view confed_peers = "Confederation Peers";
inline constexpr std::string_view cluster_id = "Cluster ID";
inline constexpr std::string_view client_to_client_reflection = "Client-to-Client Reflection";
inline constexpr std::string_view send_community = "Send-Community";
inline constexpr std::string_view next_hop_self = "Next Hop Self";
inline constexpr std::string_view default_metric = "Default Metric";
inline constexpr std::string_view failure_detection_mode = "Failure Detection Mode";
// 15.2 per address family.
inline constexpr std::string_view address_family = "Address Family";
inline constexpr std::string_view vrf_name = "VRF Name";
inline constexpr std::string_view admin_weight_ebgp = "Administrative Weight (EBGP)";
inline constexpr std::string_view admin_weight_ibgp = "Administrative Weight (IBGP)";
inline constexpr std::string_view network_reachability = "Network Reachability Information";
inline constexpr std::string_view redistribution = "Redistribution";
inline constexpr std::string_view routing_protocols = "Routing Protocols";
inline constexpr std::string_view routing_policies = "Routing Policies";
// 15.3 per neighbour.
inline constexpr std::string_view ip_address = "IP Address";
inline constexpr std::string_view remote_as = "Remote AS";
inline constexpr std::string_view description = "Description";
inline constexpr std::string_view update_source = "Update Source";
inline constexpr std::string_view ebgp_multihop = "EBGP Multihop";
inline constexpr std::string_view allow_own_as_number = "Allow Own AS Number";
inline constexpr std::string_view as_override = "AS Override";
inline constexpr std::string_view route_file = "Route File";
inline constexpr std::string_view use_neighbor_group = "Use Neighbor Group";
inline constexpr std::string_view use_neighbor_template = "Use Neighbor Template";
inline constexpr std::string_view routing_instance = "Routing Instance / VRF Name";
// 15.4 per neighbour per address family.
inline constexpr std::string_view receive_prefix_list = "Receive Prefix/Distribute List";
inline constexpr std::string_view send_prefix_list = "Send Prefix/Distribute List";
inline constexpr std::string_view receive_distribute_list = "Receive Distribute List";  // older spelling
inline constexpr std::string_view send_distribute_list = "Send Distribute List";        // older spelling
inline constexpr std::string_view receive_path_list = "Receive Path List";
inline constexpr std::string_view send_path_list = "Send Path List";
inline constexpr std::string_view route_map = "Route Map / Route Policy";
inline constexpr std::string_view applicable_direction = "Applicable Direction";
// 15.6 simulation attributes.
inline constexpr std::string_view config_log_limit = "BGP Configuration Log Message Limit";
inline constexpr std::string_view protocol_log_limit = "BGP Protocol Log Message Limit";
inline constexpr std::string_view results_log_limit = "BGP Results Log Message Limit";
inline constexpr std::string_view low_level_log_limit = "BGP Low-Level Log Message Limit";
inline constexpr std::string_view rte_table_import_export = "IP Routing Table Export/Import";
inline constexpr std::string_view sim_efficiency_mode = "BGP Sim Efficiency Mode";
}  // namespace attr_name

// 15.3: the two strings that both mean "leave the update source unset".
inline constexpr std::string_view kUpdateSourceNotUsed = "Not Used";
inline constexpr std::string_view kUpdateSourceDefault = "Default";
// 14.3: the `Route File` default; anything else makes the node an external-AS stub.
inline constexpr std::string_view kRouteFileNotUsed = "NOT_USED";
// 14.1: the mask column's symbolic value.
inline constexpr std::string_view kSubnetMaskAutoAssign = "Auto Assigned";

// 15.1 defaults, as decoded.
inline constexpr double kDefaultStartTime = 70.0;
inline constexpr double kDefaultScanTime = 60.0;
inline constexpr double kDefaultHoldTimer = 180.0;
inline constexpr double kDefaultKeepAliveTimer = 60.0;
inline constexpr double kDefaultConnectRetryTimer = 120.0;
inline constexpr double kDefaultRouterMrai = 30.0;
inline constexpr int kDefaultLogMessageLimit = 25;

// 15.2 / 15.4: the `Send-Community` symbol map.
enum class SendCommunity : std::uint8_t { NotConfigured = 0, None = 1, Both = 2, Standard = 3, Extended = 4 };

// 14.1: one `Network Reachability Information` row.
struct NetworkStatement {
    netaddr::Ipv4Address address{};
    // nullopt means the symbolic `Auto Assigned`, i.e. derive the mask from the address class.
    std::optional<unsigned> prefix_length;
};

// 14.2.1: one redistribution source, with the per-protocol process selector of the only two
// protocols that have one.
struct RedistSource {
    rtesupport::RouteProto protocol = rtesupport::RouteProto::Static;
    std::int64_t metric = BGPC_REDIST_METRIC_NOT_CONFIGURED;
    std::string ospf_process_tag;  // OSPF's `Process Tag`
    std::int64_t eigrp_as = -1;    // EIGRP's `AS Number`
    std::string route_map;
};

// 15.2: one `Address Family Parameters` row of the router.
struct AddrFamilyConfig {
    AddrFamily family = AddrFamily::Ipv4;
    std::string vrf_name = "None";
    int admin_weight_ebgp = BGPC_DEFAULT_EBGP_ADMIN_WEIGHT;
    int admin_weight_ibgp = BGPC_DEFAULT_IBGP_ADMIN_WEIGHT;
    std::vector<NetworkStatement> network_statements;
    std::int64_t redist_default_metric = BGPC_REDIST_METRIC_NOT_CONFIGURED;
    std::vector<RedistSource> redistribution;
};

// 15.4: one neighbour's settings for one address family.
struct NeighborAfConfig {
    AddrFamily family = AddrFamily::Ipv4;
    // -1 = `Not Configured`, which is the attribute's default: the neighbour-level value then
    // decides (11.3).
    int next_hop_self = BGPC_NEXT_HOP_SELF_NOT_CONFIGURED;
    SendCommunity send_community = SendCommunity::NotConfigured;
    // <= 0 falls back to the router-wide value, then to 30 (eBGP) / 5 (iBGP).
    double mrai = -1.0;
    bool rr_client = false;
    bool client_to_client_reflection = true;
    bool default_originate = false;
    std::string default_originate_policy;
    int weight = 0;
    FilterOpts filters;
};

// 15.3: one `Neighbors` row.
struct NeighborConfig {
    netaddr::Ipv4Address address{};
    // BGPC_AS_NUM_UNASSIGNED (-2) = `Not Configured`, i.e. learn it from the OPEN.
    AsNumber remote_as = BGPC_AS_NUM_UNASSIGNED;
    std::string description;
    double hold_timer = -1.0;        // <= 0 falls back to the router-wide value
    double keep_alive_timer = -1.0;  // same
    std::string update_source{kUpdateSourceNotUsed};
    int ebgp_multihop = BGPC_NO_EBGP_MULTIHOP;
    bool allow_own_as_number = false;
    bool as_override = false;
    std::string route_file{kRouteFileNotUsed};
    std::string routing_instance;
    // 15.3: the neighbour-level `Next Hop Self`, read only when the per-family one is
    // `Not Configured`, and then only the exact `Enabled` counts (11.3).
    int next_hop_self = BGPC_NEXT_HOP_SELF_NOT_CONFIGURED;
    std::vector<NeighborAfConfig> families;

    const NeighborAfConfig* family_of(AddrFamily f) const;
};

// 15.1: the router-wide settings the discrete-event model actually reads.
struct RouterConfig {
    bool enabled = true;  // `Status`; the model never reads it (15.1)
    double start_time = kDefaultStartTime;
    AsNumber as_number = BGPC_AS_NUM_AUTO_ASSGN;  // comes from the IP module, not from BGP
    double scan_time = kDefaultScanTime;
    double hold_timer = kDefaultHoldTimer;
    double keep_alive_timer = kDefaultKeepAliveTimer;
    double connect_retry_timer = kDefaultConnectRetryTimer;
    double mrai = kDefaultRouterMrai;
    int confed_id = BGPC_INVALID_CONFED_ID;
    std::vector<AsNumber> confed_peers;
    std::optional<netaddr::Ipv4Address> cluster_id;  // set => this node is a route reflector
    bool client_to_client_reflection = true;
    SendCommunity send_community = SendCommunity::None;
    // 15.1.1: declared, and never read by either process model -- next-hop-self is resolved
    // per neighbour per family, with the neighbour-level value as the only fallback (11.3).
    int next_hop_self = BGPC_NEXT_HOP_SELF_DISABLED;
    std::int64_t default_metric = BGPC_REDIST_METRIC_NOT_CONFIGURED;
    // 15.1: the default symbol is `Fast External Fallover`, so fallover is ON by default, and
    // the setting is router-wide although the record that carries it is per connection.
    bool fast_external_fallover = true;
};

// 15.6: the simulation-level attributes.
struct SimConfig {
    int config_log_limit = kDefaultLogMessageLimit;
    int protocol_log_limit = kDefaultLogMessageLimit;
    // 15.6 / 18.5 row 51: the reference reads the results limit through the CONFIGURATION
    // limit's attribute name, so setting the results limit has no effect and setting the
    // configuration limit changes both. `results_limit_defect` reproduces that.
    int results_log_limit = kDefaultLogMessageLimit;
    bool results_limit_defect = true;
    bool import_rte_table = false;
    bool sim_efficiency_enabled = false;
};

// Everything one node's BGP module is configured with.
struct BgpConfig {
    RouterConfig router;
    std::vector<AddrFamilyConfig> families;
    std::vector<NeighborConfig> neighbors;
    SimConfig sim;
    PathLists path_lists;
    CommunityLists community_lists;
    Deviations deviations{};

    const AddrFamilyConfig* family_of(AddrFamily f) const;
};

// 15.4: resolve the effective MRAI of one peer/family (15.4, 5.5).
double effective_mrai(const RouterConfig& router, const NeighborAfConfig* af, ConnType conn_type);
// 15.3: resolve the effective hold and keepalive timers of one peer.
double effective_hold_timer(const RouterConfig& router, const NeighborConfig& nbr);
double effective_keepalive_timer(const RouterConfig& router, const NeighborConfig& nbr);
// 15.4: the four send-community flags a `Send-Community` value sets, for one connection type.
std::uint32_t send_community_flags(SendCommunity v);
// 15.4: the next-hop-self flag, with the router-wide fallback of 15.1.
// 11.3: resolved from the per-family value first -- where ANY non-zero value turns it on, so
// `Disable Inherited` enables it (a reference defect, 18.5) -- and from the neighbour-level value
// only when that one is `Not Configured`, where only the exact `Enabled` counts. The router-level
// attribute is never consulted.
bool next_hop_self_enabled(const NeighborConfig& nbr, const NeighborAfConfig* af);
// 14.1: the mask of one `network` statement -- the configured length, or the classful default.
netaddr::Ipv4Prefix network_statement_prefix(const NetworkStatement& n);
// 15.3: whether an `Update Source` string means "leave it unset".
bool update_source_unset(std::string_view s);

// The attribute declarations the process model publishes: every name of 15.1 with its decoded
// default and symbol map, plus the flow-analysis-only group of 15.1.1, which the model accepts
// and ignores.
std::vector<process::AttrDef> declare_attributes();
// The names of 15.1.1 -- published, never read.
std::vector<std::string_view> unread_router_attributes();

}  // namespace netlab::bgp
