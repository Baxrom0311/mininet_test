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

// ---- the summary-LSA flush pass (spec 9.7, 10.4) ----------------------------------------------

namespace {

// R1 (area 0) -- R2 (ABR, area 0 and 1) -- R3 (area 1) -- R4 (area 1).
void build_two_areas_four(Topology& topo) {
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    r1.areas = {Ipv4Address{}};
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}, {"10.0.2.1", "255.255.255.0"}}, "2.2.2.2");
    r2.areas = {Ipv4Address{}, a4("0.0.0.1")};
    NodeSpec r3 = p2p_router("R3", {{"10.0.2.2", "255.255.255.0"}, {"10.0.3.1", "255.255.255.0"}}, "3.3.3.3");
    r3.areas = {a4("0.0.0.1"), a4("0.0.0.1")};
    NodeSpec r4 = p2p_router("R4", {{"10.0.3.2", "255.255.255.0"}}, "4.4.4.4");
    r4.areas = {a4("0.0.0.1")};
    topo.add(r1);
    topo.add(r2);
    topo.add(r3);
    topo.add(r4);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    topo.connect(Link{"R2", 1, "R3", 0, 1.0});
    topo.connect(Link{"R3", 1, "R4", 0, 1.0});
}

// Every type-3 LSA for `lsid` in `area` that is still alive (not MaxAge-flushed).
std::size_t live_summaries(OspfRouter& r, std::string_view area, std::string_view lsid) {
    const std::vector<LsaRef>* list = lsas(r, a4(area), LsaType::NetworkSummaryLinks);
    if (list == nullptr) return 0;
    return static_cast<std::size_t>(std::count_if(list->begin(), list->end(), [lsid](const LsaRef& l) {
        return l && l->header.link_state_id == a4(lsid) && l->header.age != kMaxAge;
    }));
}

}  // namespace

TEST_CASE("an ABR withdraws the summary of a destination that has gone away") {
    Topology topo;
    build_two_areas_four(topo);
    REQUIRE(topo.run(150.0, false).has_value());

    // While the area-1 tail is intact, R2 summarises it into the backbone and R1 uses the route.
    OspfRouter* r1 = topo.router("R1");
    OspfRouter* r2 = topo.router("R2");
    REQUIRE(r1 != nullptr);
    REQUIRE(r2 != nullptr);
    CHECK(live_summaries(*r2, "0.0.0.0", "10.0.3.0") == 1);
    const RteEntry* before = entry_of(*r1, "10.0.3.0", 24);
    REQUIRE(before != nullptr);
    CHECK(before->cost == 30);

    // Cut R3 -- R4. The destination disappears from R2's own table ...
    topo.set_link_state("R3", 1, "R4", 0, false, 151.0);
    REQUIRE(topo.run(400.0).has_value());
    CHECK(entry_of(*r2, "10.0.3.0", 24) == nullptr);

    // ... and the summary that described it must not survive in the backbone, or every other
    // area keeps a route to a prefix R2 can no longer reach: a permanent blackhole, because
    // OPNET never ages an LSA out with time (spec 8.4).
    CHECK(live_summaries(*r2, "0.0.0.0", "10.0.3.0") == 0);
    CHECK(entry_of(*r1, "10.0.3.0", 24) == nullptr);
    const netlab::ip::ModuleData* ip = topo.ip_data("R1");
    REQUIRE(ip != nullptr);
    CHECK(ip->fib.find(netlab::netaddr::Ipv4Prefix{a4("10.0.3.0"), 24}) == nullptr);
    // The one remaining area-1 prefix is still summarised, so the flush is selective.
    CHECK(live_summaries(*r2, "0.0.0.0", "10.0.2.0") == 1);
}

TEST_CASE("an ABR in a steady state stops re-originating its summaries") {
    Topology topo;
    build_two_areas(topo);
    REQUIRE(topo.run(150.0, false).has_value());

    OspfRouter* r1 = topo.router("R1");
    OspfRouter* r2 = topo.router("R2");
    REQUIRE(r1 != nullptr);
    REQUIRE(r2 != nullptr);
    auto seq_of = [](OspfRouter& r, std::string_view area, std::string_view lsid) {
        const std::vector<LsaRef>* list = lsas(r, a4(area), LsaType::NetworkSummaryLinks);
        REQUIRE(list != nullptr);
        for (const LsaRef& l : *list) {
            if (l && l->header.link_state_id == a4(lsid)) return l->header.sequence_num;
        }
        return std::int32_t{-1};
    };
    const std::uint64_t runs_r2 = r2->spf_runs;
    const std::uint64_t runs_r1 = r1->spf_runs;
    const std::int32_t seq = seq_of(*r2, "0.0.0.0", "10.0.2.0");
    CHECK(seq >= 0);
    CHECK(runs_r2 > 0);

    // Nothing changes in the network for another 250 s. Installing a summary this router
    // originated itself must not dirty its own routing table, or the ABR re-originates the whole
    // summary set once per SPF hold interval for the rest of the run and the sequence numbers,
    // the LSA Origination Rate and anything built on them grow with the run length.
    REQUIRE(topo.run(400.0).has_value());
    CHECK(r2->spf_runs == runs_r2);
    CHECK(r1->spf_runs == runs_r1);
    CHECK(seq_of(*r2, "0.0.0.0", "10.0.2.0") == seq);
    CHECK(r2->table.next_sched_time == netlab::SimTime{});
}

TEST_CASE("the routing table does not depend on the order of the configured areas") {
    // R1 reaches R2 twice: over the backbone in two hops (cost 20) and over area 1 in one hop
    // (cost 10). R3 sits behind R2 in area 2, so R1 learns 10.0.3.0/24 from R2's backbone
    // summary, costed against R1's own entry for R2.
    auto build = [](Topology& topo, bool backbone_first) {
        NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}, {"10.0.2.1", "255.255.255.0"}}, "1.1.1.1");
        r1.areas = {Ipv4Address{}, a4("0.0.0.1")};
        r1.area_configs = backbone_first
                              ? std::vector<AreaConfig>{AreaConfig{Ipv4Address{}}, AreaConfig{a4("0.0.0.1")}}
                              : std::vector<AreaConfig>{AreaConfig{a4("0.0.0.1")}, AreaConfig{Ipv4Address{}}};
        NodeSpec rx = p2p_router("RX", {{"10.0.1.2", "255.255.255.0"}, {"10.0.4.1", "255.255.255.0"}}, "5.5.5.5");
        rx.areas = {Ipv4Address{}, Ipv4Address{}};
        NodeSpec r2 = p2p_router("R2",
                                 {{"10.0.4.2", "255.255.255.0"},
                                  {"10.0.2.2", "255.255.255.0"},
                                  {"10.0.3.1", "255.255.255.0"}},
                                 "2.2.2.2");
        r2.areas = {Ipv4Address{}, a4("0.0.0.1"), a4("0.0.0.2")};
        NodeSpec r3 = p2p_router("R3", {{"10.0.3.2", "255.255.255.0"}}, "3.3.3.3");
        r3.areas = {a4("0.0.0.2")};
        topo.add(r1);
        topo.add(rx);
        topo.add(r2);
        topo.add(r3);
        topo.connect(Link{"R1", 0, "RX", 0, 1.0});
        topo.connect(Link{"RX", 1, "R2", 0, 1.0});
        topo.connect(Link{"R1", 1, "R2", 1, 1.0});
        topo.connect(Link{"R2", 2, "R3", 0, 1.0});
    };
    auto abr_entry = [](const OspfRouter& r) -> const RteEntry* {
        for (const RteEntry& e : r.table.current) {
            if (e.route_dest_type == RouteDestType::Abr && e.dest_prefix.length() == 32 &&
                e.dest_prefix.network() == a4("2.2.2.2")) {
                return &e;
            }
        }
        return nullptr;
    };

    int abr_cost[2] = {-1, -1};
    int inter_cost[2] = {-1, -1};
    for (int variant = 0; variant < 2; ++variant) {
        Topology topo;
        build(topo, variant == 0);
        REQUIRE(topo.run(250.0).has_value());
        OspfRouter* r1 = topo.router("R1");
        REQUIRE(r1 != nullptr);
        const RteEntry* abr = abr_entry(*r1);
        REQUIRE(abr != nullptr);
        abr_cost[variant] = abr->cost;
        const RteEntry* inter = entry_of(*r1, "10.0.3.0", 24);
        REQUIRE(inter != nullptr);
        CHECK(inter->path_type == PathType::InterArea);
        inter_cost[variant] = inter->cost;
    }
    // The same network with the same metrics must give the same table whichever order the areas
    // were configured in -- and the cheaper of the two intra-area paths must be the one kept.
    CHECK(abr_cost[0] == 10);
    CHECK(abr_cost[1] == 10);
    CHECK(inter_cost[0] == 20);
    CHECK(inter_cost[1] == 20);
}

// ---- external route selection (spec 10.6 / RFC 2328 16.4 (6)) ---------------------------------

namespace {

// R1 -- R2 -- R3, one area, with R1 and R3 both announcing the same external prefix. Every link
// costs 10, so R2's entry for either ASBR costs 10.
// `r1_first` decides which ASBR starts OSPF first, and so which of the two type-5 LSAs reaches
// R2 first and sits earlier in its router-wide AS-external list. Every selection rule is asserted
// for both orders, because the answer must be a function of the network and not of arrival order.
void build_two_asbrs(Topology& topo, ExternalMetricType r1_type, int r1_cost, ExternalMetricType r3_type,
                     int r3_cost, bool r1_first = true) {
    const netlab::netaddr::Ipv4Prefix ext{a4("172.16.0.0"), 16};
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    r1.externals = {ExternalRouteConfig{ext, r1_cost, r1_type, Ipv4Address{}}};
    r1.start_time = r1_first ? 5.0 : 45.0;
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}, {"10.0.2.1", "255.255.255.0"}}, "2.2.2.2");
    NodeSpec r3 = p2p_router("R3", {{"10.0.2.2", "255.255.255.0"}}, "3.3.3.3");
    r3.externals = {ExternalRouteConfig{ext, r3_cost, r3_type, Ipv4Address{}}};
    r3.start_time = r1_first ? 45.0 : 5.0;
    topo.add(r1);
    topo.add(r2);
    topo.add(r3);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    topo.connect(Link{"R2", 1, "R3", 0, 1.0});
}

}  // namespace

TEST_CASE("with two ASBRs announcing one prefix the cheaper external route wins") {
    // Both E2, so the cost is the advertised metric and nothing is added to it. R3 is much
    // cheaper. Whichever type-5 LSA happens to sit last in the router-wide list, the answer must
    // be the same: the candidate is compared against the entry, never written over it.
    SECTION("R3 cheaper") {
        for (const bool r1_first : {true, false}) {
            Topology topo;
            build_two_asbrs(topo, ExternalMetricType::Type2, 100, ExternalMetricType::Type2, 5, r1_first);
            REQUIRE(topo.run(300.0).has_value());
            const RteEntry* e = entry_of(*topo.router("R2"), "172.16.0.0", 16);
            REQUIRE(e != nullptr);
            CHECK(e->cost == 5);
            CHECK(e->path_type == PathType::Type2External);
            REQUIRE(e->path_list.size() == 1);
            CHECK(e->path_list.front().next_hop == a4("10.0.2.2"));
        }
    }
    SECTION("R1 cheaper") {
        for (const bool r1_first : {true, false}) {
            Topology topo;
            build_two_asbrs(topo, ExternalMetricType::Type2, 5, ExternalMetricType::Type2, 100, r1_first);
            REQUIRE(topo.run(300.0).has_value());
            const RteEntry* e = entry_of(*topo.router("R2"), "172.16.0.0", 16);
            REQUIRE(e != nullptr);
            CHECK(e->cost == 5);
            REQUIRE(e->path_list.size() == 1);
            CHECK(e->path_list.front().next_hop == a4("10.0.1.1"));
        }
    }
}

TEST_CASE("a type-1 external beats a type-2 external, and equal costs give both exits") {
    SECTION("E1 preferred over a dearer E2") {
        // R1 announces E1 metric 5, so its true cost is the ASBR cost 10 plus 5 = 15; R3
        // announces E2 metric 100, which costs 100.
        for (const bool r1_first : {true, false}) {
            Topology topo;
            build_two_asbrs(topo, ExternalMetricType::Type1, 5, ExternalMetricType::Type2, 100, r1_first);
            REQUIRE(topo.run(300.0).has_value());
            const RteEntry* e = entry_of(*topo.router("R2"), "172.16.0.0", 16);
            REQUIRE(e != nullptr);
            CHECK(e->cost == 15);
            CHECK(e->path_type == PathType::Type1External);
            REQUIRE(e->path_list.size() == 1);
            CHECK(e->path_list.front().next_hop == a4("10.0.1.1"));
        }
    }
    SECTION("E1 preferred over a cheaper E2 as well") {
        // The hard direction: R3's E2 costs 5 while R1's E1 costs 10 + 100 = 110. RFC 2328
        // 16.4 (6) (b) prefers the type-1 path whatever the costs are, and the answer must not
        // turn on which of the two type-5 LSAs reached R2 first.
        for (const bool r1_first : {true, false}) {
            Topology topo;
            build_two_asbrs(topo, ExternalMetricType::Type1, 100, ExternalMetricType::Type2, 5, r1_first);
            REQUIRE(topo.run(300.0).has_value());
            const RteEntry* e = entry_of(*topo.router("R2"), "172.16.0.0", 16);
            REQUIRE(e != nullptr);
            CHECK(e->cost == 110);
            CHECK(e->path_type == PathType::Type1External);
            REQUIRE(e->path_list.size() == 1);
            CHECK(e->path_list.front().next_hop == a4("10.0.1.1"));
        }
    }
    SECTION("equal cost: the prefix inherits both ASBRs' next hops") {
        for (const bool r1_first : {true, false}) {
            Topology topo;
            build_two_asbrs(topo, ExternalMetricType::Type2, 7, ExternalMetricType::Type2, 7, r1_first);
            REQUIRE(topo.run(300.0).has_value());
            const RteEntry* e = entry_of(*topo.router("R2"), "172.16.0.0", 16);
            REQUIRE(e != nullptr);
            CHECK(e->cost == 7);
            REQUIRE(e->path_list.size() == 2);
            std::vector<Ipv4Address> hops;
            for (const RtePath& p : e->path_list) hops.push_back(p.next_hop);
            CHECK(std::find(hops.begin(), hops.end(), a4("10.0.1.1")) != hops.end());
            CHECK(std::find(hops.begin(), hops.end(), a4("10.0.2.2")) != hops.end());
        }
    }
}

TEST_CASE("a configured external route row originates nothing at start") {
    // Spec 10.7 item 1: an `External Route Information` row is read with the rest of the
    // attribute tree. It puts a type-5 LSA on the router-wide AS-external list and a separate
    // copy on the static list, and sets the ASBR option bit -- nothing more. It does not install
    // the LSA into an area's database, does not flood it and does not re-originate a router-LSA
    // before any interface is up. Each of those would burn LSA sequence numbers and write
    // `LSA Installation Rate` samples that the reference never writes, shifting every later
    // sequence number on this router relative to a capture.
    Topology topo;
    const netlab::netaddr::Ipv4Prefix ext{a4("172.16.0.0"), 16};
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    r1.externals = {ExternalRouteConfig{ext, 20, ExternalMetricType::Type2, Ipv4Address{}}};
    topo.add(r1);
    topo.add(p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2"));
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(200.0).has_value());

    OspfRouter* a = topo.router("R1");
    REQUIRE(a != nullptr);
    // One type-5 LSA on the router-wide list and one independent copy on the static list: the
    // reference keeps two objects, so ageing the installed instance cannot mutate the copy
    // re-origination reads back.
    REQUIRE(a->as_external_lsas.size() == 1);
    REQUIRE(a->static_as_external_lsas.size() == 1);
    CHECK(a->as_external_lsas.front().get() != a->static_as_external_lsas.front().get());
    CHECK(a->as_external_lsas.front()->header.link_state_id == a4("172.16.0.0"));
    // The ASBR bit was set at read time, so the very first router-LSA already carries the E bit.
    CHECK(a->is_asbr());
    const std::vector<LsaRef>* mine = lsas(*a, Ipv4Address{}, LsaType::RouterLinks);
    REQUIRE(mine != nullptr);
    const LsaRef* self = nullptr;
    for (const LsaRef& l : *mine) {
        if (l && l->header.router_id == a4("1.1.1.1")) self = &l;
    }
    REQUIRE(self != nullptr);
    CHECK(((*self)->router.router_options & router_lsa_flag::kAsbr) != 0);
    // The one type-5 LSA took sequence number 0 when the row was read.
    CHECK(a->as_external_lsas.front()->header.sequence_num == 0);

    // The differential: the identical network without the row. The configured row must add
    // exactly one LSA creation (its own type-5, which takes sequence number 0 and shifts every
    // later number by one) and not a single installation.
    Topology plain;
    plain.add(p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1"));
    plain.add(p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2"));
    plain.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(plain.run(200.0).has_value());
    OspfRouter* b = plain.router("R1");
    REQUIRE(b != nullptr);
    const std::vector<LsaRef>* theirs = lsas(*b, Ipv4Address{}, LsaType::RouterLinks);
    REQUIRE(theirs != nullptr);
    const LsaRef* plain_self = nullptr;
    for (const LsaRef& l : *theirs) {
        if (l && l->header.router_id == a4("1.1.1.1")) plain_self = &l;
    }
    REQUIRE(plain_self != nullptr);
    CHECK((*self)->header.sequence_num == (*plain_self)->header.sequence_num + 1);
    CHECK(a->lsas_installed == b->lsas_installed);

    // And the route still reaches the neighbour: the type-5 LSA travels in the database summary
    // of the first exchange (spec 6.6), not in a flood at start time.
    const RteEntry* e = entry_of(*topo.router("R2"), "172.16.0.0", 16);
    REQUIRE(e != nullptr);
    CHECK(e->cost == 20);
    CHECK(e->path_type == PathType::Type2External);
}
