#pragma once
// The common route table (FIB) of spec 13: one Patricia tree per node keyed by prefix, entries
// owned by the protocol with the lowest administrative distance, losers kept as backups, default
// routes held apart and condensed into one gateway of last resort.
//
// This is also the interface the wave-4 routing protocols use. See `RouteApi` in routing_api.hpp
// for the documented facade; everything a protocol needs is here.
#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/lpm.hpp"
#include "netlab/process/types.hpp"
#include "netlab/ip/types.hpp"

namespace netlab::ip {

// Where a packet leaves: an interface-table index plus a sub-interface (minor port). Negative
// interface values are the pseudo-interfaces of spec 3.1 (Null0 = -10, invalid = -50).
struct PortInfo {
    std::int32_t iface = kIfaceInvalid;
    std::int32_t minor_port = 0;
    bool defined() const { return iface != kIfaceInvalid; }
    bool is_real() const { return iface >= 0; }
    bool operator==(const PortInfo&) const = default;
};

struct NextHop {
    netaddr::Ipv4Address addr{};
    PortInfo port{};
    double metric = 0;
    SimTime insert_time{};
    // Set when `port.iface` is kIfaceLdpBind: the FEC name whose LSP carries this next hop's
    // traffic (sim/docs/spec-mpls.md 11.7). It is a label of the hop, not part of its identity,
    // so it stays out of the comparison. `ldp_bound_iface` keeps the interface index the marker
    // overwrote: the reference model loses it, which makes the mark irreversible, and the hop's
    // physical interface is still needed to undo the binding.
    std::string ldp_fec_name;
    std::int32_t ldp_bound_iface = kIfaceInvalid;
    // True while the LDP-bind marker sits in `port.iface`.
    bool is_ldp_bound() const { return port.iface == kIfaceLdpBind; }
    // The physical interface this hop leaves by, marked or not. The LDP-bind marker is a label
    // the MPLS module puts on an existing hop and takes off again, so it must not change the
    // hop's identity: otherwise the next IGP re-announcement of the same route would not match
    // the marked hop and `Fib::add` would append a duplicate, silently making the prefix
    // multipath (sim/docs/spec-mpls.md 11.7).
    std::int32_t effective_iface() const { return is_ldp_bound() ? ldp_bound_iface : port.iface; }
    bool operator==(const NextHop& o) const {
        return addr == o.addr && port.minor_port == o.port.minor_port && effective_iface() == o.effective_iface();
    }
};

// A route another protocol lost to the current owner; promoted when the owner withdraws.
struct Backup {
    RouteProto proto = RouteProto::Static;
    std::uint32_t admin_distance = 255;
    std::int64_t source_id = 0;
};

struct RouteEntry {
    netaddr::Ipv4Prefix prefix{};
    RouteProto proto = RouteProto::Static;
    std::int64_t source_id = 0;  // the owning protocol's process / AS number
    std::uint32_t admin_distance = 255;
    SimTime insert_time{};
    std::vector<NextHop> hops;
    std::vector<Backup> backups;
    bool resolves_default = false;  // another route's default resolution depends on this one
    bool resolves_static = false;   // a static route's next hop is resolved through this one
    bool hidden = false;            // `Local` /32 routes are not displayed
};

// A /0 route (or a classful "default network") candidate. Default routes never enter the tree;
// the best resolved candidate becomes the gateway of last resort (spec 13.5).
struct DefaultCandidate {
    netaddr::Ipv4Prefix prefix{};  // /0: this model keeps no classful "default network" (20.33)
    RouteProto proto = RouteProto::Static;
    std::int64_t source_id = 0;
    std::uint32_t admin_distance = 255;
    // Every next hop the owner announced for /0. A protocol with two equal-cost gateways
    // (two ABRs, two eBGP peers) installs them one by one and they all stay.
    std::vector<NextHop> hops;
    bool resolved = false;
};

enum class FibStat : std::uint8_t {
    RouteAdditions,
    RouteDeletions,
    NextHopUpdates,
    TotalUpdates,
    Size,
    TimeBetweenUpdates,
};

// The redistribution types of spec-ip-routing-core.md 13.2, with the model's own numbering --
// note the gap: 3 is unused. `UpdateDirect` says that the route in the table is directly
// connected and that the thing being offered sits in its backup list.
enum class RedistAction : std::uint8_t { Add = 0, Withdraw = 1, Update = 2, UpdateDirect = 4 };

struct AddOptions {
    // The next hop need not sit on a local network (used by recursive/indirect routes).
    bool indirect_next_hop = false;
    // Insert even when an entry for the prefix already exists with a better distance (custom
    // protocols insert only when the prefix is free, spec 13.2).
    bool only_if_absent = false;
};

enum class AddOutcome : std::uint8_t {
    Rejected,       // invalid prefix or port info
    Created,        // new entry
    HopAdded,       // multipath hop added to the owning protocol's entry
    Replaced,       // better distance: the old owner became a backup
    Backed,         // worse distance: the new route became a backup
    DefaultStored,  // a /0 route went to the default-route handler
};

struct AddResult {
    AddOutcome outcome = AddOutcome::Rejected;
    bool changed_forwarding = false;
};

// One resolved forwarding decision.
struct LookupResult {
    bool found = false;
    netaddr::Ipv4Address next_hop{};
    PortInfo port{};
    netaddr::Ipv4Prefix matched{};
    RouteProto proto = RouteProto::Static;
    bool via_default = false;   // the gateway of last resort was used
    bool loop = false;          // recursion found a loop or exceeded the limit
    std::uint32_t steps = 0;    // resolution steps taken (1 = directly resolved)
};

// The port-info verifier the table uses to check that a next hop is reachable: it maps an address
// to the interface whose range contains it (the interface table provides it). Returning an
// undefined PortInfo means "not on a local network".
using PortResolver = std::function<PortInfo(netaddr::Ipv4Address)>;
// Re-installation hook of a protocol (spec 13.2): called with the prefix whose owner vanished so
// the protocol can re-add its own route through the normal path.
using InstallHook = std::function<bool(netaddr::Ipv4Prefix)>;
// Statistic sink; `value` is the sample to write.
using StatSink = std::function<void(FibStat, double)>;
// A routing process of this node: the routeproc identity plus the process handle the
// redistribution interrupt is scheduled to (spec-ip-routing-core.md 3.4, 13.6).
struct RoutingProcess {
    RouteProto proto = RouteProto::Static;
    std::int64_t source_id = 0;
    process::ProHandle handle{};
    // The source protocols this process redistributes FROM, ascending and deduplicated. A change
    // to a route of any other protocol is not delivered to it at all -- no ICI, no interrupt,
    // no event. Empty means "redistributes from nothing", which is the state of a protocol that
    // has not configured redistribution, and it is the default.
    //
    // The full engine in `netlab_rtesupport` gets this from the redistribution matrix and drops
    // a route whose source protocol has no matrix row; this list is the same filter, which the
    // standalone FIB has no matrix to compute.
    std::vector<RouteProto> redist_sources;
    bool redistributes_from(RouteProto source) const {
        return std::find(redist_sources.begin(), redist_sources.end(), source) != redist_sources.end();
    }
};

// The payload of the `ip_ext_route` ICI's single `redist info` attribute (spec 13.6). The table
// allocates it and the receiving protocol frees it with `redist_info_destroy`.
struct RedistInfo {
    RouteEntry rte_table_entry{};
    RedistAction redist_type = RedistAction::Add;
    const void* route_table = nullptr;
};

// How one redistribution reaches the target routing process. The IP root installs the delivery
// that creates the ICI and schedules a process interrupt with code -100 at the current
// simulation time (spec 13.6); a unit test installs a recorder instead.
using RedistDelivery = std::function<void(const RoutingProcess&, std::unique_ptr<RedistInfo>)>;
// Uniform draw in [0,1) from the caller's deterministic stream (next-hop choice, spec 13.3).
using Uniform01 = std::function<double()>;

class Fib {
public:
    Fib() = default;

    void set_port_resolver(PortResolver r) { resolve_port_ = std::move(r); }
    void set_stat_sink(StatSink s) { stats_ = std::move(s); }
    // Redistribution (spec 13.6): every routing process of the node registers itself with the
    // table, and a change is delivered to each one as a separate process interrupt carrying an
    // `ip_ext_route` ICI -- not as a callback inside the installer's own call. The processes are
    // kept in ascending (protocol, source_id) order, which is the order they are walked in.
    // `redist_sources` names the source protocols this process redistributes from; a process
    // registered without any receives no redistribution interrupt at all.
    void register_routing_process(RouteProto p, std::int64_t source_id, process::ProHandle handle,
                                  std::vector<RouteProto> redist_sources = {});
    void unregister_routing_process(RouteProto p, std::int64_t source_id);
    const std::vector<RoutingProcess>& routing_processes() const { return procs_; }
    void set_redist_delivery(RedistDelivery d) { deliver_ = std::move(d); }
    static void redist_info_destroy(RedistInfo* p) { delete p; }
    void set_clock(std::function<SimTime()> c) { clock_ = std::move(c); }
    // `Multipath Routes Threshold`: how many next hops of an entry may be used. -1 = unlimited.
    // The table is created with 1 so a passive-RIP host uses a single hop (spec 13.1).
    void set_usage_threshold(std::int32_t t) { threshold_ = t; }
    std::int32_t usage_threshold() const { return threshold_; }
    // 0 = packet-based, 1 = destination-based load balancing (spec 13.1).
    void set_load_type(int t) { load_type_ = t; }
    int load_type() const { return load_type_; }

    // Registers the install hook of a protocol instance (spec 13.2 backup promotion).
    void register_install_hook(RouteProto p, std::int64_t source_id, InstallHook h);

    // ---- insertion / deletion -------------------------------------------------------------
    AddResult add(const netaddr::Ipv4Prefix& prefix, const NextHop& hop, RouteProto proto,
                  std::uint32_t admin_distance, std::int64_t source_id = 0, AddOptions opt = {});
    // A protocol has no route left to `prefix`.
    bool route_delete(const netaddr::Ipv4Prefix& prefix, RouteProto proto, std::int64_t source_id = 0);
    // One next hop of `prefix` disappeared.
    bool entry_delete(const netaddr::Ipv4Prefix& prefix, netaddr::Ipv4Address next_hop, RouteProto proto,
                      std::int64_t source_id = 0);

    // ---- lookup ---------------------------------------------------------------------------
    // Longest-prefix match with recursive next-hop resolution. `ignore_defaults` implements the
    // route-map "lookup but ignore default routes" mode (spec 8 step 12). With destination-based
    // load balancing (`load_type` 1, OPNET's default) the next hop chosen for a (src, dest) pair
    // is remembered until the table changes, so a flow keeps one path; with packet-based
    // balancing every packet draws again (spec 13.3).
    LookupResult lookup(netaddr::Ipv4Address dest, const Uniform01& u, bool ignore_defaults = false,
                        netaddr::Ipv4Address src = {}) const;
    // The entry that matches `dest` (no recursion, no hop choice), or nullptr.
    const RouteEntry* match(netaddr::Ipv4Address dest) const;
    const RouteEntry* find(const netaddr::Ipv4Prefix& prefix) const;

    // ---- the MPLS data-plane hand-off (sim/docs/spec-mpls.md 11.7) ------------------------
    // Topology-driven LDP marks the next hop of `prefix` that leaves through `iface` as carried
    // by an LSP: the interface index becomes kIfaceLdpBind and the FEC name is parked beside it,
    // which is how the forwarding path later knows to invoke MPLS and what FEC to announce.
    // Returns false when `prefix` has no such next hop. Marking twice is idempotent.
    bool ldp_bind_set(const netaddr::Ipv4Prefix& prefix, std::int32_t iface, std::string fec_name);
    // Restores the interface index the mark overwrote. Returns false when nothing was marked.
    bool ldp_bind_clear(const netaddr::Ipv4Prefix& prefix, std::string_view fec_name);

    // ---- defaults -------------------------------------------------------------------------
    const std::optional<NextHop>& gateway_of_last_resort() const { return gateway_; }
    const std::vector<DefaultCandidate>& default_candidates() const { return defaults_; }

    // ---- bookkeeping ----------------------------------------------------------------------
    // Entries that `Route Table.Size (number of entries)` reports: every tree entry (hidden
    // `Local` /32 routes included) plus every default candidate. Adding a `Local` route writes
    // no statistic sample, but it does raise this count (correction 20.34).
    std::size_t size() const { return entries_; }
    std::size_t entry_count() const { return tree_.size(); }
    SimTime last_update() const { return last_update_; }
    // Routes whose next hop could not be resolved yet (static routes, spec 13.4).
    std::size_t unresolved_count() const { return unresolved_.size(); }
    // Flows remembered by the destination-based load-balancing cache (bounded, cleared on every
    // table update).
    std::size_t hop_cache_size() const { return hop_cache_.size(); }
    // Every entry in (network, length) order: a pure function of the contents.
    std::vector<RouteEntry> entries() const;

private:
    struct Unresolved {
        netaddr::Ipv4Prefix prefix{};
        NextHop hop{};
        RouteProto proto = RouteProto::Static;
        std::uint32_t admin_distance = 255;
        std::int64_t source_id = 0;
        AddOptions opt{};
    };

    void stat(FibStat s, double v) const {
        if (stats_) stats_(s, v);
    }
    // One interrupt per registered routing process, in ascending (protocol, source_id) order.
    // A connected entry is announced as `UpdateDirect`, which is what tells the target that the
    // prefix is the node's own and that the offers sit in the entry's backup list.
    void announce(RedistAction a, const RouteEntry& e) const {
        if (!deliver_) return;
        const RedistAction action =
            a == RedistAction::Update && is_connected_proto(e.proto) ? RedistAction::UpdateDirect : a;
        for (const RoutingProcess& p : procs_) {
            // The matrix filter: a target that does not redistribute this route's source
            // protocol is not told about it, so no payload is built, no ICI is created and no
            // event is scheduled for it.
            if (!p.redistributes_from(e.proto)) continue;
            auto info = std::make_unique<RedistInfo>();
            info->rte_table_entry = e;
            info->redist_type = action;
            info->route_table = this;
            deliver_(p, std::move(info));
        }
    }
    SimTime now() const { return clock_ ? clock_() : SimTime{}; }
    void touch();
    AddResult add_default(const netaddr::Ipv4Prefix& prefix, const NextHop& hop, RouteProto proto,
                          std::uint32_t admin_distance, std::int64_t source_id);
    // `next_hop == nullptr` erases the whole candidate; otherwise only that one hop, and the
    // candidate only when it was its last.
    bool delete_default(const netaddr::Ipv4Prefix& prefix, RouteProto proto, std::int64_t source_id,
                        const netaddr::Ipv4Address* next_hop);
    void recompute_gateway();
    bool resolvable_without_default(netaddr::Ipv4Address a) const;
    // Queues a re-check of the pending static routes and, unless a re-check is already running,
    // runs it. `trigger` limits the work to the routes whose next hop falls inside that prefix;
    // nullopt re-checks every pending route. The queue keeps the recursion depth at one, so a
    // chain of N recursive static routes costs N resolutions, not N stack frames (20.35).
    void queue_recheck(std::optional<netaddr::Ipv4Prefix> trigger);
    void run_recheck();
    // Erases the entry and promotes the head backup, if any.
    void remove_entry(const netaddr::Ipv4Prefix& prefix);
    void choose_hop(const std::vector<NextHop>& hops, const Uniform01& u, NextHop& out) const;

    netaddr::Ipv4PrefixTable<RouteEntry> tree_{};
    std::vector<DefaultCandidate> defaults_;
    std::optional<NextHop> gateway_;        // the first hop of the winning candidate
    std::vector<NextHop> gateway_hops_;     // all its hops, for the equal-cost choice
    // Static routes whose next hop is not resolvable yet, keyed by that next hop's address so
    // that inserting a prefix only re-checks the routes it can actually resolve (spec 13.4).
    std::multimap<std::uint32_t, Unresolved> unresolved_;
    std::deque<std::optional<netaddr::Ipv4Prefix>> recheck_queue_;
    std::map<std::pair<RouteProto, std::int64_t>, InstallHook> hooks_;
    PortResolver resolve_port_{};
    StatSink stats_{};
    std::vector<RoutingProcess> procs_;  // ascending (protocol, source_id)
    RedistDelivery deliver_{};
    std::function<SimTime()> clock_{};
    // Destination-based load balancing cache: (source, destination) -> the hop that was chosen.
    // Every table update clears it, so it never holds a stale hop and never grows beyond the
    // flows seen between two updates; `kHopCacheLimit` flows drop the whole map at once, which
    // keeps the contents a pure function of the packet order (spec 13.3). An ordered map, so
    // nothing about the iteration can reach a result.
    static constexpr std::size_t kHopCacheLimit = 100000;
    mutable std::map<std::pair<std::uint32_t, std::uint32_t>, NextHop> hop_cache_;
    std::int32_t threshold_ = 1;
    int load_type_ = 1;
    std::size_t entries_ = 0;
    SimTime last_update_{};
    bool have_last_update_ = false;
    bool promoting_ = false;    // guards against install-hook recursion
    bool rechecking_ = false;   // guards against recheck/add re-entry
};

}  // namespace netlab::ip
