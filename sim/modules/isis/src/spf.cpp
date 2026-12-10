#include "netlab/isis/spf.hpp"

#include <algorithm>
#include <memory>

#include "netlab/isis/ls.hpp"
#include "netlab/isis/system.hpp"

namespace netlab::isis {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

bool lsp_covers(const Pdu& lsp, Topology topo) { return supports(lsp.ip_support, support_of(topo)); }

TlvType nbr_tlv_of(Topology topo) {
    return topo == Topology::Ipv6 ? TlvType::IsIpv6Neighbors : TlvType::IsNeighbors;
}

TlvType reach_tlv_of(Topology topo) {
    return topo == Topology::Ipv6 ? TlvType::IntReachableIpv6 : TlvType::IpIntReachability;
}

// `isis_system_graph_edges_create` (spec 14.1).
void graph_edges_create(graph::Graph& g, const Pdu& lsp, GraphType type, Topology topo) {
    const std::size_t src = g.find_is(lsp.lsp_id);
    if (src == graph::kNoVertex) return;  // OPNET aborts the simulation here; see spec 14.1
    if (const Tlv* tlv = lsp.find(nbr_tlv_of(topo)); tlv != nullptr) {
        if (const std::vector<SystemNeighbor>* list = tlv->neighbors(); list != nullptr) {
            for (const SystemNeighbor& e : *list) {
                const std::size_t dst = g.find_is(e.nbr_id);
                if (dst == graph::kNoVertex) continue;  // we do not have that LSP yet
                if (dst == src) continue;               // no self loops
                if (type != GraphType::Metric && !e.te) continue;
                g.add_edge(src, dst, e.metric, &e);
            }
        }
    }
    if (const Tlv* tlv = lsp.find(reach_tlv_of(topo)); tlv != nullptr) {
        if (const std::vector<IpReach>* list = tlv->reach(); list != nullptr) {
            for (const IpReach& r : *list) {
                std::size_t dst = g.find_es(r.prefix);
                if (dst == graph::kNoVertex) dst = g.add_es(r.prefix, &r);
                g.add_edge(src, dst, r.metric, &r);
            }
        }
    }
}

}  // namespace

graph::Graph* area_graph_get(AreaLspDb& db, GraphType type, Topology topo) {
    // Only the plain metric graph is built: the TE and delay graphs belong to the CSPF path,
    // which this port does not reproduce (spec 21.4).
    if (type != GraphType::Metric) return nullptr;
    const std::size_t t = index_of(topo);
    if (db.graphs[t] != nullptr && !db.dirty[t]) return db.graphs[t].get();
    auto g = std::make_unique<graph::Graph>();
    // Pass 1: one vertex per LSP, skipping the sequence-0 placeholders of spec 12.4 and the
    // LSPs that do not cover this topology.
    for (const std::unique_ptr<Pdu>& lsp : db.lsps) {
        if (lsp->sequence_num == 0) continue;
        if (!lsp_covers(*lsp, topo)) continue;
        g->add_is(lsp->lsp_id, lsp.get());
    }
    // Pass 2: the edges. Our port repeats the sequence-0 test here, which OPNET does not: there
    // it is only the `ip_support == No_IP` coincidence that keeps a placeholder out of this pass,
    // and a placeholder that reached it would abort the simulation (spec 14.1).
    for (const std::unique_ptr<Pdu>& lsp : db.lsps) {
        if (lsp->sequence_num == 0) continue;
        if (!lsp_covers(*lsp, topo)) continue;
        graph_edges_create(*g, *lsp, type, topo);
    }
    db.dirty[t] = false;
    db.graphs[t] = std::move(g);
    return db.graphs[t].get();
}

namespace {

// The next hops of one destination, with pseudonodes resolved into the router behind them
// (spec 14.2, `isis_system_nh_psn_resolve`).
std::vector<RteNextHop> next_hops_of(const System& sys, const graph::Graph& g, const graph::Spf& spf,
                                     std::size_t dest) {
    std::vector<RteNextHop> out;
    const std::vector<std::size_t> firsts = spf.next_hops(dest);
    // As soon as one first edge leads to an ES the destination is directly attached and no
    // pseudonode resolution happens at all.
    bool direct = false;
    for (const std::size_t ei : firsts) {
        if (g.vertex(g.edge(ei).to).kind == graph::NodeKind::Es) direct = true;
    }
    for (const std::size_t ei : firsts) {
        const graph::Edge& e1 = g.edge(ei);
        const graph::Vertex& head = g.vertex(e1.to);
        if (head.kind == graph::NodeKind::Es) {
            // The destination hangs off our own LSP, so it is directly attached: the model
            // installs the LOCAL interface's own address as the next hop, with the interface
            // index the reachability entry carries (`isis_system_nh_entries_add`).
            const auto* r = static_cast<const IpReach*>(e1.state);
            RteNextHop h;
            h.intf_index = r != nullptr ? r->intf_index : kIntfIndexInvalid;
            if (const Interface* local = sys.interface(h.intf_index); local != nullptr) {
                h.address = local->ip_address;
            }
            if (std::find(out.begin(), out.end(), h) == out.end()) out.push_back(h);
            continue;
        }
        const auto* n1 = static_cast<const SystemNeighbor*>(e1.state);
        if (n1 == nullptr) continue;
        if (!direct && head.id.is_psn_lsp_id()) {
            // The second edge of each shortest path through this pseudonode names the real
            // router behind it; several equal-cost routers behind one pseudonode yield several
            // next hops (spec 14.2).
            for (const std::size_t e2i : spf.second_edges(dest, ei)) {
                const auto* n2 = static_cast<const SystemNeighbor*>(g.edge(e2i).state);
                if (n2 == nullptr) continue;
                RteNextHop h;
                h.address = n2->nbr_addr;
                h.intf_index = n1->intf_index;
                if (std::find(out.begin(), out.end(), h) == out.end()) out.push_back(h);
            }
            continue;
        }
        RteNextHop h;
        h.address = n1->nbr_addr;
        h.intf_index = n1->intf_index;
        if (std::find(out.begin(), out.end(), h) == out.end()) out.push_back(h);
    }
    return out;
}

}  // namespace

CalcResult route_table_calc(System& sys, Level level, Topology topo) {
    CalcResult result;
    AreaLspDb* db = lsp_dbase_get(sys, level);
    if (db == nullptr) return result;
    LevelControl& lc = sys.control(level);
    const std::size_t t = index_of(topo);
    if (lc.last_spf_time[t] > db->last_update[t]) {
        return result;  // nothing has changed since the last calculation (spec 14.2)
    }
    graph::Graph* g = area_graph_get(*db, GraphType::Metric, topo);
    if (g == nullptr) return result;
    const std::size_t root = g->find_is(sys.own_lsp_id());
    if (root == graph::kNoVertex) return result;  // our own LSP is not in the database yet
    result.ran = true;
    ++sys.counters.spf_runs;
    graph::Spf spf;
    spf.compute(*g, root);

    const SimTime now = op_sim_time().value_or(SimTime{});
    const std::uint64_t max_path = sys.max_path_metric(level);
    const RteType rte_type = level == Level::L1 ? RteType::L1Internal : RteType::L2Internal;

    for (std::size_t v = 0; v < g->vertex_count(); ++v) {
        if (g->vertex(v).kind != graph::NodeKind::Es) continue;
        const std::uint64_t d = spf.cost(v);
        if (d > max_path) continue;
        ++result.destinations;
        const std::vector<RteNextHop> hops = next_hops_of(sys, *g, spf, v);
        if (route_install(sys, rte_type, g->vertex(v).prefix, d, hops, now)) result.changed = true;
    }

    // A level-1-ONLY system injects a default route towards the nearest router whose LSP has the
    // level-2 and default-metric bits. The test is exact equality, so a level-1-2 router does
    // not (spec 14.2).
    if (sys.system_type == Level::L1 && level == Level::L1) {
        std::uint64_t min_d = max_path;  // starts at the limit, not at infinity
        std::vector<std::size_t> best;
        for (std::size_t v = 0; v < g->vertex_count(); ++v) {
            if (g->vertex(v).kind != graph::NodeKind::Is) continue;
            const auto* lsp = static_cast<const Pdu*>(g->vertex(v).state);
            if (lsp == nullptr) continue;
            if ((lsp->lsp_bit_fields & lsp_bit::kLevel2) == 0) continue;
            if ((lsp->lsp_bit_fields & lsp_bit::kDefaultMetric) == 0) continue;
            const std::uint64_t d = spf.cost(v);
            if (d < min_d) {
                min_d = d;
                best.assign(1, v);
            } else if (d == min_d) {
                best.push_back(v);
            }
        }
        if (!best.empty()) {
            std::vector<RteNextHop> hops;
            for (const std::size_t v : best) {
                for (const RteNextHop& h : next_hops_of(sys, *g, spf, v)) {
                    if (std::find(hops.begin(), hops.end(), h) == hops.end()) hops.push_back(h);
                }
            }
            if (route_install(sys, RteType::L1Internal, netaddr::Ipv4Prefix::default_route(), min_d, hops, now)) {
                result.changed = true;
            }
        }
    }

    // Level 2 also injects the external routes every other router's level-2 LSP advertises, at
    // distance-to-advertiser plus the advertised metric (spec 14.2).
    if (level == Level::L2) {
        for (std::size_t v = 0; v < g->vertex_count(); ++v) {
            if (v == root) continue;
            if (g->vertex(v).kind != graph::NodeKind::Is) continue;
            if (g->vertex(v).id.is_psn_lsp_id()) continue;
            const auto* lsp = static_cast<const Pdu*>(g->vertex(v).state);
            if (lsp == nullptr) continue;
            const std::uint64_t d = spf.cost(v);
            if (d == graph::kUnreachable) continue;
            const Tlv* tlv = lsp->find(TlvType::IpExtReachability);
            if (tlv == nullptr) continue;
            const std::vector<IpReach>* list = tlv->reach();
            if (list == nullptr) continue;
            const std::vector<RteNextHop> hops = next_hops_of(sys, *g, spf, v);
            for (const IpReach& e : *list) {
                const std::uint64_t m = d + e.metric;
                if (m > max_path) continue;
                if (route_install(sys, RteType::External, e.prefix, m, hops, now)) result.changed = true;
            }
        }
    }

    lc.last_spf_time[t] = now;
    return result;
}

void rte_table_calc_new(System& sys, RteCalcCode code) {
    const Level level = level_of(code);
    const Topology topo = topology_of(code);
    const SimTime now = op_sim_time().value_or(SimTime{});
    const CalcResult r = route_table_calc(sys, level, topo);
    // `isis_system_route_table_calc` returns "the SPF ran", not "the table changed": its last
    // statement is an unconditional `return true` and it never looks at what `route_install`
    // answered (spec 14.2, 13.7, 24.17). That one boolean is what the model hands to BOTH
    // `isis_system_old_routes_update` and the level-2 LSP regeneration, so `r.ran` -- not
    // `r.changed` -- is the gate for both. Gating the deletion walk on "the table changed"
    // would make every stale route permanent on a level-1-2 router, because `route_install`
    // answers false for a prefix a better-typed entry already holds.
    // Step 3 runs for every code, whether the SPF ran or not (spec 13.7).
    (void)old_routes_update(sys, level, r.ran, now);
    // A level-1-2 router that ran its level-1 SPF regenerates its level-2 LSP at once, in the
    // same event and with no damping, so that the new level-1 routes appear in it
    // (spec 13.4, 13.7).
    if (r.ran && level == Level::L1 && sys.system_type == Level::L1L2) {
        (void)ls_lsp_generate(sys, Level::L2);
    }
    // Spec 18.2 trigger 1: "a route calculation just happened", with the current time.
    sys.stats.convergence_trigger(now);
}

void routing_table_calc(System& sys, Topology topo) {
    const std::size_t t = index_of(topo);
    const SimTime now = op_sim_time().value_or(SimTime{});
    for (const Level level : {Level::L1, Level::L2}) {
        if (!sys.runs(level)) continue;
        LevelControl& lc = sys.control(level);
        if (op_ev_valid(lc.rt_calc_call[t]) && op_ev_pending(lc.rt_calc_call[t]).value_or(false)) continue;
        const double since = static_cast<double>((now - lc.last_rt_calc_time[t]).ps()) / 1e12;
        const double threshold = lc.rt_calc_time[t];
        const double delay = since > threshold ? 0.0 : threshold - since;
        const RteCalcCode wrapper = rte_calc_code(level, topo);
        sys.calc_args[static_cast<std::size_t>(wrapper)] =
            RteCalcArg{&sys, static_cast<std::uint8_t>(wrapper)};
        // The stamp records "when we last decided", not "when we last calculated": it is set in
        // BOTH branches (spec 4.3, 23.10).
        lc.last_rt_calc_time[t] = now;
        auto ev = op_intrpt_schedule_call(
            now + SimTime::from_seconds(delay), 0,
            [](void* arg) {
                auto* a = static_cast<RteCalcArg*>(arg);
                rte_table_calc_new(*a->sys, static_cast<RteCalcCode>(a->code));
            },
            &sys.calc_args[static_cast<std::size_t>(rte_calc_code(level, topo))]);
        if (ev) lc.rt_calc_call[t] = *ev;
    }
}

}  // namespace netlab::isis
