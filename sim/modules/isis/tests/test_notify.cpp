// The one notification site of spec-isis.md section 6.8, the interrupt the IP layer sends to
// start IS-IS (section 1.1 and 21.3) and the header check on the wire
// (acceptance tests T-11 and T-12).
#include <catch2/catch_test_macros.hpp>

#include "isisnet.hpp"

using namespace netlab::isis;
using namespace netlab::isis::testing;

TEST_CASE("T-12: a point-to-point neighbour change posts one LS-change code and no code 23") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1));
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(30.0)));
    // Creating the neighbour notifies nobody, because `isis_neighbor_create` pre-sets the state
    // the first `state_change` then installs; the one notification is the entry into `Up`.
    CHECK(t.counters("A").ls_nbr_change_posted == 1);
    CHECK(t.counters("A").neighbor_change_posted == 0);
    // The naive counts a port that initialises the state differently would produce are two.
    CHECK(t.fsm("A", 0, Level::L1)->neighbors.size() == 1);
    CHECK(t.errors().empty());
}

TEST_CASE("T-12: a broadcast neighbour change posts code 23 twice and no LS-change code") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {bcast("10.0.0.1")}, Level::L1));
    t.add("B", router("2222.2222.2222", {bcast("10.0.0.2")}, Level::L1));
    t.add("C", router("3333.3333.3333", {bcast("10.0.0.3")}, Level::L1));
    t.lan({{"A", 0}, {"B", 0}, {"C", 0}});
    // Up to the wait timer: two neighbours, one state change each (Initializing -> Up).
    REQUIRE(t.run(sec(24.9)));
    CHECK(t.counters("A").neighbor_change_posted == 2);
    CHECK(t.counters("A").ls_nbr_change_posted == 0);
    // The interface change that follows the election is posted by the interface FSM, not by the
    // neighbour, and only when the elected DIS differs from the previous one -- which it does,
    // the previous one being the placeholder.
    REQUIRE(t.run(sec(26.0)));
    CHECK(t.counters("A").ls_intf_change_posted == 1);
    CHECK(t.counters("A").neighbor_change_posted == 2);
    CHECK(t.errors().empty());
}

TEST_CASE("T-11: a PDU whose header check fails is dropped with one log entry") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1));
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
    t.connect("A", 0, "B", 0);
    // A level-1 LSP whose id_length is 4 where A's System ID Length is 6.
    Pdu bad = make_lsp(*Id::from_hex("77777777"), Level::L1, 3, {*Id::from_hex("490001")}, {}, {});
    bad.header.id_length = 4;
    t.inject("A", 0, 20.0, bad);
    // One whose max_area_addrs is 7: a level-1 LSP is dropped for it.
    Pdu bad_maa = make_lsp(*Id::from_hex("888888888888"), Level::L1, 3, {*Id::from_hex("490001")}, {}, {});
    bad_maa.header.max_area_addrs = 7;
    t.inject("A", 0, 21.0, bad_maa);
    // The same value in a level-2 LSP is accepted, because level-2 PDUs skip that check -- but
    // A runs level 1 only, so it is dropped at the level check instead, with no log entry.
    Pdu l2 = make_lsp(*Id::from_hex("999999999999"), Level::L2, 3, {*Id::from_hex("490001")}, {}, {});
    l2.header.max_area_addrs = 7;
    t.inject("A", 0, 22.0, l2);
    REQUIRE(t.run(sec(23.0)));
    CHECK(t.system("A")->log.count(LogKind::DiscardPacket) == 2);
    CHECK(t.lsp("A", Level::L1, Id::lsp_id(*Id::from_hex("888888888888"), 0, 0)) == nullptr);
    CHECK(t.lsp_count("A", Level::L2) == 0);
    CHECK(t.errors().empty());
}

TEST_CASE("an id_length of 0 is read as 6 and the PDU is accepted") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1));
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
    t.connect("A", 0, "B", 0);
    Pdu zero = make_lsp(*Id::from_hex("777777777777"), Level::L1, 3, {*Id::from_hex("490001")}, {}, {});
    zero.header.id_length = 0;
    zero.header.max_area_addrs = 0;  // read as 3
    t.inject("A", 0, 20.0, zero);
    REQUIRE(t.run(sec(21.0)));
    CHECK(t.system("A")->log.count(LogKind::DiscardPacket) == 0);
    CHECK(t.lsp("A", Level::L1, Id::lsp_id(*Id::from_hex("777777777777"), 0, 0)) != nullptr);
    CHECK(t.errors().empty());
}

TEST_CASE("the import-table wake-up parks IS-IS in import_rte_table for the whole run") {
    IsisNet t;
    RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1);
    a.import_routing_table = true;
    t.add("A", a);
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(40.0)));
    // IP woke IS-IS with the import code, so the root never ran `isis_proc_init`: no system
    // state, no PDUs, no database (spec 4, 21.3).
    CHECK(!t.system("A")->isis_active);
    CHECK(t.system("A")->intf_table.empty());
    CHECK(t.counters("A").pdus_sent == 0);
    CHECK(t.lsp_count("A", Level::L1) == 0);
    // B is unaffected and keeps sending its own hellos.
    CHECK(t.counters("B").ish_sent > 0);
    CHECK(t.errors().empty());
}
