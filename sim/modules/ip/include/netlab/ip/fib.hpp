#pragma once
// The common route table (FIB) of spec 13: one Patricia tree per node keyed by prefix, entries
// owned by the protocol with the lowest administrative distance, losers kept as backups, default
// routes held apart and condensed into one gateway of last resort.
//
// This is also the interface the wave-4 routing protocols use. See `RouteApi` in routing_api.hpp
// for the documented facade; everything a protocol needs is here.
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/lpm.hpp"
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
    bool operator==(const NextHop& o) const { return addr == o.addr && port == o.port; }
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
    netaddr::Ipv4Prefix prefix{};  // /0 for a real default route
    RouteProto proto = RouteProto::Static;
    std::int64_t source_id = 0;
    std::uint32_t admin_distance = 255;
    NextHop hop{};
    bool is_default_network = false;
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

enum class RedistAction : std::uint8_t { Add, Update, Withdraw };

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
// Redistribution sink (spec 13.7): the table announces changes to the protocols that asked.
using RedistSink = std::function<void(RedistAction, const RouteEntry&)>;
// Uniform draw in [0,1) from the caller's deterministic stream (next-hop choice, spec 13.3).
using Uniform01 = std::function<double()>;

class Fib {
public:
    Fib() = default;

    void set_port_resolver(PortResolver r) { resolve_port_ = std::move(r); }
    void set_stat_sink(StatSink s) { stats_ = std::move(s); }
    void set_redist_sink(RedistSink s) { redist_ = std::move(s); }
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

    // ---- defaults -------------------------------------------------------------------------
    const std::optional<NextHop>& gateway_of_last_resort() const { return gateway_; }
    const std::vector<DefaultCandidate>& default_candidates() const { return defaults_; }

    // ---- bookkeeping ----------------------------------------------------------------------
    // Entries that count towards `Route Table.Size`: everything except hidden `Local` routes.
    std::size_t size() const { return counted_; }
    std::size_t entry_count() const { return tree_.size(); }
    SimTime last_update() const { return last_update_; }
    // Routes whose next hop could not be resolved yet (static routes, spec 13.4).
    std::size_t unresolved_count() const { return unresolved_.size(); }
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
    void announce(RedistAction a, const RouteEntry& e) const {
        if (redist_) redist_(a, e);
    }
    SimTime now() const { return clock_ ? clock_() : SimTime{}; }
    void touch();
    AddResult add_default(const netaddr::Ipv4Prefix& prefix, const NextHop& hop, RouteProto proto,
                          std::uint32_t admin_distance, std::int64_t source_id);
    bool delete_default(const netaddr::Ipv4Prefix& prefix, RouteProto proto, std::int64_t source_id);
    void recompute_gateway();
    bool resolvable_without_default(netaddr::Ipv4Address a) const;
    void recheck_unresolved();
    // Erases the entry and promotes the head backup, if any.
    void remove_entry(const netaddr::Ipv4Prefix& prefix);
    void choose_hop(const RouteEntry& e, const Uniform01& u, NextHop& out) const;

    netaddr::Ipv4PrefixTable<RouteEntry> tree_{};
    std::vector<DefaultCandidate> defaults_;
    std::optional<NextHop> gateway_;
    std::vector<Unresolved> unresolved_;
    std::map<std::pair<RouteProto, std::int64_t>, InstallHook> hooks_;
    PortResolver resolve_port_{};
    StatSink stats_{};
    RedistSink redist_{};
    std::function<SimTime()> clock_{};
    // Destination-based load balancing cache: (source, destination) -> the hop that was chosen,
    // valid while `stamp` is not older than the table's last update (spec 13.3). An ordered map,
    // so nothing about the iteration can reach a result.
    struct CacheEntry {
        NextHop hop{};
        SimTime stamp{};
    };
    mutable std::map<std::pair<std::uint32_t, std::uint32_t>, CacheEntry> hop_cache_;
    std::int32_t threshold_ = 1;
    int load_type_ = 1;
    std::size_t counted_ = 0;
    SimTime last_update_{};
    bool have_last_update_ = false;
    bool promoting_ = false;  // guards against install-hook recursion
};

}  // namespace netlab::ip
