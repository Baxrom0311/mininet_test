#pragma once
// spec-bgp.md sections 9, 11.2, 12 and 14: the route pipelines, as plain functions over the
// shared records of `session.hpp`.
//
// Keeping them out of the FSM is deliberate (19.7): it mirrors how the reference keeps them in
// its support file, and it lets the acceptance tests of 20.5-20.9 and 20.13 drive the export
// pipeline, the import path, the decision process and the batching rules without building a
// network or a TCP session.
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "netlab/bgp/formats.hpp"
#include "netlab/bgp/session.hpp"

namespace netlab::bgp {

// ---- 11.2 the export pipeline -----------------------------------------------------------------

struct SendPreprocessResult {
    // The route to advertise, or nullptr when it is suppressed or held back by MRAI.
    RteEntryPtr route;
    bool suppressed = false;        // any of the suppression steps fired
    bool suppressed_by_policy = false;  // step 9 (which also writes BGP.Policy Discards)
    bool delayed_by_mrai = false;  // step 14 returned NIL deliberately
    bool reflected = false;        // step 2 marked it a reflected route
};

// `bgp_support_route_send_preprocess`: the entire export pipeline, steps 1..14 in order.
//
// `defer_rib_out`, when given, takes step 14's Adj-RIB-Out insert: the exported entry is appended
// to it instead, and the caller installs the batch itself. The initial table dump uses it, because
// it walks the Loc-RIB backwards (7.4.1) and would otherwise insert every route at position 0 of
// the Adj-RIB-Out -- the whole array moved once per route. The exported entries and their order are
// the same either way.
SendPreprocessResult route_send_preprocess(LocalSystemInfo& local, ConnInfo& conn, const RteEntryPtr& rte,
                                           std::vector<RteEntryPtr>* defer_rib_out = nullptr);

// One UPDATE as the export side builds it (9.12). The FSM turns each one into a packet.
struct UpdateOut {
    std::vector<MpPrefix> withdrawn;
    std::vector<MpPrefix> nlri;
    std::optional<PathAttrs> attrs;
};

// 9.12: `bgp_conn_new_route_indication_handle`. Drains the connection's Adj-RIB-Out hand-off
// list and the pending withdrawal list and answers the UPDATEs to send, in order:
//   * the withdrawals ride on the FIRST UPDATE of the batch and are then cleared;
//   * each new route gets its own UPDATE and its own copy of the path attributes;
//   * a withdrawal with no new routes is one UPDATE with no path attributes at all.
std::vector<UpdateOut> new_route_indication_handle(ConnInfo& conn);

// 7.4.1 / 4.14: the initial table dump. The Loc-RIB is walked from the LAST entry backwards, so
// that directly connected BGP networks go out before routes whose NEXT_HOP lies in them.
std::vector<UpdateOut> local_tbl_advertise(LocalSystemInfo& local, ConnInfo& conn);
// One route through the export pipeline, as one UPDATE (or nothing).
std::optional<UpdateOut> rte_entry_advertise(LocalSystemInfo& local, ConnInfo& conn, const RteEntryPtr& rte,
                                            std::vector<RteEntryPtr>* defer_rib_out = nullptr);
// 14.4: the generated default route, advertised after the table dump when
// default-information-originate is set on this peer and family.
std::optional<UpdateOut> default_route_advertise(LocalSystemInfo& local, ConnInfo& conn, AddrFamily family);

// 5.5: an MRAI deadline has arrived. Moves every due route into the Adj-RIB-Out hand-off list so
// that `new_route_indication_handle` sends it.
std::size_t mrai_delayed_process(ConnInfo& conn, SimTime now);

// ---- 9.4-9.6 the import path ------------------------------------------------------------------

// The plain view of a received UPDATE: the MP_REACH / MP_UNREACH prefixes merged into the two
// lists and the next hop taken out of MP_REACH (7.4.3 in reverse).
struct UpdateIn {
    std::vector<MpPrefix> withdrawn;
    std::vector<MpPrefix> nlri;
    std::optional<PathAttrs> attrs;
};
UpdateIn update_info_get(const UpdatePayload& payload);

// 9.5: `bgp_conn_update_loop_check`.
bool update_loop_check(const LocalSystemInfo& local, const ConnInfo& conn, const PathAttrs& attrs);

// 9.4: `bgp_conn_remove_local_intf_updates`. Drops a prefix that is one of this node's own
// interface addresses, in both directions, before anything else happens. The host-route test is
// `mask length == 32`, so it never catches an IPv6 /128 -- reproduced deliberately.
std::size_t remove_local_intf_updates(const LocalSystemInfo& local, std::vector<MpPrefix>& prefixes);

// 9.4: the whole import path, `bgp_conn_update_message_handle`. Fills the connection's
// Adj-RIB-In, its `new_routes` hand-off list and its withdrawal list.
void update_message_handle(LocalSystemInfo& local, ConnInfo& conn, const UpdateIn& in);

// 4.4: `bgp_conn_all_exchanged_rte_withdraw`. Returns nullopt (not an empty list) when the
// Adj-RIB-In held no routes, and otherwise the withdrawal list in the REVERSE of the
// Adj-RIB-In's prefix-sorted order, which is the order that reaches the wire.
std::optional<std::vector<MpPrefix>> all_exchanged_rte_withdraw(ConnInfo& conn);

// ---- 9.7-9.11 the speaker side ----------------------------------------------------------------

struct RouteSelectResult {
    bool selected = false;
    RteEntryPtr old_rte;     // the incumbent Loc-RIB entry, if any
    std::size_t old_pos = 0;  // its position, or the insertion point
};

// 9.9 / 9.10: `bgp_support_route_select`. Rejects a route whose NEXT_HOP is not resolvable
// before any comparison, and replaces an incumbent that came from the SAME peer without running
// the decision process at all.
RouteSelectResult route_select(LocalSystemInfo& local, const RteEntryPtr& rte);

// 9.7: `bgp_reachable_rte_process`. Installs into the Loc-RIB and into IP, with the
// add/delete/update decision made purely on (admin distance, next hop) equality, and appends the
// route to the speaker's hand-off list so it gets propagated onward.
bool reachable_rte_process(LocalSystemInfo& local, const RteEntryPtr& rte);

// 9.11: `bgp_replacement_route_find`. The best alternative to a route that has just been
// withdrawn, found by running the comparator pairwise over every connection's Adj-RIB-In, in
// connection-list order.
RteEntryPtr replacement_route_find(LocalSystemInfo& local, const RteEntry& old_rte);

// 9.11: `bgp_unfeasible_routes_process`. Prunes the Loc-RIB, pulls in a replacement where one
// exists, and leaves in `withdrawn` only the prefixes that really were in the Loc-RIB -- which is
// what gets advertised onward as withdrawals.
std::size_t unfeasible_routes_process(LocalSystemInfo& local, std::vector<MpPrefix>& withdrawn,
                                      int withdrawing_peer_id);

// 9.7: the speaker's work after invoking the child. Drains the connection's Adj-RIB-In hand-off
// list, stamps each entry's administrative distance and runs the decision process on each.
std::size_t absorb_new_routes(LocalSystemInfo& local, ConnInfo& conn);

// 9.11: `bgp_support_unreachable_routes_list_prune`. Keeps a withdrawn prefix in this
// connection's list only when its Adj-RIB-Out holds an entry for that prefix AND that entry came
// from the withdrawing peer; everything else is dropped. A prefix that survives also has its
// MRAI deadline for this peer reset to now + MRAI + jitter.
std::size_t unreachable_routes_list_prune(ConnInfo& conn, std::vector<MpPrefix>& withdrawn,
                                          int withdrawing_peer_id);

// 9.7 / 9.12: `bgp_new_routes_propagate`. Walks EVERY established connection, runs the export
// pipeline on each new route except the ones that connection's own peer advertised -- the skip is
// per ROUTE, not per connection -- and fills that connection's Adj-RIB-Out hand-off list and
// withdrawal list. Returns how many connections now have something to send; the caller invokes
// each one's child.
std::size_t new_routes_propagate(LocalSystemInfo& local, const std::vector<MpPrefix>* withdrawn, std::size_t n,
                                 int source_peer_id);

// ---- 14 origination ----------------------------------------------------------------------------

// 14.1: `bgp_external_networks_read` plus `bgp_nlri_for_addr_family_read`. A `network` route is
// inserted into the Loc-RIB unconditionally -- so it always wins over a redistributed route for
// the same prefix -- and is never pushed into IP.
std::size_t external_networks_read(LocalSystemInfo& local, const BgpConfig& cfg);

// 14.2.3: one redistributable route change. `vrf` selects the VRF branch, which gives the route
// ORIGIN Igp instead of Incomplete.
enum class RedistAction : std::uint8_t { Add = 0, Withdraw = 1, Update = 2 };
struct RedistRoute {
    MpPrefix prefix{};
    double metric = 0;
    RedistAction action = RedistAction::Add;
    bool vrf = false;
    std::string route_map;
};
bool ext_rte_ind_handle(LocalSystemInfo& local, const RedistRoute& r);

// 14.3: one line of an external-AS route file.
struct RouteFileEntry {
    MpPrefix dest_prefix{};
    PathAttrs path_attrs;
};
// Parses `<prefix> <as-path>` lines; a line that does not parse is reported and skipped.
std::vector<RouteFileEntry> route_file_parse(LocalSystemInfo& local, std::span<const std::string> lines);
// 14.3: what an external-AS stub advertises on reaching ESTABLISHED, plus the node's first
// loopback address, which an AS-aggregated flow needs to be reachable.
std::vector<UpdateOut> route_list_advertise(LocalSystemInfo& local, ConnInfo& conn,
                                            std::span<const RouteFileEntry> entries,
                                            std::optional<netaddr::Ipv4Address> first_loopback);

// ---- 12.4 the periodic scan --------------------------------------------------------------------

struct ScanResult {
    // Connections the scan found reachable again; the speaker invokes each one's child with
    // BGPC_SCAN_NEIGHBOR_DOWN, which the child sees as RECOVERY. Only an Idle connection whose
    // neighbour is reachable AND which this node initiated is listed, and none at all while the
    // node is in "Node Failure".
    std::vector<int> peers_up_again;
    // `network`-statement prefixes whose IGP metric changed, so their MED was updated. Each one
    // also fires the fourth convergence trigger site (9.8) and is appended to the speaker's
    // `new_rte_list` for propagation with the REDISTRIBUTED peer id.
    std::vector<MpPrefix> nlri_metric_changes;
};
// `bgp_support_periodic_scan`. The whole body is guarded by "the FIB changed within the last
// period", so a quiet network costs one comparison. The metric part runs first, then the
// neighbour part.
ScanResult periodic_scan(LocalSystemInfo& local, bool fib_changed_recently, bool node_in_failure = false);

// ---- 5.4 hold-time negotiation ------------------------------------------------------------------
// `bgp_neighbor_hold_time_value_set`. Returns true when the hold time actually decreased, which
// is the only case in which the keepalive interval is recomputed and the log written.
bool neighbor_hold_time_value_set(ConnInfo& conn, double incoming);

}  // namespace netlab::bgp
