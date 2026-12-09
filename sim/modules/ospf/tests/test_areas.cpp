// Areas, summarisation, stub areas and the default route, end to end over the real ip module
// (spec-ospf.md sections 10.2 - 10.7; acceptance tests 49, 53, 56, 58).
#include <algorithm>

#include <catch2/catch_test_macros.hpp>

#include "ospfnet.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

const RteEntry* entry_of(const OspfRouter& r, std::string_view net, unsigned len) {
    for (const RteEntry& e : r.table.current) {
        if (e.route_dest_type != RouteDestType::Network) continue;
        if (e.dest_prefix == netlab::netaddr::Ipv4Prefix{a4(net), len}) return &e;
    }
    return nullptr;
}

std::size_t count_summaries(OspfRouter& r, std::string_view area, std::string_view lsid) {
    const std::vector<LsaRef>* list = lsas(r, a4(area), LsaType::NetworkSummaryLinks);
    if (list == nullptr) return 0;
    return static_cast<std::size_t>(std::count_if(list->begin(), list->end(), [lsid](const LsaRef& l) {
        return l->header.link_state_id == a4(lsid);
    }));
}

// R1 (area 0) -- R2 (ABR, area 0 and area 1) -- R3 (area 1).
void build_two_areas(Topology& topo, AreaType area1_type = AreaType::Normal) {
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    r1.areas = {Ipv4Address{}};
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}, {"10.0.2.1", "255.255.255.0"}}, "2.2.2.2");
    r2.areas = {Ipv4Address{}, a4("0.0.0.1")};
    r2.area_configs = {AreaConfig{Ipv4Address{}, AreaType::Normal, 1},
                       AreaConfig{a4("0.0.0.1"), area1_type, 1}};
    NodeSpec r3 = p2p_router("R3", {{"10.0.2.2", "255.255.255.0"}}, "3.3.3.3");
    r3.areas = {a4("0.0.0.1")};
    r3.area_configs = {AreaConfig{a4("0.0.0.1"), area1_type, 1}};
    topo.add(r1);
    topo.add(r2);
    topo.add(r3);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    topo.connect(Link{"R2", 1, "R3", 0, 1.0});
}

}  // namespace

TEST_CASE("acceptance 49 and 56: an ABR summarises each area into the other and never into itself") {
    Topology topo;
    build_two_areas(topo);
    REQUIRE(topo.run(200.0).has_value());

    OspfRouter* r2 = topo.router("R2");
    REQUIRE(r2 != nullptr);
    CHECK(r2->is_abr());
    CHECK(r2->areas.size() == 2);

    // Area 1's prefix is summarised into area 0 and area 0's into area 1 ...
    CHECK(count_summaries(*r2, "0.0.0.0", "10.0.2.0") == 1);
    CHECK(count_summaries(*r2, "0.0.0.1", "10.0.1.0") == 1);
    // ... and never the other way round: no area is summarised into itself.
    CHECK(count_summaries(*r2, "0.0.0.0", "10.0.1.0") == 0);
    CHECK(count_summaries(*r2, "0.0.0.1", "10.0.2.0") == 0);

    // R1 learns the area-1 prefix as an inter-area route: ABR cost 10 + summary cost 10.
    OspfRouter* r1 = topo.router("R1");
    const RteEntry* inter = entry_of(*r1, "10.0.2.0", 24);
    REQUIRE(inter != nullptr);
    CHECK(inter->cost == 20);
    CHECK(inter->path_type == PathType::InterArea);
    REQUIRE(!inter->path_list.empty());
    CHECK(inter->path_list.front().next_hop == a4("10.0.1.2"));
    // And R3 learns the area-0 prefix the same way.
    const RteEntry* back = entry_of(*topo.router("R3"), "10.0.1.0", 24);
    REQUIRE(back != nullptr);
    CHECK(back->cost == 20);
    CHECK(back->path_type == PathType::InterArea);
    // The inter-area route really reaches IP, at administrative distance 110.
    const netlab::ip::ModuleData* ip = topo.ip_data("R1");
    REQUIRE(ip != nullptr);
    const netlab::ip::RouteEntry* fib = ip->fib.find(netlab::netaddr::Ipv4Prefix{a4("10.0.2.0"), 24});
    REQUIRE(fib != nullptr);
    CHECK(fib->admin_distance == 110);
    CHECK(fib->proto == netlab::ip::RouteProto::Ospf);
}

TEST_CASE("acceptance 53: a stub area gets a default summary, a totally stub area only that") {
    SECTION("stub") {
        Topology topo;
        build_two_areas(topo, AreaType::Stub);
        REQUIRE(topo.run(200.0).has_value());
        OspfRouter* r2 = topo.router("R2");
        REQUIRE(r2 != nullptr);
        OspfArea* a1 = r2->find_area(a4("0.0.0.1"));
        REQUIRE(a1 != nullptr);
        CHECK(a1->area_type == AreaType::Stub);
        // The default summary, cost = the area's Default Route Information.Metric (1).
        const std::vector<LsaRef>* list = lsas(*r2, a4("0.0.0.1"), LsaType::NetworkSummaryLinks);
        REQUIRE(list != nullptr);
        std::size_t defaults = 0;
        for (const LsaRef& l : *list) {
            if (l->header.link_state_id.is_unspecified()) {
                ++defaults;
                CHECK(l->summary.network_cost == 1);
                CHECK(l->summary.network_mask.is_unspecified());
            }
        }
        CHECK(defaults == 1);
        // Plus the ordinary inter-area summary for the area-0 prefix.
        CHECK(count_summaries(*r2, "0.0.0.1", "10.0.1.0") == 1);
        // The neighbours still came up: both ends agree the area is a stub, so the E bit matches.
        CHECK(count_neighbors(*topo.router("R3"), NeighborState::Full) == 1);
    }
    SECTION("totally stub") {
        Topology topo;
        build_two_areas(topo, AreaType::TotallyStub);
        REQUIRE(topo.run(200.0).has_value());
        OspfRouter* r2 = topo.router("R2");
        REQUIRE(r2 != nullptr);
        const std::vector<LsaRef>* list = lsas(*r2, a4("0.0.0.1"), LsaType::NetworkSummaryLinks);
        REQUIRE(list != nullptr);
        // Exactly one type-3 LSA in total: the default. Nothing else is summarised in.
        CHECK(list->size() == 1);
        CHECK(list->front()->header.link_state_id.is_unspecified());
        CHECK(count_summaries(*r2, "0.0.0.1", "10.0.1.0") == 0);
        CHECK(count_neighbors(*topo.router("R3"), NeighborState::Full) == 1);
    }
}

TEST_CASE("a stub area offers no AS-external header in the database exchange") {
    Topology topo;
    build_two_areas(topo, AreaType::Stub);
    REQUIRE(topo.run(200.0).has_value());
    // R3 is inside the stub area and holds no type-5 LSA at all.
    CHECK(topo.router("R3")->as_external_lsas.empty());
}

TEST_CASE("acceptance 58: only Originate Always originates a default route") {
    SECTION("Originate does nothing") {
        Topology topo;
        NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
        NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2");
        r2.default_route.status = kDefaultRouteOriginate;
        r2.default_route.metric = 7;
        topo.add(r1);
        topo.add(r2);
        topo.connect(Link{"R1", 0, "R2", 0, 1.0});
        REQUIRE(topo.run(120.0).has_value());
        CHECK(topo.router("R2")->as_external_lsas.empty());
        CHECK(topo.router("R1")->as_external_lsas.empty());
    }
    SECTION("Originate Always originates exactly one type-5 LSA with the E bit set") {
        Topology topo;
        NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
        NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2");
        r2.default_route.status = kDefaultRouteOriginateAlways;
        r2.default_route.metric = 7;
        r2.default_route.metric_type = ExternalMetricType::Type2;
        topo.add(r1);
        topo.add(r2);
        topo.connect(Link{"R1", 0, "R2", 0, 1.0});
        REQUIRE(topo.run(120.0).has_value());

        OspfRouter* r2p = topo.router("R2");
        REQUIRE(r2p != nullptr);
        REQUIRE(r2p->as_external_lsas.size() == 1);
        const LsaRef& lsa = r2p->as_external_lsas.front();
        CHECK(lsa->header.link_state_id.is_unspecified());
        CHECK(lsa->external.network_mask.is_unspecified());
        CHECK(lsa->external.network_cost == 7);
        CHECK(lsa->external.type == ExternalMetricType::Type2);
        CHECK(lsa->size_bytes() == 36);
        // The router-LSA was re-originated once with the ASBR bit.
        CHECK((r2p->options & router_lsa_flag::kAsbr) != 0);
        const std::vector<LsaRef>* own = lsas(*r2p, a4("0.0.0.0"), LsaType::RouterLinks);
        REQUIRE(own != nullptr);
        for (const LsaRef& l : *own) {
            if (l->header.router_id == a4("2.2.2.2")) {
                CHECK((l->router.router_options & router_lsa_flag::kAsbr) != 0);
            }
        }
        // R1 received it and installed the default route through R2.
        REQUIRE(topo.router("R1")->as_external_lsas.size() == 1);
        const RteEntry* def = entry_of(*topo.router("R1"), "0.0.0.0", 0);
        REQUIRE(def != nullptr);
        CHECK(def->cost == 7);
        CHECK(def->path_type == PathType::Type2External);
    }
}

TEST_CASE("a configured external route becomes a type-5 LSA and an external entry") {
    Topology topo;
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2");
    ExternalRouteConfig ext;
    ext.prefix = netlab::netaddr::Ipv4Prefix{a4("192.168.5.0"), 24};
    ext.cost = 100;
    ext.metric_type = ExternalMetricType::Type2;
    r2.externals = {ext};
    topo.add(r1);
    topo.add(r2);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(120.0).has_value());

    REQUIRE(topo.router("R2")->as_external_lsas.size() == 1);
    CHECK(topo.router("R2")->as_external_lsas.front()->external.network_cost == 100);
    REQUIRE(topo.router("R1")->as_external_lsas.size() == 1);
    const RteEntry* e = entry_of(*topo.router("R1"), "192.168.5.0", 24);
    REQUIRE(e != nullptr);
    CHECK(e->cost == 100);  // E2: the intra-AS cost is not added
    CHECK(e->path_type == PathType::Type2External);
    REQUIRE(!e->path_list.empty());
    CHECK(e->path_list.front().next_hop == a4("10.0.1.2"));
}

TEST_CASE("an NSSA configuration is refused rather than half-applied") {
    // Spec 10.3: the reference model has no enum value for NSSA, so a GUI that selects it leaves
    // an area that matches none of its comparisons. We refuse the symbol outright.
    CHECK(area_type_from_symbol("Normal") == AreaType::Normal);
    CHECK(area_type_from_symbol("Stub Area") == AreaType::Stub);
    CHECK(area_type_from_symbol("Totally Stub Area") == AreaType::TotallyStub);
    CHECK(!area_type_from_symbol("Not-So-Stubby-Area (NSSA)").has_value());
    CHECK(!area_type_from_symbol("NSSA Totally Stub Area").has_value());
    // And there is no type-7 LSA: the v2 types stop at 5.
    CHECK(lsa_type_valid_v2(5));
    CHECK(!lsa_type_valid_v2(6));
    CHECK(!lsa_type_valid_v2(7));
}
