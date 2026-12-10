// LSA content, origination, the MinLSInterval guard, ageing and the MaxAge rules
// (spec-ospf.md sections 8.4 - 8.8, 8.14; acceptance tests 13, 31, 34-39, 55).
#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "netlab/ospf/processes.hpp"
#include "ospffix.hpp"
#include "ospfnet.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

// A router with one area and interfaces the test places in whatever state it needs, so the
// router-LSA and network-LSA builders can be exercised directly.
struct LsaFixture {
    OspfModuleData md;
    OspfRouter router;

    explicit LsaFixture(std::string_view id, AreaType type = AreaType::Normal) {
        router.module_data = &md;
        router.router_id = a4(id);
        router.ospf_active = true;
        (void)router.ensure_area(Ipv4Address{}, type, 1);
    }

    OspfArea& area() { return *router.areas.front(); }

    OspfInterface& add_iface(std::string_view addr, std::string_view mask, InterfaceState st,
                             InterfaceType type = InterfaceType::Broadcast, int cost = 10) {
        auto i = std::make_unique<OspfInterface>();
        i->router = &router;
        i->parent_area = &area();
        i->interface_address = a4(addr);
        i->interface_mask = a4(mask);
        i->interface_type = type;
        i->oper_state = st;
        i->cost = cost;
        i->interface_num = static_cast<std::int32_t>(router.interfaces.size());
        OspfInterface* raw = i.get();
        router.interfaces.push_back(std::move(i));
        area().interfaces.push_back(raw);
        return *raw;
    }

    OspfInterface& add_loopback(std::string_view addr, std::string_view mask) {
        auto i = std::make_unique<OspfInterface>();
        i->router = &router;
        i->parent_area = &area();
        i->interface_address = a4(addr);
        i->interface_mask = a4(mask);
        i->cost = 1;
        OspfInterface* raw = i.get();
        router.interfaces.push_back(std::move(i));
        area().loopbacks.push_back(raw);
        return *raw;
    }

    OspfNeighbor& add_neighbor(OspfInterface& intf, std::string_view id, std::string_view addr,
                               NeighborState st) {
        auto n = std::make_unique<OspfNeighbor>();
        n->interface = &intf;
        n->nbr_id = a4(id);
        n->ip_address = a4(addr);
        n->state = st;
        OspfNeighbor* raw = n.get();
        intf.neighbors.push_back(std::move(n));
        return *raw;
    }
};

}  // namespace

TEST_CASE("acceptance 13: a loopback stub link costs 1, or 0 for one vendor string") {
    (void)in_process([] {
        LsaFixture f("1.1.1.1");
        f.add_loopback("192.168.1.1", "255.255.255.255");
        const LsaRef lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        REQUIRE(lsa->router.links.size() == 1);
        CHECK(lsa->router.links.front().link_type == RouterLinkType::StubNet);
        CHECK(lsa->router.links.front().link_id == a4("192.168.1.1"));
        CHECK(lsa->router.links.front().link_data == a4("255.255.255.255"));
        CHECK(lsa->router.links.front().link_cost == 1);
    });
    (void)in_process([] {
        LsaFixture f("1.1.1.1");
        f.md.vendor_name = "Juniper Networks";
        f.add_loopback("192.168.1.1", "255.255.255.255");
        const LsaRef lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        REQUIRE(lsa->router.links.size() == 1);
        CHECK(lsa->router.links.front().link_cost == 0);
    });
    (void)in_process([] {
        // Any other vendor string keeps cost 1: the comparison is literal.
        LsaFixture f("1.1.1.1");
        f.md.vendor_name = "Juniper";
        f.add_loopback("192.168.1.1", "255.255.255.255");
        const LsaRef lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        CHECK(lsa->router.links.front().link_cost == 1);
    });
}

TEST_CASE("acceptance 31: the point-to-multipoint stub entry is own address / 255.255.255.255 / 0") {
    (void)in_process([] {
        LsaFixture f("1.1.1.1");
        OspfInterface& i =
            f.add_iface("10.0.0.1", "255.255.255.0", InterfaceState::PtToPt, InterfaceType::PtToMultiPt, 7);
        f.add_neighbor(i, "2.2.2.2", "10.0.0.2", NeighborState::Full);
        const LsaRef lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        REQUIRE(lsa->router.links.size() == 2);
        CHECK(lsa->router.links[0].link_type == RouterLinkType::PointToPoint);
        CHECK(lsa->router.links[0].link_id == a4("2.2.2.2"));
        CHECK(lsa->router.links[0].link_data == a4("10.0.0.1"));
        CHECK(lsa->router.links[0].link_cost == 7);
        const RouterLink& stub = lsa->router.links[1];
        CHECK(stub.link_type == RouterLinkType::StubNet);
        CHECK(stub.link_id == a4("10.0.0.1"));             // own address, not the network
        CHECK(stub.link_data == a4("255.255.255.255"));
        CHECK(stub.link_cost == 0);                        // cost 0, not the interface cost
    });
    (void)in_process([] {
        // A plain point-to-point interface uses the masked network and the interface cost.
        LsaFixture f("1.1.1.1");
        OspfInterface& i =
            f.add_iface("10.0.0.1", "255.255.255.0", InterfaceState::PtToPt, InterfaceType::PtToPt, 7);
        f.add_neighbor(i, "2.2.2.2", "10.0.0.2", NeighborState::Full);
        const LsaRef lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        REQUIRE(lsa->router.links.size() == 2);
        CHECK(lsa->router.links[1].link_id == a4("10.0.0.0"));
        CHECK(lsa->router.links[1].link_data == a4("255.255.255.0"));
        CHECK(lsa->router.links[1].link_cost == 7);
    });
}

TEST_CASE("acceptance 32: with no Full neighbour a transit interface advertises a stub link") {
    (void)in_process([] {
        LsaFixture f("1.1.1.1");
        OspfInterface& i = f.add_iface("10.0.0.1", "255.255.255.0", InterfaceState::DrOther);
        i.dr_intf_addr = a4("10.0.0.3");
        f.add_neighbor(i, "2.2.2.2", "10.0.0.2", NeighborState::TwoWay);
        const LsaRef lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        REQUIRE(lsa->router.links.size() == 1);
        CHECK(lsa->router.links.front().link_type == RouterLinkType::StubNet);
        CHECK(lsa->router.links.front().link_id == a4("10.0.0.0"));
        // The Waiting state produces exactly the same entry.
        i.oper_state = InterfaceState::Waiting;
        const LsaRef waiting = area_router_links_lsa_create(f.area(), true);
        REQUIRE(waiting);
        CHECK(waiting->router.links.front().link_type == RouterLinkType::StubNet);
        CHECK(waiting->router.links.front().link_id == a4("10.0.0.0"));
    });
}

TEST_CASE("acceptance 34: a network-LSA needs state DR and a Full neighbour") {
    (void)in_process([] {
        LsaFixture f("1.1.1.1");
        OspfInterface& i = f.add_iface("10.0.0.1", "255.255.255.0", InterfaceState::Backup);
        f.add_neighbor(i, "2.2.2.2", "10.0.0.2", NeighborState::Full);
        CHECK(!interface_network_links_lsa_create(i, true));  // Backup
        i.oper_state = InterfaceState::DrOther;
        CHECK(!interface_network_links_lsa_create(i, true));  // DR Other
        i.oper_state = InterfaceState::Dr;
        CHECK(interface_network_links_lsa_create(i, true));   // DR with a Full neighbour
        i.neighbors.front()->state = NeighborState::TwoWay;
        CHECK(!interface_network_links_lsa_create(i, true));  // DR with no Full neighbour
    });
}

TEST_CASE("acceptance 35 and 55: the router-LSA option bits") {
    (void)in_process([] {
        LsaFixture f("1.1.1.1");
        f.add_iface("10.0.0.1", "255.255.255.0", InterfaceState::DrOther);
        LsaRef lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        CHECK(lsa->router.router_options == 0);
        // A second area with an interface makes this router an ABR, so the B bit is set.
        OspfArea* second = f.router.ensure_area(a4("0.0.0.1"), AreaType::Normal, 1);
        auto extra = std::make_unique<OspfInterface>();
        extra->router = &f.router;
        extra->parent_area = second;
        extra->interface_address = a4("10.0.1.1");
        extra->interface_mask = a4("255.255.255.0");
        extra->oper_state = InterfaceState::DrOther;
        second->interfaces.push_back(extra.get());
        f.router.interfaces.push_back(std::move(extra));
        lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        CHECK((lsa->router.router_options & router_lsa_flag::kAbr) != 0);
        CHECK((lsa->router.router_options & router_lsa_flag::kAsbr) == 0);
        // Making it an ASBR sets the E bit in a Normal area...
        f.router.options |= router_lsa_flag::kAsbr;
        lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        CHECK((lsa->router.router_options & router_lsa_flag::kAsbr) != 0);
        // ... and acceptance 55: never in a Stub or Totally Stub area.
        f.area().area_type = AreaType::Stub;
        lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        CHECK((lsa->router.router_options & router_lsa_flag::kAsbr) == 0);
        f.area().area_type = AreaType::TotallyStub;
        lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        CHECK((lsa->router.router_options & router_lsa_flag::kAsbr) == 0);
    });
}

TEST_CASE("a stopped OSPF process originates no router-LSA at all") {
    (void)in_process([] {
        LsaFixture f("1.1.1.1");
        f.add_iface("10.0.0.1", "255.255.255.0", InterfaceState::DrOther);
        f.router.ospf_active = false;
        CHECK(!area_router_links_lsa_create(f.area(), true));
        OspfInterface& i = *f.router.interfaces.front();
        i.oper_state = InterfaceState::Dr;
        f.add_neighbor(i, "2.2.2.2", "10.0.0.2", NeighborState::Full);
        CHECK(!interface_network_links_lsa_create(i, true));
    });
}

TEST_CASE("a Down interface contributes no link entry") {
    (void)in_process([] {
        LsaFixture f("1.1.1.1");
        f.add_iface("10.0.0.1", "255.255.255.0", InterfaceState::Down);
        f.add_iface("10.0.1.1", "255.255.255.0", InterfaceState::Waiting);
        const LsaRef lsa = area_router_links_lsa_create(f.area(), true);
        REQUIRE(lsa);
        REQUIRE(lsa->router.links.size() == 1);
        CHECK(lsa->router.links.front().link_id == a4("10.0.1.0"));
    });
}

TEST_CASE("acceptance 36: MinLSInterval suppresses a second origination and schedules one later") {
    auto fx = std::make_shared<LsaFixture>("1.1.1.1");
    auto counts = std::make_shared<std::vector<std::size_t>>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->add_iface("10.0.0.1", "255.255.255.0", InterfaceState::Waiting);
        std::vector<LsaRef> flood;
        CHECK(area_router_links_lsa_originate(fx->area(), flood, false));
        CHECK(flood.size() == 1);
    });
    script.emplace_back(3.0, [fx, counts] {
        // Two seconds later, inside MinLSInterval: nothing is originated, the instance is
        // marked for replacement and a regeneration is scheduled for install + 5 s.
        std::vector<LsaRef> flood;
        CHECK(!area_router_links_lsa_originate(fx->area(), flood, false));
        CHECK(flood.empty());
        REQUIRE(fx->area().router_lsas.size() == 1);
        CHECK(fx->area().router_lsas.front()->replace);
        counts->push_back(fx->router.lsas_originated);
    });
    script.emplace_back(9.0, [fx, counts] {
        // The regeneration has run by now: exactly one further LSA.
        counts->push_back(fx->router.lsas_originated);
        REQUIRE(fx->area().router_lsas.size() == 1);
        CHECK(!fx->area().router_lsas.front()->replace);
    });
    (void)in_process_at(std::move(script), 12.0);
    REQUIRE(counts->size() == 2);
    CHECK((*counts)[0] == 1);  // the suppressed request originated nothing
    CHECK((*counts)[1] == 2);  // the regeneration produced the second one
}

TEST_CASE("acceptance 37: an LSA is never aged by time and never refreshed") {
    Topology topo;
    topo.add(p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1"));
    topo.add(p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2"));
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(4000.0).has_value());
    OspfRouter* r1 = topo.router("R1");
    REQUIRE(r1 != nullptr);
    const std::vector<LsaRef>* list = lsas(*r1, a4("0.0.0.0"), LsaType::RouterLinks);
    REQUIRE(list != nullptr);
    REQUIRE(list->size() == 2);
    for (const LsaRef& l : *list) {
        // Only hop count x TransmitDelay: never 3600, never anywhere near it.
        CHECK(l->header.age < 10);
        CHECK(l->header.age != kMaxAge);
    }
    // A handful of LSAs for the whole 4000 s run: no 30-minute refresh anywhere.
    CHECK(r1->lsas_originated < 10);
    CHECK(topo.router("R2")->lsas_originated < 10);
}

TEST_CASE("acceptance 38: flooding ages an LSA by one TransmitDelay per hop") {
    Topology topo;
    const char* addrs[5][2] = {{"10.0.1.1", ""},
                               {"10.0.1.2", "10.0.2.1"},
                               {"10.0.2.2", "10.0.3.1"},
                               {"10.0.3.2", "10.0.4.1"},
                               {"10.0.4.2", ""}};
    for (int k = 0; k < 5; ++k) {
        std::vector<std::pair<std::string, std::string>> ifs;
        ifs.emplace_back(addrs[k][0], "255.255.255.0");
        if (addrs[k][1][0] != '\0') ifs.emplace_back(addrs[k][1], "255.255.255.0");
        const std::string id = std::to_string(k + 1) + "." + std::to_string(k + 1) + "." +
                               std::to_string(k + 1) + "." + std::to_string(k + 1);
        topo.add(p2p_router("R" + std::to_string(k + 1), ifs, id));
    }
    for (int k = 0; k < 4; ++k) {
        const std::int32_t a_if = k == 0 ? 0 : 1;
        topo.connect(Link{"R" + std::to_string(k + 1), a_if, "R" + std::to_string(k + 2), 0, 1.0});
    }
    REQUIRE(topo.run(200.0).has_value());

    // R1's own router-LSA, as each router sees it: age = (hops) * (int)TransmitDelay = hops.
    for (int k = 1; k <= 5; ++k) {
        OspfRouter* r = topo.router("R" + std::to_string(k));
        REQUIRE(r != nullptr);
        const std::vector<LsaRef>* list = lsas(*r, a4("0.0.0.0"), LsaType::RouterLinks);
        REQUIRE(list != nullptr);
        CHECK(list->size() == 5);
        const LsaRef* r1_lsa = nullptr;
        for (const LsaRef& l : *list) {
            if (l->header.router_id == a4("1.1.1.1")) r1_lsa = &l;
        }
        REQUIRE(r1_lsa != nullptr);
        // R1's own copy was incremented once per interface it flooded out of (one here); every
        // further hop adds one more.
        CHECK((*r1_lsa)->header.age >= k - 1);
        CHECK((*r1_lsa)->header.age <= k);
    }
}

TEST_CASE("acceptance 38: a fractional TransmitDelay is truncated to whole seconds") {
    Topology topo;
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2");
    r1.transmit_delay = 1.9;
    r2.transmit_delay = 1.9;
    topo.add(r1);
    topo.add(r2);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(120.0).has_value());
    const std::vector<LsaRef>* list = lsas(*topo.router("R2"), a4("0.0.0.0"), LsaType::RouterLinks);
    REQUIRE(list != nullptr);
    const LsaRef* r1_lsa = nullptr;
    for (const LsaRef& l : *list) {
        if (l->header.router_id == a4("1.1.1.1")) r1_lsa = &l;
    }
    REQUIRE(r1_lsa != nullptr);
    // (int)1.9 == 1 per hop, so one hop gives 1 and not 2.
    CHECK((*r1_lsa)->header.age == 1);
}

TEST_CASE("acceptance 39: a flush sets the age to MaxAge and the purge removes it") {
    auto fx = std::make_shared<LsaFixture>("1.1.1.1");
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->add_iface("10.0.0.1", "255.255.255.0", InterfaceState::Waiting);
        std::vector<LsaRef> flood;
        CHECK(area_router_links_lsa_originate(fx->area(), flood, true));
        REQUIRE(fx->area().router_lsas.size() == 1);
        lsa_flush(fx->area(), fx->area().router_lsas.front());
        CHECK(fx->area().router_lsas.front()->header.age == kMaxAge);
    });
    script.emplace_back(2.0, [fx] {
        // One neighbour is in Loading, so the purge a neighbour schedules on reaching Full
        // (spec 6.9) declines to run and the MaxAge LSA stays in the database.
        OspfInterface& i = *fx->router.interfaces.front();
        OspfNeighbor& n = fx->add_neighbor(i, "2.2.2.2", "10.0.0.2", NeighborState::Loading);
        neighbor_max_age_lsa_handle(n);
        CHECK(fx->area().router_lsas.size() == 1);
    });
    script.emplace_back(3.0, [fx] {
        // Once nothing is exchanging, the same hand-over purges it.
        OspfNeighbor& n = *fx->router.interfaces.front()->neighbors.front();
        n.state = NeighborState::Full;
        neighbor_max_age_lsa_handle(n);
        CHECK(fx->area().router_lsas.empty());
    });
    script.emplace_back(4.0, [fx] {
        // A MaxAge LSA on a retransmission list survives the purge.
        std::vector<LsaRef> flood;
        CHECK(area_router_links_lsa_originate(fx->area(), flood, true));
        REQUIRE(fx->area().router_lsas.size() == 1);
        const LsaRef lsa = fx->area().router_lsas.front();
        lsa->header.age = kMaxAge;
        neighbor_lsa_rxmt_add(*fx->router.interfaces.front()->neighbors.front(), lsa);
        CHECK(lsa->rxmt_count == 1);
        lsa_max_age_purge(fx->router);
        CHECK(fx->area().router_lsas.size() == 1);
        (void)neighbor_lsa_rxmt_remove(*fx->router.interfaces.front()->neighbors.front(), lsa->header);
        CHECK(lsa->rxmt_count == 0);
        lsa_max_age_purge(fx->router);
        CHECK(fx->area().router_lsas.empty());
    });
    (void)in_process_at(std::move(script), 6.0);
}

TEST_CASE("acceptance 29: a Backup interface acknowledges nothing from a router that is neither DR nor BDR") {
    auto fx = std::make_shared<LsaFixture>("1.1.1.1");
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        OspfInterface& i = fx->add_iface("10.0.0.1", "255.255.255.0", InterfaceState::Backup);
        i.dr_id = a4("5.5.5.5");
        i.backup_dr_id = a4("1.1.1.1");  // we are the BDR
        OspfNeighbor& sender = fx->add_neighbor(i, "2.2.2.2", "10.0.0.2", NeighborState::Full);
        auto lsa = std::make_shared<Lsa>();
        lsa->header = lsa_header_create(LsaType::RouterLinks, a4("2.2.2.2"), a4("2.2.2.2"),
                                        fx->router.next_lsa_seq());
        FloodContext ctx;
        ctx.rcvd_nbr = &sender;
        ctx.self_orig = false;
        ctx.received_from_dr = false;  // the sender is neither DR nor BDR
        CHECK(!interface_flood(fx->area(), i, lsa, ctx));
        CHECK(i.delayed_ack_list.empty());
        CHECK(sender.acks_direct == 0);
    });
    script.emplace_back(2.0, [fx] {
        // With a second adjacent neighbour the LSA goes on its retransmission list, and the
        // Backup interface still acknowledges nothing and still floods nothing.
        OspfInterface& i = *fx->router.interfaces.front();
        OspfNeighbor& other = fx->add_neighbor(i, "3.3.3.3", "10.0.0.3", NeighborState::Full);
        OspfNeighbor& sender = *i.neighbors.front();
        auto lsa = std::make_shared<Lsa>();
        lsa->header = lsa_header_create(LsaType::RouterLinks, a4("2.2.2.2"), a4("2.2.2.2"),
                                        fx->router.next_lsa_seq());
        FloodContext ctx;
        ctx.rcvd_nbr = &sender;
        ctx.received_from_dr = false;
        CHECK(!interface_flood(fx->area(), i, lsa, ctx));
        CHECK(other.ls_transmit_list.size() == 1);
        CHECK(i.delayed_ack_list.empty());
        CHECK(sender.acks_direct == 0);
    });
    script.emplace_back(3.0, [fx] {
        // Acceptance 28: the same interface, but the LSA came from the DR -- one delayed ack.
        OspfInterface& i = *fx->router.interfaces.front();
        OspfNeighbor& dr = fx->add_neighbor(i, "5.5.5.5", "10.0.0.5", NeighborState::Full);
        auto lsa = std::make_shared<Lsa>();
        lsa->header = lsa_header_create(LsaType::RouterLinks, a4("5.5.5.5"), a4("5.5.5.5"),
                                        fx->router.next_lsa_seq());
        FloodContext ctx;
        ctx.rcvd_nbr = &dr;
        ctx.received_from_dr = true;
        CHECK(!interface_flood(fx->area(), i, lsa, ctx));
        CHECK(i.delayed_ack_list.size() == 1);
        CHECK(dr.acks_direct == 0);
    });
    script.emplace_back(4.0, [fx] {
        // A DR Other interface with other adjacent neighbours floods the LSA onward and
        // acknowledges nothing from this path: the flood itself is the acknowledgement the
        // sender needs, and §8.15 only acknowledges when the LSA went on nobody's
        // retransmission list or when it came from the DR or the BDR.
        OspfInterface& i = *fx->router.interfaces.front();
        i.oper_state = InterfaceState::DrOther;
        i.delayed_ack_list.clear();
        OspfNeighbor& sender = *i.neighbors.front();
        auto lsa = std::make_shared<Lsa>();
        lsa->header = lsa_header_create(LsaType::RouterLinks, a4("2.2.2.2"), a4("2.2.2.2"),
                                        fx->router.next_lsa_seq());
        FloodContext ctx;
        ctx.rcvd_nbr = &sender;
        ctx.received_from_dr = false;
        CHECK(interface_flood(fx->area(), i, lsa, ctx));
        CHECK(i.delayed_ack_list.empty());
        CHECK(sender.acks_direct == 0);
    });
    script.emplace_back(5.0, [fx] {
        // The same interface with the sender as its ONLY adjacent neighbour: nothing goes on a
        // retransmission list, so this one is delayed-acknowledged.
        OspfInterface& i = *fx->router.interfaces.front();
        i.delayed_ack_list.clear();
        for (const auto& n : i.neighbors) {
            if (n->nbr_id != a4("2.2.2.2")) n->state = NeighborState::TwoWay;
        }
        OspfNeighbor& sender = *i.neighbors.front();
        auto lsa = std::make_shared<Lsa>();
        lsa->header = lsa_header_create(LsaType::RouterLinks, a4("2.2.2.2"), a4("2.2.2.2"),
                                        fx->router.next_lsa_seq());
        FloodContext ctx;
        ctx.rcvd_nbr = &sender;
        ctx.received_from_dr = false;
        CHECK(!interface_flood(fx->area(), i, lsa, ctx));
        CHECK(i.delayed_ack_list.size() == 1);
    });
    (void)in_process_at(std::move(script), 6.0);
}

TEST_CASE("acceptance 9: the delayed-ack timer batches the list into MTU-sized packets") {
    auto fx = std::make_shared<LsaFixture>("1.1.1.1");
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        OspfInterface& i = fx->add_iface("10.0.0.1", "255.255.255.0", InterfaceState::DrOther);
        i.mtu = 1500;
        OspfNeighbor& n = fx->add_neighbor(i, "2.2.2.2", "10.0.0.2", NeighborState::Full);
        // 150 queued acks leave in three packets of 73, 73 and 4.
        for (int k = 0; k < 150; ++k) {
            const LsaHeader h = lsa_header_create(LsaType::RouterLinks, a4("2.2.2.2"), a4("2.2.2.2"), k);
            lsa_ack_delayed_send(n, h);
        }
        CHECK(i.delayed_ack_list.size() == 150);
        CHECK(max_lsack_headers(i.mtu) == 73);
        lsa_ack_delay_timer_handler(i);
        CHECK(i.delayed_ack_list.empty());
        CHECK(i.acks_delayed_packets == 3);
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("the MaxAge purge walks exactly three lists") {
    auto fx = std::make_shared<LsaFixture>("1.1.1.1");
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->add_iface("10.0.0.1", "255.255.255.0", InterfaceState::Waiting);
        // One MaxAge LSA of each type.
        for (const LsaType t : {LsaType::RouterLinks, LsaType::NetworkLinks, LsaType::NetworkSummaryLinks,
                                LsaType::AsbrSummaryLinks, LsaType::AsExternalLinks}) {
            auto lsa = std::make_shared<Lsa>();
            lsa->header = lsa_header_create(t, a4("1.1.1.1"), a4("172.16.0.0"), fx->router.next_lsa_seq());
            lsa->header.age = kMaxAge;
            lsa_install(fx->area(), lsa);
        }
        CHECK(fx->area().router_lsas.size() == 1);
        CHECK(fx->area().network_lsas.size() == 1);
        CHECK(fx->area().summary_lsas.size() == 1);
        CHECK(fx->area().asbr_summary_lsas.size() == 1);
        CHECK(fx->router.as_external_lsas.size() == 1);
        lsa_max_age_purge(fx->router);
        // Router, network and network-summary are purged; ASBR-summary and AS-external are not.
        CHECK(fx->area().router_lsas.empty());
        CHECK(fx->area().network_lsas.empty());
        CHECK(fx->area().summary_lsas.empty());
        CHECK(fx->area().asbr_summary_lsas.size() == 1);
        CHECK(fx->router.as_external_lsas.size() == 1);
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("tearing an adjacency down gives the retransmission count back") {
    auto fx = std::make_shared<LsaFixture>("1.1.1.1");
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        OspfInterface& i = fx->add_iface("10.0.0.1", "255.255.255.0", InterfaceState::Dr);
        OspfNeighbor& n = fx->add_neighbor(i, "2.2.2.2", "10.0.0.2", NeighborState::Full);
        std::vector<LsaRef> flood;
        REQUIRE(area_router_links_lsa_originate(fx->area(), flood, true));
        REQUIRE(fx->area().router_lsas.size() == 1);
        const LsaRef lsa = fx->area().router_lsas.front();
        lsa->header.age = kMaxAge;
        neighbor_lsa_rxmt_add(n, lsa);
        REQUIRE(lsa->rxmt_count == 1);

        // `adj_tear` is the action on four live arcs of the neighbour FSM, taken whenever an
        // Adj_OK finds the adjacency no longer wanted -- which is what a broadcast election does
        // when it moves both DR and BDR away from the two ends of an existing adjacency. It must
        // release the count, or the LSA is left claiming to sit on a list it has left and can
        // never leave the database again (spec 8.11, 8.14).
        neighbor_adj_tear(n);
        CHECK(n.ls_transmit_list.empty());
        CHECK(lsa->rxmt_count == 0);
        lsa_max_age_purge(fx->router);
        CHECK(fx->area().router_lsas.empty());
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("the MaxAge purge arms the next SPF run even when it removed nothing") {
    auto fx = std::make_shared<LsaFixture>("1.1.1.1");
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        auto h = kp::op_pro_create("ospf_test_scheduled", nullptr);
        REQUIRE(h.has_value());
        fx->router.proc_handle = *h;
        fx->router.spf_calc_delay = 5.0;
        fx->router.spf_hold_time = 10.0;
        OspfInterface& i = fx->add_iface("10.0.0.1", "255.255.255.0", InterfaceState::Dr);
        (void)fx->add_neighbor(i, "2.2.2.2", "10.0.0.2", NeighborState::Full);
    });
    script.emplace_back(20.0, [fx] {
        // Nothing is at MaxAge, so the purge removes nothing -- and must still dirty the table
        // and arm the calculation, because the hand-over a neighbour schedules on reaching Full
        // is what turns a finished database exchange into routes (spec 8.14, 6.9).
        fx->router.table.dirty_flag = false;
        fx->router.table.next_sched_time = netlab::SimTime{};
        REQUIRE(fx->area().router_lsas.empty());
        lsa_max_age_purge(fx->router);
        CHECK(fx->router.table.dirty_flag);
        CHECK(fx->router.table.next_sched_time.seconds() == 25.0);
    });
    (void)in_process_at(std::move(script), 30.0);
}

TEST_CASE("the LSA lookup index agrees with a scan through installs, replacements and erases") {
    // `lsa_lookup` answers from a position index beside each list instead of scanning it, which
    // is what keeps receiving a database of N LSAs from costing O(N^2). The index is a cache and
    // the list is the authority, so this drives the three mutations that can move positions --
    // appending, replacing an instance in place, and erasing -- and compares every lookup
    // against a plain scan of the list after each one.
    auto fx = std::make_shared<LsaFixture>("1.1.1.1");
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        OspfArea& area = fx->area();
        auto scan = [&area](LsaType t, Ipv4Address lsid, Ipv4Address adv) -> LsaRef {
            const std::vector<LsaRef>* list = area.list_for(t);
            if (list == nullptr) return nullptr;
            for (const LsaRef& l : *list) {
                if (l && l->header.type == t && l->header.link_state_id == lsid &&
                    l->header.router_id == adv) {
                    return l;
                }
            }
            return nullptr;
        };
        auto make = [&fx](std::string_view lsid, std::string_view adv, int cost) {
            auto lsa = std::make_shared<Lsa>();
            lsa->header = lsa_header_create(LsaType::NetworkSummaryLinks, a4(adv), a4(lsid),
                                            fx->router.next_lsa_seq());
            lsa->summary.network_mask = a4("255.255.255.0");
            lsa->summary.network_cost = cost;
            return lsa;
        };
        std::vector<std::pair<std::string, std::string>> keys;
        for (int k = 1; k <= 12; ++k) {
            const std::string lsid = "10.0." + std::to_string(k) + ".0";
            const std::string adv = "2.2.2." + std::to_string(k % 3 + 1);
            keys.emplace_back(lsid, adv);
            lsa_install(area, make(lsid, adv, k));
            for (const auto& [l, a] : keys) {
                const LsaRef indexed = lsa_lookup(area, LsaType::NetworkSummaryLinks, a4(l), a4(a));
                CHECK(indexed == scan(LsaType::NetworkSummaryLinks, a4(l), a4(a)));
                CHECK(indexed != nullptr);
            }
        }
        // A key that was never installed is a miss, from both.
        CHECK(lsa_lookup(area, LsaType::NetworkSummaryLinks, a4("10.9.9.0"), a4("2.2.2.1")) == nullptr);

        // Replacing an instance in place keeps the key and must hand back the NEW object.
        const LsaRef replacement = make("10.0.5.0", "2.2.2.3", 999);
        lsa_install(area, replacement);
        CHECK(lsa_lookup(area, LsaType::NetworkSummaryLinks, a4("10.0.5.0"), a4("2.2.2.3")) == replacement);
        CHECK(area.summary_lsas.size() == 12);

        // Now erase from the middle, through the purge, and look every surviving key up again.
        for (const char* gone : {"10.0.2.0", "10.0.3.0", "10.0.7.0"}) {
            const LsaRef victim = lsa_lookup(area, LsaType::NetworkSummaryLinks, a4(gone),
                                             scan(LsaType::NetworkSummaryLinks, a4(gone), a4("2.2.2.1"))
                                                 ? a4("2.2.2.1")
                                                 : Ipv4Address{});
            (void)victim;
        }
        for (std::size_t i = area.summary_lsas.size(); i > 0; --i) {
            if (i % 4 == 0) area.summary_lsas[i - 1]->header.age = kMaxAge;
        }
        lsa_max_age_purge(fx->router);
        CHECK(area.summary_lsas.size() < 12);
        for (const auto& [l, a] : keys) {
            CHECK(lsa_lookup(area, LsaType::NetworkSummaryLinks, a4(l), a4(a)) ==
                  scan(LsaType::NetworkSummaryLinks, a4(l), a4(a)));
        }
        // An erase followed by an append leaves the list the same size, which is exactly the
        // case a size-only cache would miss.
        const std::size_t before = area.summary_lsas.size();
        area.summary_lsas.erase(area.summary_lsas.begin());
        area.summary_lsa_index.invalidate();
        lsa_install(area, make("10.5.5.0", "7.7.7.7", 3));
        REQUIRE(area.summary_lsas.size() == before);
        CHECK(lsa_lookup(area, LsaType::NetworkSummaryLinks, a4("10.5.5.0"), a4("7.7.7.7")) != nullptr);
        for (const auto& [l, a] : keys) {
            CHECK(lsa_lookup(area, LsaType::NetworkSummaryLinks, a4(l), a4(a)) ==
                  scan(LsaType::NetworkSummaryLinks, a4(l), a4(a)));
        }
    });
    (void)in_process_at(std::move(script), 3.0);
}
