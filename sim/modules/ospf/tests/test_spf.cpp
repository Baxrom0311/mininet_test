// The SPF calculation, its schedule, and the inter-area and external passes, driven on
// hand-built databases (spec-ospf.md sections 9.6 - 9.8, 10.5, 10.6; acceptance tests 41-43,
// 47-52).
#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "netlab/ospf/processes.hpp"
#include "ospffix.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

// Our router, one point-to-point interface to 2.2.2.2, and whatever LSAs a test installs.
struct SpfFixture {
    OspfModuleData md;
    OspfRouter router;
    OspfInterface* intf = nullptr;
    OspfNeighbor* nbr = nullptr;

    explicit SpfFixture(int cost = 10) {
        router.module_data = &md;
        router.router_id = a4("1.1.1.1");
        router.ospf_active = true;
        router.spf_calc_delay = 5.0;
        router.spf_hold_time = 10.0;
        (void)router.ensure_area(Ipv4Address{}, AreaType::Normal, 1);
        auto i = std::make_unique<OspfInterface>();
        i->router = &router;
        i->parent_area = router.areas.front().get();
        i->interface_address = a4("10.0.1.1");
        i->interface_mask = a4("255.255.255.0");
        i->interface_type = InterfaceType::PtToPt;
        i->oper_state = InterfaceState::PtToPt;
        i->cost = cost;
        i->interface_num = 0;
        intf = i.get();
        router.interfaces.push_back(std::move(i));
        router.areas.front()->interfaces.push_back(intf);
        auto n = std::make_unique<OspfNeighbor>();
        n->interface = intf;
        n->nbr_id = a4("2.2.2.2");
        n->ip_address = a4("10.0.1.2");
        n->state = NeighborState::Full;
        nbr = n.get();
        intf->neighbors.push_back(std::move(n));
    }

    OspfArea& area() { return *router.areas.front(); }

    // The peer's router-LSA: a point-to-point link back to us plus the shared stub, and
    // optionally one more stub network at `far_cost`.
    void install_peer_lsa(bool abr, bool asbr, int cost, const char* far_net = nullptr, int far_cost = 10) {
        auto lsa = std::make_shared<Lsa>();
        lsa->header = lsa_header_create(LsaType::RouterLinks, a4("2.2.2.2"), a4("2.2.2.2"),
                                        router.next_lsa_seq());
        if (abr) lsa->router.router_options |= router_lsa_flag::kAbr;
        if (asbr) lsa->router.router_options |= router_lsa_flag::kAsbr;
        RouterLink back;
        back.link_id = a4("1.1.1.1");
        back.link_data = a4("10.0.1.2");
        back.link_type = RouterLinkType::PointToPoint;
        back.link_cost = cost;
        lsa->router.links.push_back(back);
        if (far_net != nullptr) {
            RouterLink stub;
            stub.link_id = a4(far_net);
            stub.link_data = a4("255.255.255.0");
            stub.link_type = RouterLinkType::StubNet;
            stub.link_cost = far_cost;
            lsa->router.links.push_back(stub);
        }
        lsa_install(area(), lsa);
    }

    void install_summary(LsaType t, const char* lsid, const char* mask, int cost,
                         const char* adv = "2.2.2.2") {
        auto lsa = std::make_shared<Lsa>();
        lsa->header = lsa_header_create(t, a4(adv), a4(lsid), router.next_lsa_seq());
        lsa->summary.network_mask = a4(mask);
        lsa->summary.network_cost = cost;
        lsa_install(area(), lsa);
    }

    void install_external(const char* lsid, const char* mask, int cost, ExternalMetricType type,
                          const char* fwd = "0.0.0.0", const char* adv = "2.2.2.2") {
        auto lsa = std::make_shared<Lsa>();
        lsa->header = lsa_header_create(LsaType::AsExternalLinks, a4(adv), a4(lsid), router.next_lsa_seq());
        lsa->external.network_mask = a4(mask);
        lsa->external.network_cost = cost;
        lsa->external.type = type;
        lsa->external.forwarding_address = a4(fwd);
        lsa_install(area(), lsa);
    }

    void originate_own() {
        std::vector<LsaRef> flood;
        (void)area_router_links_lsa_originate(area(), flood, true);
    }

    const RteEntry* entry(const char* net, unsigned len, RouteDestType t = RouteDestType::Network) const {
        return router.table.find(netlab::netaddr::Ipv4Prefix{a4(net), len}, t);
    }
};

}  // namespace

TEST_CASE("the SPF tree becomes routes: our own subnet and the network behind the peer") {
    auto fx = std::make_shared<SpfFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->originate_own();
        fx->install_peer_lsa(false, false, 10, "10.0.2.0", 10);
        routing_table_calc(fx->router);
        CHECK(fx->router.spf_runs == 1);
        const RteEntry* own = fx->entry("10.0.1.0", 24);
        REQUIRE(own != nullptr);
        CHECK(own->cost == 10);
        CHECK(own->path_type == PathType::IntraArea);
        const RteEntry* far = fx->entry("10.0.2.0", 24);
        REQUIRE(far != nullptr);
        CHECK(far->cost == 20);
        REQUIRE(far->path_list.size() == 1);
        CHECK(far->path_list.front().next_hop == a4("10.0.1.2"));
        CHECK(far->path_list.front().out_intf_index == 0);
        // Acceptance 46: a plain router is no destination, so there is no 2.2.2.2/32 entry.
        CHECK(fx->entry("2.2.2.2", 32, RouteDestType::Abr) == nullptr);
        CHECK(fx->entry("2.2.2.2", 32, RouteDestType::Asbr) == nullptr);
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("acceptance 47: an ABR gets one host entry, and the same entry carries ASBR too") {
    auto fx = std::make_shared<SpfFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->originate_own();
        fx->install_peer_lsa(true, false, 10, "10.0.2.0", 10);
        routing_table_calc(fx->router);
        const RteEntry* abr = fx->entry("2.2.2.2", 32, RouteDestType::Abr);
        REQUIRE(abr != nullptr);
        CHECK(abr->route_dest_type == RouteDestType::Abr);
        CHECK(abr->additional_route_dest_type == RouteDestType::Invalid);
        CHECK(abr->cost == 10);
        std::size_t host_entries = 0;
        for (const RteEntry& e : fx->router.table.current) {
            if (e.dest_prefix.length() == 32) ++host_entries;
        }
        CHECK(host_entries == 1);
    });
    script.emplace_back(20.0, [fx] {
        // Both bits: still one entry, now carrying the additional destination type.
        fx->install_peer_lsa(true, true, 10, "10.0.2.0", 10);
        fx->router.table.dirty_flag = true;
        routing_table_calc(fx->router);
        const RteEntry* abr = fx->entry("2.2.2.2", 32, RouteDestType::Abr);
        REQUIRE(abr != nullptr);
        CHECK(abr->route_dest_type == RouteDestType::Abr);
        CHECK(abr->additional_route_dest_type == RouteDestType::Asbr);
        std::size_t host_entries = 0;
        for (const RteEntry& e : fx->router.table.current) {
            if (e.dest_prefix.length() == 32) ++host_entries;
        }
        CHECK(host_entries == 1);
    });
    (void)in_process_at(std::move(script), 30.0);
}

TEST_CASE("acceptance 48: a destination with no usable next hop is not installed") {
    auto fx = std::make_shared<SpfFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->install_peer_lsa(false, false, 10, "10.0.2.0", 10);
        // Our own router-LSA names an interface address we do not own, so the first-hop edge of
        // everything behind the peer yields no next hop: those entries are created at infinity
        // (spec 9.8) and the "clear invalid entries" pass then drops them.
        auto own = std::make_shared<Lsa>();
        own->header = lsa_header_create(LsaType::RouterLinks, a4("1.1.1.1"), a4("1.1.1.1"),
                                        fx->router.next_lsa_seq());
        RouterLink p2p;
        p2p.link_id = a4("2.2.2.2");
        p2p.link_data = a4("192.168.99.9");  // not one of our addresses
        p2p.link_type = RouterLinkType::PointToPoint;
        p2p.link_cost = 10;
        own->router.links.push_back(p2p);
        RouterLink stub;
        stub.link_id = a4("10.0.1.0");
        stub.link_data = a4("255.255.255.0");
        stub.link_type = RouterLinkType::StubNet;
        stub.link_cost = 10;
        own->router.links.push_back(stub);
        lsa_install(fx->area(), own);
        routing_table_calc(fx->router);
        CHECK(fx->entry("10.0.2.0", 24) == nullptr);
        // Our own connected subnet is unaffected.
        CHECK(fx->entry("10.0.1.0", 24) != nullptr);
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("acceptance 43: a clean table is not recalculated") {
    auto fx = std::make_shared<SpfFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->originate_own();
        fx->install_peer_lsa(false, false, 10, "10.0.2.0", 10);
        routing_table_calc(fx->router);
        CHECK(fx->router.spf_runs == 1);
        const std::size_t entries = fx->router.table.current.size();
        CHECK(!fx->router.table.dirty_flag);
        routing_table_calc(fx->router);
        CHECK(fx->router.spf_runs == 1);  // nothing happened
        CHECK(fx->router.table.current.size() == entries);
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("acceptance 49: an inter-area route costs the ABR's cost plus the summary's") {
    auto fx = std::make_shared<SpfFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->originate_own();
        fx->install_peer_lsa(true, false, 10, "10.0.2.0", 10);
        fx->install_summary(LsaType::NetworkSummaryLinks, "172.16.0.0", "255.255.0.0", 25);
        routing_table_calc(fx->router);
        const RteEntry* inter = fx->entry("172.16.0.0", 16);
        REQUIRE(inter != nullptr);
        CHECK(inter->cost == 35);
        CHECK(inter->path_type == PathType::InterArea);
        CHECK(fx->router.table.admin_for(PathType::InterArea) == 110);
        REQUIRE(inter->path_list.size() == 1);
        CHECK(inter->path_list.front().next_hop == a4("10.0.1.2"));
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("a summary this router originated itself is never used") {
    auto fx = std::make_shared<SpfFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->originate_own();
        fx->install_peer_lsa(true, false, 10, "10.0.2.0", 10);
        fx->install_summary(LsaType::NetworkSummaryLinks, "172.17.0.0", "255.255.0.0", 25, "1.1.1.1");
        routing_table_calc(fx->router);
        CHECK(fx->entry("172.17.0.0", 16) == nullptr);
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("acceptance 57: an ABR with no backbone attachment computes no inter-area routes") {
    auto fx = std::make_shared<SpfFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        // Move the only interface into area 1 and add a second area, so the router is an ABR
        // with no area 0 at all.
        OspfArea* a1 = fx->router.ensure_area(a4("0.0.0.1"), AreaType::Normal, 1);
        OspfArea* a2 = fx->router.ensure_area(a4("0.0.0.2"), AreaType::Normal, 1);
        fx->router.areas.erase(fx->router.areas.begin());  // drop the backbone
        fx->router.backbone_area = nullptr;
        fx->intf->parent_area = a1;
        a1->interfaces.push_back(fx->intf);
        auto second = std::make_unique<OspfInterface>();
        second->router = &fx->router;
        second->parent_area = a2;
        second->interface_address = a4("10.0.9.1");
        second->interface_mask = a4("255.255.255.0");
        second->oper_state = InterfaceState::Waiting;
        second->cost = 10;
        second->interface_num = 1;
        a2->interfaces.push_back(second.get());
        fx->router.interfaces.push_back(std::move(second));
        CHECK(fx->router.is_abr());
        std::vector<LsaRef> flood;
        (void)area_router_links_lsa_originate(*a1, flood, true);
        auto peer = std::make_shared<Lsa>();
        peer->header = lsa_header_create(LsaType::RouterLinks, a4("2.2.2.2"), a4("2.2.2.2"),
                                         fx->router.next_lsa_seq());
        peer->router.router_options |= router_lsa_flag::kAbr;
        RouterLink back;
        back.link_id = a4("1.1.1.1");
        back.link_data = a4("10.0.1.2");
        back.link_type = RouterLinkType::PointToPoint;
        back.link_cost = 10;
        peer->router.links.push_back(back);
        lsa_install(*a1, peer);
        auto summary = std::make_shared<Lsa>();
        summary->header = lsa_header_create(LsaType::NetworkSummaryLinks, a4("2.2.2.2"), a4("172.16.0.0"),
                                            fx->router.next_lsa_seq());
        summary->summary.network_mask = a4("255.255.0.0");
        summary->summary.network_cost = 25;
        lsa_install(*a1, summary);
        fx->router.table.dirty_flag = true;
        routing_table_calc(fx->router);
        CHECK(fx->entry("172.16.0.0", 16) == nullptr);
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("acceptance 50: E1 adds the intra-AS cost and E2 does not") {
    auto fx = std::make_shared<SpfFixture>(30);  // the ASBR is 30 away
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->originate_own();
        fx->install_peer_lsa(false, true, 30, "10.0.2.0", 10);
        fx->install_external("192.168.0.0", "255.255.255.0", 100, ExternalMetricType::Type1);
        routing_table_calc(fx->router);
        const RteEntry* asbr = fx->entry("2.2.2.2", 32, RouteDestType::Asbr);
        REQUIRE(asbr != nullptr);
        CHECK(asbr->cost == 30);
        const RteEntry* e = fx->entry("192.168.0.0", 24);
        REQUIRE(e != nullptr);
        CHECK(e->cost == 130);
        CHECK(e->path_type == PathType::Type1External);
        CHECK(fx->router.table.admin_for(PathType::Type1External) == 110);
    });
    (void)in_process_at(std::move(script), 3.0);

    auto fx2 = std::make_shared<SpfFixture>(30);
    ScheduledProcess::Script s2;
    s2.emplace_back(1.0, [fx2] {
        fx2->originate_own();
        fx2->install_peer_lsa(false, true, 30, "10.0.2.0", 10);
        fx2->install_external("192.168.0.0", "255.255.255.0", 100, ExternalMetricType::Type2);
        routing_table_calc(fx2->router);
        const RteEntry* e = fx2->entry("192.168.0.0", 24);
        REQUIRE(e != nullptr);
        CHECK(e->cost == 100);  // the intra-AS cost is NOT added
        CHECK(e->path_type == PathType::Type2External);
    });
    (void)in_process_at(std::move(s2), 3.0);
}

TEST_CASE("acceptance 51: a non-zero forwarding address is costed instead of the ASBR") {
    // The interface costs 3 and the peer's far stub 4, so the route to the forwarding address
    // costs 7 while the ASBR itself is 3 away.
    auto fx = std::make_shared<SpfFixture>(3);
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->originate_own();
        fx->install_peer_lsa(false, true, 3, "10.0.2.0", 4);
        fx->install_external("192.168.0.0", "255.255.255.0", 100, ExternalMetricType::Type1,
                             "10.0.2.5");
        routing_table_calc(fx->router);
        REQUIRE(fx->entry("10.0.2.0", 24) != nullptr);
        CHECK(fx->entry("10.0.2.0", 24)->cost == 7);
        const RteEntry* e = fx->entry("192.168.0.0", 24);
        REQUIRE(e != nullptr);
        CHECK(e->cost == 107);
    });
    (void)in_process_at(std::move(script), 3.0);

    auto fx2 = std::make_shared<SpfFixture>(3);
    ScheduledProcess::Script s2;
    s2.emplace_back(1.0, [fx2] {
        fx2->originate_own();
        fx2->install_peer_lsa(false, true, 3, "10.0.2.0", 4);
        fx2->install_external("192.168.0.0", "255.255.255.0", 100, ExternalMetricType::Type2,
                              "10.0.2.5");
        routing_table_calc(fx2->router);
        const RteEntry* e = fx2->entry("192.168.0.0", 24);
        REQUIRE(e != nullptr);
        CHECK(e->cost == 100);
    });
    (void)in_process_at(std::move(s2), 3.0);
}

TEST_CASE("acceptance 52: an AS-external LSA this router advertised contributes nothing") {
    auto fx = std::make_shared<SpfFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->originate_own();
        fx->install_peer_lsa(false, true, 10, "10.0.2.0", 10);
        fx->install_external("192.168.0.0", "255.255.255.0", 100, ExternalMetricType::Type2, "0.0.0.0",
                             "1.1.1.1");
        routing_table_calc(fx->router);
        CHECK(fx->entry("192.168.0.0", 24) == nullptr);
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("an external route whose ASBR is unreachable is not installed") {
    auto fx = std::make_shared<SpfFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->originate_own();
        fx->install_peer_lsa(false, false, 10, "10.0.2.0", 10);  // no ASBR bit anywhere
        fx->install_external("192.168.0.0", "255.255.255.0", 100, ExternalMetricType::Type2, "0.0.0.0",
                             "9.9.9.9");
        routing_table_calc(fx->router);
        CHECK(fx->entry("192.168.0.0", 24) == nullptr);
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("acceptance 41: the LSA-driven SPF schedule obeys Delay and Hold Time") {
    auto fx = std::make_shared<SpfFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        // A child process gives the router a handle the scheduler can post to.
        auto h = kp::op_pro_create("ospf_test_scheduled", nullptr);
        REQUIRE(h.has_value());
        fx->router.proc_handle = *h;
    });
    script.emplace_back(100.0, [fx] {
        fx->router.table.last_calc_time = netlab::SimTime{};
        fx->router.table.next_sched_time = netlab::SimTime{};
        lsa_spf_calc_schedule(fx->router);
        CHECK(fx->router.table.next_sched_time.seconds() == 105.0);
    });
    script.emplace_back(106.0, [fx] {
        // The 105 calculation has run: last_calc 105, nothing pending. Hold Time dominates the
        // Delay, so the next one is at 115 and not at 111.
        fx->router.table.last_calc_time = netlab::SimTime::from_seconds(105.0);
        fx->router.table.next_sched_time = netlab::SimTime{};
        lsa_spf_calc_schedule(fx->router);
        CHECK(fx->router.table.next_sched_time.seconds() == 115.0);
    });
    script.emplace_back(120.0, [fx] {
        fx->router.table.last_calc_time = netlab::SimTime::from_seconds(115.0);
        fx->router.table.next_sched_time = netlab::SimTime{};
        lsa_spf_calc_schedule(fx->router);
        CHECK(fx->router.table.next_sched_time.seconds() == 125.0);
    });
    script.emplace_back(140.0, [fx] {
        // Well past the hold time: the plain Delay applies.
        fx->router.table.last_calc_time = netlab::SimTime::from_seconds(125.0);
        fx->router.table.next_sched_time = netlab::SimTime{};
        lsa_spf_calc_schedule(fx->router);
        CHECK(fx->router.table.next_sched_time.seconds() == 145.0);
    });
    script.emplace_back(150.0, [fx] {
        // A pending calculation is never rescheduled.
        fx->router.table.next_sched_time = netlab::SimTime::from_seconds(160.0);
        lsa_spf_calc_schedule(fx->router);
        CHECK(fx->router.table.next_sched_time.seconds() == 160.0);
    });
    (void)in_process_at(std::move(script), 200.0);
}

TEST_CASE("acceptance 42: in periodic style the period is Hold Time and Delay is ignored") {
    auto fx = std::make_shared<SpfFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        auto h = kp::op_pro_create("ospf_test_scheduled", nullptr);
        REQUIRE(h.has_value());
        fx->router.proc_handle = *h;
        fx->router.spf_calc_delay = -1.0;  // the periodic marker
        fx->router.spf_hold_time = 10.0;
    });
    script.emplace_back(50.0, [fx] {
        // The LSA-driven scheduler does nothing at all in periodic style.
        fx->router.table.next_sched_time = netlab::SimTime{};
        lsa_spf_calc_schedule(fx->router);
        CHECK(fx->router.table.next_sched_time == netlab::SimTime{});
        // The calculation itself schedules the next one at now + Hold Time.
        routing_table_calc(fx->router);
        CHECK(fx->router.table.next_sched_time.seconds() == 60.0);
    });
    (void)in_process_at(std::move(script), 70.0);
}
