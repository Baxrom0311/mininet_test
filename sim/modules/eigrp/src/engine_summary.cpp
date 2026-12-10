// Summarisation: the three summary roles, the automatic class boundary, the component lists and
// the discard routes (sim/docs/spec-eigrp.md section 11).
#include <algorithm>
#include <format>

#include "netlab/eigrp/engine.hpp"

namespace netlab::eigrp {

bool AsEngine::best_route_is_external(const Destination& d) const {
    return !d.routes.empty() && d.routes.front().external();
}

// ---- spec 11.2: may this destination be advertised on this interface? --------------------------

bool AsEngine::summary_dest_advertise(const Destination& d, Ipv4Address intf_addr) const {
    if (!manual_summary_ && !auto_summary_enabled()) return true;
    if (d.summary_status == SummaryRole::None) return true;
    if (dest_is_manual_summary(d.summary_status) && d.route_count() == 1) {
        return false;  // a manual summary that summarises nothing is not advertised
    }
    const std::int32_t intf_index = ifaces_.by_address(intf_addr);
    const bool listed =
        std::find(d.out_ifaces.begin(), d.out_ifaces.end(), intf_index) != d.out_ifaces.end();
    if (dest_is_summary(d.summary_status)) {
        // A summary goes out only ON the interfaces in its list.
        return d.route_count() > 0 && listed;
    }
    // A summarised component goes out only on interfaces NOT in its list.
    return !listed;
}

// ---- spec 11.3: which interfaces a summary is advertised on ------------------------------------

void AsEngine::summary_auto_ifaces_list_set(std::size_t summary_index) {
    Destination& sum = topo_.at(summary_index);
    const Ipv4Prefix range = sum.prefix;
    std::vector<std::int32_t> ifaces;
    for (const Destination& d : topo_.dests()) {
        if (d.summary()) continue;
        if (d.routes.empty()) continue;
        const Ipv4Prefix masked{d.prefix.network(), range.length()};
        if (masked.network() == range.network()) continue;  // inside the summary's range
        // Duplicates are appended without a containment test, as the reference appends them.
        ifaces.push_back(d.routes.front().intf_index);
    }
    for (const std::int32_t i : ifaces) sum.out_ifaces.push_back(i);
}

// ---- spec 11.4: the automatic class boundary ---------------------------------------------------

std::vector<Ipv4Prefix> AsEngine::summary_auto_addr_find() const {
    if (topo_.num_destinations() < 2) return {};
    std::vector<Ipv4Prefix> subnets;
    bool other_network_found = false;
    for (const Destination& d : topo_.dests()) {
        if (dest_is_manual_summary(d.summary_status)) continue;  // never auto-summarise one
        // The classful mask of the historical A/B/C boundaries. Classes D and E have no network
        // part, so their length is 32 and such a destination counts as already classful; that
        // resolves spec open item 2 in the only way the length count can read.
        const unsigned class_len = d.prefix.network().classful_prefix_length();
        if (class_len == d.prefix.length()) {
            other_network_found = true;
            continue;
        }
        const Ipv4Prefix sub{d.prefix.network(), class_len};
        if (std::find(subnets.begin(), subnets.end(), sub) == subnets.end()) subnets.push_back(sub);
    }
    if (subnets.size() < 2 && !other_network_found) return {};
    return subnets;
}

void AsEngine::summary_install_discard_route(const Destination& d) {
    // spec 11.5: both kinds of summary go into the FIB as a Null0 discard route with metric 0,
    // the internal protocol id and administrative distance 5.
    FibRequest q;
    q.op = FibOp::Add;
    q.prefix = d.prefix;
    q.next_hop = Ipv4Address{};
    q.out_iface = -1;
    q.metric = 0;
    q.external = false;
    q.admin = kSummaryAdminWeight;
    q.null0 = true;
    host_->fib(q);
}

void AsEngine::auto_summary_init_start() {
    if (!auto_summary_enabled()) return;
    for (const Ipv4Prefix& p : summary_auto_addr_find()) {
        if (topo_.find(p, DestType::Summary).has_value()) continue;
        Destination d;
        d.prefix = p;
        d.summary_status = SummaryRole::AutoAddr;
        d.status = DestStatus::Passive;
        Route r;
        r.cost = kInfiniteMetric;
        r.advertised_cost = kInfiniteMetric;
        r.intf_index = -1;
        d.routes.push_back(r);
        d.fd = kInfiniteMetric;
        d.best_cost = kInfiniteMetric;
        d.successor_count = 1;
        const std::size_t index = topo_.insert_sorted(std::move(d));
        summary_auto_ifaces_list_set(index);
        summary_install_discard_route(topo_.at(index));
    }
}

// ---- spec 11.5: manual summaries ----------------------------------------------------------------

void AsEngine::manual_summary_addr_tables_add() {
    for (std::size_t i = 0; i < rows_.size() && i < ifaces_.num_interfaces(); ++i) {
        const auto index = static_cast<std::int32_t>(i);
        for (const SummaryAddressRow& row : rows_[i].summary_addresses) {
            if (row.as != kInvalidAs && row.as != as_id()) continue;
            manual_summary_ = true;
            if (const auto existing = topo_.find(row.prefix, DestType::Summary)) {
                // A second interface configuring the same summary adds its index to the
                // existing destination's whitelist, at the head.
                Destination& d = topo_.at(*existing);
                d.out_ifaces.insert(d.out_ifaces.begin(), index);
                continue;
            }
            Destination d;
            d.prefix = row.prefix;
            d.summary_status = SummaryRole::ManualAddr;
            d.status = DestStatus::Passive;
            Route r;
            r.cost = kInfiniteMetric;
            r.advertised_cost = kInfiniteMetric;
            r.intf_index = index;
            d.routes.push_back(r);
            d.fd = kInfiniteMetric;
            d.best_cost = kInfiniteMetric;
            d.successor_count = 1;
            d.out_ifaces.push_back(index);
            const std::size_t at = topo_.insert_sorted(std::move(d));
            summary_install_discard_route(topo_.at(at));
        }
    }
}

// ---- spec 11.6: keeping summaries in step with their components ---------------------------------

void AsEngine::summary_ifaces_update(std::size_t summary_index, std::size_t dest_index) {
    // Every interface the summary is advertised on is added to the component's blacklist, so a
    // component is never advertised where its summary is.
    const std::vector<std::int32_t> from = topo_.at(summary_index).out_ifaces;
    Destination& d = topo_.at(dest_index);
    for (const std::int32_t i : from) {
        if (std::find(d.out_ifaces.begin(), d.out_ifaces.end(), i) == d.out_ifaces.end()) {
            d.out_ifaces.push_back(i);
        }
    }
}

bool AsEngine::summary_component_insert(std::size_t summary_index, std::size_t dest_index) {
    Destination& d = topo_.at(dest_index);
    if (!d.summary()) d.summary_status = SummaryRole::SummarizedAddr;
    summary_ifaces_update(summary_index, dest_index);
    if (d.routes.empty()) return false;
    const Route best = d.routes.front();
    const Ipv4Prefix prefix = d.prefix;
    Destination& sum = topo_.at(summary_index);
    bool updated = false;
    if (sum.routes.empty() || sum.routes.front().cost > best.cost) {
        if (sum.routes.empty()) {
            sum.routes.push_back(best);
        } else {
            sum.routes.front() = best;
        }
        sum.summary_best = SummaryComponent{prefix, best.cost, best.intf_index};
        sum.best_cost = best.cost;
        sum.fd = best.cost;
        updated = true;
    }
    sum.components.push_back(SummaryComponent{prefix, best.cost, best.intf_index});
    return updated;
}

bool AsEngine::summary_best_reselect(std::size_t summary_index) {
    // spec 11.6: the summary's own route is the cheapest of its components, scanning the
    // component list in order so that the first minimum wins.
    Destination& sum = topo_.at(summary_index);
    const Ipv4Prefix had = sum.summary_best.prefix;
    const double had_cost = sum.routes.empty() ? kInfiniteMetric : sum.routes.front().cost;
    Route reset;
    reset.cost = kInfiniteMetric;
    reset.advertised_cost = kInfiniteMetric;
    if (sum.routes.empty()) {
        sum.routes.push_back(reset);
    } else {
        sum.routes.front() = reset;
    }
    sum.summary_best = SummaryComponent{};
    sum.best_cost = kInfiniteMetric;
    sum.fd = kInfiniteMetric;
    for (const SummaryComponent& c : sum.components) {
        const auto ci = topo_.find(c.prefix, DestType::Explicit);
        if (!ci.has_value()) continue;
        const Destination& d = topo_.at(*ci);
        if (d.routes.empty()) continue;
        if (d.routes.front().cost >= sum.routes.front().cost) continue;
        sum.routes.front() = d.routes.front();
        sum.summary_best = SummaryComponent{d.prefix, d.routes.front().cost, d.routes.front().intf_index};
        sum.best_cost = d.routes.front().cost;
        sum.fd = d.routes.front().cost;
    }
    return sum.summary_best.prefix != had || sum.routes.front().cost != had_cost;
}

bool AsEngine::summary_component_replace(std::size_t summary_index, std::size_t dest_index,
                                         bool follow_upward) {
    const Destination& d = topo_.at(dest_index);
    if (d.routes.empty()) return false;
    const Route best = d.routes.front();
    const Ipv4Prefix prefix = d.prefix;
    Destination& sum = topo_.at(summary_index);
    // Is this the component the summary's own route was copied from? The reference keeps that
    // identity in the summary route's own address/mask fields and overwrites the address with the
    // mask, so it can never match again (deviation 19.32); we keep the component's prefix.
    const bool was_best = sum.summary_best.prefix == prefix;
    // The component record is refreshed first, so an upward re-selection sees the new cost.
    for (SummaryComponent& c : sum.components) {
        if (c.prefix != prefix) continue;
        if (c.intf_index != best.intf_index) {
            // The component's outgoing interface changed: the summary follows it.
            const auto it = std::find(sum.out_ifaces.begin(), sum.out_ifaces.end(), c.intf_index);
            if (it != sum.out_ifaces.end()) sum.out_ifaces.erase(it);
            sum.out_ifaces.push_back(best.intf_index);
        }
        c.cost = best.cost;
        c.intf_index = best.intf_index;
        break;
    }
    if (!sum.routes.empty() && sum.routes.front().cost > best.cost) {
        sum.routes.front() = best;
        sum.summary_best = SummaryComponent{prefix, best.cost, best.intf_index};
        sum.best_cost = best.cost;
        sum.fd = best.cost;
        return true;
    }
    if (follow_upward && was_best) {
        // 19.36: the component the aggregate advertises got more expensive (or stayed put), so
        // the aggregate's metric has to follow it -- or move to whichever component is now the
        // cheapest. Without this the summary keeps advertising a distance it cannot deliver, and
        // downstream routers compute their feasible distances from it.
        return summary_best_reselect(summary_index);
    }
    return false;
}

AsEngine::Indices AsEngine::summary_dest_update(std::size_t di, bool new_dest, bool follow_upward) {
    Indices out;
    if (!manual_summary_ && !auto_summary_enabled()) return out;
    if (di == 0) return out;  // any summary would sit above this entry
    // The destination's index is resolved once: nothing in the loop body inserts or erases a
    // destination (`summary_component_insert`/`_replace` and `summary_ifaces_update` only touch
    // the `components`, `out_ifaces` and `routes` of entries that already exist), so re-resolving
    // it per iteration made loading a table of n routes cubic.
    const std::optional<std::size_t> dest_index = di;
    for (std::size_t t = di; t-- > 0;) {
        {
            const Destination& sum = topo_.at(t);
            if (!sum.summary()) continue;
            const Destination& dest = topo_.at(*dest_index);
            if (dest_is_auto_summary(sum.summary_status) && best_route_is_external(dest) &&
                sum.route_count() < 2) {
                // An external route is never auto-summarised while no internal route shares the
                // summary (the reference's own rule; spec open item 5).
                continue;
            }
            const Ipv4Prefix masked{dest.prefix.network(), sum.prefix.length()};
            if (masked.network() != sum.prefix.network()) break;  // a different network: stop
        }
        const bool updated = new_dest ? summary_component_insert(t, *dest_index)
                                      : summary_component_replace(t, *dest_index, follow_upward);
        summary_ifaces_update(t, *dest_index);
        if (updated) out.insert(out.begin(), topo_.at(t).id);
    }
    return out;
}

void AsEngine::summary_update(Indices& updated, Indices& deleted) {
    // The wrapper every handler calls: the summaries whose own entry changed are merged into
    // `updated` so they are advertised together with their components (spec 11.6).
    if (!manual_summary_ && !auto_summary_enabled()) return;
    const Indices snapshot = updated;
    for (const DestId id : snapshot) {
        const auto index = topo_.index_of(id);
        if (!index.has_value()) continue;
        if (topo_.at(*index).summary()) continue;
        // This is `eigrp_summary_dest_route_update_entry_updated`, which does re-select the
        // summary's best component upward; the update handler's own call below reaches
        // `eigrp_summary_dest_route_replace`, which in the reference does not (19.36).
        const Indices summaries = summary_dest_update(*index, false, true);
        merge_unique(updated, summaries);
    }
    for (const DestId id : deleted) {
        const auto index = topo_.index_of(id);
        if (!index.has_value()) continue;
        const Ipv4Prefix prefix = topo_.at(*index).prefix;
        for (std::size_t s = 0; s < topo_.num_destinations(); ++s) {
            if (!topo_.at(s).summary()) continue;
            const std::size_t before = topo_.at(s).components.size();
            summary_dest_route_update_dest_deleted(s, prefix);
            if (topo_.at(s).components.size() != before) add_unique(updated, topo_.at(s).id);
        }
    }
}

void AsEngine::summary_dest_route_update_dest_deleted(std::size_t summary_index,
                                                      const Ipv4Prefix& component) {
    Destination& sum = topo_.at(summary_index);
    const auto it = std::find_if(sum.components.begin(), sum.components.end(),
                                 [&](const SummaryComponent& c) { return c.prefix == component; });
    if (it == sum.components.end()) return;
    const bool was_best = sum.summary_best.prefix == component;
    sum.components.erase(it);
    if (!was_best) return;
    (void)summary_best_reselect(summary_index);
}

void AsEngine::summary_init_complete() {
    if (!manual_summary_ && !auto_summary_enabled()) return;
    // The sorted order puts a summary above every entry it summarises, so one forward scan from
    // each summary builds the component lists (spec 11.6).
    for (std::size_t s = 0; s < topo_.num_destinations(); ++s) {
        if (!topo_.at(s).summary()) continue;
        const Ipv4Prefix range = topo_.at(s).prefix;
        for (std::size_t j = s + 1; j < topo_.num_destinations(); ++j) {
            if (topo_.at(j).summary()) break;  // resume at the first intervening summary
            const Ipv4Prefix masked{topo_.at(j).prefix.network(), range.length()};
            if (masked.network() != range.network()) break;
            if (topo_.at(j).summary_status == SummaryRole::SummarizedAddr) {
                // Already a component of this summary from an earlier pass.
                const Destination& sum = topo_.at(s);
                const bool known =
                    std::any_of(sum.components.begin(), sum.components.end(),
                                [&](const SummaryComponent& c) { return c.prefix == topo_.at(j).prefix; });
                if (known) continue;
            }
            (void)summary_component_insert(s, j);
        }
    }
}

}  // namespace netlab::eigrp
