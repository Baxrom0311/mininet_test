// Failure and recovery: node down/up, link down/up and the per-neighbour withdrawal
// (sim/docs/spec-eigrp.md section 13).
#include <algorithm>
#include <format>

#include "netlab/eigrp/engine.hpp"

namespace netlab::eigrp {

// ---- spec 13.1: node failure --------------------------------------------------------------------

void AsEngine::down_node_process() {
    if (host_->trace_active(trace::failure_recovery)) {
        host_->trace(trace::failure_recovery, std::format("EIGRP AS {}: this node has failed.", as_id()));
    }
    // Only the summary destinations survive, with their route lists emptied; everything else,
    // including the connected networks, is deleted.
    for (std::size_t i = 0; i < topo_.num_destinations();) {
        Destination& d = topo_.at(i);
        if (d.summary()) {
            Route reset;
            reset.cost = kInfiniteMetric;
            reset.advertised_cost = kInfiniteMetric;
            d.routes.assign(1, reset);
            d.components.clear();
            d.summary_best = SummaryComponent{};
            d.best_cost = kInfiniteMetric;
            d.fd = kInfiniteMetric;
            d.status = DestStatus::Passive;
            d.query_count = 0;
            d.has_query_neighbor = false;
            disarm_sia(i);
            ++i;
            continue;
        }
        const bool external = !d.routes.empty() && d.routes.front().external();
        const bool owned = d.routes.empty() || !d.routes.front().redistributed();
        if (owned) fib_route_delete(d, external);
        disarm_sia(i);
        topo_.erase(i);
    }
    // Every neighbour everywhere is dropped, and no message is sent.
    for (std::size_t i = 0; i < ifaces_.num_interfaces(); ++i) {
        Interface& f = ifaces_.at(static_cast<std::int32_t>(i));
        while (!f.neighbours.empty()) {
            neighbour_remove(static_cast<std::int32_t>(i), f.neighbours.size() - 1);
        }
        // The reference relies on the kernel not running a failed node's modules. Our timers
        // live in the host, so the periodic Hello chain is cancelled here instead; without this
        // a failed node would keep multicasting Hellos (port decision, spec section 13.5).
        if (f.hello_timer.valid()) {
            host_->cancel(f.hello_timer);
            f.hello_timer = Timer{};
        }
    }
    write_table_size();
}

// ---- spec 13.2: node recovery --------------------------------------------------------------------

void AsEngine::node_recover(const std::vector<IfaceInit>& ifaces) {
    if (host_->trace_active(trace::failure_recovery)) {
        host_->trace(trace::failure_recovery, std::format("EIGRP AS {}: this node has recovered.", as_id()));
    }
    std::vector<std::pair<ConfigLog, AttrKind>> log;
    interfaces_init(ifaces.empty() ? ip_ifaces_ : ifaces, rows_, log);
    tables_conn_ntwrk_init();
    for (std::size_t i = 0; i < ifaces_.num_interfaces(); ++i) {
        const auto index = static_cast<std::int32_t>(i);
        const Interface& f = ifaces_.at(index);
        if (!f.eigrp_used || f.passive()) continue;
        hello_send(index, true);  // restart the periodic chain
    }
    summary_init_complete();
    sort_tables();
    write_table_size();
}

// ---- spec 13.3: link failure ----------------------------------------------------------------------

void AsEngine::link_fail_rec(EventType ev, std::int32_t intf_index) {
    if (ev == EventType::LinkFail) {
        down_link_process(intf_index);
        return;
    }
    link_recovery_process(intf_index);
}

void AsEngine::down_link_process(std::int32_t intf_index) {
    if (!ifaces_.valid(intf_index)) return;
    // An interface this AS does not run EIGRP on has no connected destination (spec 5.4) and
    // nothing to withdraw. The reference filters such an event in the root: it matches the failed
    // link against `conn_link_objid`, which is only ever assigned to an interface that carries
    // the EIGRP bit and has a row for this AS, so the child is never invoked. Our root forwards
    // IP's link event to every child (spec 20.3), so the filter lives here; `network_recovery_
    // process` has always had its twin. Without it the missing connected destination below was
    // reported as a fatal internal error, which ends the whole simulation.
    if (!ifaces_.at(intf_index).eigrp_used) return;
    if (host_->trace_active(trace::failure_recovery)) {
        host_->trace(trace::failure_recovery,
                     std::format("EIGRP AS {}: the link on interface {} has failed.", as_id(),
                                 ifaces_.at(intf_index).name));
    }
    const bool more_neighbours = more_neighbors_exist(intf_index, nullptr);
    Indices updated, dual, replied, deleted, summary;
    down_interface_process(intf_index, updated, dual, replied, deleted, summary, more_neighbours);
    if (!dual.empty()) exclude_active_destinations(updated);
    if (!replied.empty()) delayed_replies_send(replied);
    summary_update(summary, deleted);
    merge_unique(updated, summary);
    triggered_updates_and_queries_send(updated, dual);
    dest_delete(deleted);
    write_table_size();
}

void AsEngine::down_interface_process(std::int32_t intf_index, Indices& updated, Indices& dual,
                                      Indices& replied, Indices& deleted, Indices& summary,
                                      bool more_neighbours) {
    Interface& f = ifaces_.at(intf_index);
    f.link_up = false;
    while (!f.neighbours.empty()) {
        const Neighbour n = f.neighbours.front();
        down_neighbor_process_many(n, updated, dual, replied, deleted, summary, more_neighbours);
        neighbour_remove(intf_index, 0);
    }
    // The connected network behind the failed link goes into DUAL too when other neighbours
    // exist, because the LAN may still be reachable through another router (spec 13.3).
    const auto di = topo_.find(ifaces_.at(intf_index).dest_net, DestType::Explicit);
    if (!di.has_value()) {
        host_->internal_error(std::format("no topology entry for the connected network of interface {}",
                                          ifaces_.at(intf_index).name));
        return;
    }
    Destination& d = topo_.at(*di);
    if (d.routes.empty()) return;
    if (more_neighbours) {
        d.status = DestStatus::Active;
        d.fd = kInfiniteMetric;
        d.best_cost = kInfiniteMetric;
        Route& r = d.routes.front();
        r.advertised_cost = kInfiniteMetric;
        r.cost = kInfiniteMetric;
        r.m.delay = kInfiniteMetric;
        fib_update(d, r, kInfiniteMetric);
        add_unique(dual, d.id);
        arm_sia(*di);
    } else {
        d.routes.front().cost = kInfiniteMetric;
        dual_computation_complete(*di, replied, updated, deleted);
    }
}

void AsEngine::down_neighbor_process_many(const Neighbour& n, Indices& updated, Indices& dual,
                                          Indices& replied, Indices& deleted, Indices& summary,
                                          bool more_neighbours) {
    for (std::size_t i = 0; i < topo_.num_destinations(); ++i) {
        {
            const Destination& d = topo_.at(i);
            if (d.summary()) continue;                                 // the summary pass handles it
            if (d.fd == kInfiniteMetric && !d.active()) continue;      // already unreachable
        }
        if (topo_.at(i).active()) {
            stuck_in_active_check(i, n, replied, updated, deleted);
            continue;
        }
        down_route_process(i, n.address, updated, dual, replied, deleted, summary, more_neighbours);
    }
}

void AsEngine::down_route_process(std::size_t di, Ipv4Address nbr, Indices& updated, Indices& dual,
                                  Indices& replied, Indices& deleted, Indices& summary,
                                  bool more_neighbours) {
    Destination& d = topo_.at(di);
    std::optional<std::size_t> j;
    for (std::size_t i = 0; i < d.routes.size(); ++i) {
        if (d.routes[i].successor_addr == nbr) {
            j = i;
            break;  // there can be at most one
        }
    }
    if (!j.has_value()) return;
    const DestId id = d.id;

    if (d.routes.size() == 1 && more_neighbours) {
        add_unique(dual, id);
        d.status = DestStatus::Active;
        d.fd = kInfiniteMetric;
        d.best_cost = kInfiniteMetric;
        Route& r = d.routes.front();
        r.advertised_cost = kInfiniteMetric;
        r.cost = kInfiniteMetric;
        r.m.delay = kInfiniteMetric;
        if (!r.redistributed()) fib_update(d, r, kInfiniteMetric);
        arm_sia(di);
        return;
    }
    if (d.routes.size() == 1 && !more_neighbours) {
        // There is nobody to query, so DUAL completes immediately.
        dual_computation_complete(di, replied, updated, deleted);
        return;
    }

    const Route removed = d.routes[*j];
    bool best_route_removed = false;
    double old_least_cost = 0;
    if (*j == 0) {
        old_least_cost = removed.cost;
        best_route_removed = true;
        add_unique(summary, id);
    }
    if (static_cast<int>(*j) < d.successor_count) {
        --d.successor_count;
        if ((cfg_.traffic_share == TrafficShare::Balanced || d.best_cost == removed.cost) &&
            !removed.redistributed()) {
            fib_delete(d, removed);
        }
    }
    d.routes.erase(d.routes.begin() + static_cast<std::ptrdiff_t>(*j));

    if (!best_route_removed) return;
    if (d.routes.empty()) {
        d.fd = kInfiniteMetric;
        d.best_cost = kInfiniteMetric;
        d.successor_count = 0;
        add_unique(updated, id);
        add_unique(deleted, id);
        return;
    }
    // The reference re-selects the successor set here with the same arithmetic as
    // `eigrp_successors_update`, only without its early exit; the outcome is identical because
    // the list is cost-ordered (spec 13.3).
    const bool least_cost_changed = d.successor_count > 0 ? d.routes.front().cost != old_least_cost : true;
    if (!least_cost_changed) return;
    add_unique(updated, id);
    successors_update(di);
}

// ---- spec 13.4: link recovery ----------------------------------------------------------------------

void AsEngine::link_recovery_process(std::int32_t intf_index) {
    if (!ifaces_.valid(intf_index)) return;
    if (host_->trace_active(trace::failure_recovery)) {
        host_->trace(trace::failure_recovery,
                     std::format("EIGRP AS {}: the link on interface {} has recovered.", as_id(),
                                 ifaces_.at(intf_index).name));
    }
    Indices updated;
    network_recovery_process(intf_index, updated);
    if (!updated.empty()) {
        (void)messages_to_neighbors_send(kInvalidIntfIndex, updated, Opcode::Update, nullptr);
    }
    // One immediate Hello, with `schedule_next` false: the periodic chain was never interrupted
    // (spec 13.4). With simulation efficiency disabled the reference re-arms it even so, which
    // `hello_send` reproduces.
    const Interface& f = ifaces_.at(intf_index);
    if (f.eigrp_used && !f.passive()) hello_send(intf_index, false);
    sort_tables();
    write_table_size();
}

void AsEngine::network_recovery_process(std::int32_t intf_index, Indices& updated) {
    Interface& f = ifaces_.at(intf_index);
    f.link_up = true;
    if (!f.eigrp_used) return;
    const IfaceInit& init = ip_ifaces_[static_cast<std::size_t>(intf_index)];
    const IfaceConfig* row = static_cast<std::size_t>(intf_index) < rows_.size()
                                 ? &rows_[static_cast<std::size_t>(intf_index)]
                                 : nullptr;
    std::vector<Ipv4Prefix> prefixes{init.prefix};
    for (const Ipv4Prefix& p : init.secondary) prefixes.push_back(p);
    for (const Ipv4Prefix& prefix : prefixes) {
        Route r;
        r.intf_index = intf_index;
        r.connected = true;
        r.hopcount = 0;
        r.successor_addr = f.intf_addr;
        const double metric = metric_intf_compute(init, row, r, intf_index, f.loopback);
        r.cost = metric;
        r.advertised_cost = 0;  // spec 5.4, 13.4: a connected network reports no distance
        const auto di = topo_.find(prefix, DestType::Explicit);
        if (!di.has_value()) {
            Destination d;
            d.prefix = prefix;
            d.status = DestStatus::Passive;
            d.successor_count = 1;
            d.fd = metric;
            d.best_cost = metric;
            d.routes.push_back(r);
            const std::size_t at = topo_.insert_sorted(std::move(d));
            const Destination& created = topo_.at(at);
            // 19.18: the reference installs this entry with a metric of 0.
            fib_update(created, created.routes.front(),
                       dev_.opnet_recovery_metric_zero ? 0.0 : metric);
            fib_add(created, created.routes.front());
            add_unique(updated, created.id);
            merge_unique(updated, summary_dest_update(at, true, false));
            continue;
        }
        Destination& d = topo_.at(*di);
        const bool had_finite_metric = d.best_cost < kInfiniteMetric;
        bool install_fib = true;
        if (dev_.opnet_recovery_head_insert || d.active()) {
            // 19.38: the reference inserts at the head whatever the cost is, and overwrites
            // `best_cost` and `fd` with the recovered metric. While the destination is active
            // that is also what the port does, because route 0 of an active destination is the
            // stale pre-DUAL route by definition (spec 5.2) and DUAL completion drops it; the
            // reference's own comment says the recovered route "will be processed when all
            // replies are received".
            d.routes.insert(d.routes.begin(), r);
            if (!d.active()) ++d.successor_count;
            d.best_cost = metric;
            d.fd = metric;
        } else {
            // The whole engine rests on `routes` being cost-ordered (spec 5.2), so the recovered
            // route goes to its ordered position and the successor machinery decides the rest.
            std::size_t at = d.routes.size();
            while (at > 0 && metric < d.routes[at - 1].cost) --at;
            d.routes.insert(d.routes.begin() + static_cast<std::ptrdiff_t>(at), r);
            // The feasible distance only ever falls while a destination is passive, so a
            // recovered link that is *worse* than what we already have does not raise it (the
            // reference assigns the recovered metric unconditionally).
            if (metric < d.fd || d.fd == kInfiniteMetric) d.fd = metric;
            install_fib = static_cast<int>(at) <= d.successor_count &&
                          (at == 0 || metric <= d.best_cost * cfg_.variance);
            if (install_fib) ++d.successor_count;
            // Only a route that landed at the head can change `best_cost` and the successor
            // set; `successors_update` is the one place that recomputes both.
            if (at == 0) successors_update(*di);
        }
        if (had_finite_metric) feasibility_check(*di);
        const Destination& d2 = topo_.at(*di);
        if (install_fib) {
            // The reference installs the route it has just built, not whatever sits at the head,
            // and installs it whatever the other routes cost; we install it only when it is a
            // successor, so the FIB and `successor_count` cannot disagree.
            FibRequest q;
            q.op = FibOp::Add;
            q.prefix = d2.prefix;
            q.next_hop = r.successor_addr;
            q.out_iface = intf_index;
            q.metric = dev_.opnet_recovery_metric_zero ? 0.0 : metric;
            q.external = r.external();
            q.admin = cfg_.admin_for(d2.prefix, q.external);
            host_->fib(q);
        }
        add_unique(updated, d2.id);
        merge_unique(updated, summary_dest_update(*di, false, !dev_.opnet_summary_replace_no_upward));
    }
}

}  // namespace netlab::eigrp
