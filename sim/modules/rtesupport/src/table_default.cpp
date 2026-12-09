// Default routes, the gateway of last resort, default networks, the resolved/unresolved lists
// and static routes (spec sections 10 and 11).
#include <algorithm>
#include <format>

#include "netlab/rtesupport/table.hpp"

namespace netlab::rtesupport {

// ---- the two lists ----------------------------------------------------------------------------

RouteEntry* CommonRouteTable::default_route_list_find(const std::vector<RouteEntry*>& list, RouteProcId proto) const {
    for (RouteEntry* e : list) {
        if (e->route_src_proto == proto) return e;
    }
    return nullptr;
}

RouteEntry* CommonRouteTable::default_append(std::vector<RouteEntry*>& list, std::unique_ptr<RouteEntry> cand) {
    RouteEntry* raw = cand.get();
    default_storage_.push_back(std::move(cand));
    list.push_back(raw);
    return raw;
}

RouteEntry* CommonRouteTable::default_route_list_add(std::vector<RouteEntry*>& list,
                                                     std::unique_ptr<RouteEntry> cand) {
    // Spec 10.2: the list-add takes the entry BY REFERENCE. If the list already holds a
    // candidate from the same routeproc id the new one is folded into it as an extra next hop
    // and the caller gets the existing entry back -- which is how a protocol advertising two
    // equal-cost default gateways ends up with one 0/0 entry carrying two next hops.
    if (RouteEntry* existing = default_route_list_find(list, cand->route_src_proto); existing != nullptr) {
        for (const NextHop& h : cand->next_hop_list) existing->next_hop_list.push_back(h);
        return existing;
    }
    RouteEntry* raw = cand.get();
    default_storage_.push_back(std::move(cand));
    list.push_back(raw);
    return raw;
}

void CommonRouteTable::drop_default_candidate(RouteEntry* cand) {
    auto drop = [cand](std::vector<RouteEntry*>& v) {
        v.erase(std::remove(v.begin(), v.end(), cand), v.end());
    };
    drop(resolved_defaults_);
    drop(unresolved_defaults_);
    if (golr_ == cand) golr_ = nullptr;
    if (bdr_ == cand) bdr_ = nullptr;
    for (auto it = default_storage_.begin(); it != default_storage_.end(); ++it) {
        if (it->get() == cand) {
            default_storage_.erase(it);
            return;
        }
    }
}

bool CommonRouteTable::resolvable_without_default(const Address& a) const {
    if (!a.valid()) return false;
    const RouteEntry* hit = lpm(a);
    if (hit == nullptr) return false;
    // The real guard is exactly "the lookup failed, or the entry it found has mask length 0" --
    // a pure prefix-length test. The CANDIDATE_DEFAULT flag must NOT take part in it: that flag
    // sits on ordinary TREE entries that happen to resolve a default network (10.4 point 3), and
    // such an entry is a perfectly good resolver for anything else. VERIFIED against the real
    // guard and its `is default` macro.
    return !hit->dest_prefix.is_default();
}

// ---- adding a default candidate (spec 10.2) ---------------------------------------------------

AddResult CommonRouteTable::default_route_add(const AddRequest& req) {
    auto cand = std::make_unique<RouteEntry>();
    // Always literally 0.0.0.0/0, whatever address the caller passed: the add path reaches this
    // function on a mask length of 0 alone, so a protocol installing e.g. 10.0.0.0 with mask
    // length 0 still produces a 0.0.0.0/0 candidate. Only the default-NETWORK path keeps the
    // network address (spec 10.2 against 10.4 point 1).
    cand->dest_prefix = Prefix::v4_raw(netaddr::Ipv4Address{}, 0);
    cand->route_src_proto = req.proto;
    cand->admin_distance = req.admin_distance;
    cand->route_insert_time = now();
    cand->src_obj = req.src_obj;
    cand->set_flag(entry_flag::kCandidateDefault);
    next_hop_append(*cand, req.next_hop, req.metric, req.port, cand->route_insert_time);

    const bool null0 = req.port.iface == kIfaceNull0;
    if (!null0 && req.next_hop.valid() && !resolvable_without_default(req.next_hop)) {
        (void)default_route_list_add(unresolved_defaults_, std::move(cand));
        return {AddOutcome::DefaultStored, true};  // not usable yet
    }
    if (req.next_hop.valid()) {
        if (const RouteEntry* resolver = lpm(req.next_hop); resolver != nullptr) {
            const_cast<RouteEntry*>(resolver)->set_flag(entry_flag::kDefault);
        }
    }
    RouteEntry* entry = default_route_list_add(resolved_defaults_, std::move(cand));
    RouteEntry* old_bdr = bdr_;
    gateway_of_last_resort_update();
    // Spec 10.2: a default route never writes `Number of Route Additions` nor `Size`, because it
    // never enters the tree and never increments the entry counter.
    stat(TableStat::TotalUpdates, 1);
    // The three default-route reason sites do NOT substitute `Local` for `Direct` (spec 19.1).
    stamp_last_update(reason_text("Updated", req.proto, entry->dest_prefix, false, false));
    if (old_bdr == nullptr) {
        redistribute(*entry, RedistType::Add, kRouteProcInvalid);
    } else if (entry == old_bdr) {
        redistribute(*entry, RedistType::Update, kRouteProcInvalid);
    } else if (entry == bdr_) {
        redistribute(*entry, RedistType::Update, old_bdr->route_src_proto);
    }
    return {AddOutcome::DefaultStored, true};
}

bool CommonRouteTable::default_route_delete(const Prefix& prefix, RouteProcId proto) {
    RouteEntry* cand = default_route_list_find(resolved_defaults_, proto);
    bool was_resolved = cand != nullptr;
    if (cand == nullptr) cand = default_route_list_find(unresolved_defaults_, proto);
    if (cand == nullptr) return false;
    const Prefix key = cand->dest_prefix;
    drop_default_candidate(cand);
    if (was_resolved) gateway_of_last_resort_update();
    stat(TableStat::TotalUpdates, 1);
    stamp_last_update(reason_text("Updated", proto, key, false, false));
    (void)prefix;
    return true;
}

bool CommonRouteTable::default_route_next_hop_delete(const Prefix& prefix, const Address& next_hop,
                                                     RouteProcId proto) {
    RouteEntry* cand = default_route_list_find(resolved_defaults_, proto);
    bool was_resolved = cand != nullptr;
    if (cand == nullptr) cand = default_route_list_find(unresolved_defaults_, proto);
    if (cand == nullptr) return false;
    const auto it = std::find_if(cand->next_hop_list.begin(), cand->next_hop_list.end(),
                                 [&next_hop](const NextHop& h) { return h.next_hop == next_hop; });
    if (it == cand->next_hop_list.end()) return false;
    cand->next_hop_list.erase(it);
    const Prefix key = cand->dest_prefix;
    if (cand->next_hop_list.empty()) {
        drop_default_candidate(cand);
        if (was_resolved) gateway_of_last_resort_update();
    }
    stat(TableStat::TotalUpdates, 1);
    stamp_last_update(reason_text("Updated", proto, key, false, false));
    (void)prefix;
    return true;
}

bool CommonRouteTable::default_route_update(const Prefix& prefix, const Address& old_hop, RouteProcId proto,
                                            const Address& new_hop, const PortInfo& new_port, double new_metric,
                                            const void* src_obj) {
    RouteEntry* cand = default_route_list_find(resolved_defaults_, proto);
    if (cand == nullptr) cand = default_route_list_find(unresolved_defaults_, proto);
    if (cand == nullptr) return false;
    const auto it = std::find_if(cand->next_hop_list.begin(), cand->next_hop_list.end(),
                                 [&old_hop](const NextHop& h) { return h.next_hop == old_hop; });
    if (it == cand->next_hop_list.end()) return false;
    it->next_hop = new_hop;
    it->port = new_port;
    it->route_metric = new_metric;
    cand->src_obj = src_obj;
    gateway_of_last_resort_update();
    stat(TableStat::NextHopUpdates, 1);
    stat(TableStat::TotalUpdates, 1);
    // The in-place update of a default candidate DOES substitute `Local` (spec 19.1).
    stamp_last_update(reason_text("Updated", proto, cand->dest_prefix, true, false));
    (void)prefix;
    return true;
}

// ---- choosing the gateway of last resort (spec 10.3) ------------------------------------------

int CommonRouteTable::compare_defaults(const RouteEntry& a, const RouteEntry& b) const {
    if (a.admin_distance != b.admin_distance) return a.admin_distance < b.admin_distance ? 1 : -1;
    const bool a_net = a.is_default_network();
    const bool b_net = b.is_default_network();
    if (a_net != b_net) {
        const double ca = least_cost(&a);
        const double cb = least_cost(&b);
        if (ca != cb) return ca < cb ? 1 : -1;
        // Equal least cost: prefer the default-network route.
        return a_net ? 1 : -1;
    }
    if (a_net && b_net) {
        if (a.dest_prefix.a4 != b.dest_prefix.a4) return a.dest_prefix.a4 < b.dest_prefix.a4 ? 1 : -1;
        return 0;
    }
    // Both true 0/0 routes at equal distance: either will do, so the first in list order keeps
    // the post (the update loop only replaces on a strict 1).
    return 0;
}

void CommonRouteTable::gateway_of_last_resort_update() {
    RouteEntry* old = golr_;
    bdr_ = nullptr;
    golr_ = nullptr;
    for (RouteEntry* cand : resolved_defaults_) {
        if (golr_ == nullptr || compare_defaults(*cand, *golr_) == 1) golr_ = cand;
        if (!cand->is_default_network()) {
            if (bdr_ == nullptr || compare_defaults(*cand, *bdr_) == 1) bdr_ = cand;
        }
    }
    if (golr_ != old) {
        stamp_last_update({});  // a stamp with no reason, which still samples the time between
        // Only the flows that were resolved through the OLD gateway are invalidated, and only
        // when it was a true 0/0 route -- not the whole cache: a cache entry resolved through the
        // gateway carries the gateway candidate's own prefix as its key (spec 10.3).
        if (old != nullptr && !old->is_default_network()) purge_cache_of(old->dest_prefix);
    }
}

// ---- default networks (spec 10.4) -------------------------------------------------------------

void CommonRouteTable::new_default_route_handle(RouteEntry& cand) {
    // The gateway choice is updated incrementally: a full re-scan runs only when the candidate
    // beats the current gateway (spec 10.4 point 4).
    if (golr_ == nullptr) {
        golr_ = &cand;
        stamp_last_update({});
        if (cand.dest_prefix.a4.is_unspecified() && !cand.is_default_network()) bdr_ = &cand;
        return;
    }
    if (compare_defaults(cand, *golr_) == 1) {
        gateway_of_last_resort_update();
        return;
    }
    if (!cand.is_default_network() && (bdr_ == nullptr || compare_defaults(cand, *bdr_) == 1)) bdr_ = &cand;
}

bool CommonRouteTable::default_network_add(netaddr::Ipv4Address network) {
    if (!have4_) return false;
    auto cand = std::make_unique<RouteEntry>();
    // The candidate's key keeps the NETWORK address but a ZERO mask: because its mask length is
    // 0 it answers "is a default" like a real 0/0 route, and because its address is the network
    // it can be told apart from one (spec 10.4 point 1).
    cand->dest_prefix = Prefix::v4_raw(network, 0);
    cand->route_src_proto = routeproc_id(RouteProto::Default);
    cand->admin_distance = kAdminDistanceInfinity;
    cand->route_insert_time = now();
    cand->set_flag(entry_flag::kCandidateDefault);
    // Its next-hop list will be the resolver's, shared by pointer rather than copied.
    cand->next_hop_list.clear();

    const Address net = Address::v4(network);
    if (!resolvable_without_default(net)) {
        (void)default_append(unresolved_defaults_, std::move(cand));
        return true;
    }
    if (is_classful_network(network)) {
        RouteEntry* resolver = lookup_exact(Prefix::v4(classful_network(network)));
        if (resolver != nullptr) {
            // A default-network candidate is appended plainly: unlike a 0/0 candidate it is not
            // folded into an existing candidate of the same routeproc id, because every default
            // network is owned by the one pseudo-protocol `Default` and rule 4 of the comparison
            // tells two of them apart by their address (spec 10.4).
            RouteEntry* raw = default_append(resolved_defaults_, std::move(cand));
            // It is the RESOLVER that gets the two flags, not the candidate.
            resolver->set_flag(entry_flag::kDefaultNetwork);
            resolver->set_flag(entry_flag::kCandidateDefault);
            raw->admin_distance = resolver->admin_distance;
            raw->hop_share = resolver;
            new_default_route_handle(*raw);
            return true;
        }
        (void)default_append(unresolved_defaults_, std::move(cand));
        return true;
    }
    // A non-classful default network is never resolved immediately, and if the node has no route
    // to its natural network the table installs a static route to that natural network via the
    // configured address at administrative distance 1 (spec 10.4 point 5).
    (void)default_append(unresolved_defaults_, std::move(cand));
    const netaddr::Ipv4Prefix major = classful_network(network);
    if (lookup_exact(Prefix::v4(major)) == nullptr && static_table_ != nullptr) {
        PortInfo port = ifaces_.local_network_lookup ? ifaces_.local_network_lookup(net) : PortInfo{};
        (void)static_route_add(Prefix::v4(major), net, port, 1);
    }
    return true;
}

void CommonRouteTable::default_network_route_update(const RouteEntry& resolver) {
    for (RouteEntry* cand : resolved_defaults_) {
        if (!cand->is_default_network()) continue;
        if (cand->dest_prefix.a4 != resolver.dest_prefix.a4 && !resolver.dest_prefix.contains(cand->dest_prefix.a4)) {
            continue;
        }
        // The metric needs no copy: the candidate shares the resolver's next-hop list.
        cand->admin_distance = resolver.admin_distance;
    }
    gateway_of_last_resort_update();
}

// ---- re-checking the unresolved lists (spec 10.5) ---------------------------------------------

void CommonRouteTable::unresolved_routes_check(Family f, const RouteEntry& fresh) {
    (void)fresh;
    // Both checks short-circuit on a VRF table (spec 10.5).
    if (cfg_.vrf) return;
    recheck_queue_.push_back(f);
    if (rechecking_) return;
    rechecking_ = true;
    while (!recheck_queue_.empty()) {
        const Family g = recheck_queue_.front();
        recheck_queue_.pop_front();
        run_recheck(g);
    }
    rechecking_ = false;
}

void CommonRouteTable::run_recheck(Family f) {
    // Unresolved static routes: can the next hop now be resolved by a non-default route?
    if (static_table_ != nullptr) {
        auto& pending = static_table_->unresolved(f);
        for (std::size_t i = 0; i < pending.size();) {
            StaticEntry* row = pending[i];
            if (resolvable_without_default(row->next_hop)) {
                pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(i));
                install_static_row(*row);
                continue;
            }
            ++i;
        }
    }
    // Unresolved default routes (IPv4 only, and only when the list is not empty).
    if (f != Family::Ipv4 || unresolved_defaults_.empty()) return;
    std::vector<RouteEntry*> promote;
    for (RouteEntry* cand : unresolved_defaults_) {
        if (cand->is_default_network()) {
            const netaddr::Ipv4Address network = cand->dest_prefix.a4;
            if (!resolvable_without_default(Address::v4(network))) continue;
            if (!is_classful_network(network)) continue;
            if (lookup_exact(Prefix::v4(classful_network(network))) == nullptr) continue;
            promote.push_back(cand);
            continue;
        }
        const NextHop* h = cand->next_hop_list.empty() ? nullptr : &cand->next_hop_list.front();
        if (h == nullptr) continue;
        if (!h->next_hop.valid() || resolvable_without_default(h->next_hop)) promote.push_back(cand);
    }
    for (RouteEntry* cand : promote) {
        unresolved_defaults_.erase(std::remove(unresolved_defaults_.begin(), unresolved_defaults_.end(), cand),
                                   unresolved_defaults_.end());
        resolved_defaults_.push_back(cand);
        if (cand->is_default_network()) {
            RouteEntry* resolver = lookup_exact(Prefix::v4(classful_network(cand->dest_prefix.a4)));
            if (resolver != nullptr) {
                resolver->set_flag(entry_flag::kDefaultNetwork);
                resolver->set_flag(entry_flag::kCandidateDefault);
                resolver->set_flag(entry_flag::kDefault);
                cand->admin_distance = resolver->admin_distance;
                cand->hop_share = resolver;
                cand->src_obj = resolver;
            }
        } else if (!cand->next_hop_list.empty()) {
            if (RouteEntry* resolver = const_cast<RouteEntry*>(lpm(cand->next_hop_list.front().next_hop));
                resolver != nullptr) {
                resolver->set_flag(entry_flag::kDefault);
            }
        }
        gateway_of_last_resort_update();
    }
}

void CommonRouteTable::detach_shared_hops(const RouteEntry& going) {
    // A default-network candidate whose resolver is leaving the tree becomes unresolved again. It
    // keeps no copy of the hops it is losing: its own next-hop list is empty, which is what makes
    // an unresolved candidate unusable for forwarding.
    for (std::size_t i = 0; i < resolved_defaults_.size();) {
        RouteEntry* cand = resolved_defaults_[i];
        if (cand->hop_share != &going) {
            ++i;
            continue;
        }
        resolved_defaults_.erase(resolved_defaults_.begin() + static_cast<std::ptrdiff_t>(i));
        cand->hop_share = nullptr;
        cand->admin_distance = kAdminDistanceInfinity;
        unresolved_defaults_.push_back(cand);
        // The gateway is NOT recomputed here: `resolved_routes_check`, which runs at the point of
        // the withdrawal where the real model recomputes it, does that and writes the stamp.
        defaults_dirty_ = true;
    }
    // Belt and braces: a candidate that is on neither list must not keep the pointer either.
    for (auto& owned : default_storage_) {
        if (owned->hop_share == &going) owned->hop_share = nullptr;
    }
}

void CommonRouteTable::resolved_routes_check(const RouteEntry& going) {
    if (cfg_.vrf) {
        defaults_dirty_ = false;
        return;
    }
    if (going.flag(entry_flag::kStatic) && static_table_ != nullptr) {
        // Only the removed entry's own address family is scanned, and only the rows whose next hop
        // fell under the removed prefix are candidates (spec 10.5).
        const Family f = going.dest_prefix.family;
        auto& resolved = static_table_->resolved(f);
        std::vector<StaticEntry*> demote;
        for (std::size_t i = 0; i < resolved.size();) {
            StaticEntry* row = resolved[i];
            if (!going.dest_prefix.contains_address(row->next_hop)) {
                ++i;
                continue;
            }
            // A row whose next hop is Null0 or undefined was never resolved through a route, so
            // neither branch applies to it.
            if (!row->next_hop.valid()) {
                ++i;
                continue;
            }
            const RouteEntry* alt = lpm(row->next_hop);
            if (alt == nullptr || alt->dest_prefix.is_default()) {
                // The rows are collected first: withdrawing their FIB entries re-enters this
                // function, and it must see a consistent list.
                resolved.erase(resolved.begin() + static_cast<std::ptrdiff_t>(i));
                demote.push_back(row);
                continue;
            }
            // Another route resolves the next hop: it inherits the STATIC flag, so that its own
            // later withdrawal re-runs this check for the row.
            const_cast<RouteEntry*>(alt)->set_flag(entry_flag::kStatic);
            ++i;
        }
        for (StaticEntry* row : demote) {
            static_table_->unresolved(f).push_back(row);
            // The row's FIB entry is withdrawn through the one-next-hop entry point of spec 8.1,
            // so the recovery path re-creates it instead of appending a duplicate next hop to it.
            (void)entry_delete(row->dest_prefix, row->next_hop, routeproc_id(RouteProto::Static));
        }
    }
    if (going.flag(entry_flag::kDefault) || going.flag(entry_flag::kDefaultNetwork)) {
        std::vector<RouteEntry*> demote;
        for (RouteEntry* cand : resolved_defaults_) {
            if (cand->is_default_network()) {
                // `detach_shared_hops` has already demoted a candidate whose resolver left the
                // tree, so a candidate still on the resolved list either kept its resolver or
                // never had one; the latter is unusable and demoted here.
                if (cand->hop_share == nullptr ||
                    !resolvable_without_default(Address::v4(cand->dest_prefix.a4))) {
                    demote.push_back(cand);
                }
                continue;
            }
            if (cand->next_hop_list.empty()) continue;
            const Address& h = cand->next_hop_list.front().next_hop;
            if (h.valid() && !resolvable_without_default(h)) demote.push_back(cand);
        }
        for (RouteEntry* cand : demote) {
            resolved_defaults_.erase(std::remove(resolved_defaults_.begin(), resolved_defaults_.end(), cand),
                                     resolved_defaults_.end());
            cand->hop_share = nullptr;
            unresolved_defaults_.push_back(cand);
        }
        if (!demote.empty() || defaults_dirty_) {
            defaults_dirty_ = false;
            gateway_of_last_resort_update();
        }
    }
    // A candidate demoted by `detach_shared_hops` has to be accounted for even when the entry
    // that left the tree carried neither flag.
    if (defaults_dirty_) {
        defaults_dirty_ = false;
        gateway_of_last_resort_update();
    }
}

// ---- static routes (spec 11.3) ----------------------------------------------------------------

StaticEntry* StaticRouteTable::add_row(StaticEntry e) {
    rows_.push_back(e);
    return &rows_.back();
}

RouteInfo StaticRouteTable::make_route_info() {
    RouteInfo info;
    info.table_handle = this;
    info.inet_install_proc = &StaticRouteTable::install;
    // The real creator initialises the table handle and the classful procedure but not the
    // prefix one; the allocation is zero filled, so the field is nil rather than garbage. We
    // initialise both explicitly (spec 11.4).
    info.install_proc = [](std::int32_t, void* handle, CommonRouteTable& table, netaddr::Ipv4Address dest,
                           netaddr::Ipv4Address mask) {
        auto len = netaddr::Ipv4Prefix::mask_length(mask);
        if (!len) return false;
        return StaticRouteTable::install(handle, table, Prefix::v4(netaddr::Ipv4Prefix{dest, *len}));
    };
    return info;
}

bool StaticRouteTable::install(void* table_handle, CommonRouteTable& table, const Prefix& prefix) {
    auto* self = static_cast<StaticRouteTable*>(table_handle);
    if (self == nullptr) return false;
    // The loop does not stop at the first hit, so two configured rows with the same prefix are
    // both re-installed -- and both read metric 1 afterwards (spec 11.4).
    for (StaticEntry* row : self->resolved(prefix.family)) {
        if (!(row->dest_prefix == prefix.masked())) continue;
        AddRequest req;
        req.src_obj = row;
        req.prefix = row->dest_prefix;
        req.next_hop = row->next_hop;
        req.metric = 1;
        req.proto = routeproc_id(RouteProto::Static);
        req.admin_distance = row->admin_weight;
        (void)table.add(req);
    }
    return true;
}

void CommonRouteTable::install_static_row(StaticEntry& row) {
    static_table_->resolved(row.dest_prefix.family).push_back(&row);
    AddRequest req;
    req.src_obj = &row;
    req.prefix = row.dest_prefix;
    req.next_hop = row.next_hop;
    req.port = ifaces_.local_network_lookup ? ifaces_.local_network_lookup(row.next_hop) : PortInfo{};
    req.metric = 0;
    req.proto = routeproc_id(RouteProto::Static);
    req.admin_distance = row.admin_weight;
    (void)add(req);
    // The resolver's STATIC flag is set AFTER the add returns, so anything the add triggers runs
    // before the flag exists (spec 11.3).
    if (RouteEntry* resolver = const_cast<RouteEntry*>(lpm(row.next_hop)); resolver != nullptr) {
        resolver->set_flag(entry_flag::kStatic);
    }
}

bool CommonRouteTable::static_route_add(const Prefix& prefix, const Address& next_hop, const PortInfo& port,
                                        std::int64_t admin_distance) {
    if (static_table_ == nullptr) return false;
    StaticEntry e;
    e.dest_prefix = prefix.masked();
    e.next_hop = next_hop;
    e.admin_weight = admin_distance;
    StaticEntry* row = static_table_->add_row(e);

    if (prefix.len == 0 && prefix.family == Family::Ipv4) {
        // Straight to the default handler; the row is put on NEITHER list, so it can never be
        // re-installed through the install procedure (spec 11.3).
        AddRequest req;
        req.src_obj = row;
        req.prefix = prefix;
        req.next_hop = next_hop;
        req.port = port;
        req.metric = 0;
        req.proto = routeproc_id(RouteProto::Static);
        req.admin_distance = admin_distance;
        (void)add(req);
        return true;
    }

    const bool skip_resolution = port.iface == kIfaceNull0 || !next_hop.valid() ||
                                 (ifaces_.unnumbered && port.iface >= 0 && ifaces_.unnumbered(port.iface));
    bool flag_route = true;
    if (skip_resolution) {
        flag_route = false;
    } else if (!resolvable_without_default(next_hop)) {
        static_table_->unresolved(prefix.family).push_back(row);
        return true;
    }

    static_table_->resolved(prefix.family).push_back(row);
    AddRequest req;
    req.src_obj = row;
    req.prefix = prefix;
    req.next_hop = next_hop;
    req.port = port;
    req.metric = 0;
    req.proto = routeproc_id(RouteProto::Static);
    req.admin_distance = admin_distance;
    (void)add(req);
    if (flag_route) {
        if (RouteEntry* resolver = const_cast<RouteEntry*>(lpm(next_hop)); resolver != nullptr) {
            resolver->set_flag(entry_flag::kStatic);
        }
    }
    return true;
}

}  // namespace netlab::rtesupport
