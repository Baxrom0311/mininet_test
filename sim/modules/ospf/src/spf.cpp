// The SPF calculation: the per-area graph, the shortest-path tree, the routing-table entries,
// the inter-area and external passes, the summary-LSA generation and the push into IP's
// forwarding table (spec-ospf.md sections 9.3 - 9.10, 10.4 - 10.6).
#include <algorithm>
#include <utility>

#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

unsigned mask_length(Ipv4Address mask) {
    unsigned len = 0;
    std::uint32_t m = mask.value();
    while (len < 32 && (m & 0x80000000u) != 0) {
        ++len;
        m <<= 1;
    }
    return len;
}

netaddr::Ipv4Prefix prefix_of(Ipv4Address addr, Ipv4Address mask) {
    return netaddr::Ipv4Prefix{addr, mask_length(mask)};
}

netaddr::Ipv4Prefix host_prefix(Ipv4Address a) { return netaddr::Ipv4Prefix{a, 32}; }

// Everything one area's graph needs besides the graph itself.
struct AreaGraph {
    Graph g;
    std::vector<LsaRef> vertex_lsa;    // client index -> the LSA of that vertex
    std::vector<RouterLink> edge_link;  // client index -> the router-LSA link entry
    std::size_t root = kNoVertex;
};

// Spec 9.3: build the area's graph. Stub networks get a synthetic network-LSA whose Link State
// ID is the stub PREFIX; building it consumes a sequence number, exactly as the reference model
// does (spec 16 item 29).
AreaGraph build_area_graph(OspfArea& area) {
    OspfRouter& router = *area.router;
    AreaGraph ag;
    area.transit_capability = false;
    for (const LsaRef& lsa : area.router_lsas) {
        if (!lsa) continue;
        const auto client = static_cast<std::int64_t>(ag.vertex_lsa.size());
        ag.vertex_lsa.push_back(lsa);
        (void)ag.g.add_vertex(VertexKey{NodeType::Router, lsa->header.link_state_id}, client);
        if (lsa_router_virtual_endpoint(*lsa)) area.transit_capability = true;
    }
    for (const LsaRef& lsa : area.network_lsas) {
        if (!lsa) continue;
        const auto client = static_cast<std::int64_t>(ag.vertex_lsa.size());
        ag.vertex_lsa.push_back(lsa);
        (void)ag.g.add_vertex(VertexKey{NodeType::TransitNet, lsa->header.link_state_id}, client);
    }
    // add_edges: one pass over the vertex vector, dispatching on Router vertices only.
    const std::size_t initial_vertices = ag.g.vertex_count();
    for (std::size_t v = 0; v < initial_vertices; ++v) {
        if (ag.g.vertex(v).key.type != NodeType::Router) continue;
        const LsaRef lsa = ag.vertex_lsa[static_cast<std::size_t>(ag.g.vertex(v).client)];
        if (!lsa) continue;
        for (const RouterLink& link : lsa->router.links) {
            if (link.link_id.is_unspecified()) continue;  // an unusable link entry
            std::optional<std::size_t> dest;
            switch (link.link_type) {
                case RouterLinkType::PointToPoint:
                case RouterLinkType::VirtualLink:
                    dest = ag.g.find_vertex(VertexKey{NodeType::Router, link.link_id});
                    break;
                case RouterLinkType::TransitNet: {
                    dest = ag.g.find_vertex(VertexKey{NodeType::TransitNet, link.link_id});
                    if (dest) {
                        // The transit network becomes a full mesh of point-to-point edges, in
                        // addition to the router -> network edge.
                        const LsaRef net_lsa = ag.vertex_lsa[static_cast<std::size_t>(ag.g.vertex(*dest).client)];
                        if (net_lsa) {
                            for (const Ipv4Address& other : net_lsa->network.router_list) {
                                if (other == lsa->header.link_state_id) continue;
                                auto rv = ag.g.find_vertex(VertexKey{NodeType::Router, other});
                                if (!rv) continue;
                                const auto client = static_cast<std::int64_t>(ag.edge_link.size());
                                ag.edge_link.push_back(link);
                                (void)ag.g.add_edge(v, *rv, client, static_cast<double>(link.link_cost));
                            }
                        }
                    }
                    break;
                }
                case RouterLinkType::StubNet:
                default: {
                    dest = ag.g.find_vertex(VertexKey{NodeType::StubNet, link.link_id});
                    if (!dest) {
                        auto synth = std::make_shared<Lsa>();
                        synth->header = lsa_header_create(LsaType::NetworkLinks, lsa->header.link_state_id,
                                                          link.link_id, router.next_lsa_seq());
                        synth->network.network_mask = link.link_data;
                        const auto client = static_cast<std::int64_t>(ag.vertex_lsa.size());
                        ag.vertex_lsa.push_back(synth);
                        dest = ag.g.add_vertex(VertexKey{NodeType::StubNet, link.link_id}, client);
                    }
                    break;
                }
            }
            if (!dest) continue;
            const auto client = static_cast<std::int64_t>(ag.edge_link.size());
            ag.edge_link.push_back(link);
            (void)ag.g.add_edge(v, *dest, client, static_cast<double>(link.link_cost));
        }
    }
    auto root = ag.g.find_vertex(VertexKey{NodeType::Router, router.router_id});
    ag.root = root.value_or(kNoVertex);
    return ag;
}

struct NextHopResult {
    Ipv4Address next_hop{};
    std::int32_t out_iface = -1;
    bool valid = false;
};

// Spec 9.9: the next hop implied by one first-hop edge.
NextHopResult next_hop_of(OspfRouter& router, const AreaGraph& ag, std::size_t edge_index) {
    NextHopResult out;
    const Graph::Edge& e = ag.g.edge(edge_index);
    const Graph::Vertex& far = ag.g.vertex(e.to);
    if (far.key.type != NodeType::Router) {
        // A directly connected network: the next hop is the network LSA's own Link State ID.
        out.next_hop = far.key.link_state_id;
        out.valid = true;
        OspfModuleData& md = *router.module_data;
        if (md.ip.attached()) {
            const std::int32_t idx = md.ip.interfaces().containing(out.next_hop);
            out.out_iface = idx;
        }
        return out;
    }
    if (e.client < 0 || static_cast<std::size_t>(e.client) >= ag.edge_link.size()) return out;
    const RouterLink& link = ag.edge_link[static_cast<std::size_t>(e.client)];
    OspfInterface* intf = router.find_interface_by_address(link.link_data);
    // No local interface carries the advertising router's address on that link, so there is no
    // next hop: the caller turns the cost into OPC_INT_INFINITY. In the reference model the
    // transit-area pass of RFC 2328 16.3 then gets a chance to repair the entry; that pass is
    // not implemented here (sim/docs/ospf.md section 4), so the entry is erased instead.
    if (intf == nullptr) return out;
    const OspfNeighbor* nbr = intf->find_neighbor_by_router_id(far.key.link_state_id);
    if (nbr == nullptr) return out;
    out.next_hop = nbr->ip_address;
    out.out_iface = intf->interface_num;
    out.valid = true;
    return out;
}

void path_insert(RteEntry& entry, const RtePath& path) {
    if (std::find(entry.path_list.begin(), entry.path_list.end(), path) != entry.path_list.end()) return;
    entry.path_list.push_back(path);
}

RteEntry& entry_add(OspfRteTable& table, const netaddr::Ipv4Prefix& prefix, RouteDestType type,
                    bool* created = nullptr) {
    for (RteEntry& e : table.next) {
        if (e.dest_prefix == prefix && e.route_dest_type == type) {
            if (created != nullptr) *created = false;
            return e;
        }
    }
    table.next.push_back(RteEntry{});
    RteEntry& e = table.next.back();
    e.dest_prefix = prefix;
    e.route_dest_type = type;
    if (created != nullptr) *created = true;
    return e;
}

// Spec 9.8: turn the shortest-path tree into routing-table entries.
void node_entries_add(OspfRouter& router, OspfArea& area, const AreaGraph& ag, const ShortestPaths& sp) {
    for (std::size_t v = 0; v < ag.g.vertex_count(); ++v) {
        const Graph::Vertex& vert = ag.g.vertex(v);
        if (vert.client < 0) continue;
        const LsaRef lsa = ag.vertex_lsa[static_cast<std::size_t>(vert.client)];
        if (!lsa) continue;
        if (lsa->header.type != LsaType::NetworkLinks && lsa->header.type != LsaType::RouterLinks) continue;
        const bool is_abr = lsa_router_abr(*lsa);
        const bool is_asbr = lsa_router_asbr(*lsa);
        if (lsa->header.type == LsaType::RouterLinks && !is_abr && !is_asbr) continue;
        if (v == ag.root && !is_asbr) continue;
        // A stub network of a LOCAL point-to-multipoint interface is not a destination.
        if (vert.key.type == NodeType::StubNet) {
            const OspfInterface* local = router.find_interface_by_address(vert.key.link_state_id);
            if (local != nullptr && local->interface_type == InterfaceType::PtToMultiPt) continue;
        }
        const std::vector<std::size_t>& hops = sp.next_hops(v);
        if (hops.empty()) continue;
        const double raw = sp.path_cost(v);
        if (raw == ShortestPaths::kUnreachable) continue;
        int cost = static_cast<int>(raw);

        netaddr::Ipv4Prefix prefix{};
        RouteDestType dest_type = RouteDestType::Network;
        RouteDestType additional = RouteDestType::Invalid;
        if (lsa->header.type == LsaType::NetworkLinks) {
            prefix = prefix_of(lsa->header.link_state_id, lsa->network.network_mask);
            dest_type = RouteDestType::Network;
        } else if (is_abr) {
            prefix = host_prefix(lsa->header.link_state_id);
            dest_type = RouteDestType::Abr;
            if (is_asbr) additional = RouteDestType::Asbr;
        } else {
            prefix = host_prefix(lsa->header.link_state_id);
            dest_type = RouteDestType::Asbr;
        }

        const NextHopResult first = next_hop_of(router, ag, hops.front());
        // Spec 9.8: an unreachable first hop does not delete the entry, it makes its cost
        // infinite, so that the transit-area pass can still improve it. Without that pass the
        // entry is erased by the "clear entries with no valid next hop" loop below; the
        // infinite-cost entry is kept here anyway, because the erase loop is where the
        // reference model drops it too (sim/docs/ospf.md section 4).
        if (!first.valid) cost = kIntInfinity;
        // The paths are built before the entry is touched, so that a destination reachable in two
        // of this router's areas can be judged on cost rather than on which area was walked last.
        std::vector<RtePath> paths;
        auto collect = [&paths](const NextHopResult& nh, Ipv4Address adv) {
            if (!nh.valid) return;
            const RtePath p{nh.next_hop, adv, nh.out_iface};
            if (std::find(paths.begin(), paths.end(), p) == paths.end()) paths.push_back(p);
        };
        collect(first, lsa->header.router_id);
        for (std::size_t i = 1; i < hops.size(); ++i) {
            collect(next_hop_of(router, ag, hops[i]), lsa->header.router_id);
        }

        bool created = false;
        RteEntry& entry = entry_add(router.table, prefix, dest_type, &created);
        if (!created) {
            // Spec 9.8 and sim/docs/ospf.md: an earlier area of this same calculation already
            // produced a route to this destination. The reference model lets the later area's
            // entry take the prefix-tree node unconditionally, which makes the result depend on
            // the order of the configured areas; we keep the cheaper path and merge equal-cost
            // ones, so the same network always gives the same table.
            if (entry.cost < cost) continue;
            if (entry.cost == cost) {
                for (const RtePath& p : paths) path_insert(entry, p);
                continue;
            }
        }
        entry.additional_route_dest_type = additional;
        entry.area_id = area.area_id;
        entry.path_type = PathType::IntraArea;
        entry.cost = cost;
        entry.adv_router = lsa->header.router_id;
        entry.path_list = paths;
        // A virtual link through this area whose remote endpoint is this ABR comes up here.
        if (dest_type == RouteDestType::Abr) {
            VirtualLink* vl = virtual_link_find(router, area, lsa->header.link_state_id);
            if (vl != nullptr && vl->virtual_intf != nullptr && !entry.path_list.empty()) {
                OspfInterface& vi = *vl->virtual_intf;
                vi.interface_address = router.find_interface_by_index(entry.path_list.front().out_intf_index) !=
                                               nullptr
                                           ? router.find_interface_by_index(
                                                 entry.path_list.front().out_intf_index)
                                                 ->interface_address
                                           : vi.interface_address;
                vi.cost = cost;  // inherited from the intra-area cost
                if (vi.neighbors.empty()) {
                    auto nbr = std::make_unique<OspfNeighbor>();
                    nbr->interface = &vi;
                    nbr->ip_address = entry.path_list.front().next_hop;
                    nbr->nbr_id = lsa->header.link_state_id;
                    OspfNeighbor* vnbr = nbr.get();
                    vi.neighbors.push_back(std::move(nbr));
                    (void)neighbor_process_create(*vnbr);
                    vnbr->nbr_id = lsa->header.link_state_id;
                    vnbr->ip_address = entry.path_list.front().next_hop;
                }
                if (!vl->virtual_interface_up) interface_invoke(vi, InterfaceEvent::IntfUp);
            }
        }
    }
}

// Spec 10.5: the inter-area pass, for type-3 then type-4 summaries.
void inter_area_rtes_add(OspfRouter& router, LsaType summary_type) {
    OspfArea* src = nullptr;
    if (router.is_abr()) {
        src = router.backbone_area;  // an ABR reads the backbone's summaries only
    } else {
        for (const auto& a : router.areas) {
            if (!a->interfaces.empty()) {
                src = a.get();
                break;
            }
        }
    }
    if (src == nullptr) return;
    const std::vector<LsaRef>& list =
        summary_type == LsaType::NetworkSummaryLinks ? src->summary_lsas : src->asbr_summary_lsas;
    for (const LsaRef& lsa : list) {
        // Spec 10.5: a summary LSA whose cost is LSInfinity, and one that has been MaxAge-flushed,
        // describe no destination and are ignored -- which is what keeps a flushed type-3 from
        // going on producing a route until the purge happens to run.
        if (!lsa || lsa->header.age == kMaxAge) continue;
        if (lsa->summary.network_cost == kLsInfinity) continue;
        if (lsa->header.router_id == router.router_id) continue;
        // The ABR entry's cost and paths are COPIED out before `entry_add`, which may reallocate
        // the vector the entry lives in.
        const RteEntry* base = router.table.find_next(host_prefix(lsa->header.router_id), RouteDestType::Abr);
        int cost = kIntInfinity;
        std::vector<RtePath> base_paths;
        if (base != nullptr) base_paths = base->path_list;
        if (base != nullptr && base->cost != kIntInfinity) cost = base->cost + lsa->summary.network_cost;
        netaddr::Ipv4Prefix prefix{};
        RouteDestType dest_type = RouteDestType::Network;
        if (summary_type == LsaType::NetworkSummaryLinks) {
            prefix = prefix_of(lsa->header.link_state_id, lsa->summary.network_mask);
        } else {
            prefix = host_prefix(lsa->header.link_state_id);
            dest_type = RouteDestType::Asbr;
        }
        // An intra-area route to the same destination always wins.
        if (const RteEntry* have = router.table.find_next(prefix, dest_type);
            have != nullptr && have->path_type == PathType::IntraArea) {
            continue;
        }
        RteEntry& entry = entry_add(router.table, prefix, dest_type);
        if (entry.path_type == PathType::InterArea && entry.cost <= cost && !entry.path_list.empty()) continue;
        entry.area_id = src->area_id;
        entry.path_type = PathType::InterArea;
        entry.cost = cost;
        entry.adv_router = lsa->header.router_id;
        entry.path_list.clear();
        for (const RtePath& p : base_paths) path_insert(entry, p);
    }
}

// Spec 10.6: the AS-external pass.
void inter_area_external_rtes_add(OspfRouter& router) {
    for (const LsaRef& lsa : router.as_external_lsas) {
        if (!lsa || lsa->header.router_id == router.router_id) continue;
        const Ipv4Address fwd = lsa->external.forwarding_address;
        const Ipv4Address key = fwd.is_unspecified() ? lsa->header.router_id : fwd;
        const RteEntry* base = router.table.find_next(host_prefix(key), RouteDestType::Asbr);
        if (base == nullptr) base = router.table.find_next(host_prefix(key), RouteDestType::Abr);
        if (base == nullptr && !fwd.is_unspecified()) {
            // A forwarding address is an ordinary destination: use whatever route reaches it.
            for (const RteEntry& e : router.table.next) {
                if (e.route_dest_type != RouteDestType::Network) continue;
                if (!e.dest_prefix.contains(key)) continue;
                base = &e;
                break;
            }
        }
        if (base == nullptr) continue;  // the ASBR is unreachable
        const netaddr::Ipv4Prefix prefix = prefix_of(lsa->header.link_state_id, lsa->external.network_mask);
        int cost = 0;
        PathType path_type = PathType::Type2External;
        if (lsa->external.type == ExternalMetricType::Type1) {
            cost = base->cost + lsa->external.network_cost;
            path_type = PathType::Type1External;
        } else {
            cost = lsa->external.network_cost;  // the intra-AS cost is NOT added
            path_type = PathType::Type2External;
        }
        // Spec 10.6 / RFC 2328 16.4 (6): the candidate is compared against the entry that is
        // already there, instead of overwriting it, so that two ASBRs announcing one prefix do
        // not make the winner depend on which type-5 LSA sits last in the router-wide list.
        if (const RteEntry* have = router.table.find_next(prefix, RouteDestType::Network);
            have != nullptr) {
            // (a) an internal path always wins.
            if (have->path_type == PathType::IntraArea || have->path_type == PathType::InterArea) continue;
            // (b) an E1 path is preferred over an E2 path whatever the two costs are. The
            // reference model tests only one direction of this (an existing E1 is kept against an
            // E2 candidate, but an E2 entry is given up for an E1 candidate only when the E1 is
            // also cheaper), which makes the winner depend on which type-5 LSA was seen first.
            // We apply the rule both ways, so the answer is a function of the network only; the
            // deviation is recorded in spec 20.8 and sim/docs/ospf.md.
            const bool have_t1 = have->path_type == PathType::Type1External;
            const bool cand_t1 = path_type == PathType::Type1External;
            if (have_t1 && !cand_t1) continue;
            // (c) same metric type: the costs decide.
            if (have_t1 == cand_t1 && have->cost < cost) continue;
            if (have_t1 == cand_t1 && have->cost == cost) {
                // (d) equal cost: the two exits are equally good, so the destination inherits
                // both sets of next hops (equal-cost multipath across two ASBRs).
                const std::vector<RtePath> extra = base->path_list;
                if (RteEntry* entry = router.table.find_next_mut(prefix, RouteDestType::Network);
                    entry != nullptr) {
                    for (const RtePath& p : extra) path_insert(*entry, p);
                }
                continue;
            }
        }
        const std::vector<RtePath> hops = base->path_list;
        RteEntry& entry = entry_add(router.table, prefix, RouteDestType::Network);
        // The candidate has won, so the entry takes its metric type as well as its cost. The
        // reference model rewrites only the cost and the paths and leaves `path_type` as the
        // first type-5 LSA left it; with the preference rule applied both ways that would label
        // the entry with a metric type it no longer has (spec 20.8).
        entry.path_type = path_type;
        entry.area_id = lsa->external.area_id;
        entry.cost = cost;
        entry.adv_router = lsa->header.router_id;
        entry.path_list.clear();
        for (const RtePath& p : hops) path_insert(entry, p);
    }
}

// Spec 10.4: MaxAge-flush every summary LSA this router originated whose destination has gone
// away. Runs before the generation pass, so that the generation pass can re-originate the ones
// that are still needed. A type-3 LSA covers a range; the destination counts as present when the
// table the calculation has just produced holds any entry inside that range.
void summary_lsa_flush(OspfRouter& router) {
    const bool exchanging = router.neighbors_in_exchange_or_loading() > 0;
    for (const auto& area_up : router.areas) {
        OspfArea& area = *area_up;
        std::size_t i = 0;
        while (i < area.summary_lsas.size()) {
            const LsaRef lsa = area.summary_lsas[i];
            if (!lsa || lsa->header.router_id != router.router_id || lsa->header.age == kMaxAge) {
                ++i;
                continue;
            }
            const netaddr::Ipv4Prefix range =
                prefix_of(lsa->header.link_state_id, lsa->summary.network_mask);
            bool found = false;
            for (const RteEntry& e : router.table.next) {
                if (range.contains(e.dest_prefix.network())) {
                    found = true;
                    break;
                }
            }
            if (found) {
                ++i;
                continue;
            }
            lsa_flush(area, lsa);
            // Spec 8.14: a MaxAge LSA leaves the database as soon as nothing is retransmitting it
            // and no neighbour is in the middle of a database exchange.
            if (lsa->header.age == kMaxAge && lsa->rxmt_count == 0 && !exchanging) {
                const auto it = std::find(area.summary_lsas.begin(), area.summary_lsas.end(), lsa);
                if (it != area.summary_lsas.end()) {
                    area.summary_lsas.erase(it);
                    area.summary_lsa_index.invalidate();
                    continue;  // the element at `i` is a different LSA now
                }
            }
            ++i;
        }
    }
}

// Spec 10.4: the summary LSAs an ABR originates at the end of every calculation.
void summary_lsa_generate(OspfRouter& router) {
    if (!router.is_abr()) return;
    for (const auto& area_up : router.areas) {
        OspfArea& area = *area_up;
        std::vector<LsaRef> flood;
        if (area.stubby()) {
            auto lsa = std::make_shared<Lsa>();
            lsa->header = lsa_header_create(LsaType::NetworkSummaryLinks, router.router_id, Ipv4Address{},
                                            router.next_lsa_seq());
            lsa->summary.network_mask = Ipv4Address{};
            lsa->summary.network_cost = area.default_cost;
            lsa_install(area, lsa);
            flood.push_back(lsa);
            if (area.area_type == AreaType::TotallyStub) {
                FloodContext ctx;
                ctx.self_orig = true;
                area_flood(area, std::move(flood), ctx);
                continue;  // nothing else is summarised into a totally stub area
            }
        }
        for (const RteEntry& e : router.table.next) {
            if (e.route_dest_type == RouteDestType::Network) {
                if (e.area_id == area.area_id) continue;  // never summarise an area into itself
                if (e.path_type == PathType::Type1External || e.path_type == PathType::Type2External) continue;
                if (e.cost == kIntInfinity) continue;
                // An intra-area destination is summarised according to the area's ranges; a
                // hidden range advertises nothing.
                bool hidden = false;
                for (const netaddr::Ipv4Prefix& r : area.hidden_addr_list) {
                    if (r.contains(e.dest_prefix)) hidden = true;
                }
                if (hidden) continue;
                auto lsa = std::make_shared<Lsa>();
                lsa->header = lsa_header_create(LsaType::NetworkSummaryLinks, router.router_id,
                                                e.dest_prefix.network(), router.next_lsa_seq());
                lsa->summary.network_mask =
                    Ipv4Address{e.dest_prefix.length() == 0
                                    ? 0u
                                    : static_cast<std::uint32_t>(0xFFFFFFFFull << (32u - e.dest_prefix.length()))};
                lsa->summary.network_cost = e.cost;
                lsa_install(area, lsa);
                flood.push_back(lsa);
            } else if (e.route_dest_type == RouteDestType::Asbr ||
                       e.additional_route_dest_type == RouteDestType::Asbr) {
                if (e.area_id == area.area_id) continue;
                if (area.stubby()) continue;  // no type-4 LSA in a stub area
                if (e.cost == kIntInfinity) continue;
                auto lsa = std::make_shared<Lsa>();
                lsa->header = lsa_header_create(LsaType::AsbrSummaryLinks, router.router_id,
                                                e.dest_prefix.network(), router.next_lsa_seq());
                lsa->summary.network_mask = Ipv4Address{};
                lsa->summary.network_cost = e.cost;
                lsa_install(area, lsa);
                flood.push_back(lsa);
            }
        }
        if (flood.empty()) continue;
        FloodContext ctx;
        ctx.self_orig = true;
        area_flood(area, std::move(flood), ctx);
    }
}

// Spec 9.2: corroborate the new version against the current one and push only the difference
// into IP's forwarding table. Only Network entries reach IP: the ABR/ASBR host entries are
// internal to the OSPF table (recorded in sim/docs/ospf.md).
void push_into_ip(OspfRouter& router) {
    OspfModuleData& md = *router.module_data;
    if (!md.ip.attached()) {
        // The two-version swap is the routing table's own bookkeeping and must happen even when
        // there is no IP module to push into (a unit fixture, or a node whose IP is absent).
        router.table.current = router.table.next;
        router.table.next.clear();
        return;
    }
    auto same = [](const RteEntry& a, const RteEntry& b) {
        return a.cost == b.cost && a.path_type == b.path_type && a.path_list == b.path_list;
    };
    for (const RteEntry& old : router.table.current) {
        if (old.route_dest_type != RouteDestType::Network) continue;
        const RteEntry* now = router.table.find_next(old.dest_prefix, RouteDestType::Network);
        if (now == nullptr || now->cost == kIntInfinity || now->path_list.empty()) {
            (void)md.ip.withdraw(old.dest_prefix, ip::RouteProto::Ospf, router.tag);
        }
    }
    for (const RteEntry& e : router.table.next) {
        if (e.route_dest_type != RouteDestType::Network) continue;
        if (e.cost == kIntInfinity || e.path_list.empty()) continue;
        const RteEntry* before = router.table.find(e.dest_prefix, RouteDestType::Network);
        if (before != nullptr && same(*before, e)) continue;
        if (before != nullptr) (void)md.ip.withdraw(e.dest_prefix, ip::RouteProto::Ospf, router.tag);
        for (const RtePath& p : e.path_list) {
            ip::RouteSpec spec;
            spec.prefix = e.dest_prefix;
            spec.next_hop = p.next_hop;
            spec.out_iface = p.out_intf_index;
            spec.metric = static_cast<double>(e.cost);
            spec.proto = ip::RouteProto::Ospf;
            spec.source_id = router.tag;
            spec.admin_distance = static_cast<std::uint32_t>(router.table.admin_for(e.path_type));
            spec.indirect_next_hop = true;
            (void)md.ip.install(spec);
            ++router.routes_installed;
        }
    }
    router.table.current = router.table.next;
    router.table.next.clear();
}

}  // namespace

void routing_table_calc(OspfRouter& router) {
    OspfModuleData& md = *router.module_data;
    const double now = op_sim_time_sec().value_or(0.0);
    router.table.next_sched_time = SimTime{};
    // Spec 9.6: nothing happens at all once simulation efficiency has cut in.
    if (md.sim_efficiency && now > md.stop_time) return;
    // Spec 9.6: in periodic style the process drives the next calculation itself.
    if (router.spf_calc_delay == -1) {
        const double at = now + router.spf_hold_time;
        (void)op_intrpt_schedule_process(router.proc_handle, at, kSpfCalcCode);
        router.table.next_sched_time = SimTime::from_seconds(at);
    }
    if (!router.table.dirty_flag) return;
    router.table.last_calc_time = SimTime::from_seconds(now);
    ++router.table.calculations;
    ++router.spf_runs;
    router.table.next.clear();

    for (const auto& area_up : router.areas) {
        OspfArea& area = *area_up;
        if (area.interfaces.empty() && area.loopbacks.empty()) continue;
        if (ospf_tracing(md, trace_tag::rte_table)) {
            ospf_trace(md, trace_tag::rte_table,
                       msg::spf_calculation(router.router_id.to_string(), area.area_id.to_string()));
        }
        const AreaGraph ag = build_area_graph(area);
        if (ag.root == kNoVertex) continue;
        const ShortestPaths sp = single_source_compute(ag.g, ag.root, ospf_consider);
        node_entries_add(router, area, ag, sp);
    }
    // Spec 9.7: type-4 first, then type-3, so that an external route can be costed.
    inter_area_rtes_add(router, LsaType::AsbrSummaryLinks);
    inter_area_rtes_add(router, LsaType::NetworkSummaryLinks);
    // Spec 9.7 and 10.5 put `transit_area_rtes_add` (RFC 2328 16.3) here, twice. It is not
    // implemented: see sim/docs/ospf.md section 4 for what that costs -- an inter-area
    // destination whose ABR is reachable only through a transit area is lost rather than
    // repaired, which is the virtual-link case.
    // Clear entries with no valid next hop before the external pass.
    for (std::size_t i = router.table.next.size(); i > 0; --i) {
        const RteEntry& e = router.table.next[i - 1];
        if (e.path_list.empty() || e.cost == kIntInfinity) {
            router.table.next.erase(router.table.next.begin() + static_cast<std::ptrdiff_t>(i - 1));
        }
    }
    inter_area_external_rtes_add(router);
    router.table.dirty_flag = false;
    // Spec 9.7: the flush pass runs immediately before the generation pass, so that a summary
    // this router originated for a destination that has since gone away is withdrawn instead of
    // sitting in every other area's database for the rest of the run (OPNET does not age LSAs
    // with time, spec 8.4).
    summary_lsa_flush(router);
    // The summary LSAs are generated from the table the calculation just produced, so this runs
    // before the two-version swap hands that table over as the current one.
    summary_lsa_generate(router);
    push_into_ip(router);
}

}  // namespace netlab::ospf
