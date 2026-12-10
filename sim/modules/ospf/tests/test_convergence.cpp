// End-to-end convergence on real topologies, with hand-computed routing tables and LSA counts
// (spec-ospf.md sections 8, 9; acceptance tests 32-34, 46, 72-74).
#include <algorithm>

#include <catch2/catch_test_macros.hpp>

#include "ospfnet.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

// The OSPF routing table's Network entries, by prefix.
const RteEntry* network_entry(const OspfRouter& r, std::string_view net, unsigned len) {
    for (const RteEntry& e : r.table.current) {
        if (e.route_dest_type != RouteDestType::Network) continue;
        if (e.dest_prefix == netlab::netaddr::Ipv4Prefix{a4(net), len}) return &e;
    }
    return nullptr;
}

std::size_t network_entries(const OspfRouter& r) {
    return static_cast<std::size_t>(std::count_if(r.table.current.begin(), r.table.current.end(),
                                                  [](const RteEntry& e) {
                                                      return e.route_dest_type == RouteDestType::Network;
                                                  }));
}

// A four-node chain R1-R2-R3-R4, all point-to-point, 10 Mbit/s (auto cost 10), one area.
void build_chain(Topology& topo) {
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}, {"10.0.2.1", "255.255.255.0"}}, "2.2.2.2");
    NodeSpec r3 = p2p_router("R3", {{"10.0.2.2", "255.255.255.0"}, {"10.0.3.1", "255.255.255.0"}}, "3.3.3.3");
    NodeSpec r4 = p2p_router("R4", {{"10.0.3.2", "255.255.255.0"}}, "4.4.4.4");
    topo.add(r1);
    topo.add(r2);
    topo.add(r3);
    topo.add(r4);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    topo.connect(Link{"R2", 1, "R3", 0, 1.0});
    topo.connect(Link{"R3", 1, "R4", 0, 1.0});
}

}  // namespace

TEST_CASE("acceptance 72: a four-node chain converges to costs 10, 20, 30") {
    Topology topo;
    build_chain(topo);
    REQUIRE(topo.run(120.0).has_value());

    for (const char* name : {"R1", "R2", "R3", "R4"}) {
        OspfRouter* r = topo.router(name);
        REQUIRE(r != nullptr);
        // Every neighbour pair is Full.
        for (const auto& i : r->interfaces) {
            REQUIRE(i->neighbors.size() == 1);
            CHECK(i->neighbors.front()->state == NeighborState::Full);
        }
        // Every router-LSA of the area is in every database: four routers, four LSAs.
        const std::vector<LsaRef>* list = lsas(*r, a4("0.0.0.0"), LsaType::RouterLinks);
        REQUIRE(list != nullptr);
        CHECK(list->size() == 4);
    }

    OspfRouter* r1 = topo.router("R1");
    // Exactly three network entries, at the hand-computed costs.
    CHECK(network_entries(*r1) == 3);
    const RteEntry* e1 = network_entry(*r1, "10.0.1.0", 24);
    const RteEntry* e2 = network_entry(*r1, "10.0.2.0", 24);
    const RteEntry* e3 = network_entry(*r1, "10.0.3.0", 24);
    REQUIRE(e1 != nullptr);
    REQUIRE(e2 != nullptr);
    REQUIRE(e3 != nullptr);
    CHECK(e1->cost == 10);
    CHECK(e2->cost == 20);
    CHECK(e3->cost == 30);
    CHECK(e1->path_type == PathType::IntraArea);
    // Everything beyond the first hop leaves through R2.
    REQUIRE(e2->path_list.size() == 1);
    CHECK(e2->path_list.front().next_hop == a4("10.0.1.2"));
    REQUIRE(e3->path_list.size() == 1);
    CHECK(e3->path_list.front().next_hop == a4("10.0.1.2"));

    // R4's view is the mirror image.
    OspfRouter* r4 = topo.router("R4");
    CHECK(network_entries(*r4) == 3);
    CHECK(network_entry(*r4, "10.0.1.0", 24)->cost == 30);
    CHECK(network_entry(*r4, "10.0.2.0", 24)->cost == 20);
    CHECK(network_entry(*r4, "10.0.3.0", 24)->cost == 10);
}

TEST_CASE("acceptance 46: only networks become entries, and there are no host routes") {
    Topology topo;
    build_chain(topo);
    REQUIRE(topo.run(120.0).has_value());
    OspfRouter* r1 = topo.router("R1");
    REQUIRE(r1 != nullptr);
    CHECK(network_entries(*r1) == 3);
    // No ABR and no ASBR anywhere, so no /32 entry exists at all.
    for (const RteEntry& e : r1->table.current) {
        CHECK(e.route_dest_type == RouteDestType::Network);
        CHECK(e.dest_prefix.length() == 24);
    }
}

TEST_CASE("acceptance 72: the routes really reach IP's forwarding table") {
    Topology topo;
    build_chain(topo);
    REQUIRE(topo.run(120.0).has_value());
    const netlab::ip::ModuleData* ip = topo.ip_data("R1");
    REQUIRE(ip != nullptr);
    const netlab::ip::RouteEntry* far = ip->fib.find(netlab::netaddr::Ipv4Prefix{a4("10.0.3.0"), 24});
    REQUIRE(far != nullptr);
    CHECK(far->proto == netlab::ip::RouteProto::Ospf);
    CHECK(far->admin_distance == 110);
    REQUIRE(!far->hops.empty());
    CHECK(far->hops.front().addr == a4("10.0.1.2"));
}

TEST_CASE("acceptance 74: failing a link in the chain withdraws the routes behind it") {
    Topology topo;
    build_chain(topo);
    REQUIRE(topo.run(150.0, false).has_value());
    OspfRouter* r1 = topo.router("R1");
    REQUIRE(r1 != nullptr);
    REQUIRE(network_entries(*r1) == 3);
    const std::uint64_t lsas_before = topo.router("R2")->lsas_originated;

    // Fail the R2-R3 link from both ends at t = 200, exactly as the ip observer's link-failure
    // event does.
    topo.set_link_state("R2", 1, "R3", 0, false, 200.0);
    REQUIRE(topo.run(300.0).has_value());
    // R2 originated at least one new router-LSA with one link entry fewer.
    CHECK(topo.router("R2")->lsas_originated > lsas_before);
    // R1 keeps only the route to its own link and to 10.0.2.0 (still reachable through R2).
    CHECK(network_entry(*r1, "10.0.3.0", 24) == nullptr);
    CHECK(network_entry(*r1, "10.0.1.0", 24) != nullptr);
    const netlab::ip::ModuleData* ip = topo.ip_data("R1");
    REQUIRE(ip != nullptr);
    CHECK(ip->fib.find(netlab::netaddr::Ipv4Prefix{a4("10.0.3.0"), 24}) == nullptr);
}

TEST_CASE("a node failure takes its interfaces down and a recovery brings them back") {
    Topology topo;
    build_chain(topo);
    REQUIRE(topo.run(150.0, false).has_value());
    OspfRouter* r1 = topo.router("R1");
    REQUIRE(r1 != nullptr);
    REQUIRE(network_entries(*r1) == 3);

    // Fail the whole R2 node: the root process's FAILURE_OR_RECOVERY arc takes every interface
    // of every process down and stops the process originating LSAs (spec 3, 8.7, 11.2).
    REQUIRE(topo.net().fail(topo.node("R2").node, netlab::SimTime::from_seconds(200.0)).has_value());
    REQUIRE(topo.run(300.0, false).has_value());
    OspfRouter* r2 = topo.router("R2");
    REQUIRE(r2 != nullptr);
    CHECK(!r2->ospf_active);
    for (const auto& i : r2->interfaces) {
        CHECK(i->oper_state == InterfaceState::Down);
        // No adjacency survives. A Hello that still arrives can put a neighbour back into
        // `Init` -- the header check does not look at the interface state, and in our engine a
        // failure interrupt does not stop the node's other modules -- but nothing reaches 2-Way,
        // because a Down interface sends no Hello of its own.
        CHECK(i->count_at_least(NeighborState::TwoWay) == 0);
    }
    // R1's neighbour died on its inactivity timer and the far subnets are gone.
    CHECK(r1->interfaces.front()->neighbors.front()->state == NeighborState::Down);
    CHECK(network_entry(*r1, "10.0.3.0", 24) == nullptr);
    CHECK(network_entry(*r1, "10.0.2.0", 24) == nullptr);

    // Recovery brings them back and the chain converges again.
    REQUIRE(topo.net().recover(topo.node("R2").node, netlab::SimTime::from_seconds(320.0)).has_value());
    REQUIRE(topo.run(500.0).has_value());
    CHECK(r2->ospf_active);
    CHECK(r1->interfaces.front()->neighbors.front()->state == NeighborState::Full);
    CHECK(network_entries(*r1) == 3);
    CHECK(network_entry(*r1, "10.0.3.0", 24)->cost == 30);
}

TEST_CASE("acceptance 73: a five-router broadcast segment elects one DR and one BDR") {
    Topology topo;
    for (int k = 1; k <= 5; ++k) {
        const std::string id = std::to_string(k) + "." + std::to_string(k) + "." + std::to_string(k) + "." +
                               std::to_string(k);
        topo.add(bcast_router("R" + std::to_string(k), {{"10.0.0." + std::to_string(k), "255.255.255.0"}}, id));
    }
    topo.add_segment("LAN", {{"R1", 0}, {"R2", 0}, {"R3", 0}, {"R4", 0}, {"R5", 0}});
    REQUIRE(topo.run(200.0).has_value());

    // 5.5.5.5 is the DR and 4.4.4.4 the BDR on every router's view.
    for (int k = 1; k <= 5; ++k) {
        OspfRouter* r = topo.router("R" + std::to_string(k));
        REQUIRE(r != nullptr);
        REQUIRE(r->interfaces.size() == 1);
        const OspfInterface& i = *r->interfaces.front();
        CHECK(i.dr_id == a4("5.5.5.5"));
        CHECK(i.backup_dr_id == a4("4.4.4.4"));
        CHECK(i.neighbors.size() == 4);
    }
    const OspfInterface& dr = *topo.router("R5")->interfaces.front();
    const OspfInterface& bdr = *topo.router("R4")->interfaces.front();
    CHECK(dr.oper_state == InterfaceState::Dr);
    CHECK(bdr.oper_state == InterfaceState::Backup);
    CHECK(dr.count_state(NeighborState::Full) == 4);
    CHECK(bdr.count_state(NeighborState::Full) == 4);
    // Each DR Other has exactly two Full neighbours (the DR and the BDR) and two stuck in 2-Way.
    for (int k = 1; k <= 3; ++k) {
        const OspfInterface& i = *topo.router("R" + std::to_string(k))->interfaces.front();
        CHECK(i.oper_state == InterfaceState::DrOther);
        CHECK(i.count_state(NeighborState::Full) == 2);
        CHECK(i.count_state(NeighborState::TwoWay) == 2);
    }
    // Exactly one network-LSA exists in the area, originated by the DR (acceptance 34 too).
    for (int k = 1; k <= 5; ++k) {
        OspfRouter* r = topo.router("R" + std::to_string(k));
        const std::vector<LsaRef>* nets = lsas(*r, a4("0.0.0.0"), LsaType::NetworkLinks);
        REQUIRE(nets != nullptr);
        REQUIRE(nets->size() == 1);
        CHECK(nets->front()->header.router_id == a4("5.5.5.5"));
        // Spec 8.8: the Link State ID is the DR's INTERFACE address, not its router id.
        CHECK(nets->front()->header.link_state_id == a4("10.0.0.5"));
    }
}

TEST_CASE("acceptance 33: the DR's network-LSA lists its Full neighbours and itself last") {
    Topology topo;
    for (int k = 1; k <= 4; ++k) {
        const std::string id = std::to_string(k) + "." + std::to_string(k) + "." + std::to_string(k) + "." +
                               std::to_string(k);
        topo.add(bcast_router("R" + std::to_string(k), {{"10.0.0." + std::to_string(k), "255.255.255.0"}}, id));
    }
    topo.add_segment("LAN", {{"R1", 0}, {"R2", 0}, {"R3", 0}, {"R4", 0}});
    REQUIRE(topo.run(200.0).has_value());

    OspfRouter* dr = topo.router("R4");
    const std::vector<LsaRef>* nets = lsas(*dr, a4("0.0.0.0"), LsaType::NetworkLinks);
    REQUIRE(nets != nullptr);
    REQUIRE(nets->size() == 1);
    const NetworkLsa& body = nets->front()->network;
    // Three Full neighbours plus this router: four attached routers, own id last.
    REQUIRE(body.router_list.size() == 4);
    CHECK(body.router_list.back() == a4("4.4.4.4"));
    CHECK(body.network_mask == a4("255.255.255.0"));
    CHECK(nets->front()->size_bytes() == 4 + 4 * 4 + 20);
    CHECK(nets->front()->size_bytes() == 40);
}

TEST_CASE("acceptance 32: a transit link entry names the DR's interface address") {
    Topology topo;
    for (int k = 1; k <= 3; ++k) {
        const std::string id = std::to_string(k) + "." + std::to_string(k) + "." + std::to_string(k) + "." +
                               std::to_string(k);
        topo.add(bcast_router("R" + std::to_string(k), {{"10.0.0." + std::to_string(k), "255.255.255.0"}}, id));
    }
    topo.add_segment("LAN", {{"R1", 0}, {"R2", 0}, {"R3", 0}});
    REQUIRE(topo.run(200.0).has_value());

    OspfRouter* r1 = topo.router("R1");
    const std::vector<LsaRef>* list = lsas(*r1, a4("0.0.0.0"), LsaType::RouterLinks);
    REQUIRE(list != nullptr);
    const LsaRef* own = nullptr;
    for (const LsaRef& l : *list) {
        if (l->header.router_id == a4("1.1.1.1")) own = &l;
    }
    REQUIRE(own != nullptr);
    REQUIRE((*own)->router.links.size() == 1);
    const RouterLink& k = (*own)->router.links.front();
    CHECK(k.link_type == RouterLinkType::TransitNet);
    CHECK(k.link_id == a4("10.0.0.3"));     // the DR's interface address
    CHECK(k.link_data == a4("10.0.0.1"));   // our own interface address
}
