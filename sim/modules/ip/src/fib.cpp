#include "netlab/ip/fib.hpp"

#include <algorithm>
#include <utility>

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

void Fib::touch() {
    const SimTime t = now();
    if (have_last_update_) stat(FibStat::TimeBetweenUpdates, (t - last_update_).seconds());
    last_update_ = t;
    have_last_update_ = true;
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
            unresolved_.push_back(Unresolved{prefix, hop, proto, admin_distance, source_id, opt});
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
        if (!e.hidden) {
            ++counted_;
            stat(FibStat::RouteAdditions, 1.0);
            stat(FibStat::TotalUpdates, 1.0);
            stat(FibStat::Size, static_cast<double>(counted_));
        }
        touch();
        announce(RedistAction::Add, *tree_.find(prefix));
        res.outcome = AddOutcome::Created;
        res.changed_forwarding = true;
        recheck_unresolved();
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
        recheck_unresolved();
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
    DefaultCandidate c;
    c.prefix = prefix;
    c.proto = proto;
    c.source_id = source_id;
    c.admin_distance = admin_distance;
    c.hop = hop;
    c.is_default_network = !prefix.is_default();
    if (it == defaults_.end()) {
        defaults_.push_back(c);
        stat(FibStat::RouteAdditions, 1.0);
        stat(FibStat::TotalUpdates, 1.0);
        ++counted_;
        stat(FibStat::Size, static_cast<double>(counted_));
    } else {
        *it = c;
        stat(FibStat::TotalUpdates, 1.0);
    }
    touch();
    recompute_gateway();
    res.changed_forwarding = true;
    recheck_unresolved();
    return res;
}

bool Fib::delete_default(const netaddr::Ipv4Prefix& prefix, RouteProto proto, std::int64_t source_id) {
    auto it = std::find_if(defaults_.begin(), defaults_.end(), [&](const DefaultCandidate& c) {
        return c.prefix == prefix && c.proto == proto && c.source_id == source_id;
    });
    if (it == defaults_.end()) return false;
    defaults_.erase(it);
    if (counted_ > 0) --counted_;
    stat(FibStat::RouteDeletions, 1.0);
    stat(FibStat::TotalUpdates, 1.0);
    stat(FibStat::Size, static_cast<double>(counted_));
    touch();
    recompute_gateway();
    return true;
}

void Fib::recompute_gateway() {
    // Resolution: a candidate is usable when its next hop is directly reachable or resolvable
    // through a non-default route (spec 13.5).
    const DefaultCandidate* best = nullptr;
    for (DefaultCandidate& c : defaults_) {
        c.resolved = c.hop.port.is_real() || resolvable_without_default(c.hop.addr);
        if (!c.resolved) continue;
        if (best == nullptr) {
            best = &c;
            continue;
        }
        // (1) lower administrative distance wins.
        if (c.admin_distance != best->admin_distance) {
            if (c.admin_distance < best->admin_distance) best = &c;
            continue;
        }
        // (2)/(3) a default network and a 0/0 route: lower metric, then prefer 0/0.
        if (c.is_default_network != best->is_default_network) {
            if (c.hop.metric != best->hop.metric) {
                if (c.hop.metric < best->hop.metric) best = &c;
            } else if (!c.is_default_network) {
                best = &c;
            }
            continue;
        }
        // (4) two default networks: the numerically lower prefix.
        if (c.is_default_network && c.prefix.network() < best->prefix.network()) best = &c;
        // (5) two equal 0/0 routes are equivalent: keep the first.
    }
    if (best == nullptr) {
        gateway_.reset();
    } else {
        gateway_ = best->hop;
    }
}

void Fib::recheck_unresolved() {
    if (unresolved_.empty()) return;
    std::vector<Unresolved> pending;
    pending.swap(unresolved_);
    for (const Unresolved& un : pending) {
        PortInfo p = un.hop.port;
        if (!p.is_real() && resolve_port_) p = resolve_port_(un.hop.addr);
        bool ok = p.is_real();
        if (!ok) {
            // A static route's next hop must be resolvable by a non-default route (spec 13.4).
            const auto m = tree_.lookup(un.hop.addr);
            if (m) {
                ok = true;
                p = m->value->hops.empty() ? PortInfo{} : m->value->hops.front().port;
                // Flag the resolving route.
                if (RouteEntry* e = tree_.find(m->prefix)) e->resolves_static = true;
            }
        }
        if (!ok) {
            unresolved_.push_back(un);
            continue;
        }
        NextHop h = un.hop;
        h.port = p;
        AddOptions o = un.opt;
        o.indirect_next_hop = true;
        (void)add(un.prefix, h, un.proto, un.admin_distance, un.source_id, o);
    }
}

bool Fib::route_delete(const netaddr::Ipv4Prefix& prefix, RouteProto proto, std::int64_t source_id) {
    if (prefix.is_default()) return delete_default(prefix, proto, source_id);
    RouteEntry* e = tree_.find(prefix);
    if (e == nullptr) {
        // Also drop any pending unresolved static route for this prefix.
        const std::size_t before = unresolved_.size();
        unresolved_.erase(std::remove_if(unresolved_.begin(), unresolved_.end(),
                                         [&](const Unresolved& u) {
                                             return u.prefix == prefix && u.proto == proto &&
                                                    u.source_id == source_id;
                                         }),
                          unresolved_.end());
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
    if (prefix.is_default()) return delete_default(prefix, proto, source_id);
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
    if (!copy.hidden && counted_ > 0) --counted_;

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
    if (!copy.hidden) {
        stat(FibStat::RouteDeletions, 1.0);
        stat(FibStat::TotalUpdates, 1.0);
        stat(FibStat::Size, static_cast<double>(counted_));
    }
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

void Fib::choose_hop(const RouteEntry& e, const Uniform01& u, NextHop& out) const {
    const std::size_t limit = threshold_ < 0
                                  ? e.hops.size()
                                  : std::min(e.hops.size(), static_cast<std::size_t>(threshold_));
    if (limit == 0) return;
    if (limit == 1) {
        out = e.hops.front();
        return;
    }
    // Weight 1/metric; a zero metric counts as 1 so equal-cost hops spread uniformly.
    double total = 0;
    for (std::size_t k = 0; k < limit; ++k) {
        const double m = e.hops[k].metric > 0 ? e.hops[k].metric : 1.0;
        total += 1.0 / m;
    }
    const double draw = (u ? u() : 0.0) * total;
    double acc = 0;
    for (std::size_t k = 0; k < limit; ++k) {
        const double m = e.hops[k].metric > 0 ? e.hops[k].metric : 1.0;
        acc += 1.0 / m;
        if (draw < acc) {
            out = e.hops[k];
            return;
        }
    }
    out = e.hops[limit - 1];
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
            hop = *gateway_;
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
                if (it != hop_cache_.end() && !(it->second.stamp < last_update_)) {
                    const auto found = std::find(e->hops.begin(), e->hops.end(), it->second.hop);
                    if (found != e->hops.end()) {
                        hop = *found;
                        from_cache = true;
                    }
                }
            }
            if (!from_cache) {
                choose_hop(*e, u, hop);
                if (cacheable && step == 0 && e->hops.size() > 1) {
                    hop_cache_[key] = CacheEntry{hop, now()};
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
