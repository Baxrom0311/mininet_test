#pragma once
// The data model of sim/docs/spec-eigrp.md section 5: the interface table, the neighbour list,
// the topology table and the route table.
//
// One deliberate difference from the reference (19.15): the route table does not hold copies of
// (nor pointers to) the topology table's route records. The successors ARE the first
// `successor_count` routes of the topology destination, and the "route table" is that prefix of
// the list, so the two tables cannot fall out of step and no index-parallel invariant has to be
// policed. `Destination::route_table_count()` is what the reference's
// `EigrpT_Route_Table_Destination::route_count` reports.
#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/eigrp/constants.hpp"
#include "netlab/eigrp/message.hpp"
#include "netlab/eigrp/metric.hpp"
#include "netlab/netaddr/ipv4.hpp"

namespace netlab::eigrp {

// A scheduled self interrupt the engine owns. The host maps the id onto a kernel event, so the
// engine never touches the kernel (spec 20.5).
struct Timer {
    std::uint64_t id = 0;
    SimTime at{};
    int code = 0;
    bool valid() const { return id != 0; }
};

// `EigrpT_Neighbor` (spec 5.1). `hold_time` is the value the neighbour's own Parameters TLV
// carried, never local configuration.
struct Neighbour {
    Ipv4Address address{};
    double hold_time = kDefaultHoldTime;
    Timer hold_timer{};
    // `reliable_transport` mode only (19.22): the per-neighbour transmit queue the reference
    // declares and never uses, plus the sequence-number state of RFC 7868 section 5.3.
    std::vector<OutMessage> queue;
    // The packet that has been sent and not yet acknowledged; a retransmission re-emits it.
    std::optional<OutMessage> outstanding;
    std::uint32_t last_seq_sent = 0;      // sequence number of the packet awaiting an ack
    std::uint32_t last_seq_received = 0;  // highest sequence number accepted from the neighbour
    std::uint32_t retries = 0;
    Timer retransmit_timer{};
    bool awaiting_ack = false;
    // `stub_routing` mode only (19.25): what the neighbour's Stub TLV said.
    bool stub = false;
    std::uint32_t stub_flags = 0;
};

// `EigrpT_Route` (spec 5.2). `cost` is this router's computed distance over the route,
// `advertised_cost` the successor's reported distance.
struct Route {
    std::int32_t intf_index = -1;
    int hopcount = 0;
    bool connected = false;
    double cost = 0;
    double advertised_cost = 0;
    MetricComponents m{};
    Ipv4Address successor_addr{};
    std::optional<ExternalData> ext;

    bool external() const { return ext.has_value(); }
    // A route that came from redistribution, which the reference recognises by its next hop of
    // 0.0.0.0 and never withdraws from the FIB (spec 12.1, 8.10).
    bool redistributed() const { return successor_addr.is_unspecified(); }
};

// One component of a summary destination (`EigrpT_Summary_Route`, spec 11.6), identified by its
// prefix rather than by a pointer so that nothing pointer-derived can reach a result.
struct SummaryComponent {
    Ipv4Prefix prefix{};
    double cost = 0;             // the component's best cost when it was last seen
    std::int32_t intf_index = -1;  // the interface its best route points at
};

// A destination's stable identity. The reference passes topology-table *indices* between the
// handlers, which go stale the moment a destination is inserted into the sorted list in the same
// invocation; every list of destinations here holds ids instead and resolves them when it needs
// an index (deviation 19.33).
using DestId = std::uint64_t;
inline constexpr DestId kInvalidDestId = 0;

// The handlers' working lists ("updated", "dual", "replied", "deleted", "summary"). They hold
// stable destination ids, not topology-table indices (deviation 19.33), and keep the order in
// which the handler added them, which is the order a message lists them in.
//
// A link failure pushes every affected destination onto these lists, so they grow to the size of
// the table and the duplicate test `AsEngine::add_unique` performs was quadratic in it (31 million
// comparisons at 8 000 routes). Membership is therefore answered by an ordered set, which the list
// builds once it is long enough for a scan to matter and then keeps exact; short lists, which is
// nearly all of them, stay a bare vector and allocate nothing. The set is never iterated, so it
// cannot affect any order a result depends on.
class DestIdList {
public:
    using const_iterator = std::vector<DestId>::const_iterator;
    const_iterator begin() const { return v_.begin(); }
    const_iterator end() const { return v_.end(); }
    std::size_t size() const { return v_.size(); }
    bool empty() const { return v_.empty(); }
    DestId front() const { return v_.front(); }
    DestId operator[](std::size_t i) const { return v_[i]; }
    bool contains(DestId id) const {
        if (!set_.empty()) return set_.contains(id);
        return std::find(v_.begin(), v_.end(), id) != v_.end();
    }
    void push_back(DestId id) {
        v_.push_back(id);
        note(id);
    }
    // The summary scan builds its list from the bottom up, so the summary nearest the top
    // ends up first.
    void push_front(DestId id) {
        v_.insert(v_.begin(), id);
        note(id);
    }
    void pop_front() { erase_at(0); }
    void erase_at(std::size_t i) {
        set_.erase(v_[i]);
        v_.erase(v_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    template <class Pred>
    void erase_if(Pred pred) {
        // The kept ids are collected rather than compacted in place: the tail `remove_if`
        // leaves behind holds unspecified values, so erasing *those* from the membership set
        // could drop an id the list still holds and let a duplicate in.
        std::vector<DestId> kept;
        kept.reserve(v_.size());
        for (const DestId id : v_) {
            if (!pred(id)) kept.push_back(id);
        }
        if (kept.size() == v_.size()) return;
        v_ = std::move(kept);
        if (set_.empty()) return;
        set_.clear();
        if (v_.size() > kSetFrom) set_.insert(v_.begin(), v_.end());
    }
    void clear() {
        v_.clear();
        set_.clear();
    }

private:
    void note(DestId id) {
        if (!set_.empty()) {
            set_.insert(id);
        } else if (v_.size() > kSetFrom) {
            set_.insert(v_.begin(), v_.end());
        }
    }
    // Below this length the scan is cheaper than a node allocation.
    static constexpr std::size_t kSetFrom = 32;
    std::vector<DestId> v_;
    std::set<DestId> set_;
};


// `EigrpT_Destination` plus the fields the reference keeps in the parallel
// `EigrpT_Route_Table_Destination` (spec 5.2, 5.3).
struct Destination {
    DestId id = kInvalidDestId;
    Ipv4Prefix prefix{};
    int successor_count = 0;
    int query_count = 0;
    SummaryRole summary_status = SummaryRole::None;
    DestStatus status = DestStatus::Passive;
    double fd = 0;
    double best_cost = 0;
    Ipv4Address query_neighbor{};      // IPC_ADDR_INVALID is represented by `has_query_neighbor`
    bool has_query_neighbor = false;
    std::vector<Route> routes;         // ascending cost; the first successor_count are successors
    // Summary destinations only (spec 11.2, 11.6): `routes[0]` is the summary's own chosen best
    // and `components` are the destinations it summarises. `out_ifaces` is a whitelist for a
    // summary and a blacklist for a summarised component; duplicates are kept, as the reference
    // keeps them, because the list's contents decide advertisement.
    std::vector<SummaryComponent> components;
    std::vector<std::int32_t> out_ifaces;
    // Which component `routes[0]` was copied from; the reference keeps it in the summary
    // route's own address/mask fields (spec 11.6).
    SummaryComponent summary_best{};
    // `sia_timer` mode only (19.10).
    Timer sia{};

    bool summary() const { return dest_is_summary(summary_status); }
    int route_count() const {
        return summary() ? 1 + static_cast<int>(components.size()) : static_cast<int>(routes.size());
    }
    // What the reference's route-table destination reports: the number of installed successors.
    int route_table_count() const { return successor_count; }
    bool active() const { return status == DestStatus::Active; }
    unsigned mask_length() const { return prefix.length(); }
    Ipv4Address network() const { return prefix.network(); }
};

// The topology table (spec 5.2) and, folded into it, the route table (spec 5.3). Destinations are
// kept sorted by (network, prefix length, summary rank), which is the order of spec 5.3.1.
class TopologyTable {
public:
    // Read-only: every structural change goes through the members below, which keep the id index
    // in step. Element contents are mutated through `at()`.
    const std::vector<Destination>& dests() const { return dests_; }
    std::size_t num_destinations() const { return dests_.size(); }
    bool empty() const { return dests_.empty(); }
    Destination& at(std::size_t i) { return dests_[i]; }
    const Destination& at(std::size_t i) const { return dests_[i]; }

    // Inserts in sorted position and returns the index it landed at.
    std::size_t insert_sorted(Destination d);
    // Inserts at the head, which is what the reference's redistribution path does (19.13).
    std::size_t insert_front(Destination d);
    void erase(std::size_t i);
    // Re-sorts the table; stable, so ties keep their order. The ordering key -- network, prefix
    // length, summary rank -- is never changed in place (an explicit destination that becomes a
    // summarised component keeps rank 2), so only `insert_front` can leave the table unsorted and
    // a sort with nothing out of order returns immediately.
    void sort();
    // How many id -> index resolutions the table has served. Tests pin that a handler's cost per
    // destination is constant rather than linear in the table, which is what went wrong when a
    // lookup sat inside the summary scan.
    std::uint64_t lookups() const { return lookups_; }
    void lookups_reset() { lookups_ = 0; }

    // Whether the table is known to be in the order of spec 5.3.1 (tests assert on this).
    bool sorted() const { return sorted_; }

    // The index a stable id currently sits at, or nullopt once it has been deleted. A binary
    // search over `by_id_`, so a handler that resolves every destination of a large table costs
    // O(n log n) rather than O(n^2); the scan it replaced was the dominant cost of a link failure.
    std::optional<std::size_t> index_of(DestId id) const;
    DestId id_at(std::size_t i) const { return dests_[i].id; }

    // `eigrp_topology_table_binary_tree_search` (spec 5.3.1): the index of the destination with
    // this (network, prefix length) and the requested role, or nullopt.
    std::optional<std::size_t> find(const Ipv4Prefix& p, DestType type) const;
    // The destination an incoming update is for (`eigrp_topo_dest_for_update_find`): the explicit
    // entry if there is one, otherwise a summary entry for the same prefix.
    std::optional<std::size_t> find_for_update(const Ipv4Prefix& p) const;

    // Total number of routes, which is what `EIGRP AS.Routing Table Size` reports (spec 17.2).
    std::size_t route_count() const;
    // The comparison of spec 5.3.1, as a strict weak ordering.
    static bool before(const Destination& a, const Destination& b);

private:
    std::vector<Destination> dests_;
    // (id, index) for every live destination, ascending by id. Ids are handed out in increasing
    // order and never reused, so an insertion appends here and only the stored indices shift.
    std::vector<std::pair<DestId, std::size_t>> by_id_;
    DestId next_id_ = kInvalidDestId;
    bool sorted_ = true;
    mutable std::uint64_t lookups_ = 0;
    // Shifts the stored indices of every entry at or after `from` by `delta`.
    void index_shift(std::size_t from, std::ptrdiff_t delta);
    void index_rebuild();
};

// `EigrpT_Interface_Info` (spec 5.1). The configuration half lives in `IfaceConfig`; this is the
// running state.
struct Interface {
    bool eigrp_used = false;
    bool split_hor_flag = true;
    std::uint32_t mtu = 1500;
    double hello_period = kDefaultHelloInterval;  // kPassiveIface marks a passive interface
    double hold_time = kDefaultHoldTime;
    double delay = 0;  // units of 10 us
    Ipv4Address intf_addr{};
    Ipv4Address intf_mask{};
    Ipv4Prefix dest_net{};
    bool loopback = false;
    bool link_up = true;
    std::string name;
    std::vector<Neighbour> neighbours;  // discovery order, tail-appended
    Timer hello_timer{};
    // The interface's own metric components, refreshed on every received packet (spec 7.3).
    MetricComponents metric{};
    // Per-interface inbound and outbound route filters and offset lists (spec 7.6, 16.1).
    std::string filter_in;
    std::string filter_out;
    OffsetTable offsets;

    bool passive() const { return hello_period == kPassiveIface; }
    const Neighbour* neighbour_by_address(Ipv4Address a) const;
    Neighbour* neighbour_by_address(Ipv4Address a);
    std::optional<std::size_t> neighbour_index(Ipv4Address a) const;
};

// The interface table, index-parallel with IP's own interface table (spec 1).
class InterfaceTable {
public:
    std::vector<Interface>& all() { return ifaces_; }
    const std::vector<Interface>& all() const { return ifaces_; }
    std::size_t num_interfaces() const { return ifaces_.size(); }
    bool valid(std::int32_t i) const { return i >= 0 && static_cast<std::size_t>(i) < ifaces_.size(); }
    Interface& at(std::int32_t i) { return ifaces_[static_cast<std::size_t>(i)]; }
    const Interface& at(std::int32_t i) const { return ifaces_[static_cast<std::size_t>(i)]; }
    void resize(std::size_t n) { ifaces_.resize(n); }
    // The interface whose own address is `a`, or -1.
    std::int32_t by_address(Ipv4Address a) const;
    bool is_local_address(Ipv4Address a) const { return by_address(a) >= 0; }
    std::size_t neighbour_count() const;

private:
    std::vector<Interface> ifaces_;
};

}  // namespace netlab::eigrp
