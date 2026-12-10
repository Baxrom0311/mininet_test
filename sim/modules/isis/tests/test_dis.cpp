// Broadcast circuits: bring-up, the DIS election, the derived DIS hello and hold times, the
// wait interval, the one-way fallback and the pseudonode LSP
// (spec-isis.md sections 5.3, 5.6, 6.3, 6.8, 7.2, 8; acceptance tests T-4 to T-8 and T-12 to T-15).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "isisnet.hpp"

using namespace netlab::isis;
using namespace netlab::isis::testing;

namespace {

// The LAN of T-4: three routers, level-1, one area, default priority.
void three_on_a_lan(IsisNet& t) {
    t.add("A", router("1111.1111.1111", {bcast("10.0.0.1")}));
    t.add("B", router("2222.2222.2222", {bcast("10.0.0.2")}));
    t.add("C", router("3333.3333.3333", {bcast("10.0.0.3")}));
    t.lan({{"A", 0}, {"B", 0}, {"C", 0}});
}

}  // namespace

TEST_CASE("T-4: broadcast bring-up, the wait timer and the DIS election") {
    IsisNet t;
    three_on_a_lan(t);
    // 10.000: the first IIH from each router lists no neighbours, so every router ends up with
    // two neighbours in Initializing (spec 7.2).
    REQUIRE(t.run(sec(10.0)));
    for (const char* name : {"A", "B", "C"}) {
        IntfFsm* fsm = t.fsm(name, 0, Level::L1);
        REQUIRE(fsm != nullptr);
        CHECK(fsm->state == IntfState::Waiting);
        CHECK(fsm->neighbors.size() == 2);
        CHECK(fsm->num_up_neighbors == 0);
        for (const auto& n : fsm->neighbors) CHECK(n->state == NbrState::Initializing);
    }
    // 20.000: the second IIH carries both neighbours, so every adjacency reaches Up and the
    // CSNP and PSNP timers start.
    REQUIRE(t.run(sec(20.0)));
    for (const char* name : {"A", "B", "C"}) {
        IntfFsm* fsm = t.fsm(name, 0, Level::L1);
        CHECK(fsm->num_up_neighbors == 2);
        for (const auto& n : fsm->neighbors) CHECK(n->state == NbrState::Up);
        CHECK(fsm->state == IntfState::Waiting);  // the wait timer has not fired yet
    }
    // 25.000: the wait timer fires (10 x 1.5) and the election makes C, the greatest system id,
    // the DIS.
    REQUIRE(t.run(sec(25.0)));
    CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::Dis);
    CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::DisOther);
    CHECK(t.fsm("B", 0, Level::L1)->state == IntfState::DisOther);
    CHECK(t.fsm("A", 0, Level::L1)->dis_sysid.hex() == "333333333333");
    CHECK(t.fsm("B", 0, Level::L1)->dis_sysid.hex() == "333333333333");
    CHECK(t.fsm("C", 0, Level::L1)->dis_sysid.hex() == "333333333333");
    // C's pseudonode LSP is generated in the same event as the election.
    const Id psn = Id::lsp_id(sysid("333333333333"), 1, 0);
    CHECK(t.lsp("C", Level::L1, psn) != nullptr);
    // The self LSPs follow at 25.100 and the first SPF at 25.500.
    CHECK(t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0)) == nullptr);
    REQUIRE(t.run(sec(25.1)));
    CHECK(t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0)) != nullptr);
    CHECK(t.lsp("B", Level::L1, Id::lsp_id(sysid("222222222222"), 0, 0)) != nullptr);
    CHECK(t.lsp("C", Level::L1, Id::lsp_id(sysid("333333333333"), 0, 0)) != nullptr);
    // Every router holds all three router LSPs and the one pseudonode LSP.
    REQUIRE(t.run(sec(25.6)));
    for (const char* name : {"A", "B", "C"}) CHECK(t.lsp_count(name, Level::L1) == 4);
    // The LAN's own subnet is reachable at cost 10 from every router.
    for (const char* name : {"A", "B", "C"}) {
        REQUIRE(t.cost(name, "10.0.0.0/24").has_value());
        CHECK(*t.cost(name, "10.0.0.0/24") == 10);
    }
    CHECK(t.errors().empty());
}

TEST_CASE("T-5: the DIS tiebreak is the greatest system id, and a higher priority pre-empts") {
    SECTION("equal priorities: the greatest system id wins") {
        IsisNet t;
        three_on_a_lan(t);
        REQUIRE(t.run(sec(26.0)));
        CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::Dis);
    }
    SECTION("a higher priority wins regardless of the system id") {
        IsisNet t;
        IfaceSpec a_if = bcast("10.0.0.1");
        a_if.priority_l1 = 100;
        t.add("A", router("1111.1111.1111", {a_if}));
        t.add("B", router("2222.2222.2222", {bcast("10.0.0.2")}));
        t.add("C", router("3333.3333.3333", {bcast("10.0.0.3")}));
        t.lan({{"A", 0}, {"B", 0}, {"C", 0}});
        REQUIRE(t.run(sec(26.0)));
        CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::Dis);
        CHECK(t.fsm("B", 0, Level::L1)->state == IntfState::DisOther);
        CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::DisOther);
        CHECK(t.fsm("C", 0, Level::L1)->dis_sysid.hex() == "111111111111");
    }
    SECTION("a router that comes up later pre-empts the sitting DIS: no stickiness") {
        IsisNet t;
        IfaceSpec a_if = bcast("10.0.0.1");
        a_if.priority_l1 = 100;
        RouterSpec a = router("1111.1111.1111", {a_if});
        a.start_time = "constant (55.0)";  // A starts 30 s after the others have converged
        t.add("A", a);
        t.add("B", router("2222.2222.2222", {bcast("10.0.0.2")}));
        t.add("C", router("3333.3333.3333", {bcast("10.0.0.3")}));
        t.lan({{"A", 0}, {"B", 0}, {"C", 0}});
        REQUIRE(t.run(sec(30.0)));
        CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::Dis);
        CHECK(t.system("A")->isis_active == false);
        // A starts at 55, its adjacencies come up, and the next election makes A the DIS.
        REQUIRE(t.run(sec(90.0)));
        CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::Dis);
        CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::DisOther);
        CHECK(t.fsm("C", 0, Level::L1)->dis_sysid.hex() == "111111111111");
        CHECK(t.errors().empty());
    }
}

TEST_CASE("T-6 (corrected): the DIS hello interval is derived, and lost again at its first event") {
    IsisNet t;
    three_on_a_lan(t);
    REQUIRE(t.run(sec(25.0)));
    IntfFsm* dis = t.fsm("C", 0, Level::L1);
    IntfFsm* other = t.fsm("A", 0, Level::L1);
    REQUIRE(dis != nullptr);
    REQUIRE(other != nullptr);
    CHECK(dis->state == IntfState::Dis);
    // The derived interval is hello / multiplier, and entering DIS installs it as the live one.
    CHECK_THAT(dis->lan_dis_iih_interval, Catch::Matchers::WithinAbs(10.0 / 3.0, 1e-12));
    CHECK_THAT(other->lan_iih_send_interval, Catch::Matchers::WithinAbs(10.0, 1e-12));
    // But the DIS state's EXIT executive restores the slow interval on every event, including
    // the DIS -> DIS self loop that a received PDU takes, so by the time the other two routers'
    // elections have sent their IIHs the DIS is back on the slow rate. That is the model's
    // behaviour, verified in the reference sources; T-6's prediction of a sustained 10/3 s
    // interval and a sustained holding time of 10 is wrong, and sim/docs/spec-isis.md records
    // the correction.
    CHECK_THAT(dis->lan_iih_send_interval, Catch::Matchers::WithinAbs(10.0, 1e-12));
    const Neighbor* c_on_a = other->find_neighbor(sysid("333333333333"));
    REQUIRE(c_on_a != nullptr);
    CHECK(c_on_a->state == NbrState::Up);
    CHECK(t.errors().empty());
}

TEST_CASE("T-6 (corrected): a neighbour that stops sending IIHs dies when its holding time expires") {
    IsisNet t;
    three_on_a_lan(t);
    // Fail C's LAN interface at t = 40 without any notification to A and B: C's own FSM goes
    // down, and A and B have to time C out.
    t.fail_link("C", 0, sec(40.0));
    REQUIRE(t.run(sec(40.0)));
    CHECK(t.fsm("C", 0, Level::L1)->state == IntfState::Down);
    CHECK(t.fsm("A", 0, Level::L1)->num_up_neighbors == 2);
    // C became DIS at 25.000 and sent one IIH at the fast rate, which advertised a holding time
    // of 10; its exit executive then restored the slow rate, so the IIHs at 28.3333 and 38.3333
    // advertised 30 again. A armed its hold timer from the one at 38.3333, so it declares C
    // dead at 68.3333 -- not 10 s after C's last IIH, as T-6 predicted.
    REQUIRE(t.run(sec(68.0)));
    CHECK(t.fsm("A", 0, Level::L1)->find_neighbor(sysid("333333333333")) != nullptr);
    REQUIRE(t.run(sec(68.4)));
    CHECK(t.fsm("A", 0, Level::L1)->find_neighbor(sysid("333333333333")) == nullptr);
    CHECK(t.fsm("A", 0, Level::L1)->num_up_neighbors == 1);
    // And the election that follows makes B, the next greatest system id, the DIS.
    CHECK(t.fsm("B", 0, Level::L1)->state == IntfState::Dis);
    CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::DisOther);
    CHECK(t.errors().empty());
}

TEST_CASE("T-7: the wait interval is the hello interval times 1.5") {
    IsisNet t;
    IfaceSpec f = bcast("10.0.0.1");
    f.hello_l1 = 4.0;
    IfaceSpec g = bcast("10.0.0.2");
    g.hello_l1 = 4.0;
    t.add("A", router("1111.1111.1111", {f}));
    t.add("B", router("2222.2222.2222", {g}));
    t.lan({{"A", 0}, {"B", 0}});
    REQUIRE(t.run(sec(15.9)));
    CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::Waiting);
    CHECK_THAT(t.fsm("A", 0, Level::L1)->wait_interval, Catch::Matchers::WithinAbs(6.0, 1e-12));
    REQUIRE(t.run(sec(16.0)));
    CHECK(t.fsm("B", 0, Level::L1)->state == IntfState::Dis);
    CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::DisOther);
    // The DIS hello interval is 4/3.
    CHECK_THAT(t.fsm("B", 0, Level::L1)->lan_dis_iih_interval, Catch::Matchers::WithinAbs(4.0 / 3.0, 1e-12));
    CHECK(t.errors().empty());
}

TEST_CASE("T-8: a one-way IIH drops the adjacency back to Initializing, not to Down") {
    IsisNet t;
    three_on_a_lan(t);
    // At t = 40 B sends C an IIH that no longer lists C.
    t.inject("C", 0, 40.0,
             make_lan_iih(sysid("222222222222"), Level::L1, Level::L1, {*Id::from_hex("490001")},
                          a4("10.0.0.2"), {}));
    REQUIRE(t.run(sec(39.0)));
    IntfFsm* c = t.fsm("C", 0, Level::L1);
    REQUIRE(c != nullptr);
    CHECK(c->num_up_neighbors == 2);
    CHECK(c->state == IntfState::Dis);
    REQUIRE(t.run(sec(40.0)));
    const Neighbor* b = c->find_neighbor(sysid("222222222222"));
    REQUIRE(b != nullptr);
    CHECK(b->state == NbrState::Initializing);  // NOT Down
    CHECK(c->num_up_neighbors == 1);
    // The state change ran a fresh election, which C still wins.
    CHECK(c->state == IntfState::Dis);
    CHECK(t.errors().empty());
}

TEST_CASE("T-8: when the last adjacency leaves Up the CSNP and PSNP timers are cancelled") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {bcast("10.0.0.1")}));
    t.add("B", router("2222.2222.2222", {bcast("10.0.0.2")}));
    t.lan({{"A", 0}, {"B", 0}});
    t.inject("A", 0, 40.0,
             make_lan_iih(sysid("222222222222"), Level::L1, Level::L1, {*Id::from_hex("490001")},
                          a4("10.0.0.2"), {}));
    REQUIRE(t.run(sec(39.0)));
    IntfFsm* a = t.fsm("A", 0, Level::L1);
    REQUIRE(a->num_up_neighbors == 1);
    REQUIRE(t.run(sec(40.0)));
    CHECK(a->num_up_neighbors == 0);
    CHECK(!netlab::process::kp::op_ev_valid(a->csnp_timer));
    CHECK(!netlab::process::kp::op_ev_valid(a->psnp_timer));
    CHECK(t.errors().empty());
}

TEST_CASE("T-13: the pseudonode LSP charges every entry metric 0") {
    IsisNet t;
    // A and B on one LAN; B also owns a stub LAN 10.2.0.0/24 on an interface with no link.
    t.add("A", router("1111.1111.1111", {bcast("10.0.0.1")}));
    t.add("B", router("2222.2222.2222", {bcast("10.0.0.2"), bcast("10.2.0.1")}));
    t.lan({{"A", 0}, {"B", 0}});
    REQUIRE(t.run(sec(30.0)));
    // B has the greater system id, so B is the DIS and owns the pseudonode.
    CHECK(t.fsm("B", 0, Level::L1)->state == IntfState::Dis);
    const Id psn = Id::lsp_id(sysid("222222222222"), 1, 0);
    const Pdu* lsp = t.lsp("A", Level::L1, psn);
    REQUIRE(lsp != nullptr);
    // Its id ends in B's circuit id and 00, its first sequence number is our 1, the
    // default-metric bit is clear, and it carries exactly the MT and IS-Neighbours TLVs.
    CHECK(lsp->lsp_id.hex() == "2222222222220100");
    CHECK(lsp->sequence_num == 1);
    CHECK((lsp->lsp_bit_fields & lsp_bit::kDefaultMetric) == 0);
    CHECK(lsp->tlvs.size() == 2);
    CHECK(lsp->find(TlvType::LspMt) != nullptr);
    REQUIRE(lsp->find(TlvType::IsNeighbors) != nullptr);
    const auto* entries = lsp->find(TlvType::IsNeighbors)->neighbors();
    REQUIRE(entries != nullptr);
    REQUIRE(entries->size() == 2);
    // The DIS lists itself first, and every entry's metric is 0.
    CHECK((*entries)[0].nbr_id.hex() == "22222222222200");
    CHECK((*entries)[0].metric == 0);
    CHECK((*entries)[0].intf_index == kIntfIndexInvalid);
    CHECK((*entries)[1].nbr_id.hex() == "11111111111100");
    CHECK((*entries)[1].metric == 0);
    // So A's cost to B's stub is 10 (A to the pseudonode) + 0 + 10 (B to the prefix).
    REQUIRE(t.cost("A", "10.2.0.0/24").has_value());
    CHECK(*t.cost("A", "10.2.0.0/24") == 20);
    const RteEntry* e = t.route("A", "10.2.0.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->rte_type == RteType::L1Internal);
    REQUIRE(e->next_hops.size() == 1);
    // The next hop is B's real address, resolved through the pseudonode, out of interface 0.
    CHECK(e->next_hops.front().address == a4("10.0.0.2"));
    CHECK(e->next_hops.front().intf_index == 0);
    CHECK(t.errors().empty());
}

TEST_CASE("T-13: a third router grows the pseudonode LSP and bumps its sequence number") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {bcast("10.0.0.1")}));
    t.add("B", router("2222.2222.2222", {bcast("10.0.0.2"), bcast("10.2.0.1")}));
    RouterSpec c = router("0333.3333.3333", {bcast("10.0.0.3")});
    c.start_time = "constant (60.0)";  // C joins after A and B have converged
    t.add("C", c);
    t.lan({{"A", 0}, {"B", 0}, {"C", 0}});
    REQUIRE(t.run(sec(40.0)));
    const Id psn = Id::lsp_id(sysid("222222222222"), 1, 0);
    REQUIRE(t.lsp("B", Level::L1, psn) != nullptr);
    CHECK(t.lsp("B", Level::L1, psn)->find(TlvType::IsNeighbors)->neighbors()->size() == 2);
    CHECK(t.lsp("B", Level::L1, psn)->sequence_num == 1);
    // C's system id is smaller than B's, so B stays DIS; the pseudonode LSP grows to three
    // entries and its own counter advances.
    REQUIRE(t.run(sec(100.0)));
    CHECK(t.fsm("B", 0, Level::L1)->state == IntfState::Dis);
    const Pdu* lsp = t.lsp("B", Level::L1, psn);
    REQUIRE(lsp != nullptr);
    CHECK(lsp->find(TlvType::IsNeighbors)->neighbors()->size() == 3);
    CHECK(lsp->sequence_num > 1);
    // And A's cost to the stub is unchanged, because the pseudonode's entries cost nothing.
    REQUIRE(t.cost("A", "10.2.0.0/24").has_value());
    CHECK(*t.cost("A", "10.2.0.0/24") == 20);
    CHECK(t.errors().empty());
}

TEST_CASE("T-14: a router that loses the DIS election leaves its pseudonode LSP behind") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {bcast("10.0.0.1")}));
    t.add("B", router("2222.2222.2222", {bcast("10.0.0.2")}));
    t.lan({{"A", 0}, {"B", 0}});
    // At t = 60 A's priority rises, so A wins the next election. The injected IIH is A's own
    // view of the LAN... instead, drive it the way the model does: raise A's priority by
    // injecting a hello from a new system with a higher priority, which becomes the DIS.
    t.inject("B", 0, 60.0,
             make_lan_iih(sysid("090909090909"), Level::L1, Level::L1, {*Id::from_hex("490001")},
                          a4("10.0.0.9"), {sysid("222222222222")}, 200));
    t.inject("A", 0, 60.0,
             make_lan_iih(sysid("090909090909"), Level::L1, Level::L1, {*Id::from_hex("490001")},
                          a4("10.0.0.9"), {sysid("111111111111")}, 200));
    REQUIRE(t.run(sec(40.0)));
    const Id old_psn = Id::lsp_id(sysid("222222222222"), 1, 0);
    REQUIRE(t.lsp("A", Level::L1, old_psn) != nullptr);
    const std::size_t before = t.lsp_count("A", Level::L1);
    REQUIRE(t.run(sec(61.0)));
    // The new system wins the election with priority 200, so B is no longer the DIS.
    CHECK(t.fsm("B", 0, Level::L1)->state == IntfState::DisOther);
    CHECK(t.fsm("B", 0, Level::L1)->dis_sysid.hex() == "090909090909");
    // B's old pseudonode LSP is still in every database: nothing purges it, and no LSP with a
    // zero sequence number or a zero lifetime was ever sent (spec 8.2, 19.5).
    CHECK(t.lsp("A", Level::L1, old_psn) != nullptr);
    CHECK(t.lsp_count("A", Level::L1) >= before);
    CHECK(t.errors().empty());
}

TEST_CASE("T-15: every router on a LAN sends periodic CSNPs, not only the DIS") {
    IsisNet t;
    three_on_a_lan(t);
    REQUIRE(t.run(sec(60.0)));
    // Counting PDUs on the wire needs a packet trace, which the harness does not keep; what is
    // observable here is that the CSNP timer is armed on every router, DIS or not (spec 12.7).
    for (const char* name : {"A", "B", "C"}) {
        IntfFsm* fsm = t.fsm(name, 0, Level::L1);
        REQUIRE(fsm != nullptr);
        CHECK(netlab::process::kp::op_ev_valid(fsm->csnp_timer));
        CHECK(netlab::process::kp::op_ev_valid(fsm->psnp_timer));
    }
    CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::DisOther);
    CHECK(t.errors().empty());
}

TEST_CASE("T-12: the neighbour-change notification goes to the interface FSM on a LAN") {
    // A broadcast circuit posts ISISC_NEIGHBOR_CHANGE_CODE to the interface FSM, which re-runs
    // the election; a point-to-point circuit posts an LS-change code to the root instead. The
    // observable difference is that the LAN re-elects while the point-to-point link
    // regenerates an LSP (spec 6.8).
    IsisNet t;
    three_on_a_lan(t);
    REQUIRE(t.run(sec(20.0)));
    // Every adjacency reached Up at 20.000, so each router ran two elections' worth of
    // notifications before the wait timer fired -- but the interface is still in Waiting,
    // because a NEIGHBOR_CHANGE has no transition out of Waiting.
    CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::Waiting);
    CHECK(t.fsm("A", 0, Level::L1)->num_up_neighbors == 2);
    CHECK(t.errors().empty());
}
