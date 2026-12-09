// Redistribution and the external route fields (sim/docs/spec-eigrp.md section 12).
#include <algorithm>
#include <format>

#include "netlab/eigrp/engine.hpp"

namespace netlab::eigrp {

namespace {

// Which metric the configuration says to stamp on a redistributed route (spec 12.5). An
// unconfigured component is the "use the interface" sentinel, which sends the whole resolution
// down the interface branch of spec 12.4.
struct RedistMetricSet {
    MetricComponents m{};
    bool configured = false;
};

double or_sentinel(const std::optional<double>& v) { return v.has_value() ? *v : kUseInterfaceInfoMetric; }

RedistMetricSet metric_set_for(const RedistConfig& cfg, const RedistSource& src, const RedistRoute& r) {
    RedistMetricSet out;
    if (src.has_metric()) {
        out.m.bandwidth = or_sentinel(src.bandwidth);
        out.m.delay = or_sentinel(src.delay);
        out.m.reliability = or_sentinel(src.reliability);
        out.m.load = or_sentinel(src.load);
        out.m.mtu = or_sentinel(src.mtu);
        out.configured = true;
        return out;
    }
    if (cfg.default_metric_configured()) {
        out.m.bandwidth = or_sentinel(cfg.def_bandwidth);
        out.m.delay = or_sentinel(cfg.def_delay);
        out.m.reliability = or_sentinel(cfg.def_reliability);
        out.m.load = or_sentinel(cfg.def_load);
        out.m.mtu = or_sentinel(cfg.def_mtu);
        out.configured = true;
        return out;
    }
    if (r.have_configured) {
        out.m = r.configured;
        out.configured = true;
        return out;
    }
    // The attribute's own help text: with no default metric and a protocol whose metric is the
    // default, redistribution does not happen for that protocol.
    return out;
}

bool all_equal(const MetricComponents& m, double v) {
    return m.delay == v && m.bandwidth == v && m.reliability == v && m.load == v && m.mtu == v;
}

}  // namespace

void AsEngine::redistribute(const RedistRoute& r) {
    if (!cfg_.redist.enabled) return;
    const RedistSource* src = cfg_.redist.source(r.source_protocol);
    if (src == nullptr || !src->enabled) return;
    if (!src->route_filter.empty()) {
        const RouteFilter* f = cfg_.filter(src->route_filter);
        if (f != nullptr && !f->permits(r.prefix)) return;
    }
    if (host_->trace_active(trace::ip_redist)) {
        host_->trace(trace::ip_redist, std::format("Redistribution of {} from {} into EIGRP AS {}.",
                                                   r.prefix.to_string(), r.source_protocol, as_id()));
    }
    auto di = topo_.find(r.prefix, DestType::Explicit);
    Indices updated, deleted;

    if (r.action == RedistAction::Withdraw) {
        if (!di.has_value()) return;
        Destination& d = topo_.at(*di);
        for (std::size_t i = 0; i < d.routes.size(); ++i) {
            if (!d.routes[i].redistributed()) continue;
            (void)route_remove(*di, i);
            add_unique(updated, topo_.at(*di).id);
            break;
        }
        if (topo_.at(*di).routes.empty()) add_unique(deleted, topo_.at(*di).id);
        summary_update(updated, deleted);
        if (!updated.empty()) {
            (void)messages_to_neighbors_send(kInvalidIntfIndex, updated, Opcode::Update, nullptr);
        }
        dest_delete(deleted);
        write_table_size();
        return;
    }

    // Build the route. A redistributed route is recognised everywhere by its next hop of
    // 0.0.0.0, and EIGRP never withdraws the FIB entry the other protocol owns (spec 12.1).
    Route route;
    route.successor_addr = Ipv4Address{};
    route.intf_index = r.out_iface;
    route.connected = false;
    route.hopcount = 0;
    const RedistMetricSet set = metric_set_for(cfg_.redist, *src, r);
    if (!set.configured) return;
    const double absolute = redist_metric_resolve(route, set.m, r);
    route.cost = absolute >= 0 ? absolute : metric_compute(route.m);
    route.advertised_cost = route.cost;
    ExternalData ext;
    ext.orig_router = cfg_.router_id;
    ext.ext_prot_metric = r.ext_prot_metric;
    ext.ext_prot_id = r.ext_prot_id;
    ext.orig_as = static_cast<std::uint32_t>(as_id());
    route.ext = ext;

    if (!di.has_value()) {
        Destination d;
        d.prefix = r.prefix;
        d.status = DestStatus::Passive;
        d.successor_count = 1;
        d.fd = route.cost;       // the CONFIGURED redistribution metric, not the source's
        d.best_cost = route.cost;
        d.routes.push_back(route);
        // 19.13: the reference inserts a redistributed destination at the head of both lists,
        // which breaks the sorted invariant every binary search depends on.
        const std::size_t at = dev_.opnet_head_insert_redistributed ? topo_.insert_front(std::move(d))
                                                                    : topo_.insert_sorted(std::move(d));
        add_unique(updated, topo_.at(at).id);
        merge_unique(updated, summary_dest_update(at, true, false));
    } else {
        Destination& d = topo_.at(*di);
        std::optional<std::size_t> ri;
        for (std::size_t i = 0; i < d.routes.size(); ++i) {
            if (d.routes[i].redistributed()) ri = i;
        }
        if (!ri.has_value()) {
            // A new redistributed route beside the EIGRP-learned ones: it has to pass the
            // feasibility condition like any other (spec 12.1, 19.3).
            if (!feasible(route.advertised_cost, d.fd, false)) return;
            std::size_t at = d.routes.size();
            while (at > 0 && route.cost < d.routes[at - 1].cost) --at;
            d.routes.insert(d.routes.begin() + static_cast<std::ptrdiff_t>(at), route);
            if (at == 0) {
                if (route.cost < d.fd) d.fd = route.cost;
                successors_update(*di);
            } else if (route.cost <= d.best_cost * cfg_.variance) {
                ++d.successor_count;
            }
            add_unique(updated, d.id);
        } else {
            const double old = d.routes[*ri].cost;
            d.routes[*ri] = route;
            if (route.cost == old) return;
            const DestId id = d.id;
            if (route.cost < old) {
                (void)route_move_up(*di, *ri);
                Destination& d2 = topo_.at(*di);
                if (route.cost < d2.fd) {
                    d2.fd = route.cost;
                    feasibility_check(*di);
                }
            } else {
                (void)route_move_down(*di, *ri);
            }
            add_unique(updated, id);
            const auto index = topo_.index_of(id);
            if (index.has_value()) {
                merge_unique(updated, summary_dest_update(*index, false, !dev_.opnet_summary_replace_no_upward));
            }
        }
    }
    summary_update(updated, deleted);
    // Unbounded: the redistribution path never excludes an interface (spec 11.1).
    if (!updated.empty()) {
        (void)messages_to_neighbors_send(kInvalidIntfIndex, updated, Opcode::Update, nullptr);
    }
    dest_delete(deleted);
    write_table_size();
}

double AsEngine::redist_metric_resolve(Route& route, const MetricComponents& set, const RedistRoute& r) {
    // spec 12.4.
    if (all_equal(set, kStaticRedistMetric)) {
        // The static-route case: the redistribution API filled all five components with 256,
        // which the reference reads as "skip the formula, the metric is simply 256".
        route.m = set;
        return kStaticRedistMetric;
    }
    if (all_equal(set, kInvalidMetric)) {
        route.m = MetricComponents{kInvalidMetric, kInvalidMetric, kInvalidMetric, kInvalidMetric,
                                   kInvalidMetric};
        return kInvalidMetric;
    }
    const bool any_interface = set.delay == kUseInterfaceInfoMetric || set.bandwidth == kUseInterfaceInfoMetric ||
                               set.reliability == kUseInterfaceInfoMetric ||
                               set.load == kUseInterfaceInfoMetric || set.mtu == kUseInterfaceInfoMetric;
    if (!any_interface) {
        route.m.delay = set.delay;
        route.m.bandwidth = inverse_bandwidth_from_kbps(set.bandwidth);
        // 19.17: the reference hard-codes reliability to 255 here and ignores the configured
        // value; invisible under the default K values.
        route.m.reliability = dev_.opnet_redist_reliability_255 ? kMaxReliability : set.reliability;
        route.m.mtu = set.mtu;
        route.m.load = set.load;
        return -1;
    }
    // At least one component says "use the interface": take all of them from the interface the
    // route points at, falling back to the per-media defaults.
    constexpr double kDciMtu = 1500.0;
    const IfaceInit* init = r.out_iface >= 0 && static_cast<std::size_t>(r.out_iface) < ip_ifaces_.size()
                                ? &ip_ifaces_[static_cast<std::size_t>(r.out_iface)]
                                : nullptr;
    const IfaceConfig* row = r.out_iface >= 0 && static_cast<std::size_t>(r.out_iface) < rows_.size()
                                 ? &rows_[static_cast<std::size_t>(r.out_iface)]
                                 : nullptr;
    const double delay = row != nullptr && row->user_delay >= 0
                             ? row->user_delay
                             : (ifaces_.valid(r.out_iface) ? ifaces_.at(r.out_iface).delay : 0.0);
    const double kbps = row != nullptr && row->user_bandwidth > 0
                            ? row->user_bandwidth
                            : (init != nullptr ? init->link_bandwidth / 1000.0 : 0.0);
    route.m.delay = delay;
    route.m.bandwidth = inverse_bandwidth_from_kbps(kbps);
    route.m.load = row != nullptr && row->user_load >= 0 && row->user_load <= kMaxLoad ? row->user_load
                                                                                       : kMaxLoad;
    route.m.reliability = row != nullptr && row->user_reliability >= 0 && row->user_reliability <= kMaxReliability
                              ? row->user_reliability
                              : kMaxReliability;
    route.m.mtu = init != nullptr && init->mtu > 20 ? static_cast<double>(init->mtu) : kDciMtu;
    return -1;
}

}  // namespace netlab::eigrp
