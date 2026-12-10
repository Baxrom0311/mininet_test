#pragma once
// The area graph, the SPF and route installation (spec-isis.md section 14).
#include <cstdint>
#include <vector>

#include "netlab/isis/defs.hpp"
#include "netlab/isis/graph.hpp"

namespace netlab::isis {

// The four (level, topology) pairs `isis_routing_table_calc` schedules the callback with
// (`IsisT_Rte_Wrapper_Call_Code`, spec 4, 13.7).
enum class RteCalcCode : std::uint8_t { L1Ipv4 = 0, L1Ipv6 = 1, L2Ipv4 = 2, L2Ipv6 = 3 };
constexpr Level level_of(RteCalcCode c) {
    return c == RteCalcCode::L2Ipv4 || c == RteCalcCode::L2Ipv6 ? Level::L2 : Level::L1;
}
constexpr Topology topology_of(RteCalcCode c) {
    return c == RteCalcCode::L1Ipv6 || c == RteCalcCode::L2Ipv6 ? Topology::Ipv6 : Topology::Ipv4;
}
constexpr RteCalcCode rte_calc_code(Level level, Topology topo) {
    if (level == Level::L2) return topo == Topology::Ipv6 ? RteCalcCode::L2Ipv6 : RteCalcCode::L2Ipv4;
    return topo == Topology::Ipv6 ? RteCalcCode::L1Ipv6 : RteCalcCode::L1Ipv4;
}

// Builds (or returns the cached) graph of one area database (spec 14.1). Vertices are created in
// database order, which is LSP-id order, so the graph -- and therefore every equal-cost next-hop
// set -- is a pure function of the database contents.
graph::Graph* area_graph_get(AreaLspDb& db, GraphType type, Topology topo);

struct CalcResult {
    bool ran = false;      // false when nothing has changed since the last calculation
    bool changed = false;  // the route table changed
    std::size_t destinations = 0;
};

// `isis_system_route_table_calc` (spec 14.2).
CalcResult route_table_calc(System& sys, Level level, Topology topo);

// `rte_table_calc_new` (spec 13.7): the calculation, the push into IP, the level-2 LSP a
// level-1-2 router regenerates when its level-1 table changed, and the convergence trigger.
void rte_table_calc_new(System& sys, RteCalcCode code);

// `isis_routing_table_calc` (spec 4.3): schedules the callback per level with the minimum-interval
// damping. `topo` selects which topologies take part.
void routing_table_calc(System& sys, Topology topo);

}  // namespace netlab::isis
