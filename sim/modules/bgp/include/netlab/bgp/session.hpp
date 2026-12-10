#pragma once
// spec-bgp.md section 1.1 and 2: the two records the speaker and its children share, plus the
// MRAI delay store of 5.5.
//
// `ConnInfo` is allocated by the speaker and the pointer is handed to the child; both sides read
// and write it, so our port shares ONE mutable record rather than exchanging copies (1.1).
//
// Everything here is free of the FSM and of the kernel: the route pipelines of sections 9, 11 and
// 14 are plain functions over these records, which is what lets the acceptance tests of section
// 20 drive them without building a network (19.7). The few things that need the outside world --
// the IGP view, route installation into IP, the statistics, the logs, the clock and the jitter --
// arrive as function objects.
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "netlab/bgp/config.hpp"
#include "netlab/bgp/decision.hpp"
#include "netlab/bgp/policy.hpp"
#include "netlab/bgp/rib.hpp"
#include "netlab/bgp/stats.hpp"
#include "netlab/core/time.hpp"
#include "netlab/process/types.hpp"

namespace netlab::bgp {

struct LocalSystemInfo;

// 5.5: the per-connection per-family delay store. An ORDERED map keyed by the prefix, because
// the expiry callback iterates it and the order can reach a result (19.6).
class MraiStore {
public:
    struct Elem {
        SimTime earliest_mrai_compliant_time{};
        // The newest route held back for this prefix. A newer route REPLACES it; nothing is
        // queued, which is the whole point of MRAI (5.5.1).
        RteEntryPtr rte_entry;
        bool event_pending = false;
    };

    // What the compliance check needs from the outside.
    struct Env {
        SimTime now{};
        double mrai_seconds = BGPC_DEFAULT_MRAI_EBGP;
        // U(0, BGPC_MRAI_TIMER_JITTER), ADDED to the deadline, not multiplied.
        std::function<double()> jitter;
        // Makes sure a send event is pending at that time; called only when a route is held.
        std::function<void(SimTime)> ensure_event;
    };

    // `bgp_support_rte_mrai_timer_check`. True == BGPC_MRAI_COMPLIANT.
    bool check(const MpPrefix& prefix, const Env& env, RteEntryPtr rte);
    // `bgp_support_mrai_delayed_rtes_purge` for ONE prefix: a withdrawal drops any pending
    // advertisement of that prefix, so a withdrawal is never queued behind one -- and if the
    // prefix has NO entry in the store, one is created, with a deadline a full interval away and
    // no route. That is deliberate in the reference: a prefix this peer was never sent still
    // starts an MRAI interval here, so its first later advertisement to this peer is delayed.
    // The jitter is drawn only on the creating path, which is the reference's draw order.
    bool purge_one(const MpPrefix& prefix, const Env& env);
    // The whole list, for a store whose family is configured. Returns how many held routes went.
    std::size_t purge(std::span<const MpPrefix> withdrawn);
    // True when the store has an entry for that prefix at all.
    bool has(const MpPrefix& prefix) const { return elems_.find(prefix) != elems_.end(); }
    // `bgp_support_mrai_delayed_process`: the routes whose deadline has arrived, in prefix order,
    // removed from the store. Each one's entry has its deadline pushed out to
    // `now + MRAI + U(0, 0.001)` as the route leaves, so the NEXT advertisement of that prefix is
    // held for a full interval -- without that, one extra advertisement escapes the rate limit.
    // The jitter is drawn once per route taken, as the reference's per-route callback does.
    std::vector<RteEntryPtr> take_due(const Env& env);
    // The earliest pending deadline, if any.
    std::optional<SimTime> next_deadline() const;
    // 9.11: a withdrawal of a prefix this peer really held resets that prefix's deadline, so the
    // next advertisement of it is held for a full interval. Does nothing when the prefix has no
    // entry in the store.
    bool reset_deadline(const MpPrefix& prefix, SimTime at);

    const std::map<MpPrefix, Elem>& elems() const { return elems_; }
    std::size_t size() const { return elems_.size(); }

private:
    std::map<MpPrefix, Elem> elems_;
};

// `BgpT_Conn_Addr_Family_Info` (1.1, 2.6).
struct ConnAddrFamilyInfo {
    AddrFamily family = AddrFamily::Ipv4;
    std::uint32_t flags = 0;
    double mrai_timer_value = BGPC_DEFAULT_MRAI_EBGP;
    int weight = 0;
    FilterOpts filters;
    std::string default_originate_policy;
    MraiStore mrai;

    bool has(std::uint32_t flag) const { return (flags & flag) != 0; }
};

// `BgpT_Conn_Info` (1.1).
struct ConnInfo {
    Addr neighbor_ip_address = Addr::invalid();
    AsNumber neighbor_as_number = BGPC_AS_NUM_UNASSIGNED;
    netaddr::Ipv4Address neighbor_bgp_id{};
    ConnType bgp_connection_type = ConnType::None;
    std::array<std::unique_ptr<ConnAddrFamilyInfo>, BgpC_Addr_Family_Count> af_info_array{};
    Addr update_source_addr = Addr::invalid();
    LocalSystemInfo* local_info = nullptr;
    double hold_timer_value = kDefaultHoldTimer;
    double keepalive_timer_sec = kDefaultKeepAliveTimer;
    double connect_retry_timer_value = kDefaultConnectRetryTimer;
    RteTable adj_rib_in{RteTableType::RibIn};
    RteTable adj_rib_out{RteTableType::RibOut};
    RteTable* adj_local_rib = nullptr;  // every connection points at the node's one Loc-RIB
    std::string route_file_name{kRouteFileNotUsed};
    int num_updates_sent = 0;
    bool unreachable_rte_exists = false;
    // OPC_NIL, not an empty list: every test of it in the reference is a null test (4.4).
    std::optional<std::vector<MpPrefix>> unreachable_rte_list;
    int peer_id = BGPC_INITIAL_PEER_ID;
    ConnState bgp_connection_state = ConnState::Idle;
    // The reference allocates the record zero-filled, so an untorn-down connection reports
    // `Message_Header` (0) -- a value no teardown ever writes (7.5.1).
    ErrorCode error_code = ErrorCode::MessageHeader;
    process::ProHandle bgp_connection_prohandle{};
    int tcp_connection_id = -1;  // TCPC_CONN_ID_UNSPEC
    // The second half of our TCP module's connection handle; the reference's single
    // `tcp_intf_handle` carries the same information.
    int tcp_local_key = -1;
    // Our own, not the reference's: true once BGP knows this connection's transport is gone --
    // it closed it itself, or TCP told it the connection is Closed or Aborted, or the node
    // failed. The reference can hand an UPDATE to a dead TCB without consequence, because its
    // packet owns the prefix/attribute block through the destructor registered with the field;
    // ours does not, so a message built for a transport that is known to be gone is destroyed
    // instead of sent -- after its statistics have been written, so nothing observable changes
    // (6.5, 19.3).
    bool transport_gone = false;
    std::uint32_t flags = 0;
    bool locally_initiated = false;
    bool fast_external_fallover = true;
    std::string neighbor_site_vrf_name;
    // Our own: the neighbour row this connection came from, so the speaker can copy policy.
    std::size_t config_row = 0;
    // 5.5: makes sure an MRAI send event is pending at that time. The FSM installs it; a unit
    // test records the time instead.
    std::function<void(SimTime)> ensure_mrai_event;

    ConnAddrFamilyInfo* af(AddrFamily f) { return af_info_array[static_cast<std::size_t>(f)].get(); }
    const ConnAddrFamilyInfo* af(AddrFamily f) const { return af_info_array[static_cast<std::size_t>(f)].get(); }
    bool allow_as_in() const { return (flags & BGPC_CONN_FLAG_ALLOW_AS_IN) != 0; }
    bool as_override() const { return (flags & BGPC_CONN_FLAG_AS_OVERRIDE) != 0; }
    bool nhs_enabled(AddrFamily f) const {
        const ConnAddrFamilyInfo* a = af(f);
        return a != nullptr && a->has(BGPC_CONN_AF_FLAG_NHS);
    }
    bool is_rr_client(AddrFamily f) const {
        const ConnAddrFamilyInfo* a = af(f);
        return a != nullptr && a->has(BGPC_CONN_AF_FLAG_RR_CLIENT);
    }
    bool cli_to_cli_refl(AddrFamily f) const {
        const ConnAddrFamilyInfo* a = af(f);
        return a != nullptr && a->has(BGPC_CONN_AF_FLAG_CLI_TO_CLI_REFL);
    }
    bool default_originate(AddrFamily f) const {
        const ConnAddrFamilyInfo* a = af(f);
        return a != nullptr && a->has(BGPC_CONN_AF_FLAG_DIO);
    }
};

using ConnInfoPtr = std::shared_ptr<ConnInfo>;

// What a log writer reports (17.2). The text is ours; only the writer's identity is the
// reference's, because that is the interface a trace reader sees.
enum class LogKind : std::uint8_t {
    TransportOpenUnsuccessful,
    MaxConnectRetryCountReached,
    HoldTimerValueChanged,
    AttemptToCreateDuplicateConnection,
    AttemptToCreateBadConnection,
    ConnectionAttemptFromUnallowedAddress,
    UnmatchedConnectionRequestReceived,
    ConnNoLocalInterface,
    AsNumberMismatchError,
    InvalidRemoteAsNumberForNeighbor,
    UnassignedRemoteAsNumber,
    InvalidUpdateSource,
    NonDirectlyConnectedEbgpNeighbor,
    NoRtrId,
    PktBeingIgnored,
    RoutingPoliciesEnforcedWarning,
    InvalidRouteMapLabelForNeighbor,
    RouteMapLabelUnspecified,
    InvalidRouteMapEntry,
    InvalidNextLabel,
    InvalidMatchPropertyConditionCombo,
    InvalidSetAttributeOperationCombo,
    InvalidIpAddrValue,
    InvalidCommunityListNumber,
    InvalidCommunityNumberString,
    InvalidSetCommunityValue,
    InvaidNetworkAddress,
    InvaidSubnetMask,
    ClientListEmpty,
    NoIpv4AddrFamily,
    UnsupportedAddrFamily,
    RouteFileNotSpecified,
    RouteFileDoesNotExist,
    InvalidLineInRouteFile,
    NoValidLspBetweenNodes,
    NoConnToMsfcAltNbr,
};
std::string_view to_string(LogKind k);

struct LogEntry {
    LogKind kind = LogKind::PktBeingIgnored;
    std::string text;
};

// `BgpT_Local_System_Info` (1.1).
struct LocalSystemInfo {
    AsNumber as_number = BGPC_DEFAULT_AS_NUMBER;
    int confed_id = BGPC_INVALID_CONFED_ID;
    std::vector<AsNumber> confed_peers;
    // `rr_info_ptr`: a cluster id makes the node a route reflector (11.4).
    std::optional<netaddr::Ipv4Address> cluster_id;
    netaddr::Ipv4Address my_bgp_identifier{};
    CommunityLists community_lists;
    PathLists path_lists;
    bool external_as_node = false;
    std::vector<ConnInfoPtr> conn_list;  // configuration order, and it must stay so (19.6)
    RteTable loc_rib{RteTableType::LocRib};
    // The hand-off list of 9.7: entries the speaker has accepted and must propagate onward.
    std::vector<RteEntryPtr> new_rte_list;
    // 12.4: the `network`-statement routes, so the periodic scan can watch their metrics.
    std::vector<MpPrefix> nlri_routes;
    RouterConfig router;
    SimConfig sim;
    Deviations deviations{};
    int admin_distance = BGPC_DEFAULT_EBGP_ADMIN_WEIGHT;
    int ibgp_admin_distance = BGPC_DEFAULT_IBGP_ADMIN_WEIGHT;
    bool mpls_enabled = false;  // 11.2 step 8: decides mapped versus compatible IPv6 next hops

    // ---- the outside world, as function objects ----------------------------------------------
    // 10.5 / 9.9: the IP common route table.
    IgpMetricQuery igp{};
    // 9.9: is this next hop resolvable at all? Defaults to "yes" when unset, which is what a
    // unit test without a FIB wants.
    std::function<bool(const Addr&)> next_hop_reachable;
    // 12.4: the IP route table's `last_update_time`, which is what the periodic scan's early-out
    // compares against. Unset means "there is no FIB at all" -- a unit test or a node with no
    // `RouteApi` -- and the scan then behaves as if the table had just changed, so its body runs.
    std::function<SimTime()> fib_last_update;
    // 14.5: `bgp_update_ip_tables`. add/update/delete exactly as 9.7 decides them.
    struct IpUpdate {
        RteEntryPtr old_rte;
        RteEntryPtr new_rte;
        bool del = false;
        bool update = false;
        bool add = false;
    };
    std::function<void(const IpUpdate&)> install_into_ip;
    // 9.4: is this prefix one of our own interface addresses?
    std::function<bool(const MpPrefix&)> is_local_interface;
    std::function<SimTime()> clock;
    // `op_dist_uniform(limit)`: a draw from [0, limit) out of the owning process's own stream
    // (19.6). Unset means no jitter at all, which is what a deterministic unit test wants.
    std::function<double(double)> uniform;
    // The policy engine of the node (route maps and prefix lists live in the IP module).
    rtesupport::PolicyEngine* policy_engine = nullptr;
    Stats* stats = nullptr;
    std::vector<LogEntry> logs;
    // 9.8: every Loc-RIB mutation.
    std::function<void()> convergence_hook;
    // Diagnostics: how many times the pairwise comparator ran (acceptance tests 35, 36).
    std::size_t decision_calls = 0;

    bool is_route_reflector() const { return cluster_id.has_value(); }
    bool in_confederation() const { return confed_id != BGPC_INVALID_CONFED_ID; }
    SimTime now() const { return clock ? clock() : SimTime{}; }
    void log(LogKind k, std::string text = {}) { logs.push_back(LogEntry{k, std::move(text)}); }
    PolicyContext policy_context() const;
    // 11.1: `is_confed_peer`.
    bool is_confed_peer(AsNumber remote_as) const;
    ConnInfo* conn_by_tcp_id(int tcp_conn_id);
    ConnInfo* conn_by_peer_id(int peer_id);
    ConnInfo* conn_by_address(const Addr& address);
    std::size_t count_log(LogKind k) const;
};

// 11.1: `bgp_connection_type_set`. Recomputed when a peer's AS is learned from its OPEN (4.11).
ConnType connection_type_set(const LocalSystemInfo& local, AsNumber neighbor_as);

// 3.5 / 3.6 / 11.6: `bgp_neighbor_policy_info_copy`. Copies the configured side of one connection
// record onto another -- the whole per-address-family block (flags, weight, MRAI interval, the
// filters and the default-originate policy, with a FRESH and empty MRAI store), the VRF name, the
// connection flags, the route-file name, the hold and keepalive timers, and the update source when
// the source has one. It deliberately does NOT touch `neighbor_as_number`, `neighbor_ip_address`,
// the peer id, the transport or the FSM state: the AS number is what the two call sites test to
// decide whether the copy has already been made.
void policy_info_copy(const ConnInfo& from, ConnInfo& to);

}  // namespace netlab::bgp
