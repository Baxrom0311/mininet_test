// Switching a PVC over several hops, with a different DLCI on every link, and what a switch
// does with a DLCI it has no PVC for.
#include <catch2/catch_test_macros.hpp>

#include "frnet.hpp"

using namespace netlab::framerelay;
using namespace netlab::framerelay::testing;

namespace {

// A --(DLCI 16)-- S1 --(DLCI 100)-- S2 --(DLCI 777)-- B
//
// Three different DLCIs for one PVC, chosen so that no two hops share a value: a switch that
// forgot to rewrite the DLCI, or rewrote it with the incoming one, is caught by the DLCI the
// receiving FRAD sees.
struct Chain {
    Net net;
    ObjId a = kInvalidObjId, b = kInvalidObjId, s1 = kInvalidObjId, s2 = kInvalidObjId;

    explicit Chain(std::vector<SendSpec> a_sends, std::vector<SendSpec> b_sends = {}) {
        AccessConfig ca;
        // A policed PVC with plenty of headroom: this file is about switching, and a zero-CIR
        // PVC marks every frame DE (which is the reference's behaviour, and is asserted in
        // test_policing.cpp) which would make the DE assertions below meaningless.
        ca.pvcs = {pvc(16, kRateT1, kRateT1, 0, 0, "A to B")};
        ca.default_rate_bps = kRateT1;
        AccessConfig cb;
        cb.pvcs = {pvc(777, kRateT1, kRateT1, 0, 0, "B to A")};
        cb.default_rate_bps = kRateT1;

        SwitchConfig c1;
        c1.port_count = 2;
        c1.default_rate_bps = kRateT1;
        // port 0 faces A, port 1 faces S2.
        c1.table = {{0, 16, 1, 100}, {1, 100, 0, 16}};
        SwitchConfig c2;
        c2.port_count = 2;
        c2.default_rate_bps = kRateT1;
        // port 0 faces S1, port 1 faces B.
        c2.table = {{0, 100, 1, 777}, {1, 777, 0, 100}};

        a = net.add_access("a", ca, 1, std::move(a_sends)).fr;
        b = net.add_access("b", cb, 1, std::move(b_sends)).fr;
        s1 = net.add_switch("s1", c1);
        s2 = net.add_switch("s2", c2);
        REQUIRE(net.link(a, 0, s1, 0, sec(0.001)));
        REQUIRE(net.link(s1, 1, s2, 0, sec(0.002)));
        REQUIRE(net.link(s2, 1, b, 0, sec(0.003)));
    }
};

}  // namespace

TEST_CASE("the switching table is ordered and refuses what it must", "[framerelay][switching]") {
    SwitchTable t;
    CHECK_FALSE(t.add(0, 16, 1, 100).has_value());
    CHECK(t.add(0, 16, 1, 200) == TableErrc::Duplicate);
    CHECK(t.add(0, 15, 1, 100) == TableErrc::DlciOutOfRange);
    CHECK(t.add(0, 1008, 1, 100) == TableErrc::DlciOutOfRange);
    CHECK(t.add(-1, 16, 1, 100) == TableErrc::PortOutOfRange);
    CHECK(t.size() == 1);
    REQUIRE(t.lookup(0, 16).has_value());
    CHECK(t.lookup(0, 16)->out_port == 1);
    CHECK(t.lookup(0, 16)->out_dlci == 100);
    // The same DLCI on another port is a different PVC: a DLCI is link-local.
    CHECK_FALSE(t.add(1, 16, 0, 300).has_value());
    CHECK(t.lookup(1, 16)->out_dlci == 300);
    CHECK_FALSE(t.lookup(2, 16).has_value());

    SwitchTable bi;
    CHECK_FALSE(bi.add_bidirectional(0, 16, 1, 100).has_value());
    CHECK(bi.size() == 2);
    // A half-built pair is rolled back rather than left behind.
    SwitchTable half;
    CHECK(half.add_bidirectional(0, 16, 1, 1008) == TableErrc::DlciOutOfRange);
    CHECK(half.size() == 0);
    // Iteration order is by (in_port, in_dlci), whatever the insertion order was.
    SwitchTable ord;
    (void)ord.add(1, 30, 0, 16);
    (void)ord.add(0, 40, 1, 17);
    (void)ord.add(0, 20, 1, 18);
    std::vector<std::pair<std::int32_t, std::int32_t>> keys;
    for (const auto& [k, v] : ord.entries()) keys.push_back(k);
    CHECK(keys == std::vector<std::pair<std::int32_t, std::int32_t>>{{0, 20}, {0, 40}, {1, 30}});
}

TEST_CASE("a frame crosses two switches and arrives with the last hop's DLCI", "[framerelay][switching]") {
    Chain c({SendSpec{1.0, 1, 0, 8000, 0}});
    REQUIRE(c.net.run(sec(2.0)));

    const AppHooks& rx = *c.net.access("b").hooks;
    REQUIRE(rx.rx.size() == 1);
    // B's FRAD saw DLCI 777, which is the value S2 wrote - not 16 and not 100.
    CHECK(rx.rx[0].dlci == 777);
    CHECK(rx.rx[0].pvc_index == 0);
    CHECK(rx.rx[0].bits == 8000);  // the payload came back out intact
    CHECK_FALSE(rx.rx[0].de);
    CHECK_FALSE(rx.rx[0].fecn);
    CHECK_FALSE(rx.rx[0].becn);

    // Both switches forwarded it and dropped nothing.
    const FrSwitch* s1 = c.net.switch_process("s1");
    const FrSwitch* s2 = c.net.switch_process("s2");
    REQUIRE(s1 != nullptr);
    REQUIRE(s2 != nullptr);
    CHECK(s1->counters().frames_in == 1);
    CHECK(s1->counters().frames_out == 1);
    CHECK(s1->counters().dropped_total() == 0);
    CHECK(s2->counters().frames_in == 1);
    CHECK(s2->counters().frames_out == 1);
    CHECK(s2->counters().dropped_total() == 0);
}

TEST_CASE("the end-to-end delay is three serialisations and three propagations",
          "[framerelay][switching]") {
    // 8000 payload bits + 72 of frame overhead = 8072 bits on every hop at T1, plus 1, 2 and 3 ms
    // of propagation. Three hops, so three serialisations: the FRAD's, S1's and S2's.
    Chain c({SendSpec{1.0, 1, 0, 8000, 0}});
    REQUIRE(c.net.run(sec(2.0)));
    const AppHooks& rx = *c.net.access("b").hooks;
    REQUIRE(rx.rx.size() == 1);
    const double tx = 8072.0 / kRateT1;
    const SimTime expect = sec(1.0) + SimTime::from_seconds(tx) + sec(0.001) + SimTime::from_seconds(tx) +
                           sec(0.002) + SimTime::from_seconds(tx) + sec(0.003);
    // Exact to the picosecond: nothing else is in this path (no queueing, no policing).
    CHECK(rx.rx[0].time == expect);
}

TEST_CASE("the PVC carries traffic in both directions on its own DLCIs", "[framerelay][switching]") {
    Chain c({SendSpec{1.0, 3, 0.01, 4000, 0}}, {SendSpec{1.5, 2, 0.01, 2000, 0}});
    REQUIRE(c.net.run(sec(3.0)));
    const AppHooks& at_b = *c.net.access("b").hooks;
    const AppHooks& at_a = *c.net.access("a").hooks;
    REQUIRE(at_b.rx.size() == 3);
    REQUIRE(at_a.rx.size() == 2);
    for (const Rx& r : at_b.rx) CHECK(r.dlci == 777);  // A -> B arrives on B's local DLCI
    for (const Rx& r : at_a.rx) CHECK(r.dlci == 16);   // B -> A arrives on A's local DLCI
    for (const Rx& r : at_b.rx) CHECK(r.bits == 4000);
    for (const Rx& r : at_a.rx) CHECK(r.bits == 2000);
}

TEST_CASE("a DLCI with no PVC is destroyed at the switch, silently and completely",
          "[framerelay][switching]") {
    // A's PVC says DLCI 16, but S1's table is emptied of the A side, so every frame A sends
    // reaches a switch that has no PVC for (port 0, 16).
    Net net;
    AccessConfig ca;
    ca.pvcs = {pvc(16, 0, 0, 0, 0, "A to nowhere")};
    SwitchConfig c1;
    c1.port_count = 2;
    c1.table = {{1, 100, 0, 16}};  // only the reverse direction exists
    const ObjId a = net.add_access("a", ca, 1, {SendSpec{1.0, 4, 0.01, 1000, 0}}).fr;
    const ObjId s1 = net.add_switch("s1", c1);
    REQUIRE(net.link(a, 0, s1, 0, sec(0.001)));
    REQUIRE(net.run(sec(2.0)));

    const FrSwitch* s = net.switch_process("s1");
    REQUIRE(s != nullptr);
    CHECK(s->counters().frames_in == 4);
    CHECK(s->counters().dropped_no_pvc == 4);
    CHECK(s->counters().frames_out == 0);
    // No answer went back to A: an unknown DLCI produces no notification, no learned mapping
    // and no frame of any kind.
    CHECK(net.access("a").hooks->rx.empty());
    const FrAccess* acc = net.access_process("a");
    REQUIRE(acc != nullptr);
    CHECK(acc->counters(0).frames_sent == 4);
    CHECK(acc->counters(0).frames_received == 0);
}

TEST_CASE("a frame that arrives at a FRAD on an unconfigured DLCI is destroyed there too",
          "[framerelay][switching]") {
    // S1 maps (port 1, 100) -> (port 0, 500), but A's only PVC is DLCI 16, so the frame reaches
    // A's FRAD on a DLCI it knows nothing about.
    Net net;
    AccessConfig ca;
    ca.pvcs = {pvc(16, 0, 0, 0, 0)};
    AccessConfig cb;
    cb.pvcs = {pvc(100, 0, 0, 0, 0)};
    SwitchConfig c1;
    c1.port_count = 2;
    c1.table = {{1, 100, 0, 500}, {0, 16, 1, 100}};
    const ObjId a = net.add_access("a", ca, 1).fr;
    const ObjId b = net.add_access("b", cb, 1, {SendSpec{1.0, 2, 0.01, 1000, 0}}).fr;
    const ObjId s1 = net.add_switch("s1", c1);
    REQUIRE(net.link(a, 0, s1, 0, sec(0.001)));
    REQUIRE(net.link(b, 0, s1, 1, sec(0.001)));
    REQUIRE(net.run(sec(2.0)));

    const FrSwitch* s = net.switch_process("s1");
    REQUIRE(s != nullptr);
    CHECK(s->counters().frames_out == 2);  // the switch did its job
    const FrAccess* acc = net.access_process("a");
    REQUIRE(acc != nullptr);
    CHECK(acc->frames_without_pvc() == 2);
    CHECK(acc->counters(0).frames_received == 0);
    CHECK(net.access("a").hooks->rx.empty());
}

TEST_CASE("the switch serves a port at its own line rate", "[framerelay][switching]") {
    // S1's port 1 is a DS0 while everything else is a T1: the bottleneck must show up as the
    // DS0 serialisation of the frame, not the T1 one.
    Net net;
    AccessConfig ca;
    ca.pvcs = {pvc(16, 0, 0, 0, 0)};
    ca.default_rate_bps = kRateT1;
    AccessConfig cb;
    cb.pvcs = {pvc(100, 0, 0, 0, 0)};
    cb.default_rate_bps = kRateDs0;
    SwitchConfig c1;
    c1.port_count = 2;
    c1.default_rate_bps = kRateT1;
    c1.port_rate_bps = {kRateT1, kRateDs0};
    c1.table = {{0, 16, 1, 100}, {1, 100, 0, 16}};
    const ObjId a = net.add_access("a", ca, 1, {SendSpec{1.0, 1, 0, 1024, 0}}).fr;
    const ObjId b = net.add_access("b", cb, 1).fr;
    const ObjId s1 = net.add_switch("s1", c1);
    REQUIRE(net.link(a, 0, s1, 0, SimTime{}));
    REQUIRE(net.link(s1, 1, b, 0, SimTime{}));
    REQUIRE(net.run(sec(3.0)));

    const AppHooks& rx = *net.access("b").hooks;
    REQUIRE(rx.rx.size() == 1);
    const double bits = 1024 + 72;
    const SimTime expect = sec(1.0) + SimTime::from_seconds(bits / kRateT1) + SimTime::from_seconds(bits / kRateDs0);
    CHECK(rx.rx[0].time == expect);
}
