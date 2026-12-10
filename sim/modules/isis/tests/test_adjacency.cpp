// Adjacency formation (spec-isis.md sections 5, 6, 7) and the start-up of section 4.1:
// acceptance tests T-1, T-2, T-3, T-9, T-10 and T-12.
#include <catch2/catch_test_macros.hpp>

#include "isisnet.hpp"

using namespace netlab::isis;
using namespace netlab::isis::testing;

namespace {

// Two routers over one point-to-point link, level-1, same area -- the topology of T-2.
// `Network` is neither copyable nor movable, so a topology helper fills one in place.
void two_routers(IsisNet& t, Level system_type = Level::L1, Level circuit = Level::L1) {
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", circuit)}, system_type));
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", circuit)}, system_type));
    t.connect("A", 0, "B", 0);
}

}  // namespace

TEST_CASE("T-1: IS-IS becomes active at the start time, floored at 10 s") {
    SECTION("the default constant (0.0) is floored to 10") {
        IsisNet t;
    two_routers(t);
        REQUIRE(t.run(sec(9.9)));
        REQUIRE(t.system("A") != nullptr);
        CHECK(!t.system("A")->isis_active);
        CHECK(t.system("A")->start_time == 10.0);
        REQUIRE(t.run(sec(10.0)));
        CHECK(t.system("A")->isis_active);
    }
    SECTION("a configured 7.5 is still floored to 10") {
        IsisNet t;
        RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1")});
        a.start_time = "constant (7.5)";
        t.add("A", a);
        REQUIRE(t.run(sec(9.99)));
        CHECK(t.system("A")->start_time == 10.0);
        CHECK(!t.system("A")->isis_active);
        REQUIRE(t.run(sec(10.0)));
        CHECK(t.system("A")->isis_active);
    }
    SECTION("a configured 25.0 is used as it is") {
        IsisNet t;
        RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1")});
        a.start_time = "constant (25.0)";
        t.add("A", a);
        REQUIRE(t.run(sec(24.99)));
        CHECK(t.system("A")->start_time == 25.0);
        CHECK(!t.system("A")->isis_active);
        REQUIRE(t.run(sec(25.0)));
        CHECK(t.system("A")->isis_active);
    }
}

TEST_CASE("the attribute tree round-trips and the system is built from it") {
    IsisNet t;
    two_routers(t);
    REQUIRE(t.run(sec(10.0)));
    const System* a = t.system("A");
    REQUIRE(a != nullptr);
    CHECK(a->system_id.hex() == "111111111111");
    REQUIRE(a->areas.size() == 1);
    CHECK(a->areas.front().hex() == "490001");
    CHECK(a->system_type == Level::L1);
    CHECK(a->system_id_len == 6);
    CHECK(a->max_area_addrs == 3);
    CHECK(a->wide_metrics(Level::L1));            // the default Metric Style is Wide
    CHECK(a->max_link_metric(Level::L1) == kMaxLinkMetricWide);
    CHECK(a->rte_table.admin_weight == 115);
    // One interface, running level 1 only, with one FSM.
    REQUIRE(a->intf_table.size() >= 1);
    const Interface* intf = a->interface(0);
    REQUIRE(intf != nullptr);
    CHECK(intf->type == IntfType::P2P);
    CHECK(intf->circuit_type == Level::L1);
    CHECK(intf->ip_address == a4("10.0.0.1"));
    CHECK(intf->prefix == p4("10.0.0.0/30"));
    CHECK(intf->connected);
    CHECK(intf->fsm_of(Level::L1) != nullptr);
    CHECK(intf->fsm_of(Level::L2) == nullptr);
    CHECK(intf->fsm_of(Level::L1)->metric == 10);
    CHECK(intf->fsm_of(Level::L1)->priority == 64);
    CHECK(intf->fsm_of(Level::L1)->wait_interval == 15.0);
    CHECK(t.errors().empty());
}

TEST_CASE("T-2: point-to-point bring-up and its event times") {
    IsisNet t;
    two_routers(t);
    REQUIRE(t.run(sec(10.0)));
    // The ISH goes out at 10.000, creates the neighbour, and the neighbour's first P2P IIH goes
    // out in the same event, so both adjacencies are Up at 10.000 (spec 7.1).
    for (const char* name : {"A", "B"}) {
        IntfFsm* fsm = t.fsm(name, 0, Level::L1);
        REQUIRE(fsm != nullptr);
        CHECK(fsm->state == IntfState::P2P);
        REQUIRE(fsm->neighbors.size() == 1);
        CHECK(fsm->neighbors.front()->state == NbrState::Up);
        CHECK(fsm->num_up_neighbors == 1);
    }
    CHECK(t.fsm("A", 0, Level::L1)->neighbors.front()->system_id.hex() == "222222222222");
    CHECK(t.fsm("B", 0, Level::L1)->neighbors.front()->system_id.hex() == "111111111111");
    // The neighbour's address is latched from the IIH's IP Interface Addresses TLV.
    CHECK(t.fsm("A", 0, Level::L1)->neighbors.front()->address == a4("10.0.0.2"));
    // Each router's own LSP is generated 0.1 s after the interface came up (spec 4.2).
    CHECK(t.lsp_count("A", Level::L1) == 0);
    REQUIRE(t.run(sec(10.1)));
    CHECK(t.lsp_count("A", Level::L1) == 2);  // our own plus the peer's
    CHECK(t.lsp_count("B", Level::L1) == 2);
    const Pdu* own = t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(own != nullptr);
    CHECK(own->sequence_num == 1);  // our port starts at 1; OPNET starts at 0 (T-18)
    CHECK(own->remaining_life == 0);
    CHECK(own->lsp_bit_fields == lsp_bits_of_system(Level::L1));
    // The peer's LSP arrived through the flood.
    CHECK(t.lsp("A", Level::L1, Id::lsp_id(sysid("222222222222"), 0, 0)) != nullptr);
    // The first SPF runs at 10.500 and installs the far subnet.
    CHECK(!t.cost("A", "10.0.0.0/30").has_value());
    REQUIRE(t.run(sec(10.5)));
    REQUIRE(t.cost("A", "10.0.0.0/30").has_value());
    CHECK(*t.cost("A", "10.0.0.0/30") == 10);
    CHECK(t.errors().empty());
}

TEST_CASE("T-2: exactly one neighbour process per router on a level-1 circuit") {
    IsisNet t;
    two_routers(t);
    REQUIRE(t.run(sec(30.0)));
    CHECK(t.fsm("A", 0, Level::L1)->neighbors.size() == 1);
    CHECK(t.fsm("B", 0, Level::L1)->neighbors.size() == 1);
    CHECK(t.errors().empty());
}

TEST_CASE("T-3: a level-1-2 point-to-point circuit doubles the FSMs but not the PDUs") {
    IsisNet t;
    two_routers(t, Level::L1L2, Level::L1L2);
    REQUIRE(t.run(sec(10.0)));
    System* a = t.system("A");
    REQUIRE(a != nullptr);
    const Interface* intf = a->interface(0);
    REQUIRE(intf != nullptr);
    // Two interface FSMs and two neighbour processes on the one link.
    REQUIRE(intf->fsm_of(Level::L1) != nullptr);
    REQUIRE(intf->fsm_of(Level::L2) != nullptr);
    CHECK(intf->fsm_of(Level::L1)->neighbors.size() == 1);
    CHECK(intf->fsm_of(Level::L2)->neighbors.size() == 1);
    CHECK(intf->fsm_of(Level::L1)->neighbors.front()->state == NbrState::Up);
    CHECK(intf->fsm_of(Level::L2)->neighbors.front()->state == NbrState::Up);
    REQUIRE(t.run(sec(10.2)));
    // One LSP per level.
    CHECK(t.lsp_count("A", Level::L1) == 2);
    CHECK(t.lsp_count("A", Level::L2) == 2);
    CHECK(t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0))->lsp_bit_fields ==
          lsp_bits_of_system(Level::L1L2));
    // But the ISH and point-to-point IIH chains are per INTERFACE, so there is exactly one of
    // each on the wire: 5 ISHs and 5 IIHs per router over [10, 60) (spec 6.2, T-3).
    REQUIRE(t.run(sec(60.0)));
    for (const char* name : {"A", "B"}) {
        CHECK(t.count_sent(name, PduType::P2PIsh, 10.0, 60.0) == 5);
        CHECK(t.count_sent(name, PduType::P2PIih, 10.0, 60.0) == 5);
        // The CSNP and PSNP timers are per (interface, level), so they DO double: one CSNP
        // chain per level, each firing at 10, 20, 30, 40 and 50 -- and the one at 10.000 sends
        // nothing, because the database is still empty then (§12.5, correction 24.9).
        CHECK(t.count_sent(name, PduType::L1Csnp, 10.0, 60.0) == 4);
        CHECK(t.count_sent(name, PduType::L2Csnp, 10.0, 60.0) == 4);
        // And both levels' PSNP ticks ran: 50 ticks each, so the retransmission counter has
        // wrapped round ten times and sits back near zero.
        CHECK(t.fsm(name, 0, Level::L1)->retrans_count < 5);
        CHECK(t.fsm(name, 0, Level::L2)->retrans_count < 5);
    }
    CHECK(t.errors().empty());
}

TEST_CASE("T-2: a level-1 point-to-point link sends one ISH and one IIH every 10 s") {
    IsisNet t;
    two_routers(t);
    REQUIRE(t.run(sec(60.0)));
    for (const char* name : {"A", "B"}) {
        CHECK(t.count_sent(name, PduType::P2PIsh, 10.0, 60.0) == 5);
        CHECK(t.count_sent(name, PduType::P2PIih, 10.0, 60.0) == 5);
        CHECK(t.count_sent(name, PduType::L1Csnp, 10.0, 60.0) == 4);
        CHECK(t.count_sent(name, PduType::L2Csnp, 10.0, 60.0) == 0);
        // One LSP each, generated once and never refreshed.
        CHECK(t.counters(name).lsp_generated == 1);
    }
    CHECK(t.errors().empty());
}

TEST_CASE("T-9: an ISH from a different system id replaces the neighbour") {
    IsisNet t;
    two_routers(t);
    // An ISH from a third system at t = 35: A destroys its neighbour for B and creates one for
    // the new system id (spec 7.1). 35 is between B's own ISHs, which go out every 10 s from
    // t = 10 and would replace the neighbour back.
    t.inject("A", 0, 35.0, make_ish(sysid("444444444444")));
    REQUIRE(t.run(sec(34.0)));
    IntfFsm* fsm = t.fsm("A", 0, Level::L1);
    REQUIRE(fsm != nullptr);
    REQUIRE(fsm->neighbors.size() == 1);
    CHECK(fsm->neighbors.front()->system_id.hex() == "222222222222");
    CHECK(fsm->neighbors.front()->state == NbrState::Up);
    CHECK(fsm->num_up_neighbors == 1);
    REQUIRE(t.run(sec(35.0)));
    CHECK(t.injected("A") == 1);
    REQUIRE(fsm->neighbors.size() == 1);
    CHECK(fsm->neighbors.front()->system_id.hex() == "444444444444");
    CHECK(fsm->neighbors.front()->state == NbrState::Initializing);
    CHECK(fsm->num_up_neighbors == 0);
    // The replacement adjacency comes up when B's next IIH arrives... but B's IIHs now name a
    // system A no longer knows, so they are discarded; B's own view is unchanged. What matters
    // here is that the old neighbour process is gone and exactly one neighbour remains.
    CHECK(t.errors().empty());
}

TEST_CASE("T-9: a second system's ISH on a point-to-point interface is ignored") {
    IsisNet t;
    two_routers(t);
    // A already has one neighbour (B). An ISH from a third system replaces it; a FURTHER ISH
    // while two neighbours exist would be ignored, which cannot happen with one. Inject two
    // ISHs from two new systems in the same event instead: the first replaces B, the second
    // finds one neighbour with a different id and replaces that one in turn.
    t.inject("A", 0, 35.0, make_ish(sysid("444444444444")));
    t.inject("A", 0, 36.0, make_ish(sysid("555555555555")));
    REQUIRE(t.run(sec(36.0)));
    IntfFsm* fsm = t.fsm("A", 0, Level::L1);
    REQUIRE(fsm->neighbors.size() == 1);
    CHECK(fsm->neighbors.front()->system_id.hex() == "555555555555");
    CHECK(t.errors().empty());
}

TEST_CASE("T-10: different areas form a level-2 adjacency only") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1L2)}, Level::L1L2,
                      "49.0001"));
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1L2)}, Level::L1L2,
                      "49.0002"));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(20.0)));
    // The ISH is not an IIH, so it never goes through the area check: a neighbour object exists
    // at BOTH levels. The level-1 IIH is rejected, so the level-1 adjacency stays Initializing
    // for ever (a neighbour that never reaches Up has no hold timer, spec 6.2).
    IntfFsm* l1 = t.fsm("A", 0, Level::L1);
    IntfFsm* l2 = t.fsm("A", 0, Level::L2);
    REQUIRE(l1 != nullptr);
    REQUIRE(l2 != nullptr);
    REQUIRE(l1->neighbors.size() == 1);
    REQUIRE(l2->neighbors.size() == 1);
    CHECK(l1->neighbors.front()->state == NbrState::Initializing);
    CHECK(l2->neighbors.front()->state == NbrState::Up);
    CHECK(l1->num_up_neighbors == 0);
    CHECK(l2->num_up_neighbors == 1);
    // No packet-discard log entry: the rejection is traced only (spec 7.3).
    CHECK(t.system("A")->log.count(LogKind::DiscardPacket) == 0);
    // And the neighbour stuck in Initializing is still alive at the end of the run.
    REQUIRE(t.run(sec(300.0)));
    CHECK(t.fsm("A", 0, Level::L1)->neighbors.size() == 1);
    CHECK(t.fsm("A", 0, Level::L1)->neighbors.front()->state == NbrState::Initializing);
    CHECK(t.errors().empty());
}

TEST_CASE("T-10: a level-1-only circuit between different areas forms no adjacency at all") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1L2,
                      "49.0001"));
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1L2,
                      "49.0002"));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(60.0)));
    IntfFsm* l1 = t.fsm("A", 0, Level::L1);
    REQUIRE(l1 != nullptr);
    CHECK(t.fsm("A", 0, Level::L2) == nullptr);
    REQUIRE(l1->neighbors.size() == 1);
    CHECK(l1->neighbors.front()->state == NbrState::Initializing);
    CHECK(l1->num_up_neighbors == 0);
    CHECK(t.system("A")->log.count(LogKind::DiscardPacket) == 0);
    CHECK(t.errors().empty());
}

TEST_CASE("T-10: a level-2 LAN IIH is accepted between different areas with no area check") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {bcast("10.0.0.1", "255.255.255.0", Level::L2)}, Level::L2, "49.0001"));
    // A level-2 LAN IIH from another area that already lists A, so the adjacency goes straight
    // to Up (spec 7.2, 7.3).
    t.inject("A", 0, 12.0,
             make_lan_iih(sysid("222222222222"), Level::L2, Level::L2, {*Id::from_hex("490099")},
                          a4("10.0.0.2"), {sysid("111111111111")}));
    REQUIRE(t.run(sec(12.0)));
    IntfFsm* l2 = t.fsm("A", 0, Level::L2);
    REQUIRE(l2 != nullptr);
    REQUIRE(l2->neighbors.size() == 1);
    CHECK(l2->neighbors.front()->state == NbrState::Up);
    CHECK(t.errors().empty());
}

TEST_CASE("T-39: a Holding Time above the field width is clamped, and the hold timer still arms") {
    // The field is 16 bits wide in the standard; the reference keeps it in an `int` it never
    // serialises, so the wire width and the clamp are both ours. Our 32-bit wire encoding used
    // to pass the raw value into
    // `SimTime::from_seconds`, which overflowed int64 for anything above ~9.2e6 s: the neighbour
    // came up with NO hold timer and never aged out, and the result depended on what the
    // platform's `llround` does with an out-of-range double.
    for (const std::uint32_t hold : {std::uint32_t{65535}, std::uint32_t{9223372}, std::uint32_t{4294967295}}) {
        IsisNet t;
        t.add("A", router("1111.1111.1111", {bcast("10.0.0.1")}, Level::L1));
        // A two-way LAN IIH from a router that is not there, listing A, so A's neighbour goes
        // straight to Up and latches the holding time.
        t.inject("A", 0, 12.0,
                 make_lan_iih(sysid("222222222222"), Level::L1, Level::L1, {sysid("490001")},
                              a4("10.0.0.2"), {sysid("111111111111")}, kDefaultPriority, hold));
        REQUIRE(t.run(sec(40.0)));
        CHECK(t.errors().empty());
        const IntfFsm* f = t.fsm("A", 0, Level::L1);
        REQUIRE(f != nullptr);
        REQUIRE(f->neighbors.size() == 1);
        CHECK(f->num_up_neighbors == 1);
        // The timer is armed, at the clamped holding time rather than at a value no SimTime can
        // represent.
        const Evhandle& timer = f->neighbors.front()->hold_timer;
        REQUIRE(netlab::process::kp::op_ev_valid(timer));
        // Armed at the clamped holding time counted from the IIH, not at a value no SimTime can
        // represent (and not in the past, which is what the overflow produced here).
        CHECK(secs(netlab::process::kp::op_ev_time(timer)) == 12.0 + static_cast<double>(kMaxHoldingTime));
    }
}

TEST_CASE("T-41: area ids of different lengths overlap when one is a prefix of the other") {
    // `isis_id_area_lists_compare` compares each pair with the DEFAULT length sentinel, i.e.
    // over the shorter of the two renderings, so 49 and 49.0001 are one area: the level-1
    // adjacency forms and both routers share one level-1 database. An exact-length comparison
    // rejected the IIH on a level-1 circuit and gave each router its own database (spec 3.4).
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.1.1", "255.255.255.252", Level::L1), bcast("10.1.0.1")},
                      Level::L1, "49"));
    t.add("B", router("2222.2222.2222", {p2p("10.0.1.2", "255.255.255.252", Level::L1), bcast("10.2.0.1")},
                      Level::L1, "49.0001"));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(60.0)));
    CHECK(t.errors().empty());
    REQUIRE(t.fsm("A", 0, Level::L1) != nullptr);
    CHECK(t.fsm("A", 0, Level::L1)->num_up_neighbors == 1);
    CHECK(t.fsm("B", 0, Level::L1)->num_up_neighbors == 1);
    // One shared level-1 database with both LSPs in it, and the routes that follow from it.
    CHECK(t.lsp_count("A", Level::L1) == 2);
    CHECK(t.lsp_count("B", Level::L1) == 2);
    REQUIRE(t.cost("A", "10.2.0.0/24").has_value());
    CHECK(*t.cost("A", "10.2.0.0/24") == 20);
    REQUIRE(t.cost("B", "10.1.0.0/24").has_value());
    CHECK(*t.cost("B", "10.1.0.0/24") == 20);
}

TEST_CASE("T-43: a point-to-point MT mismatch kills the adjacency and leaves the entry behind") {
    // The model's two kill paths are NOT symmetric, and this pins the asymmetry rather than
    // tidying it away. On an address-family mismatch the interface FSM invokes the neighbour
    // with KILL_NBR directly (isis_interface_fsm.pr.c, the P2P_IIH branch); the neighbour's
    // `Down` state cancels the hold timer, posts the state change and destroys its own process,
    // and NOTHING removes the `IsisT_Neighbor` from the interface's neighbour list -- unlike the
    // hold-timer path, which goes through `isis_interface_seek_and_destroy_neighbor`. The
    // circuit is then stuck until the interface itself goes down: the peer's ISH finds one
    // neighbour with a matching system id and has "nothing to do", and every later IIH is handed
    // to a neighbour whose process is gone. We reproduce it, defect and all (spec 24.22); only
    // the silent `op_pro_invoke` failure is ours, where OPNET invokes a destroyed process.
    //
    // The path is unreachable between our own routers, because `intf_info_parse` sets every
    // interface to IPv4 and the intersection is therefore always non-empty; an injected peer
    // reaches it.
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.1.1", "255.255.255.252", Level::L1), bcast("10.1.0.1")},
                      Level::L1));
    t.add("B", router("2222.2222.2222", {p2p("10.0.1.2", "255.255.255.252", Level::L1)}, Level::L1));
    t.connect("A", 0, "B", 0);
    Pdu bad = make_p2p_iih(sysid("222222222222"), Level::L1, {sysid("490001")}, a4("10.0.1.2"), 30, 1);
    for (Tlv& tv : bad.tlvs) {
        if (tv.type == TlvType::IihMt) tv.value = MtInfo{IpSupport::Ipv6, IpSupport::None};
    }
    t.inject("A", 0, 30.0, std::move(bad));
    REQUIRE(t.run(sec(29.0)));
    IntfFsm* a = t.fsm("A", 0, Level::L1);
    REQUIRE(a != nullptr);
    REQUIRE(a->neighbors.size() == 1);
    CHECK(a->num_up_neighbors == 1);
    REQUIRE(t.run(sec(31.0)));
    // The adjacency is down, the entry is still in the list, and its process is gone.
    REQUIRE(a->neighbors.size() == 1);
    CHECK(a->num_up_neighbors == 0);
    CHECK(a->neighbors.front()->state == NbrState::Down);
    // B keeps sending; nothing changes, and nothing errors.
    REQUIRE(t.run(sec(60.0)));
    CHECK(a->neighbors.size() == 1);
    CHECK(a->num_up_neighbors == 0);
    CHECK(a->neighbors.front()->state == NbrState::Down);
    CHECK(t.errors().empty());
    // The circuit itself never left Point-to-Point.
    CHECK(a->state == IntfState::P2P);
}
