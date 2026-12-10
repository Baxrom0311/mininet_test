#include "netlab/ip/fib.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace netlab::ip {

namespace {
// Equal admin distance from the SAME protocol means multipath; from a different protocol the
// loser becomes a backup (spec 13.2, 20.13).
bool same_owner(const RouteEntry& e, RouteProto p, std::int64_t src) {
    return e.proto == p && e.source_id == src;
}
}  // namespace

void Fib::register_install_hook(RouteProto p, std::int64_t source_id, InstallHook h) {
    hooks_[{p, source_id}] = std::move(h);
}

void Fib::register_routing_process(RouteProto p, std::int64_t source_id, process::ProHandle handle,
                                   std::vector<RouteProto> redist_sources) {
    // Sorted and deduplicated, so the stored filter is a pure function of the configuration and
    // not of the order the configuration was read in.
    std::sort(redist_sources.begin(), redist_sources.end());
    redist_sources.erase(std::unique(redist_sources.begin(), redist_sources.end()), redist_sources.end());
    const auto key = std::pair<RouteProto, std::int64_t>{p, source_id};
    for (RoutingProcess& r : procs_) {
        if (std::pair<RouteProto, std::int64_t>{r.proto, r.source_id} == key) {
            r.handle = handle;
            r.redist_sources = std::move(redist_sources);
            return;
        }
    }
    // Inserted at the first position whose key is greater, so the walk order is a pure function
    // of the identities, never of the registration order (spec-ip-routing-core.md 3.4).
    const auto at = std::find_if(procs_.begin(), procs_.end(), [&key](const RoutingProcess& r) {
        return std::pair<RouteProto, std::int64_t>{r.proto, r.source_id} > key;
    });
    procs_.insert(at, RoutingProcess{p, source_id, handle, std::move(redist_sources)});
}

void Fib::unregister_routing_process(RouteProto p, std::int64_t source_id) {
    const auto key = std::pair<RouteProto, std::int64_t>{p, source_id};
    procs_.erase(std::remove_if(procs_.begin(), procs_.end(),
                                [&key](const RoutingProcess& r) {
                                    return std::pair<RouteProto, std::int64_t>{r.proto, r.source_id} == key;
                                }),
                 procs_.end());
}

void Fib::touch() {
    const SimTime t = now();
    if (have_last_update_) stat(FibStat::TimeBetweenUpdates, (t - last_update_).seconds());
    last_update_ = t;
    have_last_update_ = true;
    // Every change invalidates the per-flow hop cache: clearing it here is the same condition
    // the lookup used to test, and it bounds the cache instead of letting stale entries pile up.
    hop_cache_.clear();
}

bool Fib::resolvable_without_default(netaddr::Ipv4Address a) const {
    if (resolve_port_ && resolve_port_(a).is_real()) return true;
    return tree_.lookup(a).has_value();
}

AddResult Fib::add(const netaddr::Ipv4Prefix& prefix, const NextHop& hop, RouteProto proto,
                   std::uint32_t admin_distance, std::int64_t source_id, AddOptions opt) {
    AddResult res;
    if (prefix.network().is_multicast()) return res;

    NextHop h = hop;
    h.insert_time = now();
    // Port-info verification: unless the next hop is explicitly indirect, it must sit on a local
    // network, and the port info is corrected to the interface that contains it (spec 13.2).
    if (!opt.indirect_next_hop && !h.port.is_real() && resolve_port_ && !h.addr.is_unspecified()) {
        const PortInfo p = resolve_port_(h.addr);
        if (p.is_real()) h.port = p;
    }
    if (!opt.indirect_next_hop && !h.port.defined() && !h.addr.is_unspecified()) {
        // Keep it for later: a static route whose next hop is not yet resolvable (spec 13.4).
        if (proto == RouteProto::Static) {
            unresolved_.emplace(hop.addr.value(),
                                Unresolved{prefix, hop, proto, admin_distance, source_id, opt});
        }
        return res;
    }

    if (prefix.is_default()) return add_default(prefix, h, proto, admin_distance, source_id);

    RouteEntry* existing = tree_.find(prefix);
    if (existing == nullptr) {
        RouteEntry e;
        e.prefix = prefix;
        e.proto = proto;
        e.source_id = source_id;
        e.admin_distance = admin_distance;
        e.insert_time = now();
        e.hops.push_back(h);
        e.hidden = proto == RouteProto::Local;
        tree_.insert(prefix, e);
        // The entry count always grows; only the statistic writes are suppressed for a hidden
        // `Local` route (spec 13.8, correction 20.34).
        ++entries_;
        if (!e.hidden) {
            stat(FibStat::RouteAdditions, 1.0);
            stat(FibStat::TotalUpdates, 1.0);
            stat(FibStat::Size, static_cast<double>(entries_));
        }
        touch();
        announce(RedistAction::Add, *tree_.find(prefix));
        res.outcome = AddOutcome::Created;
        res.changed_forwarding = true;
        queue_recheck(prefix);
        return res;
    }

    if (opt.only_if_absent) {
        res.outcome = AddOutcome::Backed;
        return res;
    }

    if (same_owner(*existing, proto, source_id) && existing->admin_distance == admin_distance) {
        auto it = std::find(existing->hops.begin(), existing->hops.end(), h);
        if (it != existing->hops.end()) {
            it->metric = h.metric;
        } else {
            existing->hops.push_back(h);
        }
        stat(FibStat::TotalUpdates, 1.0);
        touch();
        announce(RedistAction::Update, *existing);
        res.outcome = AddOutcome::HopAdded;
        res.changed_forwarding = true;
        return res;
    }

    if (admin_distance < existing->admin_distance) {
        Backup b{existing->proto, existing->admin_distance, existing->source_id};
        RouteEntry e;
        e.prefix = prefix;
        e.proto = proto;
        e.source_id = source_id;
        e.admin_distance = admin_distance;
        e.insert_time = now();
        e.hops.push_back(h);
        e.hidden = proto == RouteProto::Local;
        e.backups = existing->backups;
        e.backups.insert(e.backups.begin(), b);
        e.resolves_default = existing->resolves_default;
        e.resolves_static = existing->resolves_static;
        tree_.insert(prefix, e);
        stat(FibStat::TotalUpdates, 1.0);
        touch();
        announce(RedistAction::Update, *tree_.find(prefix));
        res.outcome = AddOutcome::Replaced;
        res.changed_forwarding = true;
        queue_recheck(prefix);
        return res;
    }

    // Equal (different protocol) or worse: the new route is only a backup.
    Backup b{proto, admin_distance, source_id};
    auto it = std::find_if(existing->backups.begin(), existing->backups.end(),
                           [&](const Backup& x) { return x.proto == proto && x.source_id == source_id; });
    if (it == existing->backups.end()) {
        existing->backups.push_back(b);
        std::stable_sort(existing->backups.begin(), existing->backups.end(), [](const Backup& a, const Backup& x) {
            return a.admin_distance < x.admin_distance;
        });
    } else {
        it->admin_distance = admin_distance;
    }
    if (is_connected_proto(existing->proto)) announce(RedistAction::Update, *existing);
    res.outcome = AddOutcome::Backed;
    return res;
}

AddResult Fib::add_default(const netaddr::Ipv4Prefix& prefix, const NextHop& hop, RouteProto proto,
                           std::uint32_t admin_distance, std::int64_t source_id) {
    AddResult res;
    res.outcome = AddOutcome::DefaultStored;
    auto it = std::find_if(defaults_.begin(), defaults_.end(), [&](const DefaultCandidate& c) {
        return c.prefix == prefix && c.proto == proto && c.source_id == source_id;
    });
    if (it == defaults_.end()) {
        DefaultCandidate c;
        c.prefix = prefix;
        c.proto = proto;
        c.source_id = source_id;
        c.admin_distance = admin_distance;
        c.hops.push_back(hop);
        defaults_.push_back(c);
        stat(FibStat::RouteAdditions, 1.0);
        stat(FibStat::TotalUpdates, 1.0);
        ++entries_;
        stat(FibStat::Size, static_cast<double>(entries_));
    } else {
        // The owner announced another gateway for the same prefix: an equal-cost default route,
        // exactly as a second next hop of any other prefix (multipath, spec 13.2/13.5).
        it->admin_distance = admin_distance;
        auto h = std::find(it->hops.begin(), it->hops.end(), hop);
        if (h != it->hops.end()) {
            h->metric = hop.metric;
        } else {
            it->hops.push_back(hop);
        }
        stat(FibStat::TotalUpdates, 1.0);
    }
    touch();
    recompute_gateway();
    res.changed_forwarding = true;
    queue_recheck(std::nullopt);
    return res;
}

bool Fib::delete_default(const netaddr::Ipv4Prefix& prefix, RouteProto proto, std::int64_t source_id,
                         const netaddr::Ipv4Address* next_hop) {
    auto it = std::find_if(defaults_.begin(), defaults_.end(), [&](const DefaultCandidate& c) {
        return c.prefix == prefix && c.proto == proto && c.source_id == source_id;
    });
    if (it == defaults_.end()) return false;
    if (next_hop != nullptr) {
        auto h = std::find_if(it->hops.begin(), it->hops.end(),
                              [&](const NextHop& x) { return x.addr == *next_hop; });
        if (h == it->hops.end()) return false;
        it->hops.erase(h);
        stat(FibStat::NextHopUpdates, 1.0);
        stat(FibStat::TotalUpdates, 1.0);
        if (!it->hops.empty()) {
            touch();
            recompute_gateway();
            return true;
        }
    }
    defaults_.erase(it);
    if (entries_ > 0) --entries_;
    stat(FibStat::RouteDeletions, 1.0);
    stat(FibStat::TotalUpdates, 1.0);
    stat(FibStat::Size, static_cast<double>(entries_));
    touch();
    recompute_gateway();
    return true;
}

void Fib::recompute_gateway() {
    // Resolution: a candidate is usable when at least one of its next hops is directly reachable
    // or resolvable through a non-default route (spec 13.5).
    const DefaultCandidate* best = nullptr;
    for (DefaultCandidate& c : defaults_) {
        c.resolved = std::any_of(c.hops.begin(), c.hops.end(), [this](const NextHop& h) {
            return h.port.is_real() || resolvable_without_default(h.addr);
        });
        if (!c.resolved) continue;
        if (best == nullptr) {
            best = &c;
            continue;
        }
        // (1) lower administrative distance wins; (5) two equal 0/0 routes are equivalent, so
        // the first one installed keeps the gateway. Rules (2) to (4) of spec 13.5 concern
        // classful "default networks", which this model does not keep (deviation 20.33).
        if (c.admin_distance < best->admin_distance) best = &c;
    }
    gateway_hops_.clear();
    if (best == nullptr) {
        gateway_.reset();
        return;
    }
    for (const NextHop& h : best->hops) {
        if (h.port.is_real() || resolvable_without_default(h.addr)) gateway_hops_.push_back(h);
    }
    if (gateway_hops_.empty()) {
        gateway_.reset();
        return;
    }
    gateway_ = gateway_hops_.front();
}

void Fib::queue_recheck(std::optional<netaddr::Ipv4Prefix> trigger) {
    if (unresolved_.empty() && recheck_queue_.empty()) return;
    recheck_queue_.push_back(trigger);
    if (rechecking_) return;  // the running loop picks it up; the stack does not grow
    run_recheck();
}

void Fib::run_recheck() {
    rechecking_ = true;
    while (!recheck_queue_.empty()) {
        const std::optional<netaddr::Ipv4Prefix> trigger = recheck_queue_.front();
        recheck_queue_.pop_front();
        if (unresolved_.empty()) continue;
        // Only the pending routes whose next hop falls inside the prefix that was just inserted
        // can have become resolvable; nullopt means "re-check everything".
        auto first = unresolved_.begin();
        auto last = unresolved_.end();
        if (trigger.has_value()) {
            first = unresolved_.lower_bound(trigger->network().value());
            last = unresolved_.upper_bound(trigger->broadcast().value());
        }
        std::vector<Unresolved> ready;
        for (auto it = first; it != last;) {
            const Unresolved& un = it->second;
            PortInfo p = un.hop.port;
            if (!p.is_real() && resolve_port_) p = resolve_port_(un.hop.addr);
            bool ok = p.is_real();
            if (!ok) {
                // A static route's next hop must be resolvable by a non-default route (13.4).
                const auto m = tree_.lookup(un.hop.addr);
                if (m) {
                    ok = true;
                    p = m->value->hops.empty() ? PortInfo{} : m->value->hops.front().port;
                    if (RouteEntry* e = tree_.find(m->prefix)) e->resolves_static = true;
                }
            }
            if (!ok) {
                ++it;
                continue;
            }
            Unresolved resolved = un;
            resolved.hop.port = p;
            ready.push_back(resolved);
            it = unresolved_.erase(it);
        }
        for (const Unresolved& un : ready) {
            AddOptions o = un.opt;
            o.indirect_next_hop = true;
            // A nested add() only appends to `recheck_queue_`, so this loop stays flat.
            (void)add(un.prefix, un.hop, un.proto, un.admin_distance, un.source_id, o);
        }
    }
    rechecking_ = false;
}

bool Fib::route_delete(const netaddr::Ipv4Prefix& prefix, RouteProto proto, std::int64_t source_id) {
    if (prefix.is_default()) return delete_default(prefix, proto, source_id, nullptr);
    RouteEntry* e = tree_.find(prefix);
    if (e == nullptr) {
        // Also drop any pending unresolved static route for this prefix.
        const std::size_t before = unresolved_.size();
        for (auto it = unresolved_.begin(); it != unresolved_.end();) {
            const Unresolved& u = it->second;
            if (u.prefix == prefix && u.proto == proto && u.source_id == source_id) {
                it = unresolved_.erase(it);
            } else {
                ++it;
            }
        }
        return unresolved_.size() != before;
    }
    if (!same_owner(*e, proto, source_id)) {
        // A non-owner's withdrawal only removes it from the backup list.
        const std::size_t before = e->backups.size();
        e->backups.erase(std::remove_if(e->backups.begin(), e->backups.end(),
                                        [&](const Backup& b) { return b.proto == proto && b.source_id == source_id; }),
                         e->backups.end());
        return e->backups.size() != before;
    }
    remove_entry(prefix);
    return true;
}

bool Fib::entry_delete(const netaddr::Ipv4Prefix& prefix, netaddr::Ipv4Address next_hop, RouteProto proto,
                       std::int64_t source_id) {
    if (prefix.is_default()) return delete_default(prefix, proto, source_id, &next_hop);
    RouteEntry* e = tree_.find(prefix);
    if (e == nullptr) return false;
    if (!same_owner(*e, proto, source_id)) return true;  // silent success (spec 13.2)
    auto it = std::find_if(e->hops.begin(), e->hops.end(), [&](const NextHop& h) { return h.addr == next_hop; });
    if (it == e->hops.end()) return false;
    e->hops.erase(it);
    stat(FibStat::NextHopUpdates, 1.0);
    stat(FibStat::TotalUpdates, 1.0);
    touch();
    if (!e->hops.empty()) {
        announce(RedistAction::Update, *e);
        return true;
    }
    remove_entry(prefix);
    return true;
}

void Fib::remove_entry(const netaddr::Ipv4Prefix& prefix) {
    RouteEntry* e = tree_.find(prefix);
    if (e == nullptr) return;
    const RouteEntry copy = *e;
    // Poison the distance so a re-add through the hook does not see the dying entry as better.
    std::vector<Backup> backups = copy.backups;
    tree_.erase(prefix);
    if (entries_ > 0) --entries_;

    if (!backups.empty() && !promoting_) {
        const Backup b = backups.front();
        backups.erase(backups.begin());
        auto hook = hooks_.find({b.proto, b.source_id});
        if (hook != hooks_.end() && hook->second) {
            promoting_ = true;
            const bool installed = hook->second(prefix);
            promoting_ = false;
            if (installed) {
                // Carry the remaining backups over to the promoted entry.
                if (RouteEntry* fresh = tree_.find(prefix)) {
                    for (const Backup& rest : backups) fresh->backups.push_back(rest);
                }
                return;
            }
        }
    }
    // A deletion always writes, hidden `Local` routes included (correction 20.34).
    stat(FibStat::RouteDeletions, 1.0);
    stat(FibStat::TotalUpdates, 1.0);
    stat(FibStat::Size, static_cast<double>(entries_));
    touch();
    announce(RedistAction::Withdraw, copy);
    recompute_gateway();
}

const RouteEntry* Fib::match(netaddr::Ipv4Address dest) const {
    auto m = tree_.lookup(dest);
    if (!m) return nullptr;
    return m->value;
}

const RouteEntry* Fib::find(const netaddr::Ipv4Prefix& prefix) const { return tree_.find(prefix); }

bool Fib::ldp_bind_set(const netaddr::Ipv4Prefix& prefix, std::int32_t iface, std::string fec_name) {
    RouteEntry* e = tree_.find(prefix);
    if (e == nullptr) return false;
    for (NextHop& h : e->hops) {
        // `effective_iface` so that marking a hop twice is idempotent and so that the physical
        // interface, not the marker, decides which hop is meant.
        if (h.effective_iface() != iface) continue;
        if (!h.is_ldp_bound()) {
            h.ldp_bound_iface = iface;
            h.port.iface = kIfaceLdpBind;
        }
        h.ldp_fec_name = std::move(fec_name);
        return true;
    }
    return false;
}

bool Fib::ldp_bind_clear(const netaddr::Ipv4Prefix& prefix, std::string_view fec_name) {
    RouteEntry* e = tree_.find(prefix);
    if (e == nullptr) return false;
    bool cleared = false;
    for (NextHop& h : e->hops) {
        if (!h.is_ldp_bound() || h.ldp_fec_name != fec_name) continue;
        h.port.iface = h.ldp_bound_iface;
        h.ldp_bound_iface = kIfaceInvalid;
        h.ldp_fec_name.clear();
        cleared = true;
    }
    return cleared;
}

void Fib::choose_hop(const std::vector<NextHop>& hops, const Uniform01& u, NextHop& out) const {
    const std::size_t limit = threshold_ < 0
                                  ? hops.size()
                                  : std::min(hops.size(), static_cast<std::size_t>(threshold_));
    if (limit == 0) return;
    if (limit == 1) {
        out = hops.front();
        return;
    }
    // Weight 1/metric; a zero metric counts as 1 so equal-cost hops spread uniformly.
    double total = 0;
    for (std::size_t k = 0; k < limit; ++k) {
        const double m = hops[k].metric > 0 ? hops[k].metric : 1.0;
        total += 1.0 / m;
    }
    const double draw = (u ? u() : 0.0) * total;
    double acc = 0;
    for (std::size_t k = 0; k < limit; ++k) {
        const double m = hops[k].metric > 0 ? hops[k].metric : 1.0;
        acc += 1.0 / m;
        if (draw < acc) {
            out = hops[k];
            return;
        }
    }
    out = hops[limit - 1];
}

LookupResult Fib::lookup(netaddr::Ipv4Address dest, const Uniform01& u, bool ignore_defaults,
                         netaddr::Ipv4Address src) const {
    LookupResult r;
    const bool cacheable = load_type_ == 1 && !ignore_defaults;
    const auto key = std::pair<std::uint32_t, std::uint32_t>{src.value(), dest.value()};
    netaddr::Ipv4Address target = dest;
    std::vector<netaddr::Ipv4Address> seen;
    for (std::uint32_t step = 0; step < static_cast<std::uint32_t>(kRecursiveLookupLimit); ++step) {
        const RouteEntry* e = match(target);
        NextHop hop;
        bool used_default = false;
        if (e == nullptr) {
            if (ignore_defaults || !gateway_.has_value()) {
                r.found = false;
                r.steps = step;
                return r;
            }
            choose_hop(gateway_hops_, u, hop);
            used_default = true;
            r.via_default = true;
            r.matched = netaddr::Ipv4Prefix::default_route();
            r.proto = RouteProto::Default;
        } else {
            // Destination-based balancing reuses the hop this flow already took, as long as the
            // table has not changed since.
            bool from_cache = false;
            if (cacheable && step == 0 && e->hops.size() > 1) {
                const auto it = hop_cache_.find(key);
                if (it != hop_cache_.end()) {
                    const auto found = std::find(e->hops.begin(), e->hops.end(), it->second);
                    if (found != e->hops.end()) {
                        hop = *found;
                        from_cache = true;
                    }
                }
            }
            if (!from_cache) {
                choose_hop(e->hops, u, hop);
                if (cacheable && step == 0 && e->hops.size() > 1) {
                    if (hop_cache_.size() >= kHopCacheLimit) hop_cache_.clear();
                    hop_cache_[key] = hop;
                }
            }
            // A Null0 route is a terminal decision, not an unresolved next hop.
            if (hop.addr.is_unspecified() && !hop.port.is_real() && hop.port.iface != kIfaceNull0) {  // NOLINT
                r.found = false;
                r.steps = step + 1;
                return r;
            }
            if (step == 0) {
                r.matched = e->prefix;
                r.proto = e->proto;
            }
        }
        r.steps = step + 1;
        if (hop.port.is_real() || hop.port.iface == kIfaceNull0) {
            r.found = true;
            r.next_hop = hop.addr.is_unspecified() ? target : hop.addr;
            r.port = hop.port;
            if (used_default && e == nullptr && step == 0) r.proto = RouteProto::Default;
            return r;
        }
        // Recursive resolution: resolve the next hop itself.
        if (std::find(seen.begin(), seen.end(), hop.addr) != seen.end()) {
            r.found = false;
            r.loop = true;
            return r;
        }
        seen.push_back(target);
        if (hop.addr == target) {
            r.found = false;
            r.loop = true;
            return r;
        }
        target = hop.addr;
    }
    r.found = false;
    r.loop = true;
    return r;
}

std::vector<RouteEntry> Fib::entries() const {
    std::vector<RouteEntry> out;
    out.reserve(tree_.size());
    for (const auto& e : tree_) out.push_back(e.value);
    return out;
}

}  // namespace netlab::ip
