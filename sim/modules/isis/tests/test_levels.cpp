// Level-1 / level-2 interaction, the SPF, the metric styles, route preference and
// redistribution (spec-isis.md sections 13.4, 14, 15; acceptance tests T-21 to T-27).
#include <cstdio>

#include <catch2/catch_test_macros.hpp>

#include "isisnet.hpp"

using namespace netlab::isis;
using namespace netlab::isis::testing;

namespace {

const Id kArea1 = *Id::from_hex("490001");
const Id kArea2 = *Id::from_hex("490002");

// T-21's topology: L1 (level-1 only) -- L12 (level-1-2) -- L2 (level-2 only). L1 and L12 share
// area 490001; L12 also has a NET in 490002, which is L2's area.
void three_levels(IsisNet& t, bool with_stub = false) {
    std::vector<IfaceSpec> l1_ifaces{p2p("10.0.0.1", "255.255.255.252", Level::L1L2)};
    if (with_stub) l1_ifaces.push_back(bcast("10.1.0.1"));
    t.add("L1", router("1111.1111.1111", l1_ifaces, Level::L1, "49.0001"));
    RouterSpec l12 = router("2222.2222.2222",
                            {p2p("10.0.0.2", "255.255.255.252", Level::L1L2),
                             p2p("10.0.1.1", "255.255.255.252", Level::L1L2)},
                            Level::L1L2, "49.0001");
    l12.extra_nets.push_back("49.0002.2222.2222.2222.00");
    t.add("L12", l12);
    t.add("L2", router("3333.3333.3333", {p2p("10.0.1.2", "255.255.255.252", Level::L1L2)}, Level::L2,
                       "49.0002"));
    t.connect("L1", 0, "L12", 0);
    t.connect("L12", 1, "L2", 0);
}

}  // namespace

TEST_CASE("the three-level topology forms the adjacencies it should") {
    IsisNet t;
    three_levels(t);
    REQUIRE(t.run(sec(15.0)));
    // L1 runs level 1 only, so its circuit was narrowed and it has one FSM.
    CHECK(t.fsm("L1", 0, Level::L1) != nullptr);
    CHECK(t.fsm("L1", 0, Level::L2) == nullptr);
    CHECK(t.fsm("L1", 0, Level::L1)->num_up_neighbors == 1);
    // L12 runs both levels on both circuits.
    CHECK(t.fsm("L12", 0, Level::L1)->num_up_neighbors == 1);  // towards L1
    CHECK(t.fsm("L12", 1, Level::L2)->num_up_neighbors == 1);  // towards L2
    // The crossed levels never come up: L1 sends no level-2 IIH and L2 no level-1 IIH, and the
    // neighbour the ISH created on each stays in Initializing for ever (spec 6.2, 7.3).
    CHECK(t.fsm("L12", 0, Level::L2)->num_up_neighbors == 0);
    CHECK(t.fsm("L12", 1, Level::L1)->num_up_neighbors == 0);
    CHECK(t.system("L12")->areas.size() == 2);
    CHECK(t.errors().empty());
}

TEST_CASE("T-21: a level-1-only router installs a default route, a level-1-2 router does not") {
    IsisNet t;
    three_levels(t);
    REQUIRE(t.run(sec(20.0)));
    const RteEntry* def = t.route("L1", "0.0.0.0/0");
    REQUIRE(def != nullptr);
    CHECK(def->cost == 10);  // the distance to L12
    CHECK(def->rte_type == RteType::L1Internal);
    REQUIRE(def->next_hops.size() == 1);
    CHECK(def->next_hops.front().address == a4("10.0.0.2"));
    // The test is exact equality against Level-1, so L12 installs none (spec 14.2).
    CHECK(t.route("L12", "0.0.0.0/0") == nullptr);
    CHECK(t.route("L2", "0.0.0.0/0") == nullptr);
    CHECK(t.errors().empty());
}

TEST_CASE("T-21: two equal-cost level-1-2 routers give the default route two next hops") {
    IsisNet t;
    t.add("L1", router("1111.1111.1111",
                       {p2p("10.0.0.1", "255.255.255.252", Level::L1L2),
                        p2p("10.0.2.1", "255.255.255.252", Level::L1L2)},
                       Level::L1, "49.0001"));
    RouterSpec l12 = router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1L2)},
                            Level::L1L2, "49.0001");
    l12.extra_nets.push_back("49.0002.2222.2222.2222.00");
    t.add("L12", l12);
    RouterSpec l12b = router("4444.4444.4444", {p2p("10.0.2.2", "255.255.255.252", Level::L1L2)},
                             Level::L1L2, "49.0001");
    l12b.extra_nets.push_back("49.0002.4444.4444.4444.00");
    t.add("L12b", l12b);
    t.connect("L1", 0, "L12", 0);
    t.connect("L1", 1, "L12b", 0);
    REQUIRE(t.run(sec(20.0)));
    const RteEntry* def = t.route("L1", "0.0.0.0/0");
    REQUIRE(def != nullptr);
    CHECK(def->cost == 10);
    CHECK(def->next_hops.size() == 2);
    CHECK(t.errors().empty());
}

TEST_CASE("T-21: the attached indication is unconditional, so an isolated level-2 side still attracts") {
    IsisNet t;
    // L12 has no level-2 neighbour at all: its second interface is not connected to anything.
    t.add("L1", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1L2)}, Level::L1,
                       "49.0001"));
    RouterSpec l12 = router("2222.2222.2222",
                            {p2p("10.0.0.2", "255.255.255.252", Level::L1L2),
                             p2p("10.0.1.1", "255.255.255.252", Level::L2)},
                            Level::L1L2, "49.0001");
    l12.extra_nets.push_back("49.0002.2222.2222.2222.00");
    t.add("L12", l12);
    t.connect("L1", 0, "L12", 0);
    REQUIRE(t.run(sec(20.0)));
    CHECK(t.fsm("L12", 1, Level::L2)->num_up_neighbors == 0);
    const RteEntry* def = t.route("L1", "0.0.0.0/0");
    REQUIRE(def != nullptr);
    CHECK(def->cost == 10);
    CHECK(t.errors().empty());
}

TEST_CASE("T-22: level-2 prefixes are never leaked into level 1") {
    IsisNet t;
    // L2 owns a stub 10.9.0.0/24.
    t.add("L1", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1L2)}, Level::L1,
                       "49.0001"));
    RouterSpec l12 = router("2222.2222.2222",
                            {p2p("10.0.0.2", "255.255.255.252", Level::L1L2),
                             p2p("10.0.1.1", "255.255.255.252", Level::L1L2)},
                            Level::L1L2, "49.0001");
    l12.extra_nets.push_back("49.0002.2222.2222.2222.00");
    t.add("L12", l12);
    // The stub's circuit type has to name a level the system runs: a Level-1-only circuit on a
    // level-2-only system is the misconfiguration of spec 15.1, and the interface is skipped.
    t.add("L2", router("3333.3333.3333",
                       {p2p("10.0.1.2", "255.255.255.252", Level::L1L2),
                        bcast("10.9.0.1", "255.255.255.0", Level::L2)},
                       Level::L2, "49.0002"));
    t.connect("L1", 0, "L12", 0);
    t.connect("L12", 1, "L2", 0);
    REQUIRE(t.run(sec(25.0)));
    // L12 learns the stub as a level-2 internal route at 10 (the link) + 10 (the stub).
    const RteEntry* at_l12 = t.route("L12", "10.9.0.0/24");
    REQUIRE(at_l12 != nullptr);
    CHECK(at_l12->cost == 20);
    CHECK(at_l12->rte_type == RteType::L2Internal);
    // L1 does not learn the prefix at all: only the default route.
    CHECK(t.route("L1", "10.9.0.0/24") == nullptr);
    CHECK(t.route("L1", "0.0.0.0/0") != nullptr);
    // And no level-1 LSP in L1's database mentions it.
    const AreaLspDb* db = lsp_dbase_find(*t.system("L1"), Level::L1);
    REQUIRE(db != nullptr);
    for (const auto& lsp : db->lsps) {
        if (const Tlv* tlv = lsp->find(TlvType::IpIntReachability); tlv != nullptr) {
            for (const IpReach& e : *tlv->reach()) CHECK(e.prefix != p4("10.9.0.0/24"));
        }
    }
    CHECK(t.errors().empty());
}

TEST_CASE("T-23: a level-1-2 router injects its level-1 routes into its level-2 LSP") {
    IsisNet t;
    three_levels(t, /*with_stub=*/true);
    REQUIRE(t.run(sec(25.0)));
    // L12's level-1 cost to L1's stub is 10 across the link plus 10 for the stub interface.
    REQUIRE(t.cost("L12", "10.1.0.0/24").has_value());
    CHECK(*t.cost("L12", "10.1.0.0/24") == 20);
    // Its level-2 LSP carries that prefix with metric 20, which can only come from the level-1
    // route table: a directly advertised interface would carry the interface metric 10.
    const Pdu* l2_lsp = t.lsp("L12", Level::L2, Id::lsp_id(sysid("222222222222"), 0, 0));
    REQUIRE(l2_lsp != nullptr);
    const Tlv* reach = l2_lsp->find(TlvType::IpIntReachability);
    REQUIRE(reach != nullptr);
    bool found = false;
    for (const IpReach& e : *reach->reach()) {
        if (e.prefix != p4("10.1.0.0/24")) continue;
        CHECK(e.metric == 20);
        found = true;
    }
    CHECK(found);
    // So L2's cost to the stub is 10 (to L12) + 20.
    REQUIRE(t.cost("L2", "10.1.0.0/24").has_value());
    CHECK(*t.cost("L2", "10.1.0.0/24") == 30);
    CHECK(t.route("L2", "10.1.0.0/24")->rte_type == RteType::L2Internal);
    CHECK(t.errors().empty());
}

TEST_CASE("T-24: the narrow path metric limit of 1023 cuts a chain off") {
    const auto build = [](IsisNet& t, int style) {
        // A chain of 17 routers, every interface metric 63, every router owning one stub /24.
        for (int i = 1; i <= 17; ++i) {
            std::vector<IfaceSpec> ifaces;
            if (i > 1) {
                IfaceSpec left = p2p("10.0." + std::to_string(i - 1) + ".2", "255.255.255.252", Level::L1);
                left.metric_l1 = 63;
                ifaces.push_back(left);
            }
            if (i < 17) {
                IfaceSpec right = p2p("10.0." + std::to_string(i) + ".1", "255.255.255.252", Level::L1);
                right.metric_l1 = 63;
                ifaces.push_back(right);
            }
            IfaceSpec stub = bcast("10.1." + std::to_string(i) + ".1");
            stub.metric_l1 = 63;
            ifaces.push_back(stub);
            char sysid_buf[32];
            std::snprintf(sysid_buf, sizeof(sysid_buf), "%04d.0000.0001", i);
            RouterSpec r = router(sysid_buf, ifaces, Level::L1);
            r.metric_style_l1 = style;
            r.metric_style_l2 = style;
            r.record_history = false;  // 17 routers for 40 s would be a large trace
            t.add("R" + std::to_string(i), r);
        }
        for (int i = 1; i < 17; ++i) {
            // The right interface of R(i) is its last-but-one; the left of R(i+1) is its first.
            const std::int32_t right = i == 1 ? 0 : 1;
            t.connect("R" + std::to_string(i), right, "R" + std::to_string(i + 1), 0);
        }
    };
    SECTION("Narrow: R16's stub is reachable at 1008 and R17's at 1071 is not") {
        IsisNet t;
        build(t, kMetricStyleNarrow);
        REQUIRE(t.run(sec(40.0)));
        REQUIRE(t.cost("R1", "10.1.16.0/24").has_value());
        CHECK(*t.cost("R1", "10.1.16.0/24") == 1008);  // 15 x 63 + 63
        CHECK(!t.cost("R1", "10.1.17.0/24").has_value());
        CHECK(t.system("R1")->max_path_metric(Level::L1) == kMaxPathMetricNarrow);
        CHECK(t.errors().empty());
    }
    SECTION("Wide: both are reachable") {
        IsisNet t;
        build(t, kMetricStyleWide);
        REQUIRE(t.run(sec(40.0)));
        REQUIRE(t.cost("R1", "10.1.16.0/24").has_value());
        CHECK(*t.cost("R1", "10.1.16.0/24") == 1008);
        REQUIRE(t.cost("R1", "10.1.17.0/24").has_value());
        CHECK(*t.cost("R1", "10.1.17.0/24") == 1071);
        CHECK(t.errors().empty());
    }
    SECTION("Both behaves exactly as Narrow, because the test is equality against Wide") {
        IsisNet t;
        build(t, kMetricStyleBoth);
        REQUIRE(t.run(sec(40.0)));
        CHECK(!t.system("R1")->wide_metrics(Level::L1));
        CHECK(t.system("R1")->max_path_metric(Level::L1) == kMaxPathMetricNarrow);
        CHECK(!t.cost("R1", "10.1.17.0/24").has_value());
        CHECK(t.errors().empty());
    }
}

TEST_CASE("T-25: a configured metric above the limit is clamped and logged once") {
    SECTION("Narrow clamps 100 to 63 with one configuration warning") {
        IsisNet t;
        IfaceSpec f = p2p("10.0.0.1", "255.255.255.252", Level::L1);
        f.metric_l1 = 100;
        RouterSpec a = router("1111.1111.1111", {f}, Level::L1);
        a.metric_style_l1 = kMetricStyleNarrow;
        t.add("A", a);
        REQUIRE(t.run(sec(11.0)));
        CHECK(t.fsm("A", 0, Level::L1)->metric == 63);
        CHECK(t.system("A")->log.count(LogKind::IntfMetricTooLarge) == 1);
    }
    SECTION("Wide accepts 100 with no entry") {
        IsisNet t;
        IfaceSpec f = p2p("10.0.0.1", "255.255.255.252", Level::L1);
        f.metric_l1 = 100;
        t.add("A", router("1111.1111.1111", {f}, Level::L1));
        REQUIRE(t.run(sec(11.0)));
        CHECK(t.fsm("A", 0, Level::L1)->metric == 100);
        CHECK(t.system("A")->log.count(LogKind::IntfMetricTooLarge) == 0);
    }
    SECTION("Wide clamps 20000000 to 16777215 with one entry") {
        IsisNet t;
        IfaceSpec f = p2p("10.0.0.1", "255.255.255.252", Level::L1);
        f.metric_l1 = 20000000;
        t.add("A", router("1111.1111.1111", {f}, Level::L1));
        REQUIRE(t.run(sec(11.0)));
        CHECK(t.fsm("A", 0, Level::L1)->metric == kMaxLinkMetricWide);
        CHECK(t.system("A")->log.count(LogKind::IntfMetricTooLarge) == 1);
    }
}

TEST_CASE("T-26: route preference is level-1 internal, then level-2 internal, then external") {
    // One level-1-2 router with three point-to-point interfaces whose peers do not run IS-IS,
    // so every adjacency and every LSP comes from an injection and the test controls the costs.
    IsisNet t;
    RouterSpec r = router("1111.1111.1111",
                          {p2p("10.0.0.1", "255.255.255.252", Level::L1),
                           p2p("10.0.1.1", "255.255.255.252", Level::L2),
                           p2p("10.0.2.1", "255.255.255.252", Level::L2)},
                          Level::L1L2, "49.0001");
    t.add("R", r);
    // The level-1 neighbour X advertises 10.9.0.0/24 at metric 90, so R's level-1 cost is 100.
    t.inject("R", 0, 10.0, make_ish(sysid("222222222222")));
    t.inject("R", 0, 10.0, make_p2p_iih(sysid("222222222222"), Level::L1, {kArea1}, a4("10.0.0.2")));
    SystemNeighbor to_r;
    to_r.nbr_id = Id::nbr_id(sysid("111111111111"));
    to_r.metric = 10;
    t.inject("R", 0, 12.0,
             make_lsp(sysid("222222222222"), Level::L1, 1, {kArea1}, {to_r},
                      {IpReach{p4("10.9.0.0/24"), 90, 0, false}}));
    // The level-2 neighbour Y advertises the same prefix at metric 0, so the level-2 cost is 10,
    // and also as an external route at metric 1, which would come to 11.
    t.inject("R", 1, 10.0, make_ish(sysid("333333333333")));
    t.inject("R", 1, 10.0, make_p2p_iih(sysid("333333333333"), Level::L2, {kArea1}, a4("10.0.1.2")));
    Pdu y_lsp = make_lsp(sysid("333333333333"), Level::L2, 1, {kArea1}, {to_r},
                         {IpReach{p4("10.9.0.0/24"), 0, 0, false}});
    y_lsp.append(TlvType::IpExtReachability, std::vector<IpReach>{IpReach{p4("10.8.0.0/24"), 1, 0, false}});
    t.inject("R", 1, 12.0, y_lsp);
    REQUIRE(t.run(sec(20.0)));
    // Both levels computed a route to 10.9.0.0/24; the level-1 one wins although it costs ten
    // times as much (spec 14.4).
    const RteEntry* e = t.route("R", "10.9.0.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->rte_type == RteType::L1Internal);
    CHECK(e->cost == 100);
    // The external prefix is reachable at distance-to-advertiser plus the advertised metric.
    const RteEntry* ext = t.route("R", "10.8.0.0/24");
    REQUIRE(ext != nullptr);
    CHECK(ext->rte_type == RteType::External);
    CHECK(ext->cost == 11);
    CHECK(t.errors().empty());
}

TEST_CASE("T-26: two equal-cost level-2 paths merge into one entry with two next hops") {
    IsisNet t;
    t.add("R", router("1111.1111.1111",
                      {p2p("10.0.1.1", "255.255.255.252", Level::L2),
                       p2p("10.0.2.1", "255.255.255.252", Level::L2)},
                      Level::L2, "49.0001"));
    SystemNeighbor to_r;
    to_r.nbr_id = Id::nbr_id(sysid("111111111111"));
    to_r.metric = 10;
    t.inject("R", 0, 10.0, make_ish(sysid("333333333333")));
    t.inject("R", 0, 10.0, make_p2p_iih(sysid("333333333333"), Level::L2, {kArea1}, a4("10.0.1.2")));
    t.inject("R", 1, 10.0, make_ish(sysid("444444444444")));
    t.inject("R", 1, 10.0, make_p2p_iih(sysid("444444444444"), Level::L2, {kArea1}, a4("10.0.2.2")));
    t.inject("R", 0, 12.0,
             make_lsp(sysid("333333333333"), Level::L2, 1, {kArea1}, {to_r},
                      {IpReach{p4("10.9.0.0/24"), 0, 0, false}}));
    t.inject("R", 1, 12.0,
             make_lsp(sysid("444444444444"), Level::L2, 1, {kArea1}, {to_r},
                      {IpReach{p4("10.9.0.0/24"), 0, 0, false}}));
    REQUIRE(t.run(sec(20.0)));
    const RteEntry* e = t.route("R", "10.9.0.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->cost == 10);
    CHECK(e->next_hops.size() == 2);
    CHECK(t.errors().empty());
}

TEST_CASE("T-27: redistributed routes become external reachability in the level-2 LSP") {
    IsisNet t;
    RedistConfig redist;
    redist.enabled = true;
    redist.default_metric = -1;  // `Not Configured`, so the attribute's own 20 is used
    RedistProtoConfig statics;
    statics.protocol = "Static";
    statics.enabled = true;
    statics.metric = -1;  // `Use Default Metric`
    redist.protocols.push_back(statics);
    RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L2)}, Level::L2,
                          "49.0001");
    a.redist = redist;
    t.add("A", a);
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L2)}, Level::L2,
                      "49.0001"));
    t.connect("A", 0, "B", 0);
    // Five static routes appear in A's IP table at t = 20, after IS-IS has registered as a
    // redistribution target.
    for (int i = 0; i < 5; ++i) {
        t.install_route("A", 20.0, "10.5." + std::to_string(i) + ".0/24", "10.0.0.2", 0);
    }
    REQUIRE(t.run(sec(19.0)));
    CHECK(t.system("A")->ext_routes.empty());
    REQUIRE(t.run(sec(21.0)));
    REQUIRE(t.system("A")->ext_routes.size() == 5);
    for (const IpReach& e : t.system("A")->ext_routes) CHECK(e.metric == 20);
    // A's level-2 LSP carries them as an IP External Reachability TLV with five entries.
    const Pdu* lsp = t.lsp("A", Level::L2, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(lsp != nullptr);
    const Tlv* ext = lsp->find(TlvType::IpExtReachability);
    REQUIRE(ext != nullptr);
    REQUIRE(ext->reach() != nullptr);
    CHECK(ext->reach()->size() == 5);
    // Our length formula: 5 x (4 + 24/8) + 2 = 37 bytes (spec 9.4; the OPNET number has to be
    // measured, see T-27 and correction 24.8).
    CHECK(ext->len == 37);
    // B, ten away, installs all five as external routes at cost 30.
    REQUIRE(t.run(sec(22.0)));
    for (int i = 0; i < 5; ++i) {
        const std::string prefix = "10.5." + std::to_string(i) + ".0/24";
        const RteEntry* e = t.route("B", prefix);
        REQUIRE(e != nullptr);
        CHECK(e->rte_type == RteType::External);
        CHECK(e->cost == 30);
    }
    CHECK(t.errors().empty());
}

TEST_CASE("T-27: withdrawing a redistributed route shrinks the TLV again") {
    IsisNet t;
    RedistConfig redist;
    redist.enabled = true;
    RedistProtoConfig statics;
    statics.protocol = "Static";
    statics.enabled = true;
    statics.metric = 20;
    redist.protocols.push_back(statics);
    RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L2)}, Level::L2,
                          "49.0001");
    a.redist = redist;
    t.add("A", a);
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L2)}, Level::L2,
                      "49.0001"));
    t.connect("A", 0, "B", 0);
    for (int i = 0; i < 5; ++i) {
        t.install_route("A", 20.0, "10.5." + std::to_string(i) + ".0/24", "10.0.0.2", 0);
    }
    t.withdraw_route("A", 30.0, "10.5.2.0/24");
    REQUIRE(t.run(sec(22.0)));
    CHECK(t.system("A")->ext_routes.size() == 5);
    REQUIRE(t.run(sec(32.0)));
    CHECK(t.system("A")->ext_routes.size() == 4);
    const Pdu* lsp = t.lsp("A", Level::L2, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(lsp != nullptr);
    REQUIRE(lsp->find(TlvType::IpExtReachability) != nullptr);
    CHECK(lsp->find(TlvType::IpExtReachability)->reach()->size() == 4);
    CHECK(t.route("B", "10.5.2.0/24") == nullptr);
    CHECK(t.route("B", "10.5.1.0/24") != nullptr);
    CHECK(t.errors().empty());
}

TEST_CASE("T-27: a route that appears before the IS-IS start time is still redistributed") {
    IsisNet t;
    RedistConfig redist;
    redist.enabled = true;
    RedistProtoConfig statics;
    statics.protocol = "Static";
    statics.enabled = true;
    statics.metric = 20;
    redist.protocols.push_back(statics);
    RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L2)}, Level::L2,
                          "49.0001");
    a.redist = redist;
    t.add("A", a);
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L2)}, Level::L2,
                      "49.0001"));
    t.connect("A", 0, "B", 0);
    // The route appears at t = 5, before the IS-IS start time of 10: the interrupt arrives while
    // the root is still in `Wait`, where it is handled at once instead of being parked.
    t.install_route("A", 5.0, "10.7.0.0/24", "10.0.0.2", 0);
    REQUIRE(t.run(sec(6.0)));
    REQUIRE(t.system("A")->ext_routes.size() == 1);
    REQUIRE(t.run(sec(15.0)));
    const Pdu* lsp = t.lsp("A", Level::L2, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(lsp != nullptr);
    REQUIRE(lsp->find(TlvType::IpExtReachability) != nullptr);
    CHECK(lsp->find(TlvType::IpExtReachability)->reach()->size() == 1);
    const RteEntry* e = t.route("B", "10.7.0.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->cost == 30);
    CHECK(t.errors().empty());
}

TEST_CASE("T-27: with redistribution disabled the TLV is absent entirely") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L2)}, Level::L2,
                      "49.0001"));
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L2)}, Level::L2,
                      "49.0001"));
    t.connect("A", 0, "B", 0);
    for (int i = 0; i < 5; ++i) {
        t.install_route("A", 20.0, "10.5." + std::to_string(i) + ".0/24", "10.0.0.2", 0);
    }
    REQUIRE(t.run(sec(25.0)));
    CHECK(t.system("A")->ext_routes.empty());
    const Pdu* lsp = t.lsp("A", Level::L2, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(lsp != nullptr);
    CHECK(lsp->find(TlvType::IpExtReachability) == nullptr);
    CHECK(t.errors().empty());
}
