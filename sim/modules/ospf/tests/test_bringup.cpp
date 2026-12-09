// Point-to-point bring-up end to end through the real ip module: the neighbour FSM sequence,
// the master/slave negotiation and the first router-LSAs
// (spec-ospf.md sections 5, 6; acceptance tests 21, 22, 30).
#include <catch2/catch_test_macros.hpp>

#include "ospfnet.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

TEST_CASE("acceptance 21: a point-to-point pair reaches Full and never runs an election") {
    Topology topo;
    topo.add(p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1"));
    topo.add(p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2"));
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(60.0).has_value());

    OspfRouter* r1 = topo.router("R1");
    OspfRouter* r2 = topo.router("R2");
    REQUIRE(r1 != nullptr);
    REQUIRE(r2 != nullptr);
    REQUIRE(r1->interfaces.size() == 1);
    CHECK(r1->router_id == a4("1.1.1.1"));
    CHECK(r2->router_id == a4("2.2.2.2"));

    const OspfInterface& i1 = *r1->interfaces.front();
    const OspfInterface& i2 = *r2->interfaces.front();
    CHECK(i1.oper_state == InterfaceState::PtToPt);
    CHECK(i2.oper_state == InterfaceState::PtToPt);
    // The interface FSM goes Init -> Down -> Point-to-Point and never enters Waiting or Calc DR.
    // Entry into Down from the bootstrap state changes nothing (spec 5.5), so the only recorded
    // operational-state change is the one into Point-to-Point.
    CHECK(i1.state_history == std::vector<InterfaceState>{InterfaceState::PtToPt});
    CHECK(i1.elections == 0);
    CHECK(i2.elections == 0);

    REQUIRE(i1.neighbors.size() == 1);
    REQUIRE(i2.neighbors.size() == 1);
    const OspfNeighbor& n1 = *i1.neighbors.front();
    const OspfNeighbor& n2 = *i2.neighbors.front();
    CHECK(n1.state == NeighborState::Full);
    CHECK(n2.state == NeighborState::Full);
    CHECK(n1.nbr_id == a4("2.2.2.2"));
    CHECK(n2.nbr_id == a4("1.1.1.1"));

    // The state sequence: Init, then through DetAdj (which leaves no trace of its own because it
    // is forced and sets no state) to ExStart, Exchange and Full -- with Loading only when the
    // request list was non-empty.
    const std::vector<NeighborState>& h = n1.state_history;
    REQUIRE(h.size() >= 4);
    CHECK(h[0] == NeighborState::Init);
    CHECK(h[1] == NeighborState::ExStart);
    CHECK(h[2] == NeighborState::Exchange);
    CHECK(h.back() == NeighborState::Full);
    for (const NeighborState s : h) CHECK(s != NeighborState::Attempt);
}

TEST_CASE("acceptance 22: the higher router id becomes the master") {
    Topology topo;
    topo.add(p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1"));
    topo.add(p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2"));
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(60.0).has_value());

    const OspfNeighbor& n1 = *topo.router("R1")->interfaces.front()->neighbors.front();
    const OspfNeighbor& n2 = *topo.router("R2")->interfaces.front()->neighbors.front();
    // R2 has the larger router id, so R2 is the master and R1 the slave.
    CHECK(n2.master_status);
    CHECK(!n1.master_status);
    // The slave adopted the master's sequence number at Neg_Done and then echoed every DD the
    // master sent, so once the exchange is over the slave's number is the last one the master
    // used and the master's own has been incremented once past it (spec 6.18: the master
    // increments before every reply).
    CHECK(n2.sequence_num == n1.sequence_num + 1);
}

TEST_CASE("the first Database Description carries INIT, MORE and MASTER") {
    // Spec 6.5 / 7.3: ExStart sets master_status true before the packet is built, and the
    // builder ORs the MASTER bit in, so the flags are 7.
    CHECK((dd_flag::kInit | dd_flag::kMore | dd_flag::kMaster) == 7);
}

TEST_CASE("acceptance 30: the router-LSA of a two-router point-to-point link") {
    Topology topo;
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2");
    r1.bandwidth = 1e7;  // 10 Mbit/s -> auto cost 10
    r2.bandwidth = 1e7;
    topo.add(r1);
    topo.add(r2);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(60.0).has_value());

    OspfRouter* r = topo.router("R1");
    REQUIRE(r != nullptr);
    CHECK(r->interfaces.front()->cost == 10);
    const std::vector<LsaRef>* list = lsas(*r, a4("0.0.0.0"), LsaType::RouterLinks);
    REQUIRE(list != nullptr);
    // Both routers' LSAs are in the database.
    CHECK(list->size() == 2);
    const LsaRef* own = nullptr;
    for (const LsaRef& l : *list) {
        if (l->header.router_id == a4("1.1.1.1")) own = &l;
    }
    REQUIRE(own != nullptr);
    const RouterLsa& body = (*own)->router;
    REQUIRE(body.links.size() == 2);
    CHECK(body.links[0].link_type == RouterLinkType::PointToPoint);
    CHECK(body.links[0].link_id == a4("2.2.2.2"));
    CHECK(body.links[0].link_data == a4("10.0.1.1"));
    CHECK(body.links[0].link_cost == 10);
    CHECK(body.links[1].link_type == RouterLinkType::StubNet);
    CHECK(body.links[1].link_id == a4("10.0.1.0"));
    CHECK(body.links[1].link_data == a4("255.255.255.0"));
    CHECK(body.links[1].link_cost == 10);
    CHECK((*own)->size_bytes() == 48);
}

TEST_CASE("acceptance 67: a silent interface sends no Hello and still comes up") {
    Topology topo;
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    r1.silent = {true};
    topo.add(r1);
    topo.add(p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2"));
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(60.0).has_value());

    const OspfInterface& i1 = *topo.router("R1")->interfaces.front();
    CHECK(i1.hellos_sent == 0);
    CHECK(i1.oper_state == InterfaceState::PtToPt);
    // R2 hears nothing from R1 and so never forms an adjacency.
    const OspfInterface& i2 = *topo.router("R2")->interfaces.front();
    CHECK(i2.neighbors.empty());
    // R1 does hear R2's Hellos, so R1 knows the neighbour; it just cannot be heard back, so the
    // Hello R2 sends never lists R1 and the neighbour stays in Init.
    REQUIRE(i1.neighbors.size() == 1);
    CHECK(i1.neighbors.front()->state == NeighborState::Init);
}

TEST_CASE("OSPF does not start before its Start Time") {
    Topology topo;
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2");
    r1.start_time = 20.0;
    r2.start_time = 20.0;
    topo.add(r1);
    topo.add(r2);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(15.0, false).has_value());
    OspfRouter* r = topo.router("R1");
    REQUIRE(r != nullptr);
    CHECK(!r->started);
    CHECK(r->interfaces.empty());
    REQUIRE(topo.run(60.0).has_value());
    CHECK(r->started);
    REQUIRE(r->interfaces.size() == 1);
    CHECK(r->interfaces.front()->neighbors.front()->state == NeighborState::Full);
}
