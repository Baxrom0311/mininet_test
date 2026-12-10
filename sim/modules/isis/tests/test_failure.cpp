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

namespace {

std::size_t isis_fib_rows(const IsisNet& t, const std::string& who) {
    std::size_t n = 0;
    const netlab::ip::ModuleData* md = t.ip_data(who);
    if (md == nullptr) return 0;
    for (const netlab::ip::RouteEntry& e : md->fib.entries()) {
        if (e.proto == netlab::ip::RouteProto::Isis) ++n;
    }
    return n;
}

}  // namespace

TEST_CASE("T-36: a router whose only circuit fails drops every route it learned") {
    // The deletion walk of spec 14.5 is reached with the SPF having installed NOTHING: A has one
    // IS-IS interface and no stub, so once the link is gone its own LSP carries no reachability
    // entry at all and `route_install` is never called. Gating the walk on "the table changed"
    // instead of "the SPF ran" left both tables holding the dead routes for the rest of the run.
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.1.1", "255.255.255.252", Level::L1)}, Level::L1));
    t.add("B", router("2222.2222.2222",
                      {p2p("10.0.1.2", "255.255.255.252", Level::L1), bcast("10.2.0.1")}, Level::L1));
    t.connect("A", 0, "B", 0);
    t.fail_link("A", 0, sec(60.0));
    t.fail_link("B", 0, sec(60.0));
    REQUIRE(t.run(sec(40.0)));
    REQUIRE(t.cost("A", "10.2.0.0/24").has_value());
    // One FIB row: the IS-IS route to A's own connected subnet loses to the connected route of
    // the same prefix, and the FIB keeps one winner per destination.
    CHECK(isis_fib_rows(t, "A") == 1);
    const std::uint64_t runs_before = t.counters("A").spf_runs;
    // The link fails at 60.000, A's own LSP is regenerated with no reachability entry, and the
    // SPF runs again half a second later.
    REQUIRE(t.run(sec(100.0)));
    CHECK(t.counters("A").spf_runs > runs_before);
    CHECK(t.system("A")->rte_table.entries.empty());
    CHECK(isis_fib_rows(t, "A") == 0);
    CHECK(t.errors().empty());
}

TEST_CASE("T-37: a level-1-2 router that loses its level-2 link withdraws its level-2 routes") {
    // R1(L1) -- R2(L1-2) =L2= R3(L1-2) -- R4(L1), two areas. Every prefix R2's level-2 SPF
    // recomputes is normally already held as a level-1 route, so `route_install` answers false
    // for all of them and the level-2 run's "changed" flag is false on every single run: with
    // the walk gated on it, no level-2 route of a level-1-2 router could ever be deleted and
    // area 2 stayed blackholed for the rest of the run.
    IsisNet t;
    t.add("R1", router("1111.1111.1111",
                       {p2p("10.0.12.1", "255.255.255.252", Level::L1), bcast("10.1.0.1")}, Level::L1,
                       "49.0001"));
    t.add("R2", router("2222.2222.2222",
                       {p2p("10.0.12.2", "255.255.255.252", Level::L1),
                        p2p("10.0.23.1", "255.255.255.252", Level::L2), bcast("10.2.0.1")},
                       Level::L1L2, "49.0001"));
    t.add("R3", router("3333.3333.3333",
                       {p2p("10.0.23.2", "255.255.255.252", Level::L2),
                        p2p("10.0.34.1", "255.255.255.252", Level::L1), bcast("10.3.0.1")},
                       Level::L1L2, "49.0002"));
    t.add("R4", router("4444.4444.4444",
                       {p2p("10.0.34.2", "255.255.255.252", Level::L1), bcast("10.4.0.1")}, Level::L1,
                       "49.0002"));
    t.connect("R1", 0, "R2", 0);
    t.connect("R2", 1, "R3", 0);
    t.connect("R3", 1, "R4", 0);
    t.fail_link("R2", 1, sec(60.0));
    t.fail_link("R3", 0, sec(60.0));
    REQUIRE(t.run(sec(50.0)));
    // Before the failure R2 reaches area 2 across the level-2 link.
    REQUIRE(t.cost("R2", "10.3.0.0/24").has_value());
    CHECK(*t.cost("R2", "10.3.0.0/24") == 20);
    CHECK(t.route("R2", "10.3.0.0/24")->rte_type == RteType::L2Internal);
    REQUIRE(t.cost("R2", "10.4.0.0/24").has_value());
    REQUIRE(t.run(sec(120.0)));
    // The level-2 link is gone at both ends: nothing of area 2 may survive in either table.
    CHECK(!t.cost("R2", "10.3.0.0/24").has_value());
    CHECK(!t.cost("R2", "10.4.0.0/24").has_value());
    CHECK(!t.cost("R2", "10.0.34.0/30").has_value());
    CHECK(!t.cost("R2", "10.0.23.0/30").has_value());
    // What is left is exactly area 1: R1's stub, R2's own stub and the level-1 link.
    CHECK(t.system("R2")->rte_table.entries.size() == 3);
    CHECK(t.cost("R2", "10.1.0.0/24").has_value());
    const netlab::ip::ModuleData* md = t.ip_data("R2");
    REQUIRE(md != nullptr);
    for (const netlab::ip::RouteEntry& e : md->fib.entries()) {
        if (e.proto != netlab::ip::RouteProto::Isis) continue;
        CHECK(e.prefix != p4("10.3.0.0/24"));
        CHECK(e.prefix != p4("10.4.0.0/24"));
        CHECK(e.prefix != p4("10.0.34.0/30"));
    }
    CHECK(t.errors().empty());
}

TEST_CASE("T-38: a redundant INTERFACE_UP must not disable a circuit that is already up") {
    // The IP event relay produces one on an ordinary repair sequence: the cable is replaced
    // while the node is still failed, so the circuit leaves `Down` on the link recovery and the
    // node recovery then invokes it a second time. `Point-to-Point` has no default transition
    // (spec 5), so the second event used to be a missing-transition failure that disabled the
    // interface process -- no hellos, no neighbour and no LSP from that circuit ever again.
    // The reference would end the whole run on it, so there is nothing to reproduce: we drop
    // the event (spec 24.19).
    IsisNet t;
    t.add("A", router("1111.1111.1111",
                      {p2p("10.0.1.1", "255.255.255.252", Level::L1), bcast("10.1.0.1")}, Level::L1));
    t.add("B", router("2222.2222.2222",
                      {p2p("10.0.1.2", "255.255.255.252", Level::L1), bcast("10.2.0.1")}, Level::L1));
    t.connect("A", 0, "B", 0);
    t.fail_link("B", 0, sec(40.0));
    t.fail_node("B", sec(60.0));
    t.recover_link("B", 0, sec(80.0));
    t.recover_node("B", sec(100.0));
    REQUIRE(t.run(sec(140.0)));
    CHECK(t.errors().empty());
    CHECK(t.fsm("B", 0, Level::L1)->state == IntfState::P2P);
    CHECK(t.fsm("B", 0, Level::L1)->num_up_neighbors == 1);
    CHECK(t.cost("B", "10.1.0.0/24").has_value());
}

TEST_CASE("T-38b: a recovery with no preceding failure leaves the circuit alone") {
    IsisNet t;
    t.add("A", router("1111.1111.1111",
                      {p2p("10.0.1.1", "255.255.255.252", Level::L1), bcast("10.1.0.1")}, Level::L1));
    t.add("B", router("2222.2222.2222",
                      {p2p("10.0.1.2", "255.255.255.252", Level::L1), bcast("10.2.0.1")}, Level::L1));
    t.connect("A", 0, "B", 0);
    t.recover_node("B", sec(60.0));
    t.recover_link("B", 0, sec(70.0));
    REQUIRE(t.run(sec(100.0)));
    CHECK(t.errors().empty());
    CHECK(t.fsm("B", 0, Level::L1)->state == IntfState::P2P);
    CHECK(t.fsm("B", 0, Level::L1)->num_up_neighbors == 1);
    CHECK(t.cost("B", "10.1.0.0/24").has_value());
}

TEST_CASE("T-38c: a broadcast circuit in DIS survives a redundant recovery") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {bcast("10.0.0.1"), bcast("10.1.0.1")}));
    t.add("B", router("2222.2222.2222", {bcast("10.0.0.2"), bcast("10.2.0.1")}));
    t.lan({{"A", 0}, {"B", 0}});
    t.recover_link("B", 0, sec(60.0));
    REQUIRE(t.run(sec(100.0)));
    CHECK(t.errors().empty());
    CHECK(t.fsm("B", 0, Level::L1)->num_up_neighbors == 1);
    CHECK(t.cost("B", "10.1.0.0/24").has_value());
}

TEST_CASE("T-32b: a loopback with no Interface Information row is still built and advertised") {
    // The model's attribute-row lookup and its `continue` on a missing row sit inside the
    // non-loopback branch (isis.pr.c, the `! ip_rte_intf_is_loopback` test), so a loopback needs
    // no row at all -- which is the normal shape of a reference configuration, where loopbacks
    // live in their own sub-table. Doing the lookup first dropped the loopback entirely: it was
    // absent from the interface table and from both level interface lists, and its prefix never
    // reached any LSP, so no other router in the area had a route to it.
    IsisNet t;
    IfaceSpec loop;
    loop.address = "10.255.0.1";
    loop.mask = "255.255.255.255";
    loop.loopback = true;
    loop.isis = true;
    RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1), loop}, Level::L1);
    a.loopback_attr_rows = false;  // rows only for the physical interfaces
    t.add("A", a);
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(40.0)));
    System* sys = t.system("A");
    REQUIRE(sys != nullptr);
    const Interface* lo = nullptr;
    for (const auto& intf : sys->intf_table) {
        if (intf != nullptr && intf->loopback) lo = intf.get();
    }
    REQUIRE(lo != nullptr);
    CHECK(lo->circuit_type == Level::L1);
    CHECK(lo->fsm_of(Level::L1) == nullptr);
    // In the level's interface list, and no warning about a missing row.
    const std::vector<Interface*>& list = sys->control(Level::L1).interfaces;
    CHECK(std::find(list.begin(), list.end(), lo) != list.end());
    CHECK(sys->log.count(LogKind::MissingInterfaceAttrRow) == 0);
    // Advertised with the hard-coded loopback metric, so B has a route to it.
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
    REQUIRE(t.cost("B", "10.255.0.1/32").has_value());
    CHECK(*t.cost("B", "10.255.0.1/32") == 20);
    CHECK(t.errors().empty());
}
