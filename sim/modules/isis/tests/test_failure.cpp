// Failure and recovery, and the loopback interface (spec-isis.md sections 4.1, 4.4, 5.2, 13.3;
// acceptance tests T-30, T-31, T-32).
#include <catch2/catch_test_macros.hpp>

#include "isisnet.hpp"

using namespace netlab::isis;
using namespace netlab::isis::testing;

namespace {

void three_on_a_lan(IsisNet& t) {
    // A owns a stub as well, so that C holds at least one IS-IS route to a prefix that is not
    // one of its own connected subnets -- a connected route always wins in the IP table, so an
    // IS-IS route to a local subnet is only ever a backup there.
    t.add("A", router("1111.1111.1111", {bcast("10.0.0.1"), bcast("10.1.0.1")}));
    t.add("B", router("2222.2222.2222", {bcast("10.0.0.2")}));
    t.add("C", router("3333.3333.3333", {bcast("10.0.0.3"), bcast("10.3.0.1")}));
    t.lan({{"A", 0}, {"B", 0}, {"C", 0}});
}

}  // namespace

TEST_CASE("T-30: a node failure tears down every circuit and empties the IP table") {
    IsisNet t;
    three_on_a_lan(t);
    t.fail_node("C", sec(100.0));
    REQUIRE(t.run(sec(60.0)));
    // Before the failure every router knows C's stub.
    REQUIRE(t.cost("A", "10.3.0.0/24").has_value());
    CHECK(*t.cost("A", "10.3.0.0/24") == 20);
    CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::Dis);
    const netlab::ip::ModuleData* c_ip = t.ip_data("C");
    REQUIRE(c_ip != nullptr);
    std::size_t isis_routes = 0;
    for (const netlab::ip::RouteEntry& e : c_ip->fib.entries()) {
        if (e.proto == netlab::ip::RouteProto::Isis) ++isis_routes;
    }
    CHECK(isis_routes > 0);
    // The failure: every interface FSM goes Down, every neighbour is killed, and every IS-IS
    // route leaves C's IP table in the same event (spec 4.4).
    REQUIRE(t.run(sec(100.0)));
    CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::Down);
    CHECK(t.fsm("C", 0, Level::L1)->neighbors.empty());
    CHECK(t.fsm("C", 0, Level::L1)->num_up_neighbors == 0);
    CHECK(t.fsm("C", 1, Level::L1)->state == IntfState::Down);
    isis_routes = 0;
    for (const netlab::ip::RouteEntry& e : c_ip->fib.entries()) {
        if (e.proto == netlab::ip::RouteProto::Isis) ++isis_routes;
    }
    CHECK(isis_routes == 0);
    CHECK(t.errors().empty());
}

TEST_CASE("T-30: the neighbours time C out, re-elect, and drop every route through it") {
    IsisNet t;
    three_on_a_lan(t);
    t.fail_node("C", sec(100.0));
    REQUIRE(t.run(sec(100.0)));
    CHECK(t.fsm("A", 0, Level::L1)->num_up_neighbors == 2);
    // C's last IIH went out at 98.3333 advertising a holding time of 30 (correction 24.1), so A
    // and B declare it dead at 128.3333.
    REQUIRE(t.run(sec(128.0)));
    CHECK(t.fsm("A", 0, Level::L1)->find_neighbor(sysid("333333333333")) != nullptr);
    REQUIRE(t.run(sec(128.4)));
    CHECK(t.fsm("A", 0, Level::L1)->find_neighbor(sysid("333333333333")) == nullptr);
    CHECK(t.fsm("A", 0, Level::L1)->num_up_neighbors == 1);
    // B, the next greatest system id, is the new DIS.
    CHECK(t.fsm("B", 0, Level::L1)->state == IntfState::Dis);
    // And the SPF that follows removes C's stub.
    REQUIRE(t.run(sec(130.0)));
    CHECK(!t.cost("A", "10.3.0.0/24").has_value());
    CHECK(t.errors().empty());
}

TEST_CASE("T-30: recovery brings the adjacencies back and restores the route tables") {
    IsisNet t;
    three_on_a_lan(t);
    t.fail_node("C", sec(100.0));
    t.recover_node("C", sec(200.0));
    REQUIRE(t.run(sec(60.0)));
    const std::uint64_t before = *t.cost("A", "10.3.0.0/24");
    REQUIRE(t.run(sec(150.0)));
    CHECK(!t.cost("A", "10.3.0.0/24").has_value());
    // The recovery: C's interfaces come up again, so the hellos restart and the adjacencies are
    // back within one hello interval.
    REQUIRE(t.run(sec(215.0)));
    CHECK(t.fsm("C", 0, Level::L1)->num_up_neighbors == 2);
    CHECK(t.fsm("A", 0, Level::L1)->num_up_neighbors == 2);
    // And the route table is exactly what it was before the failure.
    REQUIRE(t.run(sec(230.0)));
    REQUIRE(t.cost("A", "10.3.0.0/24").has_value());
    CHECK(*t.cost("A", "10.3.0.0/24") == before);
    CHECK(t.errors().empty());
}

TEST_CASE("T-31: shutting the DIS's interface cancels its timers and kills its neighbours") {
    IsisNet t;
    three_on_a_lan(t);
    t.fail_link("C", 0, sec(60.0));
    REQUIRE(t.run(sec(59.0)));
    IntfFsm* c = t.fsm("C", 0, Level::L1);
    REQUIRE(c != nullptr);
    CHECK(c->state == IntfState::Dis);
    CHECK(c->num_up_neighbors == 2);
    CHECK(netlab::process::kp::op_ev_valid(c->csnp_timer));
    REQUIRE(t.run(sec(60.0)));
    CHECK(c->state == IntfState::Down);
    CHECK(c->neighbors.empty());
    CHECK(c->num_up_neighbors == 0);
    // All four of this level's timers are cancelled (spec 5.2).
    CHECK(!netlab::process::kp::op_ev_valid(c->lan_iih_timer));
    CHECK(!netlab::process::kp::op_ev_valid(c->wait_timer));
    CHECK(!netlab::process::kp::op_ev_valid(c->csnp_timer));
    CHECK(!netlab::process::kp::op_ev_valid(c->psnp_timer));
    CHECK(t.errors().empty());
}

TEST_CASE("T-31: a recovered interface re-enters Waiting, so the next election is 15 s later") {
    IsisNet t;
    three_on_a_lan(t);
    t.fail_link("C", 0, sec(60.0));
    t.recover_link("C", 0, sec(100.0));
    REQUIRE(t.run(sec(99.0)));
    CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::Down);
    REQUIRE(t.run(sec(100.0)));
    // Not DIS: the circuit starts again from Waiting and has to wait out the wait interval.
    CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::Waiting);
    REQUIRE(t.run(sec(114.9)));
    CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::Waiting);
    REQUIRE(t.run(sec(115.0)));
    CHECK(t.fsm("C", 0, Level::L1)->state != IntfState::Waiting);
    // C has the greatest system id, so it is the DIS again.
    CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::Dis);
    CHECK(t.errors().empty());
}

TEST_CASE("T-32: a loopback interface is advertised with metric 10 and runs no FSM") {
    IsisNet t;
    IfaceSpec loop;
    loop.address = "10.255.0.1";
    loop.mask = "255.255.255.255";
    loop.loopback = true;
    loop.isis = true;
    loop.metric_l1 = 55;  // configured and ignored: a loopback is always advertised with 10
    IfaceSpec link = p2p("10.0.0.1", "255.255.255.252", Level::L1);
    t.add("A", router("1111.1111.1111", {link, loop}, Level::L1));
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(15.0)));
    System* a = t.system("A");
    REQUIRE(a != nullptr);
    // The loopback is in the interface table and in the level's interface list, but has no FSM.
    const Interface* lo = nullptr;
    for (const auto& intf : a->intf_table) {
        if (intf != nullptr && intf->loopback) lo = intf.get();
    }
    REQUIRE(lo != nullptr);
    CHECK(lo->fsm_of(Level::L1) == nullptr);
    CHECK(lo->fsm_of(Level::L2) == nullptr);
    CHECK(lo->circuit_type == Level::L1);  // the system's own type (spec 16.2)
    // Its address is advertised with metric 10 regardless of the configured 55.
    const Pdu* lsp = t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(lsp != nullptr);
    const Tlv* reach = lsp->find(TlvType::IpIntReachability);
    REQUIRE(reach != nullptr);
    bool found = false;
    for (const IpReach& e : *reach->reach()) {
        if (e.prefix != p4("10.255.0.1/32")) continue;
        CHECK(e.metric == kLoopbackMetric);
        found = true;
    }
    CHECK(found);
    // No hello of any kind went out on it.
    for (const PduTraceEntry& e : t.trace("A")) {
        if (e.sent) CHECK(e.iface != lo->index);
    }
    // And B reaches the loopback at 10 (the link) + 10 (the loopback metric).
    REQUIRE(t.cost("B", "10.255.0.1/32").has_value());
    CHECK(*t.cost("B", "10.255.0.1/32") == 20);
    CHECK(t.errors().empty());
}

TEST_CASE("a node that is failed at the IS-IS start time never starts IS-IS") {
    IsisNet t;
    RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1);
    a.node_up = false;  // the node's `condition` attribute says failed
    t.add("A", a);
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(60.0)));
    // IS-IS never becomes active, because the failure and recovery interrupts it would need
    // were switched off in Init and the enable calls come after the early return (spec 4.1).
    CHECK(!t.system("A")->isis_active);
    CHECK(t.counters("A").pdus_sent == 0);
    CHECK(t.lsp_count("A", Level::L1) == 0);
    // One configuration-warning log line records the silence, which is our addition; the rest
    // of A's log entries are the packet discards of the PDUs that arrive on its Down interfaces
    // (spec 5.2).
    CHECK(t.system("A")->log.count(LogKind::NodeFailedAtStart) == 1);
    CHECK(t.system("A")->log.count(LogKind::DiscardPacket) > 0);
    // B keeps trying: its ISHs go out and nothing answers.
    CHECK(t.counters("B").ish_sent > 0);
    CHECK(t.fsm("B", 0, Level::L1)->num_up_neighbors == 0);
    CHECK(t.errors().empty());
}
