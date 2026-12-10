#pragma once
// spec-bgp.md section 9: the route entry and the three route tables (Adj-RIB-In, Adj-RIB-Out,
// Loc-RIB).
//
// Each table is a PREFIX-SORTED array searched by binary search (9.2). The order is part of the
// observable behaviour: the initial table dump walks the Loc-RIB backwards (7.4.1) and the
// withdrawal list is the reverse of the Adj-RIB-In order (4.4), so both reach the wire.
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "netlab/bgp/attrs.hpp"
#include "netlab/bgp/constants.hpp"

namespace netlab::bgp {

// `BgpT_Rte_Entry` (9.3). The path-attribute block is shared and reference counted: every route
// that arrived in one UPDATE points at the same block, and a route can sit in an Adj-RIB-In, the
// Loc-RIB and an Adj-RIB-Out at once, which is what the entry's own reference count is for --
// here both are `shared_ptr`.
struct RteEntry {
    MpPrefix dest_prefix{};
    std::shared_ptr<PathAttrs> path_attrs;
    int degree_of_preference = BGPC_DEFAULT_DEGREE_OF_PREF;
    int weight = BGPC_DEFAULT_LOCAL_RTE_WEIGHT;
    // >= 0 a real peer, -1 a `network`-statement route, -2 a redistributed route.
    int local_adv_receive_peer_id = BGPC_INITIAL_PEER_ID;
    netaddr::Ipv4Address advertising_rtr_bgp_id{};
    AsNumber advertising_rtr_as_number = BGPC_DEFAULT_AS_NUMBER;
    NeighborType advertising_neighbor_type = NeighborType::None;
    int admin = 0;

    const PathAttrs& attrs() const { return *path_attrs; }
    PathAttrs& attrs() { return *path_attrs; }
    bool locally_originated() const { return local_adv_receive_peer_id < 0; }
};

using RteEntryPtr = std::shared_ptr<RteEntry>;

// 14.2.4: `bgp_support_rte_entry_create`. Every route starts with weight 32768, which is why a
// locally originated route beats a peer route at decision step 0 unless the peer is configured
// with a weight of 32768 or more.
RteEntryPtr rte_entry_create(MpPrefix prefix, std::shared_ptr<PathAttrs> attrs, int peer_id, int admin);
// A deep copy: a new entry with its own copy of the path attributes.
RteEntryPtr rte_entry_copy(const RteEntry& e);

// `BgpT_Rte_Table` (9.1).
class RteTable {
public:
    explicit RteTable(RteTableType type) : type_(type) {}

    RteTableType table_type() const { return type_; }
    const std::vector<RteEntryPtr>& routes() const { return routes_; }
    std::size_t size() const { return routes_.size(); }
    bool empty() const { return routes_.empty(); }

    // 9.2: `bgp_support_rte_entry_find`. On a miss returns nullptr and sets `*pos` to the
    // insertion point.
    RteEntryPtr find(const MpPrefix& prefix, std::size_t* pos = nullptr) const;
    const RteEntryPtr& at(std::size_t i) const { return routes_[i]; }

    // Inserts at the sorted position. Fires the convergence trigger for a Loc-RIB (9.8).
    std::size_t rte_entry_insert(RteEntryPtr e);
    // The raw positional insert. Also a trigger site for a Loc-RIB.
    void ith_place_insert(std::size_t pos, RteEntryPtr e);
    // Also a trigger site for a Loc-RIB.
    RteEntryPtr ith_entry_delete(std::size_t pos);
    // Delete then raw insert, which fires exactly ONE convergence event because only the delete
    // triggers (9.8, acceptance test 72).
    void ith_entry_replace(std::size_t pos, RteEntryPtr e);
    // 9.11: `bgp_support_unreachable_routes_withdraw`. Removes the matching entries and returns
    // how many went away.
    std::size_t unreachable_routes_withdraw(std::span<const MpPrefix> withdrawn);

    // 4.4: the whole table's contents in one move, leaving it empty. Equivalent to deleting every
    // entry from position 0 upwards, convergence events included, without the per-entry memmove
    // that makes draining a table quadratic.
    std::vector<RteEntryPtr> take_routes();
    // 7.4.1: install an already prefix-sorted batch as the table's contents. Equivalent to
    // inserting the entries one by one at their sorted positions into an EMPTY table, convergence
    // events included; the table must be empty, because a batch cannot be merged in place.
    void assign_sorted(std::vector<RteEntryPtr> sorted);

    // The hand-off list to the parent (9.6, 9.7, 9.12). `num_new_routes` counts the entries at
    // the head of `new_routes` that are fresh.
    std::vector<RteEntryPtr>& new_routes() { return new_routes_; }
    const std::vector<RteEntryPtr>& new_routes() const { return new_routes_; }
    std::size_t num_new_routes = 0;
    bool decision_proc_reqd = false;

    AsNumber owner_as_number = BGPC_DEFAULT_AS_NUMBER;
    std::int64_t routeproc_id = 0;
    std::int64_t ibgp_routeproc_id = 0;
    int ibgp_admin = BGPC_DEFAULT_IBGP_ADMIN_WEIGHT;

    // 9.8: fired on every Loc-RIB mutation. The three table-side sites check the table type, so
    // an Adj-RIB-In or Adj-RIB-Out change never counts.
    void set_convergence_hook(std::function<void()> h) { convergence_ = std::move(h); }
    std::size_t convergence_events() const { return convergence_events_; }

private:
    void trigger_convergence();

    RteTableType type_;
    std::vector<RteEntryPtr> routes_;
    std::vector<RteEntryPtr> new_routes_;
    std::function<void()> convergence_{};
    std::size_t convergence_events_ = 0;
};

}  // namespace netlab::bgp
