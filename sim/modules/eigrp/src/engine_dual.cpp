// DUAL: the topology table, the feasibility condition, the successor set, the active/passive
// machine, queries and replies (sim/docs/spec-eigrp.md sections 8 and 9).
#include <algorithm>
#include <format>

#include "netlab/eigrp/engine.hpp"

namespace netlab::eigrp {

namespace {

// Where a reply or a second route belongs in the cost-ordered list, never before index 1 (route 0
// is the successor while passive and the stale pre-DUAL route while active).
std::size_t cost_insert_position(const std::vector<Route>& routes, double cost) {
    for (std::size_t i = 1; i < routes.size(); ++i) {
        if (cost <= routes[i].cost) return i;
    }
    return routes.size();
}

}  // namespace

bool AsEngine::feasible(double advertised_cost, double fd, bool pruning) const {
    // spec 8.2 / 19.3. Acceptance rejects when RD >= FD; the reference's two pruning sites drop
    // only when RD > FD, so a reported distance exactly equal to the new FD survives there. The
    // default is the RFC's strict condition everywhere.
    if (dev_.opnet_tie_feasibility && pruning) return advertised_cost <= fd;
    return advertised_cost < fd;
}

Route AsEngine::route_from_tlv(const RouteTlv& tlv, std::int32_t intf_index) const {
    Route r;
    r.successor_addr = tlv.next_hop;
    r.advertised_cost = tlv.cost;
    r.intf_index = intf_index;
    r.hopcount = tlv.hopcount + 1;
    r.m = route_fields_fill(tlv.m, curr_);
    r.cost = metric_compute(r.m);
    r.connected = false;
    r.ext = tlv.ext;
    return r;
}

// ---- spec 8.4: a destination we have never heard of -------------------------------------------

AsEngine::Indices AsEngine::new_destination_from_tlv_add(const RouteTlv& tlv, std::int32_t intf_index,
                                                         std::size_t* index_out) {
    Route r = route_from_tlv(tlv, intf_index);
    Destination d;
    d.prefix = tlv.prefix();
    d.summary_status = SummaryRole::None;
    d.status = DestStatus::Passive;
    d.successor_count = 1;
    d.fd = r.cost;
    d.best_cost = r.cost;
    d.routes.push_back(r);
    const std::size_t index = topo_.insert_sorted(std::move(d));
    if (index_out != nullptr) *index_out = index;
    Indices summaries = summary_dest_update(index, true, false);
    // `summary_dest_update` cannot insert or erase a destination, so `index` still addresses the
    // entry just inserted; re-deriving it from its id cost an O(n) scan per new destination.
    const Destination& inserted = topo_.at(index);
    if (!inserted.routes.empty()) fib_add(inserted, inserted.routes.front());
    return summaries;
}

// ---- spec 8.5: a second route to a destination we already know --------------------------------

bool AsEngine::new_route_from_tlv_add(std::size_t di, const RouteTlv& tlv, std::int32_t intf_index) {
    {
        const Destination& probe = topo_.at(di);
        if (!feasible(tlv.cost, probe.fd, false)) return false;  // infeasible: not even stored
    }
    const Route r = route_from_tlv(tlv, intf_index);
    Destination& d = topo_.at(di);
    if (r.cost < d.best_cost) {
        const double old_best = d.best_cost;
        fib_add(d, r);  // an Add, whether or not the old best was infinite
        if (cfg_.traffic_share == TrafficShare::Minimum && old_best < kInfiniteMetric) {
            for (int i = 0; i < d.successor_count && static_cast<std::size_t>(i) < d.routes.size(); ++i) {
                if (d.routes[static_cast<std::size_t>(i)].cost != old_best) break;
                fib_delete(d, d.routes[static_cast<std::size_t>(i)]);
            }
        }
        d.best_cost = r.cost;
        int old_successor_count = d.successor_count + 1;
        d.successor_count = 1;
        d.routes.insert(d.routes.begin(), r);
        if (d.best_cost < d.fd) d.fd = d.best_cost;
        // Re-apply the feasibility condition against the new FD and recount the successors.
        for (std::size_t i = 1; i < d.routes.size();) {
            if (!feasible(d.routes[i].advertised_cost, d.fd, true)) {
                if (static_cast<int>(i) < old_successor_count) {
                    --old_successor_count;
                    if (cfg_.traffic_share == TrafficShare::Balanced) fib_delete(d, d.routes[i]);
                }
                d.routes.erase(d.routes.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                if (d.routes[i].cost <= d.best_cost * cfg_.variance) ++d.successor_count;
                ++i;
            }
        }
        // Trim what the route table held beyond the new successor set.
        for (int i = d.successor_count; i < old_successor_count && static_cast<std::size_t>(i) < d.routes.size();
             ++i) {
            if (cfg_.traffic_share == TrafficShare::Balanced) {
                fib_delete(d, d.routes[static_cast<std::size_t>(i)]);
            }
        }
        return true;
    }
    // The new route is not the best: insert it in cost order. The reference's downward walk has
    // no lower bound and is safe only because route 0 is at most as expensive as the new route
    // (spec 8.5); the bound is explicit here.
    std::size_t i = d.routes.size();
    while (i > 0 && r.cost < d.routes[i - 1].cost) --i;
    d.routes.insert(d.routes.begin() + static_cast<std::ptrdiff_t>(i), r);
    if (r.cost <= d.best_cost * cfg_.variance) {
        ++d.successor_count;
        if (cfg_.traffic_share == TrafficShare::Balanced || r.cost == d.best_cost) {
            fib_add(d, d.routes[i]);
        }
    }
    return false;
}

// ---- spec 8.6: an update to a route we already have -------------------------------------------

bool AsEngine::route_from_tlv_update(std::size_t di, std::size_t ri, const RouteTlv& tlv,
                                     std::int32_t intf_index, bool* went_active) {
    // The reference marks this parameter unused: an existing route keeps the interface it was
    // first learned on, whichever interface the update arrived by (spec 8.6).
    (void)intf_index;
    if (went_active != nullptr) *went_active = false;
    Destination& d = topo_.at(di);
    if (ri >= d.routes.size()) return false;
    if (d.fd == kInfiniteMetric && tlv.cost == kInfiniteMetric) return false;

    if (!feasible(tlv.cost, d.fd, false)) {
        if (d.routes.size() == 1) {
            // The destination goes active. FD keeps its old value; best_cost becomes the newly
            // computed, worse cost, and the FIB entry is updated in place rather than withdrawn,
            // so traffic keeps flowing through the infeasible successor while DUAL runs (19.5).
            d.status = DestStatus::Active;
            if (went_active != nullptr) *went_active = true;
            Route& r = d.routes[0];
            r.advertised_cost = tlv.cost;
            r.hopcount = tlv.hopcount + 1;
            r.m = route_fields_fill(tlv.m, curr_);
            r.ext = tlv.ext;
            r.cost = metric_compute(r.m);
            d.best_cost = r.cost;
            if (dev_.withdraw_fib_on_active) {
                fib_route_delete(d, r.external());
            } else {
                fib_update(d, r, d.best_cost);
            }
            arm_sia(di);
            return false;  // an active destination is not advertised
        }
        const int old_successor_count = d.successor_count;
        const bool changed = route_remove(di, ri);
        Destination& d2 = topo_.at(di);
        if (cfg_.traffic_share == TrafficShare::Minimum && old_successor_count != 1 && changed) {
            // 19.29: the reference reads the external-ness off the route it has just destroyed;
            // we read it off the routes actually being installed.
            for (int i = 0; i < d2.successor_count && static_cast<std::size_t>(i) < d2.routes.size(); ++i) {
                const Route& rr = d2.routes[static_cast<std::size_t>(i)];
                if (rr.cost == d2.best_cost) fib_add(d2, rr);
            }
        }
        return changed;
    }

    // Still feasible: recompute our own cost over this route.
    Route& r = d.routes[ri];
    r.advertised_cost = tlv.cost;
    r.hopcount = tlv.hopcount + 1;
    r.m = route_fields_fill(tlv.m, curr_);
    r.ext = tlv.ext;
    const double old = r.cost;
    r.cost = metric_compute(r.m);
    const double new_cost = r.cost;
    const Ipv4Address next_hop = r.successor_addr;
    if (new_cost == old) return false;
    if (new_cost < old) {
        const bool changed = route_move_up(di, ri);
        Destination& d3 = topo_.at(di);
        if (new_cost < d3.fd) {
            d3.fd = new_cost;
            feasibility_check(di);
        }
        if (old == kInfiniteMetric) {
            // The destination became reachable again. 19.29: the reference always installs this
            // with the internal protocol id and distance; we pick them from the route itself.
            Destination& d4 = topo_.at(di);
            for (const Route& rr : d4.routes) {
                if (rr.successor_addr == next_hop) {
                    fib_add(d4, rr);
                    break;
                }
            }
        }
        return changed;
    }
    return route_move_down(di, ri);
}

// ---- spec 8.7 / 8.8: a route's cost fell or rose ----------------------------------------------

bool AsEngine::route_move_up(std::size_t di, std::size_t ri) {
    Destination& d = topo_.at(di);
    if (ri == 0) {
        successors_update(di);
        return true;
    }
    const double cost = d.routes[ri].cost;
    std::size_t ni = ri;
    while (ni > 0 && cost < d.routes[ni - 1].cost) --ni;
    if (ni == ri) {
        if (static_cast<int>(ri) == d.successor_count && cost <= d.best_cost * cfg_.variance) {
            ++d.successor_count;
            if (cfg_.traffic_share == TrafficShare::Balanced || cost == d.best_cost) {
                fib_add(d, d.routes[ri]);
            }
        }
        return false;
    }
    const Route moved = d.routes[ri];
    d.routes.erase(d.routes.begin() + static_cast<std::ptrdiff_t>(ri));
    d.routes.insert(d.routes.begin() + static_cast<std::ptrdiff_t>(ni), moved);
    if (static_cast<int>(ri) < d.successor_count) {
        // It was already a successor and stays one; the route table's membership is unchanged.
    } else if (static_cast<int>(ni) < d.successor_count ||
               (static_cast<int>(ni) == d.successor_count && moved.cost <= d.best_cost * cfg_.variance)) {
        ++d.successor_count;
        if (cfg_.traffic_share == TrafficShare::Balanced) {
            fib_add(d, moved);
        } else if (moved.cost <= d.best_cost) {
            fib_add(d, moved);
            // In Minimum mode only the best-cost routes belong in the FIB: drop the ones that
            // are now more expensive, walking from index 1 and stopping at the first that is not.
            for (std::size_t i = 1; static_cast<int>(i) < d.successor_count && i < d.routes.size(); ++i) {
                if (d.routes[i].cost <= d.best_cost) break;
                fib_delete(d, d.routes[i]);
            }
        }
    }
    if (ni == 0) {
        successors_update(di);
        return true;
    }
    return false;
}

bool AsEngine::route_move_down(std::size_t di, std::size_t ri) {
    Destination& d = topo_.at(di);
    const double cost = d.routes[ri].cost;
    std::size_t ni = ri;
    while (ni + 1 < d.routes.size() && cost > d.routes[ni + 1].cost) ++ni;
    if (ni != ri) {
        const Route moved = d.routes[ri];
        d.routes.erase(d.routes.begin() + static_cast<std::ptrdiff_t>(ri));
        d.routes.insert(d.routes.begin() + static_cast<std::ptrdiff_t>(ni), moved);
        if (static_cast<int>(ri) < d.successor_count) {
            if (static_cast<int>(ni) < d.successor_count) {
                // Still inside the route table.
            } else {
                --d.successor_count;
                if (cfg_.traffic_share == TrafficShare::Balanced || moved.cost <= d.best_cost) {
                    fib_delete(d, moved);
                }
            }
        }
    } else if (static_cast<int>(ri) + 1 == d.successor_count && ri != 0) {
        if (cost > d.best_cost * cfg_.variance) {
            --d.successor_count;
            if (cfg_.traffic_share == TrafficShare::Balanced || cost <= d.best_cost) {
                fib_delete(d, d.routes[ri]);
            }
        }
    }
    if (ri == 0) {
        successors_update(di);
        return true;
    }
    return false;
}

// ---- spec 8.9: recompute the successor set ----------------------------------------------------

void AsEngine::successors_update(std::size_t di) {
    Destination& d = topo_.at(di);
    if (d.routes.empty()) return;
    const double old_cost = d.best_cost;
    d.best_cost = d.routes.front().cost;
    if (cfg_.traffic_share == TrafficShare::Balanced) {
        fib_update(d, d.routes.front(), d.best_cost);
    }
    if (d.successor_count == 0) {
        d.successor_count = 1;
        fib_add(d, d.routes.front());
    }
    int new_count = 1;
    while (static_cast<std::size_t>(new_count) < d.routes.size()) {
        const Route& r = d.routes[static_cast<std::size_t>(new_count)];
        if (r.cost <= d.best_cost * cfg_.variance) {
            ++new_count;
            if (new_count > d.successor_count) {
                ++d.successor_count;
                if (cfg_.traffic_share == TrafficShare::Balanced || r.cost == d.best_cost) fib_add(d, r);
            }
        } else {
            break;  // the list is cost-ordered
        }
    }
    while (d.successor_count > new_count) {
        const std::size_t tail = static_cast<std::size_t>(d.successor_count) - 1;
        if (tail >= d.routes.size()) {
            --d.successor_count;
            continue;
        }
        const Route r = d.routes[tail];
        --d.successor_count;
        if (cfg_.traffic_share == TrafficShare::Balanced || old_cost <= r.cost) fib_delete(d, r);
    }
}

// ---- spec 8.10: drop one route ----------------------------------------------------------------

bool AsEngine::route_remove(std::size_t di, std::size_t ri) {
    Destination& d = topo_.at(di);
    if (ri >= d.routes.size()) return false;
    const Route r = d.routes[ri];
    if (static_cast<int>(ri) < d.successor_count) {
        --d.successor_count;
        if ((cfg_.traffic_share == TrafficShare::Balanced || r.cost == d.best_cost) && !r.redistributed()) {
            fib_delete(d, r);
        }
    }
    d.routes.erase(d.routes.begin() + static_cast<std::ptrdiff_t>(ri));
    if (ri == 0 && !d.routes.empty()) {
        if (d.routes.front().cost != d.best_cost) {
            successors_update(di);
            return true;
        }
    }
    if (d.routes.empty()) {
        d.fd = kInfiniteMetric;
        d.best_cost = kInfiniteMetric;
        d.successor_count = 0;
        return true;
    }
    return false;
}

void AsEngine::feasibility_check(std::size_t di) {
    Destination& d = topo_.at(di);
    for (std::size_t i = 1; i < d.routes.size();) {
        if (!feasible(d.routes[i].advertised_cost, d.fd, true)) {
            (void)route_remove(di, i);  // route 0 is the successor and is always kept
        } else {
            ++i;
        }
    }
}

// ---- spec 8.3: processing an Update -----------------------------------------------------------

void AsEngine::update_process(std::vector<RouteTlv> tlvs, std::int32_t intf_index,
                              std::size_t neighbour_index) {
    if (!ifaces_.valid(intf_index)) return;
    const bool split_horizon = ifaces_.at(intf_index).split_hor_flag;
    Ipv4Address sender{};
    {
        const Interface& f = ifaces_.at(intf_index);
        if (neighbour_index < f.neighbours.size()) sender = f.neighbours[neighbour_index].address;
    }
    Indices updated, dual;
    for (RouteTlv tlv : tlvs) {
        if (tlv.type != kTypeIpInternalRoute && tlv.type != kTypeIpExternalRoute) {
            host_->internal_error(std::format("an EIGRP Update carried a TLV of type {:#06x}", tlv.type));
            continue;
        }
        const Interface& f = ifaces_.at(intf_index);
        if (filter_rejects(f, tlv.prefix(), true)) {
            if (host_->trace_active(trace::acl)) {
                host_->trace(trace::acl, std::format("Inbound filter dropped {} from an Update.",
                                                     tlv.prefix().to_string()));
            }
            continue;
        }
        offsets_apply(tlv, f, MetricOffsetDir::In);
        auto di = topo_.find_for_update(tlv.prefix());

        // spec 12.3: an internal route beats any external one for the same prefix,
        // unconditionally; the whole destination is deleted and recreated.
        if (di.has_value() && !tlv.external()) {
            const Destination& d = topo_.at(*di);
            bool has_external = false;
            if (!dest_is_auto_summary(d.summary_status)) {
                const std::size_t from = dest_is_manual_summary(d.summary_status) ? 1 : 0;
                for (std::size_t i = from; i < d.routes.size(); ++i) {
                    if (d.routes[i].external()) has_external = true;
                }
            }
            if (has_external) {
                if (tlv.cost >= kInfiniteMetric) continue;
                fib_route_delete(d, true);
                disarm_sia(*di);
                topo_.erase(*di);
                di.reset();
            }
        }

        if (!di.has_value()) {
            if (tlv.cost >= kInfiniteMetric) continue;  // never create an unreachable destination
            std::size_t new_index = 0;
            const Indices summaries = new_destination_from_tlv_add(tlv, intf_index, &new_index);
            add_unique(updated, topo_.at(new_index).id);
            merge_unique(updated, summaries);
            continue;
        }

        {
            const Destination& d = topo_.at(*di);
            if (d.summary()) continue;  // summaries are never updated from the wire
            if (tlv.cost < kInfiniteMetric && !feasible(tlv.cost, d.fd, false)) continue;
        }
        const DestId id = topo_.at(*di).id;
        if (!topo_.at(*di).active()) {
            std::optional<std::size_t> ri;
            for (std::size_t i = 0; i < topo_.at(*di).routes.size(); ++i) {
                if (topo_.at(*di).routes[i].successor_addr == tlv.next_hop) ri = i;
            }
            bool changed = false;
            bool went_active = false;
            if (!ri.has_value()) {
                changed = new_route_from_tlv_add(*di, tlv, intf_index);
            } else {
                changed = route_from_tlv_update(*di, *ri, tlv, intf_index, &went_active);
                if (went_active) add_unique(dual, id);
            }
            if (changed) {
                const auto index = topo_.index_of(id);
                if (index.has_value()) {
                    const Indices summaries =
                        summary_dest_update(*index, false, !dev_.opnet_summary_replace_no_upward);
                    add_unique(updated, id);
                    merge_unique(updated, summaries);
                }
            }
        } else {
            Destination& d = topo_.at(*di);
            bool queued = false;
            for (std::size_t i = 1; i < d.routes.size(); ++i) {
                if (d.routes[i].successor_addr == tlv.next_hop) queued = true;
            }
            if (queued) reply_from_tlv_update(*di, tlv, intf_index);
            if (!d.routes.empty() && tlv.next_hop == d.routes.front().successor_addr) {
                // spec 6.5: with no reliable transport, an Update from the old successor would
                // otherwise be lost, so it is inserted into the reply list in cost order without
                // touching `query_count`.
                const Route r = route_from_tlv(tlv, intf_index);
                const std::size_t at = cost_insert_position(d.routes, r.cost);
                d.routes.insert(d.routes.begin() + static_cast<std::ptrdiff_t>(at), r);
            }
        }
    }

    if (!updated.empty()) {
        // The one place split horizon is consulted: the update triggered by a received update
        // (spec 11.1). The per-interface setting decides, as the reference has it.
        const std::int32_t excluded = split_horizon ? intf_index : kInvalidIntfIndex;
        (void)messages_to_neighbors_send(excluded, updated, Opcode::Update, nullptr);
    }
    if (!dual.empty()) {
        // Cisco applies split horizon to queries as well; the reference does not (19.11).
        const std::int32_t excluded_intf =
            dev_.split_horizon_all_paths && split_horizon ? intf_index : kInvalidIntfIndex;
        const int q = messages_to_neighbors_send(excluded_intf, dual, Opcode::Query, &sender);
        for (const DestId id : dual) {
            const auto index = topo_.index_of(id);
            if (!index.has_value()) continue;
            topo_.at(*index).query_count = q;
        }
        // The reference does NOT complete DUAL here when the query count is zero, unlike the
        // query handler, so a destination driven active by its only neighbour's Update stays
        // active for the rest of the run (spec correction, section 8.3).
    }
    if (dev_.sort_after_update) sort_tables();  // 19.4
    write_table_size();
}

// ---- spec 9.3: processing a Query --------------------------------------------------------------

void AsEngine::query_process(std::vector<RouteTlv> tlvs, std::int32_t intf_index, Ipv4Address src,
                             std::size_t neighbour_index) {
    (void)neighbour_index;
    if (!ifaces_.valid(intf_index)) return;
    Indices replied, updated, dual, deleted;
    std::vector<RouteTlv> unreach;
    bool malformed = false;
    for (RouteTlv tlv : tlvs) {
        if (tlv.type != kTypeIpInternalRoute && tlv.type != kTypeIpExternalRoute) {
            malformed = true;
            break;  // the reference stops the loop and leaves the remaining TLVs
        }
        const Interface& f = ifaces_.at(intf_index);
        if (filter_rejects(f, tlv.prefix(), true)) {
            if (host_->trace_active(trace::acl)) {
                host_->trace(trace::acl,
                             std::format("Inbound filter dropped {} from a Query.", tlv.prefix().to_string()));
            }
            continue;
        }
        offsets_apply(tlv, f, MetricOffsetDir::In);
        const auto di = topo_.find(tlv.prefix(), DestType::Any);
        if (!di.has_value()) {
            unreach.push_back(tlv);  // answered with an explicit infinite-metric reply
            continue;
        }
        const DestId id = topo_.at(*di).id;
        if (topo_.at(*di).summary()) {
            // A summary is never driven by the wire, exactly as the update handler refuses to
            // touch one (spec 8.3). `Dest_Type_Any` deliberately resolves to the summary entry
            // when one exists for the key, and in the reference a summary's route list holds
            // `EigrpT_Summary_Route` records rather than `EigrpT_Route` ones, so its next-hop
            // scan cannot match. Folding both into one `routes` vector (19.15) would let it
            // match here, run DUAL on the aggregate and delete it together with its Null0
            // discard route, so the guard is explicit (19.37). The Query is answered from the
            // summary's current information, which is what a Reply for it must carry.
            add_unique(replied, id);
            continue;
        }
        bool changed = false;
        bool went_active = false;
        if (!topo_.at(*di).active()) {
            std::optional<std::size_t> ri;
            for (std::size_t i = 0; i < topo_.at(*di).routes.size(); ++i) {
                if (topo_.at(*di).routes[i].successor_addr == tlv.next_hop) ri = i;
            }
            if (ri.has_value()) {
                changed = route_from_tlv_update(*di, *ri, tlv, intf_index, &went_active);
            }
            // A query from a neighbour that is not a stored next hop changes nothing.
        } else {
            bool queued = false;
            const Destination& d = topo_.at(*di);
            for (std::size_t i = 1; i < d.routes.size(); ++i) {
                if (d.routes[i].successor_addr == tlv.next_hop) queued = true;
            }
            if (queued) reply_from_tlv_update(*di, tlv, intf_index);
        }
        if (went_active) {
            add_unique(dual, id);
        } else {
            add_unique(replied, id);
            if (changed) add_unique(updated, id);
        }
    }
    if (malformed) {
        host_->internal_error("an EIGRP Query carried a TLV of an unexpected type");
    }

    if (!dual.empty()) {
        // 19.7: the reference excludes only the sender, not the sender's interface, although its
        // own comment claims otherwise; `query_excludes_sender_only` set to false (or applying
        // split horizon to every path) excludes the whole interface instead.
        const bool split_horizon = ifaces_.at(intf_index).split_hor_flag;
        const bool exclude_interface =
            !dev_.query_excludes_sender_only || (dev_.split_horizon_all_paths && split_horizon);
        const int q = messages_to_neighbors_send(exclude_interface ? intf_index : kInvalidIntfIndex, dual,
                                                 Opcode::Query, &src);
        for (const DestId id : dual) {
            const auto index = topo_.index_of(id);
            if (!index.has_value()) continue;
            Destination& d = topo_.at(*index);
            d.query_count = q;
            d.query_neighbor = src;
            d.has_query_neighbor = true;
            if (q == 0) dual_computation_complete(*index, replied, updated, deleted);
        }
    }
    if (!replied.empty() || !unreach.empty()) {
        reply_to_query_send(src, intf_index, replied, unreach);
    }
    summary_update(updated, deleted);
    if (!updated.empty()) {
        (void)messages_to_neighbors_send(kInvalidIntfIndex, updated, Opcode::Update, nullptr);
    }
    dest_delete(deleted);
    write_table_size();
    sort_tables();
}

// ---- spec 9.5: processing a Reply --------------------------------------------------------------

void AsEngine::reply_process(std::vector<RouteTlv> tlvs, std::int32_t intf_index) {
    if (!ifaces_.valid(intf_index)) return;
    Indices replied, updated, deleted;
    bool malformed = false;
    for (RouteTlv tlv : tlvs) {
        if (tlv.type != kTypeIpInternalRoute && tlv.type != kTypeIpExternalRoute) {
            malformed = true;
            break;
        }
        const auto di = topo_.find(tlv.prefix(), DestType::Explicit);
        if (!di.has_value() || topo_.at(*di).query_count == 0) continue;  // a late reply
        const Interface& f = ifaces_.at(intf_index);
        if (filter_rejects(f, tlv.prefix(), true)) {
            // DUAL still needs the count to reach zero.
            --topo_.at(*di).query_count;
            if (host_->trace_active(trace::acl)) {
                host_->trace(trace::acl,
                             std::format("Inbound filter dropped {} from a Reply.", tlv.prefix().to_string()));
            }
            if (topo_.at(*di).query_count == 0) {
                dual_computation_complete(*di, replied, updated, deleted);
            }
            continue;
        }
        offsets_apply(tlv, f, MetricOffsetDir::In);
        one_reply_process(*di, tlv, intf_index, replied, updated, deleted);
    }
    if (malformed) host_->internal_error("an EIGRP Reply carried a TLV of an unexpected type");
    if (!replied.empty()) delayed_replies_send(replied);
    summary_update(updated, deleted);
    if (!updated.empty()) {
        (void)messages_to_neighbors_send(kInvalidIntfIndex, updated, Opcode::Update, nullptr);
    }
    dest_delete(deleted);
    write_table_size();
}

void AsEngine::reply_from_tlv_update(std::size_t di, const RouteTlv& tlv, std::int32_t intf_index) {
    Destination& d = topo_.at(di);
    for (std::size_t i = 1; i < d.routes.size(); ++i) {
        if (d.routes[i].successor_addr != tlv.next_hop) continue;
        Route r = d.routes[i];
        r.advertised_cost = tlv.cost;
        r.hopcount = tlv.hopcount + 1;
        r.intf_index = intf_index;
        r.m = route_fields_fill(tlv.m, curr_);
        r.ext = tlv.ext;
        r.cost = metric_compute(r.m);
        d.routes.erase(d.routes.begin() + static_cast<std::ptrdiff_t>(i));
        const std::size_t at = cost_insert_position(d.routes, r.cost);
        d.routes.insert(d.routes.begin() + static_cast<std::ptrdiff_t>(at), r);
        return;
    }
}

void AsEngine::one_reply_process(std::size_t di, const RouteTlv& tlv, std::int32_t intf_index,
                                 Indices& replied, Indices& updated, Indices& deleted) {
    Destination& d = topo_.at(di);
    const Route r = route_from_tlv(tlv, intf_index);
    // A reply is never feasibility-tested on arrival: every reply is stored and the condition is
    // applied once, at the end, against the new FD (spec 9.5).
    const std::size_t at = cost_insert_position(d.routes, r.cost);
    d.routes.insert(d.routes.begin() + static_cast<std::ptrdiff_t>(at), r);
    --d.query_count;
    if (d.query_count == 0) dual_computation_complete(di, replied, updated, deleted);
}

// ---- spec 9.6: completing DUAL ------------------------------------------------------------------

void AsEngine::dual_computation_complete(std::size_t di, Indices& replied, Indices& updated,
                                         Indices& deleted) {
    Destination& d = topo_.at(di);
    const DestId id = d.id;
    disarm_sia(di);
    if (d.routes.empty()) {
        d.fd = kInfiniteMetric;
        d.best_cost = kInfiniteMetric;
        d.successor_count = 0;
        d.status = DestStatus::Passive;
        add_unique(updated, id);
        add_unique(deleted, id);
        if (d.has_query_neighbor) add_unique(replied, id);
        return;
    }
    const Route old = d.routes.front();
    const bool update_ip_table = !old.redistributed();
    d.routes.erase(d.routes.begin());
    if (d.successor_count > 0) --d.successor_count;
    // Drop every infinite reply.
    for (std::size_t j = 0; j < d.routes.size();) {
        if (d.routes[j].cost == kInfiniteMetric) {
            d.routes.erase(d.routes.begin() + static_cast<std::ptrdiff_t>(j));
            if (static_cast<int>(j) < d.successor_count) --d.successor_count;
        } else {
            ++j;
        }
    }
    if (d.routes.empty()) {
        if (update_ip_table) fib_route_delete(d, old.external());
        d.fd = kInfiniteMetric;
        d.successor_count = 0;
        d.status = DestStatus::Passive;
        add_unique(updated, id);  // tell the neighbours we have nothing
        add_unique(deleted, id);
        // 19.9: the field is cleared when the reply is resolved, which `delayed_replies_send`
        // does for every destination it takes, delivered or not.
        if (d.has_query_neighbor) add_unique(replied, id);
        return;
    }
    if (update_ip_table) fib_delete(d, old);
    // The surviving head route becomes the successor and the new feasible distance.
    if (dev_.opnet_keep_successor_count_on_dual_complete) {
        ++d.successor_count;
    } else {
        d.successor_count = 1;  // 19.8
    }
    if (update_ip_table) fib_add(d, d.routes.front());
    d.fd = d.routes.front().cost;
    feasibility_check(di);
    successors_update(di);
    Destination& d2 = topo_.at(di);
    d2.status = DestStatus::Passive;
    add_unique(updated, id);
    if (d2.has_query_neighbor) add_unique(replied, id);
    // The reference's trailing `fd == infinite` block is unreachable (spec 9.6) and is not
    // reproduced as live logic.
}

// ---- spec 9.7: stuck-in-active resolution -------------------------------------------------------

void AsEngine::stuck_in_active_check(std::size_t di, const Neighbour& n, Indices& replied, Indices& updated,
                                     Indices& deleted) {
    Destination& d = topo_.at(di);
    for (std::size_t i = 1; i < d.routes.size(); ++i) {
        if (d.routes[i].successor_addr != n.address) continue;
        // It had replied: rewrite the reply as infinite and move it to the tail. `query_count`
        // is not touched.
        Route r = d.routes[i];
        r.advertised_cost = kInfiniteMetric;
        r.cost = kInfiniteMetric;
        r.m.delay = kInfiniteMetric;
        d.routes.erase(d.routes.begin() + static_cast<std::ptrdiff_t>(i));
        if (static_cast<int>(i) < d.successor_count) --d.successor_count;
        d.routes.push_back(r);
        return;
    }
    // It had not replied: we will never get one.
    --d.query_count;
    Route synth;
    synth.successor_addr = n.address;
    synth.advertised_cost = kInfiniteMetric;
    synth.cost = kInfiniteMetric;
    synth.m.delay = kInfiniteMetric;
    d.routes.push_back(synth);
    if (d.has_query_neighbor && d.query_neighbor == n.address) {
        d.query_neighbor = Ipv4Address{};
        d.has_query_neighbor = false;
    }
    if (d.query_count == 0) dual_computation_complete(di, replied, updated, deleted);
}

}  // namespace netlab::eigrp
