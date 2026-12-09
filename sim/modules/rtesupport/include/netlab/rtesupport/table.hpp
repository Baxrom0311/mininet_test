#pragma once
// The common route table of the IP routing core: the FIB every routing protocol of a node
// shares. One Patricia tree per address family, entries owned by the routing process with the
// lowest administrative distance, losers kept as backups with a call back into their owner on
// withdrawal, IPv4 default candidates held apart from the tree and condensed into one gateway of
// last resort, a per-destination load-balancing cache, and the redistribution engine.
//
// Behaviour recorded in sim/docs/spec-ip-routing-core.md sections 6-13 and 19-21, derived from a
// clean-room study of the real OPNET 14.5 standard models. Nothing is copied from them.
//
// The table is support code, not a process: it is created and owned by the node's IP root
// process and reached by every routing protocol of the node. Its only scheduled event is the
// redistribution process interrupt, at the current simulation time (spec 21).
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/ip/fib.hpp"
#include "netlab/netaddr/lpm.hpp"
#include "netlab/process/types.hpp"
#include "netlab/rtesupport/ids.hpp"
#include "netlab/rtesupport/prefix.hpp"
#include "netlab/rtesupport/redist.hpp"

namespace netlab::rtesupport {

// Where a packet leaves: the interface-table index plus a sub-interface (minor port). Negative
// interface values are the pseudo-interfaces of spec 5.4.
using PortInfo = ip::PortInfo;

// ---- entry flags (spec 6.4) -------------------------------------------------------------------
namespace entry_flag {
inline constexpr std::uint16_t kDefault = 0x01;           // resolves a 0/0 route's next hop
inline constexpr std::uint16_t kDefaultNetwork = 0x02;    // a default network resolves through it
inline constexpr std::uint16_t kStatic = 0x04;            // resolves a static route's next hop
inline constexpr std::uint16_t kCandidateDefault = 0x08;  // the route is itself a default candidate
inline constexpr std::uint16_t kDontDisplay = 0x10;       // excluded from the exported table
}  // namespace entry_flag

struct NextHop {
    Address next_hop{};  // may be invalid: a route over a tunnel or Null0
    SimTime insert_time{};
    double route_metric = 0;
    PortInfo port{};
};

// A routing process that lost the prefix to the current owner (spec 6.3). It carries no next hop
// and no metric, so promotion must call the owner back.
struct Backup {
    RouteProcId route_proto = kRouteProcInvalid;
    std::int64_t admin_distance = 0;
    const void* src_obj = nullptr;
};

struct RouteEntry {
    Prefix dest_prefix{};  // the only key
    RouteProcId route_src_proto = kRouteProcInvalid;
    SimTime route_insert_time{};
    std::uint16_t flags = 0;
    // The owning protocol's own route object; for a directly connected route it points at the
    // entry itself, so that route maps can match on it (spec 6.3).
    const void* src_obj = nullptr;
    std::int64_t admin_distance = 0;
    std::vector<NextHop> next_hop_list;
    std::vector<Backup> backup_list;  // ascending administrative distance
    // A default-network candidate borrows the resolving entry's next-hop list by reference
    // instead of copying it, so it tracks the resolver's metric automatically (spec 10.4).
    const RouteEntry* hop_share = nullptr;

    const std::vector<NextHop>& hops() const { return hop_share != nullptr ? hop_share->next_hop_list : next_hop_list; }
    bool flag(std::uint16_t f) const { return (flags & f) != 0; }
    void set_flag(std::uint16_t f) { flags = static_cast<std::uint16_t>(flags | f); }
    void clear_flag(std::uint16_t f) { flags = static_cast<std::uint16_t>(flags & ~f); }
    // A default candidate's address half: `<network>/0` for a default network, 0.0.0.0/0 for a
    // true default route.
    bool is_default_network() const { return proto_of(route_src_proto) == RouteProto::Default; }
};

// ---- statistics (spec 19) ---------------------------------------------------------------------
enum class TableStat : std::uint8_t {
    TotalUpdates,
    RouteAdditions,
    RouteDeletions,
    NextHopUpdates,
    Size,
    TimeBetweenUpdates,
};
inline constexpr std::size_t kTableStatCount = 6;
std::string_view stat_name(TableStat s);
// Spec 19.1: the two convergence statistic pairs the IP root hands to the convergence package.
std::string_view convergence_stat_name(std::size_t index);  // 0..3

// ---- simulation-log entries of the routing core (spec 20) -------------------------------------
enum class LogCategory : std::uint8_t { ProtocolError, ProtocolWarning, ConfigError, ConfigWarning };
enum class LogKind : std::uint8_t {
    InvalidPortInfo,            // the named output interface cannot reach the next hop
    PortInfoNotSpecified,       // no output interface although the next hop is directly connected
    // One kind for BOTH exits of the recursive lookup -- the loop and the step limit -- because
    // the real model has a single log writer for both (spec 20). It is NOT written for a rejected
    // insertion: an invalid prefix or an inactive address family produces no log entry at all.
    RecursiveLookupLoop,
    RouteLostBackupExists,      // the owner lost the prefix and a backup from another protocol exists
    RedistDefaultMetricZero,    // redistribution with a default metric of 0 (written at most once)
    MissingRoutingProcess,      // zero or several processes registered under a protocol's name
    ForwardingTableFromFile,    // the forwarding table was imported
    ImportFileMissing,          // the import file or table could not be read
    DefaultGatewayIgnored,      // `Default Gateway` is configured and ignored
    PolicyConfigurationError,   // an invalid match property / condition / filter in a route map
};
LogCategory category_of(LogKind k);
std::string_view log_name(LogKind k);

struct LogEntry {
    LogKind kind = LogKind::InvalidPortInfo;
    LogCategory category = LogCategory::ProtocolWarning;
    std::string text;
};
using LogSink = std::function<void(const LogEntry&)>;
using StatSink = std::function<void(TableStat, double)>;
// Uniform draw in [0, limit) from the *calling* process's deterministic stream (spec 9.4).
using Uniform = std::function<double(double limit)>;
// Recoverable simulation error (spec 8.3, 8.4).
using ErrorSink = std::function<void(std::string_view)>;

// ---- the interface view the table needs (spec 5.1, 7.1) ---------------------------------------
// The control plane needs only a subset of the interface table, and it needs it exactly. The
// table reaches it through these four questions so that it stays independent of how the node
// builds its interface table.
struct IfaceView {
    // The interface whose address range contains `a`, or an undefined PortInfo when the address
    // is not on any locally connected network.
    std::function<PortInfo(const Address&)> local_network_lookup;
    std::function<bool(std::int32_t)> exists;      // is this a row of the interface table?
    std::function<bool(std::int32_t)> unnumbered;  // an unnumbered interface skips the range check
    std::function<bool(std::int32_t, const Address&)> in_range;  // is `a` in a range of that interface?
};

// ---- the install-procedure record a protocol publishes (spec 3.3) -----------------------------
class CommonRouteTable;

// (table handle, common table, destination prefix) -> status
using PrefixInstallProc = std::function<bool(void*, CommonRouteTable&, const Prefix&)>;
// (fast-address index of the destination network, table handle, common table, destination, mask)
using ClassfulInstallProc =
    std::function<bool(std::int32_t, void*, CommonRouteTable&, netaddr::Ipv4Address, netaddr::Ipv4Address)>;

struct RouteInfo {
    void* table_handle = nullptr;
    ClassfulInstallProc install_proc;       // the classful form
    PrefixInstallProc inet_install_proc;    // the prefix form
};
// Spec 8.3.2: Static, RIPng, BGP, IS-IS and OSPF are called through the prefix form; RIP, IGRP,
// EIGRP and anything else through the classful form.
bool uses_prefix_install_form(std::int32_t proto_code);
// Spec 3.2: OSPF and EIGRP publish their record under `"routing information <n>"` with the quote
// characters part of the attribute name; every other protocol under plain `routing information`.
std::string routing_information_attr_name(RouteProcId id);

// How the table finds the install-procedure record of a backup's owner (spec 8.3.1). The
// registry-backed implementation lives in `registry.hpp`; a unit test installs its own.
using RouteInfoLookup = std::function<const RouteInfo*(RouteProcId)>;

// Spec 8.3.2/26.9: the classful "fast address" conversion -- a lookup of the address in the
// network-wide table of the IP networks that exist in the simulation, returning a small integer
// index or nothing.
using FastAddressConverter = std::function<std::optional<std::int32_t>(netaddr::Ipv4Address)>;

// ---- redistribution delivery (spec 13.6) ------------------------------------------------------
// The payload of the `ip_ext_route` ICI's single `redist info` attribute.
struct RedistInfoPayload {
    RouteEntry rte_table_entry{};  // a COPY of the entry, with its protocol codes normalised
    RedistType redist_type = RedistType::Add;
    CommonRouteTable* route_table = nullptr;
};
// How one redistribution reaches the target routing process. The default implementation creates
// the ICI and schedules a process interrupt with code -100 at the current simulation time; a
// unit test installs a recorder instead.
using RedistInjector = std::function<void(process::ProHandle, std::unique_ptr<RedistInfoPayload>)>;

// ---- static routes (spec 11) ------------------------------------------------------------------
struct StaticEntry {
    bool valid = false;  // never written by the install path, exactly as in the real model
    Prefix dest_prefix{};
    Address next_hop{};
    std::int64_t admin_weight = 1;
};

// A *second* table, separate from the FIB: its rows are the configuration, the FIB holds
// whichever of them are currently installed (spec 11.1).
class StaticRouteTable {
public:
    using List = std::vector<StaticEntry*>;
    StaticEntry* add_row(StaticEntry e);  // stable address; the row is the table's source object
    List& resolved(Family f) { return resolved_[static_cast<std::size_t>(f)]; }
    List& unresolved(Family f) { return unresolved_[static_cast<std::size_t>(f)]; }
    const List& resolved(Family f) const { return resolved_[static_cast<std::size_t>(f)]; }
    const List& unresolved(Family f) const { return unresolved_[static_cast<std::size_t>(f)]; }
    std::size_t row_count() const { return rows_.size(); }
    // Spec 11.4: the prefix-form install procedure. Every resolved row with that prefix is
    // re-installed, at metric 1.
    static bool install(void* table_handle, CommonRouteTable& table, const Prefix& prefix);
    RouteInfo make_route_info();

private:
    std::deque<StaticEntry> rows_;
    List resolved_[kNumFamilies];
    List unresolved_[kNumFamilies];
};

// ---- add / lookup vocabulary ------------------------------------------------------------------
struct AddOptions {
    // Spec 6.5: skip the local-connectivity check entirely. Used by the MANET protocols, which
    // route /32 prefixes between nodes that are not in a common subnet.
    bool indirect_next_hop = false;
};

enum class AddOutcome : std::uint8_t {
    Rejected,       // invalid prefix, absent tree, bad port info, or a taken prefix for a custom protocol
    Created,        // a new tree entry
    HopAdded,       // same owner, same distance: another next hop (case 2)
    Replaced,       // better distance: the old owner became a backup (case 3)
    Backed,         // worse or equal distance: the new route became a backup (case 4)
    DefaultStored,  // an IPv4 0/0 route went to the default handler
};

struct AddRequest {
    const void* src_obj = nullptr;
    Prefix prefix{};
    Address next_hop{};
    PortInfo port{};
    double metric = 0;
    RouteProcId proto = routeproc_id(RouteProto::Static);
    std::int64_t admin_distance = 1;
    AddOptions opt{};
};

struct AddResult {
    AddOutcome outcome = AddOutcome::Rejected;
    bool ok = false;
};

struct LookupOptions {
    // The route-map "lookup without defaults" mode (spec 15.7 mode 2). A lookup carrying it
    // bypasses the per-destination cache entirely, in both directions.
    bool ignore_defaults = false;
    std::int32_t dest_fast_addr = -1;
    std::int32_t src_fast_addr = -1;
    int lookup_index = 0;
};

struct LookupResult {
    bool found = false;
    Address next_hop{};
    PortInfo port{};
    RouteProcId src_proto = kRouteProcInvalid;
    const RouteEntry* entry = nullptr;
    bool via_default = false;
    bool loop = false;
    unsigned steps = 0;
};

// Deliberate, documented divergences from the real model (spec 22). Each one is a defect of the
// original that our implementation fixes; a test asserts the fixed behaviour, and switching a
// flag off reproduces the original so the divergence stays visible.
struct Deviations {
    // 22.1: a metric of 0 with several next hops divides by zero. We treat a non-positive metric
    // as weight 1.
    bool metric_zero_as_weight_one = true;
    // 22.4: replacement iterates the *capped* hop count and leaves surplus hops behind. We
    // delete the whole list.
    bool replace_clears_all_hops = true;
    // 22.21: a failed backup promotion leaves a poisoned entry in the table forever. We remove
    // the entry and issue the WITHDRAW instead.
    bool fix_failed_promotion = true;
    // 22.14: redistributing the whole table leaves the function instead of skipping an absent
    // address family, so an IPv6-only node redistributes nothing.
    bool whole_table_skips_absent_family = true;
    // 22.22: an in-place update naming a next hop the entry does not hold empties the entry's
    // whole next-hop list and leaves the empty entry in the tree, where it wins longest-prefix
    // match and blackholes the prefix. We leave the hop list untouched and fail the call.
    bool fix_empty_update_hop_list = true;
};

// Spec 6.2: the IPv4 tree exists iff IPv4 is active on the node (it has an IPv4 loopback
// interface), likewise IPv6; the resolved/unresolved default lists exist iff IPv4 is active;
// `usage_threshold` is created as 1 and a router overwrites it from `Multipath Routes Threshold`;
// load balancing is created per packet and a router overwrites it with per-destination.
struct TableConfig {
    bool ipv4_active = true;
    bool ipv6_active = false;
    process::ObjId node_objid = process::kInvalidObjId;
    std::string node_name;
    bool vrf = false;
    SimTime created_at{};
};

// ---- the table --------------------------------------------------------------------------------
class CommonRouteTable {
public:
    using Config = TableConfig;
    explicit CommonRouteTable(Config cfg = TableConfig{});
    CommonRouteTable(const CommonRouteTable&) = delete;
    CommonRouteTable& operator=(const CommonRouteTable&) = delete;

    // ---- wiring -------------------------------------------------------------------------------
    void set_clock(std::function<SimTime()> c) { clock_ = std::move(c); }
    void set_stat_sink(StatSink s) { stats_ = std::move(s); }
    void set_log_sink(LogSink s) { logs_ = std::move(s); }
    void set_error_sink(ErrorSink s) { errors_ = std::move(s); }
    void set_iface_view(IfaceView v) { ifaces_ = std::move(v); }
    void set_route_info_lookup(RouteInfoLookup l) { route_info_ = std::move(l); }
    void set_fast_address_converter(FastAddressConverter c) { fast_addr_ = std::move(c); }
    void set_redist_injector(RedistInjector i) { inject_ = std::move(i); }
    void set_static_table(StaticRouteTable* t) { static_table_ = t; }
    StaticRouteTable* static_table() const { return static_table_; }
    void set_import_in_progress(bool v) { importing_ = v; }  // spec 16.7
    bool import_in_progress() const { return importing_; }
    Deviations& deviations() { return dev_; }
    const Deviations& deviations() const { return dev_; }
    const Config& config() const { return cfg_; }

    // Convergence: the reason string of a last-update stamp is only built once the table's
    // convergence status says "reached" (spec 19.1).
    using ConvergenceHook = std::function<void(SimTime, std::string_view)>;
    void set_convergence_hook(ConvergenceHook h) { convg_ = std::move(h); }
    void set_converged(bool v) { converged_ = v; }
    bool converged() const { return converged_; }

    // A unit test (and the install-hook path) installs its own route-info records directly.
    void set_route_info(RouteProcId id, RouteInfo info);

    // ---- configuration attributes -------------------------------------------------------------
    void set_usage_threshold(std::int32_t t) { usage_threshold_ = t; }
    std::int32_t usage_threshold() const { return usage_threshold_; }
    void set_load_type(int t) { load_type_ = t; }
    int load_type() const { return load_type_; }  // 0 = per packet, 1 = per destination

    // ---- routing processes and redistribution (spec 3.4, 13) ----------------------------------
    void install_routing_process(RouteProcId id, process::ProHandle handle);
    std::optional<process::ProHandle> process_handle(RouteProcId id) const;
    struct RoutingProcess {
        RouteProcId id = kRouteProcInvalid;
        process::ProHandle handle{};
    };
    const std::vector<RoutingProcess>& routing_processes() const { return procs_; }
    RedistMatrix& redist_matrix() { return matrix_; }
    const RedistMatrix& redist_matrix() const { return matrix_; }
    bool install_redist_matrix_entry(RouteProcId target, RouteProcId source, double metric,
                                     std::int8_t bgp_redist_type, Family family, const void* route_map);
    std::optional<double> redist_metric(RouteProcId target, RouteProcId source, Family family) const {
        return matrix_.metric(target, source, family);
    }
    const void* redist_route_map(RouteProcId target, RouteProcId source, Family family) const {
        return matrix_.route_map(target, source, family);
    }
    bool process_redistributes_direct(RouteProcId target, Family family) const {
        return matrix_.redistributes_direct(target, family);
    }
    // Spec 4: called once per router after the whole table has been seeded; walks both family
    // trees and issues an UPDATE_DIRECT for every entry present.
    std::size_t redistribute_whole_table();

    // ---- insertion / withdrawal ---------------------------------------------------------------
    AddResult add(const AddRequest& req);
    // Spec 8.1: one next hop of `prefix` disappeared.
    bool entry_delete(const Prefix& prefix, const Address& next_hop, RouteProcId proto);
    // Spec 8.2: the protocol has no route left to `prefix`. Takes no lock in the real model.
    bool route_delete(const Prefix& prefix, RouteProcId proto);
    // Spec 8.4: update a route in place.
    bool entry_update(const Prefix& prefix, const Address& old_next_hop, RouteProcId proto,
                      const Address& new_next_hop, const PortInfo& new_port, double new_metric,
                      const void* src_obj);
    // Spec 6.6: clear a whole address family (a configuration/teardown operation).
    void clear_family(Family f);

    // ---- static routes (spec 11.3) ------------------------------------------------------------
    bool static_route_add(const Prefix& prefix, const Address& next_hop, const PortInfo& port,
                          std::int64_t admin_distance);
    // Spec 10.4: a classful network the node treats as the default.
    bool default_network_add(netaddr::Ipv4Address network);

    // ---- queries ------------------------------------------------------------------------------
    const RouteEntry* find(const Prefix& prefix) const;
    bool exists(const Prefix& prefix) const { return find(prefix) != nullptr; }
    // Spec 6.6 "exists (by distance)": true when an entry for the prefix exists whose
    // administrative distance is `admin_distance`.
    bool exists_with_distance(const Prefix& prefix, std::int64_t admin_distance) const;
    // Longest prefix match only; on an IPv4 miss the gateway of last resort (spec 9.1).
    const RouteEntry* tree_lookup(const Address& dest) const;
    LookupResult lookup(const Address& dest, const Uniform& u, const LookupOptions& opt = {}) const;
    // Spec 9.5: repeat the lookup on the next hop until the port info names a real interface.
    LookupResult lookup_recursive(const Address& dest, const Uniform& u, const LookupOptions& opt = {}) const;

    std::size_t num_entries() const { return num_entries_; }
    std::size_t tree_size(Family f) const;
    bool family_active(Family f) const;
    SimTime last_update_time() const { return last_update_; }
    // Every entry of both families in (family, network, length) order: a pure function of the
    // contents, never of insertion order.
    std::vector<const RouteEntry*> entries() const;
    std::size_t hop_cache_size() const { return cache_.size(); }

    // ---- defaults (spec 10.1) -----------------------------------------------------------------
    const RouteEntry* gateway_of_last_resort() const { return golr_; }
    const RouteEntry* best_default_route() const { return bdr_; }
    const std::vector<RouteEntry*>& resolved_default_routes() const { return resolved_defaults_; }
    const std::vector<RouteEntry*>& unresolved_default_routes() const { return unresolved_defaults_; }

    // ---- next-hop accessors (spec 9.3) --------------------------------------------------------
    std::size_t hop_count(const RouteEntry& e) const;  // capped by `usage_threshold`
    const NextHop* hop_get(const RouteEntry& e, std::size_t i) const;
    double cost_get(const RouteEntry& e, std::size_t i) const;  // 0 when out of range
    double least_cost(const RouteEntry* e) const;               // over the whole, uncapped list
    const NextHop* next_hop_pick(const RouteEntry& e, const Uniform& u) const;

    // Spec 2.3: custom protocols register by label and get ids from 100 upwards.
    CustomProtoRegistry& custom_protocols() { return custom_; }

    // Spec 13.6: the table allocates the payload; the receiving protocol frees it.
    static void redist_info_destroy(RedistInfoPayload* p) { delete p; }

private:
    using V4Tree = netaddr::Ipv4PrefixTable<std::unique_ptr<RouteEntry>>;
    using V6Tree = netaddr::Ipv6PrefixTable<std::unique_ptr<RouteEntry>>;

    struct CacheKey {
        std::int32_t src = 0;
        std::int32_t dest = 0;
        int index = 0;
        auto operator<=>(const CacheKey&) const = default;
    };
    struct CacheVal {
        Prefix entry_key{};
        Address hop{};
        PortInfo port{};
        RouteProcId proto = kRouteProcInvalid;
        SimTime creation_time{};
        bool via_default = false;
    };

    SimTime now() const { return clock_ ? clock_() : cfg_.created_at; }
    void stat(TableStat s, double v) const {
        if (stats_) stats_(s, v);
    }
    void log(LogKind k, std::string text) const;
    void error(std::string_view text) const;
    // Spec 19: writes `Time Between Updates (sec)` first, then stores the new time, then
    // triggers the convergence event -- with a reason only once the table has converged.
    void stamp_last_update(std::string_view reason);
    std::string reason_text(std::string_view verb, RouteProcId proto, const Prefix& prefix, bool substitute_local,
                            bool full_stop) const;

    RouteEntry* lookup_exact(const Prefix& prefix);
    const RouteEntry* lookup_exact(const Prefix& prefix) const;
    // Longest prefix match with no gateway-of-last-resort fallback.
    const RouteEntry* lpm(const Address& dest) const;
    void install_static_row(StaticEntry& row);
    void run_recheck(Family f);
    RouteEntry* tree_insert(const Prefix& prefix, std::unique_ptr<RouteEntry> e);
    void tree_erase(const Prefix& prefix);

    PortInfo verify_port_info(const Prefix& prefix, const Address& next_hop, PortInfo port, RouteProcId proto) const;
    static void next_hop_append(RouteEntry& e, const Address& addr, double metric, const PortInfo& port, SimTime now);
    bool enter_backup(RouteEntry& e, RouteProcId proto, std::int64_t admin_distance, const void* src_obj) const;
    void entry_replace(RouteEntry& e, const AddRequest& req);
    void rte_list_entry_delete(RouteEntry& e, RouteProcId proto);
    // Drop an entry out of the tree and announce the withdrawal: the WITHDRAW first, while the
    // entry is intact but already out of the tree, then the three statistics and the stamp
    // (spec 8.3).
    void withdraw_entry(RouteEntry& e, RouteProcId proto);
    // Deviation 22.21: after a backup's install procedure has returned, the entry is repaired
    // only if the promotion really re-added a route. If it did not, it is still poisoned.
    void finish_promotion(const Prefix& prefix, RouteProcId proto);
    bool delete_backup(RouteProcId proto, RouteEntry& e);
    // The cache's four mutators. Every one of them keeps `cache_index_` in step, so that
    // invalidating one prefix costs the number of cache entries that point at it and not the size
    // of the whole cache (spec 9.2).
    void purge_cache_of(const Prefix& prefix) const;
    void cache_insert(const CacheKey& k, const CacheVal& v) const;
    // Erases `it` and returns the iterator that follows it.
    std::map<CacheKey, CacheVal>::iterator cache_erase(std::map<CacheKey, CacheVal>::iterator it) const;
    // Moves a key from the bucket of `from` to the bucket of `to`.
    void cache_rekey(const CacheKey& k, const Prefix& from, const Prefix& to) const;
    void cache_clear() const;

    // defaults
    AddResult default_route_add(const AddRequest& req);
    bool default_route_delete(const Prefix& prefix, RouteProcId proto);
    bool default_route_next_hop_delete(const Prefix& prefix, const Address& next_hop, RouteProcId proto);
    bool default_route_update(const Prefix& prefix, const Address& old_hop, RouteProcId proto,
                              const Address& new_hop, const PortInfo& new_port, double new_metric,
                              const void* src_obj);
    RouteEntry* default_append(std::vector<RouteEntry*>& list, std::unique_ptr<RouteEntry> cand);
    RouteEntry* default_route_list_add(std::vector<RouteEntry*>& list, std::unique_ptr<RouteEntry> cand);
    RouteEntry* default_route_list_find(const std::vector<RouteEntry*>& list, RouteProcId proto) const;
    void gateway_of_last_resort_update();
    int compare_defaults(const RouteEntry& a, const RouteEntry& b) const;
    void new_default_route_handle(RouteEntry& cand);
    void default_network_route_update(const RouteEntry& resolver);
    void unresolved_routes_check(Family f, const RouteEntry& fresh);
    void resolved_routes_check(const RouteEntry& going);
    // Before an entry is destroyed: no default-network candidate may keep a pointer into it.
    void detach_shared_hops(const RouteEntry& going);
    bool resolvable_without_default(const Address& a) const;
    void drop_default_candidate(RouteEntry* cand);

    // redistribution (spec 13.3)
    void redistribute(const RouteEntry& route, RedistType type, RouteProcId removed_proto);
    std::size_t prune_backups(RouteEntry& copy, RouteProcId target, const RedistMatrixRow* source_row) const;
    void inject(RedistType type, process::ProHandle target, RouteEntry copy);
    static RouteEntry entry_copy_normalised(const RouteEntry& e);

    Config cfg_;
    Deviations dev_{};
    V4Tree t4_{};
    V6Tree t6_{};
    bool have4_ = true, have6_ = false;
    std::size_t num_entries_ = 0;
    std::int32_t usage_threshold_ = 1;
    int load_type_ = 0;
    SimTime last_update_{};
    bool converged_ = false;
    bool importing_ = false;

    std::vector<RoutingProcess> procs_;  // ascending routeproc id (spec 3.4)
    RedistMatrix matrix_{};
    CustomProtoRegistry custom_{};
    std::map<RouteProcId, RouteInfo> route_infos_;

    // Default candidates: owned here, listed by pointer (spec 10.1).
    std::deque<std::unique_ptr<RouteEntry>> default_storage_;
    std::vector<RouteEntry*> resolved_defaults_;
    std::vector<RouteEntry*> unresolved_defaults_;
    RouteEntry* golr_ = nullptr;
    RouteEntry* bdr_ = nullptr;
    // Set by `detach_shared_hops` when it demoted a candidate, so that the gateway is recomputed
    // (and the stamp written) at the point in the withdrawal where the real model recomputes it.
    bool defaults_dirty_ = false;

    StaticRouteTable* static_table_ = nullptr;

    std::function<SimTime()> clock_{};
    StatSink stats_{};
    mutable LogSink logs_{};
    mutable ErrorSink errors_{};
    IfaceView ifaces_{};
    RouteInfoLookup route_info_{};
    FastAddressConverter fast_addr_{};
    RedistInjector inject_{};
    ConvergenceHook convg_{};

    // The per-destination load-balancing cache (spec 9.2). An ordered map, so nothing about the
    // iteration can reach a result; it is dropped wholesale past the limit, which keeps the
    // contents a pure function of the lookup order.
    static constexpr std::size_t kCacheLimit = 100'000;
    mutable std::map<CacheKey, CacheVal> cache_;
    // The reverse index of spec 9.2's per-next-hop key list: for each prefix the cache keys that
    // currently resolve to it. Ordered, and only ever looked up by prefix, so no iteration of it
    // can reach a result.
    mutable std::map<Prefix, std::vector<CacheKey>> cache_index_;
    // Re-checking the unresolved lists can install routes, which re-checks again: the queue
    // keeps the recursion depth at one, so a chain of N recursive static routes costs N
    // resolutions and not N stack frames.
    std::deque<Family> recheck_queue_;
    bool rechecking_ = false;
};

// Spec 9.5: at most 15 resolution steps (lookup index <= 14).
inline constexpr unsigned kRecursiveLookupLimit = 15;
inline constexpr int kMaxLookupIndex = 14;

}  // namespace netlab::rtesupport
