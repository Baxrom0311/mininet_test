// Lookup, longest prefix match, multipath selection, the per-destination cache and recursive
// next-hop resolution (spec section 9).
#include <algorithm>
#include <format>

#include "netlab/rtesupport/table.hpp"

namespace netlab::rtesupport {

const RouteEntry* CommonRouteTable::lpm(const Address& dest) const {
    if (!family_active(dest.family)) return nullptr;
    if (dest.family == Family::Ipv4) {
        auto m = t4_.lookup(dest.a4);
        return m ? m->value->get() : nullptr;
    }
    auto m = t6_.lookup(dest.a6);
    return m ? m->value->get() : nullptr;
}

const RouteEntry* CommonRouteTable::tree_lookup(const Address& dest) const {
    const RouteEntry* hit = lpm(dest);
    if (hit != nullptr) return hit;
    // There is no gateway of last resort for IPv6, and the IPv4 0/0 route is not in the tree at
    // all: the default is reached only through this miss branch (spec 9.1).
    return dest.family == Family::Ipv4 ? golr_ : nullptr;
}

std::size_t CommonRouteTable::hop_count(const RouteEntry& e) const {
    const std::size_t n = e.hops().size();
    if (usage_threshold_ < 0) return n;
    return std::min(static_cast<std::size_t>(usage_threshold_), n);
}

const NextHop* CommonRouteTable::hop_get(const RouteEntry& e, std::size_t i) const {
    const auto& hops = e.hops();
    if (i >= hops.size()) return nullptr;
    return &hops[i];
}

double CommonRouteTable::cost_get(const RouteEntry& e, std::size_t i) const {
    const NextHop* h = hop_get(e, i);
    return h != nullptr ? h->route_metric : 0.0;
}

double CommonRouteTable::least_cost(const RouteEntry* e) const {
    if (e == nullptr) return static_cast<double>(kAdminDistanceInfinity);
    double best = static_cast<double>(kAdminDistanceInfinity);
    // The minimum over the whole, UNCAPPED next-hop list (spec 9.3).
    for (const NextHop& h : e->hops()) best = std::min(best, h.route_metric);
    return best;
}

const NextHop* CommonRouteTable::next_hop_pick(const RouteEntry& e, const Uniform& u) const {
    const auto& hops = e.hops();
    const std::size_t n = hop_count(e);
    if (n == 0) return nullptr;
    if (n == 1) return &hops.front();
    // The probability of a hop is (1/metric_i) / sum_j (1/metric_j): inversely proportional to
    // the metric. For equal metrics this is the equal-cost choice; for unequal metrics it is
    // unequal-cost load sharing, and it needs no configuration (spec 9.3).
    auto weight = [this](double metric) {
        if (metric > 0) return 1.0 / metric;
        // Deviation 22.1: a metric of 0 divides by zero in the real model. Connected routes and
        // freshly parsed static routes have metric 0, so we treat a non-positive metric as
        // weight 1 and document it.
        return dev_.metric_zero_as_weight_one ? 1.0 : 0.0;
    };
    double total = 0;
    for (std::size_t i = 0; i < n; ++i) total += weight(hops[i].route_metric);
    if (!(total > 0)) return &hops.front();
    const double x = u ? u(total) : 0.0;
    double acc = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double w = weight(hops[i].route_metric);
        if (acc <= x && x < acc + w) return &hops[i];
        acc += w;
    }
    // The real loop exits through a break, so an x that falls exactly on the accumulated total
    // returns the last eligible hop.
    return &hops[n - 1];
}

LookupResult CommonRouteTable::lookup(const Address& dest, const Uniform& u, const LookupOptions& opt) const {
    LookupResult r;
    // The real model has no "lookup without defaults" variant at all: mode 2 of spec 15.7 is the
    // caller doing an ordinary lookup and then testing whether the answer was a default route. So
    // the cache knows nothing about the flag, and a lookup that carries it must neither read nor
    // write the cache -- otherwise it is answered with the gateway of last resort it has to
    // ignore, and it poisons the ordinary flow's entry.
    const bool cacheable =
        load_type_ == 1 && opt.dest_fast_addr >= 0 && opt.src_fast_addr >= 0 && !opt.ignore_defaults;
    const RouteEntry* best = nullptr;
    const NextHop* hop = nullptr;

    auto pick = [&](const RouteEntry* e) -> const NextHop* { return e != nullptr ? next_hop_pick(*e, u) : nullptr; };
    auto resolve = [&]() -> const RouteEntry* {
        if (opt.ignore_defaults) {
            const RouteEntry* e = lpm(dest);
            return e;
        }
        return tree_lookup(dest);
    };

    if (cacheable) {
        const CacheKey key{opt.src_fast_addr, opt.dest_fast_addr, opt.lookup_index};
        auto it = cache_.find(key);
        if (it != cache_.end()) {
            CacheVal& v = it->second;
            if (last_update_ > v.creation_time) {
                // The cache may be stale: re-resolve and rewrite the entry in place.
                best = resolve();
                if (best == nullptr) {
                    (void)cache_erase(it);
                    return r;
                }
                if (!(best->dest_prefix == v.entry_key)) {
                    const NextHop* h = pick(best);
                    if (h == nullptr) {
                        (void)cache_erase(it);
                        return r;
                    }
                    cache_rekey(key, v.entry_key, best->dest_prefix);
                    v.entry_key = best->dest_prefix;
                    v.hop = h->next_hop;
                    v.port = h->port;
                    v.proto = best->route_src_proto;
                    v.via_default = best == golr_;
                }
            }
            // A cache hit whose creation time is at or after the table's last update is used
            // WITHOUT re-validating, so a per-destination flow keeps its next hop until the
            // table changes (spec 9.2).
            v.creation_time = now();
            r.found = true;
            r.next_hop = v.hop.valid() ? v.hop : dest;
            r.port = v.port;
            r.src_proto = v.proto;
            r.via_default = v.via_default;
            r.entry = lookup_exact(v.entry_key);
            if (r.entry == nullptr && v.via_default) r.entry = golr_;
            r.steps = 1;
            return r;
        }
        best = resolve();
        hop = pick(best);
        if (best == nullptr || hop == nullptr) return r;
        if (cache_.size() >= kCacheLimit) cache_clear();
        CacheVal v;
        v.entry_key = best->dest_prefix;
        v.hop = hop->next_hop;
        v.port = hop->port;
        v.proto = best->route_src_proto;
        v.creation_time = now();
        v.via_default = best == golr_;
        cache_insert(key, v);
    } else {
        best = resolve();
        hop = pick(best);
        if (best == nullptr || hop == nullptr) return r;
    }

    r.found = true;
    r.entry = best;
    r.next_hop = hop->next_hop.valid() ? hop->next_hop : dest;
    r.port = hop->port;
    r.src_proto = best->route_src_proto;
    r.via_default = best == golr_;
    r.steps = 1;
    return r;
}

LookupResult CommonRouteTable::lookup_recursive(const Address& dest, const Uniform& u,
                                                const LookupOptions& opt_in) const {
    LookupOptions opt = opt_in;
    Address target = dest;
    std::vector<Address> seen;
    LookupResult r;
    for (unsigned step = 0; step < kRecursiveLookupLimit; ++step) {
        opt.lookup_index = static_cast<int>(step);
        LookupResult hit = lookup(target, u, opt);
        if (!hit.found) {
            r.steps = step + 1;
            return r;
        }
        // The route entry is part of our result, so the recursion takes the model's
        // "entry was asked for" branch: it stops at an entry whose (capped) next hops are ALL
        // directly connected, so that the caller can load-balance over all of them, and
        // otherwise follows the FIRST hop that is not -- in list order, with no random draw
        // (spec 9.5).
        if (const RouteEntry* e = hit.entry; e != nullptr) {
            const std::size_t n = hop_count(*e);
            if (n == 0) {
                r = hit;
                r.found = false;
                r.steps = step + 1;
                return r;
            }
            if (n > 1) {
                const NextHop* unresolved = nullptr;
                for (std::size_t i = 0; i < n; ++i) {
                    const NextHop* h = hop_get(*e, i);
                    if (h == nullptr) continue;
                    if (!(h->port.is_real() || iface_skips_connectivity_check(h->port.iface))) {
                        unresolved = h;
                        break;
                    }
                }
                if (unresolved == nullptr) {
                    // Every eligible hop is directly connected: return the entry untouched.
                    r = hit;
                    r.steps = step + 1;
                    return r;
                }
                // Only the next-hop address is replaced. The port info stays the one the inner
                // lookup wrote for the hop IT picked, which is what the real model leaves in
                // place -- and which is why the test below can still end the recursion here.
                hit.next_hop = unresolved->next_hop.valid() ? unresolved->next_hop : target;
            }
        }
        r = hit;
        r.steps = step + 1;
        if (hit.port.is_real() || iface_skips_connectivity_check(hit.port.iface)) return r;
        // The next hop is not directly connected: repeat the lookup on it. The loop check is
        // "the same next hop seen twice", and the lookup index keeps the recursion levels apart
        // in the destination cache (spec 9.2, 9.5).
        if (std::find(seen.begin(), seen.end(), hit.next_hop) != seen.end()) {
            log(LogKind::RecursiveLookupLoop,
                std::format("{}: loop while resolving the next hop of {}", cfg_.node_name, dest.to_string()));
            r.found = false;
            r.loop = true;
            return r;
        }
        seen.push_back(hit.next_hop);
        target = hit.next_hop;
    }
    // The same log kind as the loop exit: the real model has one writer for both (spec 20).
    log(LogKind::RecursiveLookupLoop,
        std::format("{}: the next hop of {} could not be resolved in {} steps", cfg_.node_name, dest.to_string(),
                    kRecursiveLookupLimit));
    r.found = false;
    r.loop = true;
    r.steps = kRecursiveLookupLimit;
    return r;
}

}  // namespace netlab::rtesupport
