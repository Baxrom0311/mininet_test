// The common route table: creation, bookkeeping, insertion (spec 7), withdrawal and backup
// promotion (spec 8), in-place update (spec 8.4).
#include <algorithm>
#include <format>
#include <utility>

#include "netlab/rtesupport/table.hpp"

namespace netlab::rtesupport {

namespace {

constexpr std::int32_t code_of(RouteProcId id) { return protocol_of(id); }
constexpr bool is_direct(RouteProcId id) {
    return code_of(id) == static_cast<std::int32_t>(RouteProto::DirectlyConnected);
}
constexpr bool is_local(RouteProcId id) { return code_of(id) == static_cast<std::int32_t>(RouteProto::Local); }

}  // namespace

std::string_view stat_name(TableStat s) {
    switch (s) {
        case TableStat::TotalUpdates: return "Route Table.Total Number of Updates";
        case TableStat::RouteAdditions: return "Route Table.Number of Route Additions";
        case TableStat::RouteDeletions: return "Route Table.Number of Route Deletions";
        case TableStat::NextHopUpdates: return "Route Table.Number of Next Hop Updates";
        case TableStat::Size: return "Route Table.Size (number of entries)";
        case TableStat::TimeBetweenUpdates: return "Route Table.Time Between Updates (sec)";
    }
    return {};
}

std::string_view convergence_stat_name(std::size_t index) {
    switch (index) {
        case 0: return "Route Table.Forwarding Table Convergence Duration";
        case 1: return "Route Table.Forwarding Table Convergence Activity";
        case 2: return "IP.Network Convergence Duration (sec)";
        case 3: return "IP.Network Convergence Activity";
        default: return {};
    }
}

LogCategory category_of(LogKind k) {
    switch (k) {
        case LogKind::RecursiveLookupLoop:
        case LogKind::InvalidRoutingTable: return LogCategory::ProtocolError;
        case LogKind::InvalidPortInfo:
        case LogKind::PortInfoNotSpecified:
        case LogKind::RouteLostBackupExists:
        case LogKind::RedistDefaultMetricZero:
        case LogKind::MissingRoutingProcess: return LogCategory::ProtocolWarning;
        case LogKind::PolicyConfigurationError: return LogCategory::ConfigError;
        case LogKind::ForwardingTableFromFile:
        case LogKind::ImportFileMissing:
        case LogKind::DefaultGatewayIgnored: return LogCategory::ConfigWarning;
    }
    return LogCategory::ProtocolWarning;
}

std::string_view log_name(LogKind k) {
    switch (k) {
        case LogKind::InvalidPortInfo: return "invalid port info in route";
        case LogKind::PortInfoNotSpecified: return "port info not specified in route";
        case LogKind::RecursiveLookupLoop: return "loop while resolving next hop";
        case LogKind::RouteLostBackupExists: return "route lost, backup exists";
        case LogKind::RedistDefaultMetricZero: return "redistribution default metric is zero";
        case LogKind::MissingRoutingProcess: return "no single routing process registered";
        case LogKind::InvalidRoutingTable: return "invalid routing table";
        case LogKind::ForwardingTableFromFile: return "forwarding table read from file";
        case LogKind::ImportFileMissing: return "forwarding table import failed";
        case LogKind::DefaultGatewayIgnored: return "Default Gateway is ignored";
        case LogKind::PolicyConfigurationError: return "route map configuration error";
    }
    return {};
}

bool uses_prefix_install_form(std::int32_t proto_code) {
    switch (static_cast<RouteProto>(proto_code)) {
        case RouteProto::Static:
        case RouteProto::Ripng:
        case RouteProto::Bgp:
        case RouteProto::Isis:
        case RouteProto::Ospf: return true;
        default: return false;
    }
}

std::string routing_information_attr_name(RouteProcId id) {
    const auto p = proto_of(id);
    if (p == RouteProto::Ospf || p == RouteProto::Eigrp) {
        // The quote characters really are part of the attribute name (spec 3.2, 23.1).
        return std::format("\"routing information {}\"", as_of(id));
    }
    return "routing information";
}

// ---- creation ---------------------------------------------------------------------------------

CommonRouteTable::CommonRouteTable(Config cfg) : cfg_(std::move(cfg)) {
    have4_ = cfg_.ipv4_active;
    have6_ = cfg_.ipv6_active;
    // Spec 6.2: the creation value of the multipath threshold is 1, justified in the real model
    // as a safeguard for the passive-RIP configuration; a router overwrites it at once from
    // `Multipath Routes Threshold`. Load balancing is created per packet, while the attribute
    // default is per destination -- so a host balances per packet and a router per destination.
    usage_threshold_ = 1;
    load_type_ = 0;
    last_update_ = cfg_.created_at;
}

bool CommonRouteTable::family_active(Family f) const { return f == Family::Ipv4 ? have4_ : have6_; }

std::size_t CommonRouteTable::tree_size(Family f) const {
    if (!family_active(f)) return 0;
    return f == Family::Ipv4 ? t4_.size() : t6_.size();
}

void CommonRouteTable::log(LogKind k, std::string text) const {
    if (!logs_) return;
    logs_(LogEntry{k, category_of(k), std::move(text)});
}

void CommonRouteTable::error(std::string_view text) const {
    if (errors_) errors_(text);
}

std::string CommonRouteTable::reason_text(std::string_view verb, RouteProcId proto, const Prefix& prefix,
                                          bool substitute_local, bool full_stop) const {
    const std::string_view name =
        substitute_local ? proto_name_for_reason(code_of(proto)) : proto_name(code_of(proto));
    return std::format("{} {} route to destination {}{}", verb, name, prefix.to_string(), full_stop ? "." : "");
}

void CommonRouteTable::stamp_last_update(std::string_view reason) {
    const SimTime t = now();
    // The time-between-updates sample is written first, before the stored time is overwritten,
    // so the very first sample is `now - table creation time` (spec 19).
    stat(TableStat::TimeBetweenUpdates, (t - last_update_).seconds());
    last_update_ = t;
    if (convg_) convg_(t, converged_ ? reason : std::string_view{});
}

// ---- tree access ------------------------------------------------------------------------------

RouteEntry* CommonRouteTable::lookup_exact(const Prefix& prefix) {
    if (!family_active(prefix.family)) return nullptr;
    if (prefix.family == Family::Ipv4) {
        auto* v = t4_.find(prefix.masked().as_v4());
        return v != nullptr ? v->get() : nullptr;
    }
    auto* v = t6_.find(prefix.masked().as_v6());
    return v != nullptr ? v->get() : nullptr;
}

const RouteEntry* CommonRouteTable::lookup_exact(const Prefix& prefix) const {
    return const_cast<CommonRouteTable*>(this)->lookup_exact(prefix);
}

const RouteEntry* CommonRouteTable::find(const Prefix& prefix) const { return lookup_exact(prefix); }

bool CommonRouteTable::exists_with_distance(const Prefix& prefix, std::int64_t admin_distance) const {
    const RouteEntry* e = lookup_exact(prefix);
    return e != nullptr && e->admin_distance == admin_distance;
}

RouteEntry* CommonRouteTable::tree_insert(const Prefix& prefix, std::unique_ptr<RouteEntry> e) {
    if (prefix.family == Family::Ipv4) {
        const auto key = prefix.masked().as_v4();
        t4_.insert(key, std::move(e));
        auto* v = t4_.find(key);
        return v != nullptr ? v->get() : nullptr;
    }
    const auto key = prefix.masked().as_v6();
    t6_.insert(key, std::move(e));
    auto* v = t6_.find(key);
    return v != nullptr ? v->get() : nullptr;
}

void CommonRouteTable::tree_erase(const Prefix& prefix) {
    // The single choke point through which an entry leaves a tree, and therefore the only safe
    // place to break the pointers into it: a default-network candidate borrows its resolver's
    // next-hop list by pointer (spec 10.4), so it must be demoted BEFORE the resolver is freed.
    if (const RouteEntry* e = lookup_exact(prefix); e != nullptr) detach_shared_hops(*e);
    if (prefix.family == Family::Ipv4) {
        (void)t4_.erase(prefix.masked().as_v4());
    } else {
        (void)t6_.erase(prefix.masked().as_v6());
    }
}

std::vector<const RouteEntry*> CommonRouteTable::entries() const {
    std::vector<const RouteEntry*> out;
    if (have4_) {
        for (auto it = t4_.begin(); it != t4_.end(); ++it) out.push_back((*it).value.get());
    }
    if (have6_) {
        for (auto it = t6_.begin(); it != t6_.end(); ++it) out.push_back((*it).value.get());
    }
    return out;
}

void CommonRouteTable::clear_family(Family f) {
    if (!family_active(f)) return;
    const std::size_t n = tree_size(f);
    if (f == Family::Ipv4) {
        t4_.clear();
    } else {
        t6_.clear();
    }
    num_entries_ -= std::min(num_entries_, n);
    cache_clear();
    if (f == Family::Ipv4) {
        resolved_defaults_.clear();
        unresolved_defaults_.clear();
        default_storage_.clear();
        golr_ = nullptr;
        bdr_ = nullptr;
    }
}

void CommonRouteTable::set_route_info(RouteProcId id, RouteInfo info) { route_infos_[id] = std::move(info); }

void CommonRouteTable::install_routing_process(RouteProcId id, process::ProHandle handle) {
    // Spec 3.4: a vector sorted by ascending routeproc id, inserted at the first position whose
    // id is greater. It is the only ordering the redistribution engine has.
    for (auto& p : procs_) {
        if (p.id == id) {
            p.handle = handle;
            return;
        }
    }
    const auto at = std::find_if(procs_.begin(), procs_.end(), [id](const RoutingProcess& p) { return p.id > id; });
    procs_.insert(at, RoutingProcess{id, handle});
}

std::optional<process::ProHandle> CommonRouteTable::process_handle(RouteProcId id) const {
    for (const auto& p : procs_) {
        if (p.id == id) return p.handle;
    }
    return std::nullopt;
}

bool CommonRouteTable::install_redist_matrix_entry(RouteProcId target, RouteProcId source, double metric,
                                                   std::int8_t bgp_redist_type, Family family,
                                                   const void* route_map) {
    return matrix_.install(target, source, metric, bgp_redist_type, family, route_map);
}

// ---- port-info verification (spec 7.1) --------------------------------------------------------

PortInfo CommonRouteTable::verify_port_info(const Prefix& prefix, const Address& next_hop, PortInfo port,
                                            RouteProcId proto) const {
    const std::int32_t idx = port.iface;
    if (iface_skips_connectivity_check(idx) || !next_hop.valid()) return port;
    if (idx != kIfaceInvalid) {
        const bool present = ifaces_.exists ? ifaces_.exists(idx) : true;
        const bool numbered = ifaces_.unnumbered ? !ifaces_.unnumbered(idx) : true;
        const bool covered = ifaces_.in_range ? ifaces_.in_range(idx, next_hop) : true;
        if (!present || (numbered && !covered)) {
            log(LogKind::InvalidPortInfo,
                std::format("{}: {} route to {} names interface {}, which cannot reach next hop {}", cfg_.node_name,
                            proto_name(code_of(proto)), prefix.to_string(), idx, next_hop.to_string()));
            // The lookup itself writes the corrected port info; an unresolvable next hop leaves
            // the port info undefined.
            return ifaces_.local_network_lookup ? ifaces_.local_network_lookup(next_hop) : PortInfo{};
        }
        return port;
    }
    // No interface named: if the next hop IS inside one of this node's local networks the lookup
    // fills the port info in, and the log entry is the only visible difference.
    PortInfo fixed = ifaces_.local_network_lookup ? ifaces_.local_network_lookup(next_hop) : PortInfo{};
    if (fixed.defined()) {
        log(LogKind::PortInfoNotSpecified,
            std::format("{}: {} route to {} has no output interface; next hop {} is on interface {}", cfg_.node_name,
                        proto_name(code_of(proto)), prefix.to_string(), next_hop.to_string(), fixed.iface));
        return fixed;
    }
    return port;
}

// ---- next hops --------------------------------------------------------------------------------

void CommonRouteTable::next_hop_append(RouteEntry& e, const Address& addr, double metric, const PortInfo& port,
                                       SimTime t) {
    // Spec 7 consequence 1: the append stores address, time, metric and port info and inserts at
    // the list TAIL, with no comparison at all. Unequal-cost multipath is therefore the table's
    // default behaviour.
    NextHop h;
    h.next_hop = addr;
    h.route_metric = metric;
    h.port = port;
    h.insert_time = t;
    e.next_hop_list.push_back(h);
}

bool CommonRouteTable::enter_backup(RouteEntry& e, RouteProcId proto, std::int64_t admin_distance,
                                    const void* src_obj) const {
    // Spec 7.2: a directly connected route and every custom protocol's route are not eligible.
    if (!backup_eligible(code_of(proto))) return false;
    if (e.backup_list.empty()) {
        e.backup_list.push_back(Backup{proto, admin_distance, src_obj});
        return true;
    }
    std::size_t pos = 0;
    for (const Backup& b : e.backup_list) {
        // A protocol holds at most one backup per prefix; a second offer is silently discarded,
        // even when its distance is lower (spec 7.2, deviation 22.5).
        if (b.route_proto == proto) return false;
        // Only strictly lower distances advance the insert position, so an equal distance sorts
        // in FRONT of the entries that already hold it: last-in-first-out among equals.
        if (b.admin_distance < admin_distance) ++pos;
    }
    e.backup_list.insert(e.backup_list.begin() + static_cast<std::ptrdiff_t>(pos),
                         Backup{proto, admin_distance, src_obj});
    return pos == 0;
}

void CommonRouteTable::entry_replace(RouteEntry& e, const AddRequest& req) {
    // Spec 7.3. The real model's loop bound is the *capped* hop count, which leaves surplus hops
    // behind under the new owner (deviation 22.4); we delete the whole list.
    if (dev_.replace_clears_all_hops) {
        e.next_hop_list.clear();
    } else {
        const std::size_t keep = hop_count(e);
        e.next_hop_list.erase(e.next_hop_list.begin(), e.next_hop_list.begin() + static_cast<std::ptrdiff_t>(keep));
    }
    purge_cache_of(e.dest_prefix);
    e.route_src_proto = req.proto;
    e.route_insert_time = now();
    e.admin_distance = req.admin_distance;
    e.src_obj = is_direct(req.proto) ? static_cast<const void*>(&e) : req.src_obj;
    next_hop_append(e, req.next_hop, req.metric, req.port, e.route_insert_time);
}

void CommonRouteTable::purge_cache_of(const Prefix& prefix) const {
    const auto bucket = cache_index_.find(prefix);
    if (bucket == cache_index_.end()) return;
    for (const CacheKey& k : bucket->second) cache_.erase(k);
    cache_index_.erase(bucket);
}

void CommonRouteTable::cache_insert(const CacheKey& k, const CacheVal& v) const {
    const auto [it, fresh] = cache_.emplace(k, v);
    if (!fresh) return;
    cache_index_[v.entry_key].push_back(k);
}

std::map<CommonRouteTable::CacheKey, CommonRouteTable::CacheVal>::iterator CommonRouteTable::cache_erase(
    std::map<CacheKey, CacheVal>::iterator it) const {
    const auto bucket = cache_index_.find(it->second.entry_key);
    if (bucket != cache_index_.end()) {
        auto& keys = bucket->second;
        keys.erase(std::remove(keys.begin(), keys.end(), it->first), keys.end());
        if (keys.empty()) cache_index_.erase(bucket);
    }
    return cache_.erase(it);
}

void CommonRouteTable::cache_rekey(const CacheKey& k, const Prefix& from, const Prefix& to) const {
    if (from == to) return;
    const auto bucket = cache_index_.find(from);
    if (bucket != cache_index_.end()) {
        auto& keys = bucket->second;
        keys.erase(std::remove(keys.begin(), keys.end(), k), keys.end());
        if (keys.empty()) cache_index_.erase(bucket);
    }
    cache_index_[to].push_back(k);
}

void CommonRouteTable::cache_clear() const {
    cache_.clear();
    cache_index_.clear();
}

// ---- insertion (spec 7) -----------------------------------------------------------------------

AddResult CommonRouteTable::add(const AddRequest& req_in) {
    AddRequest req = req_in;
    if (!req.prefix.valid() || !family_active(req.prefix.family)) {
        log(LogKind::InvalidRoutingTable,
            std::format("{}: route to {} rejected: invalid prefix or inactive address family", cfg_.node_name,
                        req.prefix.to_string()));
        return {AddOutcome::Rejected, false};
    }
    if (!req.opt.indirect_next_hop) {
        req.port = verify_port_info(req.prefix, req.next_hop, req.port, req.proto);
    } else if (req.port.iface == kIfaceInvalid) {
        return {AddOutcome::Rejected, false};
    }

    const std::int32_t proto_code = code_of(req.proto);

    // 1. IPv4 default routes never enter the tree.
    if (req.prefix.len == 0 && req.prefix.family == Family::Ipv4 && !cfg_.vrf) return default_route_add(req);

    RouteEntry* cur = lookup_exact(req.prefix);

    // 2. custom protocols (and the Default pseudo-protocol) insert only into a free prefix.
    if (restricted_insert(proto_code) && cur != nullptr) return {AddOutcome::Rejected, false};

    if (cur != nullptr && !restricted_insert(proto_code)) {
        // 3. a standard protocol with the prefix already taken.
        if (cur->admin_distance == req.admin_distance && cur->route_src_proto == req.proto) {
            // CASE 2: the same owner, another path.
            next_hop_append(*cur, req.next_hop, req.metric, req.port, now());
            cur->src_obj = req.src_obj;
            purge_cache_of(cur->dest_prefix);
            stamp_last_update(reason_text("Added", req.proto, req.prefix, true, true));
            redistribute(*cur, is_direct(cur->route_src_proto) ? RedistType::UpdateDirect : RedistType::Update,
                         kRouteProcInvalid);
            if (cur->flag(entry_flag::kDefaultNetwork)) default_network_route_update(*cur);
            return {AddOutcome::HopAdded, true};
        }
        if (cur->admin_distance > req.admin_distance) {
            // CASE 3: the new route is better.
            const RouteProcId old_proto = cur->route_src_proto;
            const std::int64_t old_distance = cur->admin_distance;
            if (old_distance != kAdminDistanceInfinity) {
                (void)enter_backup(*cur, old_proto, old_distance, cur->src_obj);
            }
            RouteProcId removed = kRouteProcInvalid;
            const bool new_is_direct = proto_code == static_cast<std::int32_t>(RouteProto::DirectlyConnected);
            if ((old_distance == kAdminDistanceInfinity && new_is_direct) || !new_is_direct) removed = old_proto;
            entry_replace(*cur, req);
            stamp_last_update(reason_text("Added", req.proto, req.prefix, true, false));
            redistribute(*cur, is_direct(cur->route_src_proto) ? RedistType::UpdateDirect : RedistType::Update,
                         removed);
            if (cur->flag(entry_flag::kDefaultNetwork)) default_network_route_update(*cur);
            return {AddOutcome::Replaced, true};
        }
        // CASE 4: the existing route is better, or equal distance from another routing process.
        // Equality falls here, so "first come, first served" decides (spec 7.4, deviation 22.11).
        (void)enter_backup(*cur, req.proto, req.admin_distance, req.src_obj);
        if (is_direct(cur->route_src_proto)) {
            // The new protocol's route to a connected network must still be offered to the
            // redistribution engine.
            redistribute(*cur, RedistType::UpdateDirect, kRouteProcInvalid);
        }
        return {AddOutcome::Backed, true};
    }

    // CREATE.
    ++num_entries_;
    stamp_last_update(reason_text("Added", req.proto, req.prefix, true, false));
    auto fresh = std::make_unique<RouteEntry>();
    fresh->dest_prefix = req.prefix.masked();
    fresh->route_src_proto = req.proto;
    fresh->admin_distance = req.admin_distance;
    fresh->route_insert_time = now();
    fresh->src_obj = req.src_obj;
    next_hop_append(*fresh, req.next_hop, req.metric, req.port, fresh->route_insert_time);
    RouteEntry* e = tree_insert(req.prefix, std::move(fresh));
    if (e == nullptr) return {AddOutcome::Rejected, false};
    if (is_direct(e->route_src_proto)) e->src_obj = e;  // route maps match on the entry itself
    if (!is_local(req.proto)) {
        // Spec 7 consequence 5: the entry counter counts `Local` routes too; only these three
        // statistic writes are suppressed for them.
        stat(TableStat::RouteAdditions, 1);
        stat(TableStat::TotalUpdates, 1);
        stat(TableStat::Size, static_cast<double>(num_entries_));
    }
    redistribute(*e, RedistType::Add, kRouteProcInvalid);
    unresolved_routes_check(req.prefix.family, *e);
    return {AddOutcome::Created, true};
}

// ---- withdrawal (spec 8) ----------------------------------------------------------------------

bool CommonRouteTable::entry_delete(const Prefix& prefix, const Address& next_hop, RouteProcId proto) {
    if (prefix.len == 0 && prefix.family == Family::Ipv4 && !cfg_.vrf) {
        return default_route_next_hop_delete(prefix, next_hop, proto);
    }
    RouteEntry* e = lookup_exact(prefix);
    if (e == nullptr) return false;
    if (e->route_src_proto != proto) return true;  // a silent no-op, not a failure

    // The hop is removed unconditionally: there is no "is this the last one?" test before the
    // removal (spec 8.1).
    const auto it = std::find_if(e->next_hop_list.begin(), e->next_hop_list.end(),
                                 [&next_hop](const NextHop& h) { return h.next_hop == next_hop; });
    if (it == e->next_hop_list.end()) return false;
    e->next_hop_list.erase(it);
    purge_cache_of(e->dest_prefix);
    const bool last = e->next_hop_list.empty();

    // These three happen on BOTH paths, before the whole-route deletion, which is why
    // withdrawing a route's only next hop through this entry point writes
    // `Total Number of Updates` twice (spec 8.1).
    stat(TableStat::NextHopUpdates, 1);
    stat(TableStat::TotalUpdates, 1);
    stamp_last_update(reason_text("Deleted", proto, prefix, true, false));
    if (last) {
        rte_list_entry_delete(*e, proto);
    } else {
        redistribute(*e, is_direct(e->route_src_proto) ? RedistType::UpdateDirect : RedistType::Update,
                     kRouteProcInvalid);
        if (e->flag(entry_flag::kDefaultNetwork)) default_network_route_update(*e);
    }
    return true;
}

bool CommonRouteTable::route_delete(const Prefix& prefix, RouteProcId proto) {
    if (prefix.len == 0 && prefix.family == Family::Ipv4 && !cfg_.vrf) return default_route_delete(prefix, proto);
    RouteEntry* e = lookup_exact(prefix);
    if (e == nullptr) return false;
    if (e->route_src_proto != proto) return delete_backup(proto, *e);
    rte_list_entry_delete(*e, proto);
    return true;
}

bool CommonRouteTable::delete_backup(RouteProcId proto, RouteEntry& e) {
    const auto it = std::find_if(e.backup_list.begin(), e.backup_list.end(),
                                 [proto](const Backup& b) { return b.route_proto == proto; });
    if (it == e.backup_list.end()) return true;
    e.backup_list.erase(it);
    // A protocol sitting in the backup list of a directly connected entry does get
    // redistributed, so the deletion is announced with the removed protocol set (spec 8.2).
    redistribute(e, is_direct(e.route_src_proto) ? RedistType::UpdateDirect : RedistType::Update, proto);
    return true;
}

void CommonRouteTable::withdraw_entry(RouteEntry& e, RouteProcId proto) {
    const Prefix prefix = e.dest_prefix;
    RouteEntry gone = e;  // copied before the tree drops it
    // A directly connected entry's source object points at the entry itself, which the tree is
    // about to destroy; the redistribution payload must not carry that pointer (spec 13.6).
    if (gone.src_obj == static_cast<const void*>(&e)) gone.src_obj = nullptr;
    tree_erase(prefix);
    if (num_entries_ > 0) --num_entries_;
    // The WITHDRAW is issued while the entry is still intact but already out of the tree, and
    // BEFORE the three statistics and the stamp (spec 8.3).
    redistribute(gone, RedistType::Withdraw, kRouteProcInvalid);
    stat(TableStat::RouteDeletions, 1);
    stat(TableStat::TotalUpdates, 1);
    stat(TableStat::Size, static_cast<double>(num_entries_));
    stamp_last_update(reason_text("Deleted", proto, prefix, true, false));
    resolved_routes_check(gone);
    purge_cache_of(prefix);
}

void CommonRouteTable::finish_promotion(const Prefix& prefix, RouteProcId proto) {
    if (!dev_.fix_failed_promotion) return;
    RouteEntry* e = lookup_exact(prefix);
    // The install procedure either re-added a route -- which wins case 3 against the poisoned
    // distance and repairs the entry -- or it added nothing at all.
    if (e == nullptr || e->admin_distance != kAdminDistanceInfinity) return;
    error(std::format("{}: the promotion of a backup of {} re-installed no route", cfg_.node_name,
                      prefix.to_string()));
    withdraw_entry(*e, proto);
}

void CommonRouteTable::rte_list_entry_delete(RouteEntry& e, RouteProcId proto) {
    // Poison the entry so that a re-add always wins case 3; this is also what stops a withdrawal
    // from looping (spec 7 consequence 3, 8.3).
    e.admin_distance = kAdminDistanceInfinity;
    if (!e.backup_list.empty()) {
        const Backup b = e.backup_list.front();
        e.backup_list.erase(e.backup_list.begin());
        log(LogKind::RouteLostBackupExists,
            std::format("{}: {} lost its route to {}; a backup from {} does exist", cfg_.node_name,
                        proto_name(code_of(proto)), e.dest_prefix.to_string(), proto_name(code_of(b.route_proto))));

        // The table's own record is consulted first: the registry lookup behind `route_info_`
        // walks every process in the network under a network-wide mutex, and phase 3 already
        // installs the records it can resolve locally (spec 8.3.1).
        const RouteInfo* info = nullptr;
        if (const auto it = route_infos_.find(b.route_proto); it != route_infos_.end()) info = &it->second;
        if (info == nullptr && route_info_) info = route_info_(b.route_proto);
        const Prefix prefix = e.dest_prefix;
        if (info == nullptr) {
            error(std::format("{}: no routing-information record for {}; route to {} cannot be reinstalled",
                              cfg_.node_name, proto_name(code_of(b.route_proto)), prefix.to_string()));
            if (dev_.fix_failed_promotion) {
                // Deviation 22.21: the real model leaves a poisoned entry in the tree forever.
                withdraw_entry(e, proto);
                return;
            }
            // The real behaviour: the entry stays, poisoned, with one fewer backup.
            default_network_route_update(e);
            return;
        }
        if (uses_prefix_install_form(code_of(b.route_proto))) {
            if (info->inet_install_proc) (void)info->inet_install_proc(info->table_handle, *this, prefix);
            // Exit two of three: the procedure was called and may have re-added nothing.
            finish_promotion(prefix, proto);
            return;
        }
        // The classful form additionally needs a "fast address" index of the destination
        // network; EIGRP is the only effective exemption from that test (spec 8.3.2).
        std::optional<std::int32_t> fast;
        if (prefix.family == Family::Ipv4 && fast_addr_) fast = fast_addr_(prefix.a4);
        const bool exempt = proto_of(b.route_proto) == RouteProto::Eigrp;
        if (!fast.has_value() && !exempt) {
            if (dev_.fix_failed_promotion) {
                // Exit three of three, and the one the earlier fix missed: the classful promotion
                // never even calls the install procedure, so the entry is left poisoned.
                error(std::format("{}: no fast address for {}; the backup of {} cannot be promoted",
                                  cfg_.node_name, prefix.to_string(), proto_name(code_of(b.route_proto))));
                withdraw_entry(e, proto);
                return;
            }
            default_network_route_update(e);
            return;
        }
        if (info->install_proc) {
            (void)info->install_proc(fast.value_or(-1), info->table_handle, *this, prefix.a4,
                                     prefix.as_v4().mask());
        }
        finish_promotion(prefix, proto);
        return;
    }

    withdraw_entry(e, proto);
}

// ---- in-place update (spec 8.4) ---------------------------------------------------------------

bool CommonRouteTable::entry_update(const Prefix& prefix, const Address& old_next_hop, RouteProcId proto,
                                    const Address& new_next_hop_in, const PortInfo& new_port, double new_metric,
                                    const void* src_obj) {
    Address new_next_hop = new_next_hop_in;
    if (new_next_hop.family == Family::Ipv4 && new_next_hop.a4.is_unspecified()) new_next_hop = Address{};
    if (prefix.len == 0 && prefix.family == Family::Ipv4 && !cfg_.vrf) {
        return default_route_update(prefix, old_next_hop, proto, new_next_hop, new_port, new_metric, src_obj);
    }
    RouteEntry* e = lookup_exact(prefix);
    if (e == nullptr) return false;
    if (e->route_src_proto != proto) {
        // Not a failure: the caller only holds a backup, so refresh that backup's source object.
        for (Backup& b : e->backup_list) {
            if (b.route_proto == proto) {
                b.src_obj = src_obj;
                return true;
            }
        }
        return false;
    }
    e->src_obj = src_obj;  // unconditional
    if (new_next_hop.valid()) {
        // Supplying a valid new next hop first collapses the hop list down to the named old hop.
        const auto keep = std::find_if(e->next_hop_list.begin(), e->next_hop_list.end(),
                                       [&old_next_hop](const NextHop& h) { return h.next_hop == old_next_hop; });
        if (keep == e->next_hop_list.end()) {
            // Deviation 22.22: the real model drops every hop and raises only a recoverable
            // error, leaving an empty entry that still wins longest-prefix match. We leave the
            // entry exactly as it was; the caller already learns of the failure from the result.
            error(std::format("{}: route update for {} names next hop {}, which it does not hold",
                              cfg_.node_name, prefix.to_string(), old_next_hop.to_string()));
            if (dev_.fix_empty_update_hop_list) return false;
            e->next_hop_list.clear();
        } else {
            const NextHop kept = *keep;
            e->next_hop_list.assign(1, kept);
        }
    }
    const auto it = std::find_if(e->next_hop_list.begin(), e->next_hop_list.end(),
                                 [&old_next_hop](const NextHop& h) { return h.next_hop == old_next_hop; });
    if (it == e->next_hop_list.end()) return false;
    const bool changed = !(it->next_hop == new_next_hop && it->port == new_port && it->route_metric == new_metric);
    it->next_hop = new_next_hop;
    it->port = new_port;
    it->route_metric = new_metric;
    if (!changed) return false;
    purge_cache_of(e->dest_prefix);
    stat(TableStat::NextHopUpdates, 1);
    stat(TableStat::TotalUpdates, 1);
    stamp_last_update(reason_text("Updated", proto, prefix, true, false));
    if (e->flag(entry_flag::kDefaultNetwork)) default_network_route_update(*e);
    // The redistribution type is ALWAYS plain UPDATE here, never UPDATE_DIRECT (spec 8.4).
    redistribute(*e, RedistType::Update, kRouteProcInvalid);
    return true;
}

}  // namespace netlab::rtesupport
