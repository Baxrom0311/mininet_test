// Congestion at a switch: FECN forward, BECN backward on the reverse-direction traffic, DE set
// by the network, and the discard ladder.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>

#include "frnet.hpp"

using namespace netlab::framerelay;
using namespace netlab::framerelay::testing;

namespace {

// A --T1-- S --DS0-- B
//
// A's port is a T1 and the switch's port towards B is a DS0, 24x slower, so A can fill the
// switch's outgoing buffer towards B. Everything is zero-CIR, so the access policer never gets
// in the way and the only thing acting on these frames is the switch.
//
// The buffer is 80 000 bits, so with the reference's default fractions the thresholds are
//   congested  at 56 000 (0.7), DE discard at 64 000 (0.8), all discard at 72 000 (0.9),
//   and on the way down: stop all at 56 000 (0.7), stop DE at 48 000 (0.6), uncongested at
//   40 000 (0.5).
struct Bottleneck {
    Net net;
    ObjId a = kInvalidObjId, b = kInvalidObjId, s = kInvalidObjId;

    // `a_policed` gives A's PVC a CIR with so much headroom that its own policer never acts, so
    // any DE seen at B must have come from the switch. The default (zero CIR) is the opposite
    // case: A's policer marks every frame DE before it leaves.
    Bottleneck(std::vector<SendSpec> a_sends, std::vector<SendSpec> b_sends, bool network_de = true,
               bool a_policed = false) {
        AccessConfig ca;
        ca.pvcs = {a_policed ? pvc(16, 1e9, 1e9, 0, 0, "A to B") : pvc(16, 0, 0, 0, 0, "A to B")};
        ca.default_rate_bps = kRateT1;
        AccessConfig cb;
        cb.pvcs = {pvc(100, 0, 0, 0, 0, "B to A")};
        cb.default_rate_bps = kRateDs0;
        SwitchConfig cs;
        cs.port_count = 2;
        cs.port_rate_bps = {kRateT1, kRateDs0};
        cs.default_rate_bps = kRateT1;
        cs.buffer_capacity_bits = 80'000;
        cs.network_action_on_de = network_de;
        cs.table = {{0, 16, 1, 100}, {1, 100, 0, 16}};
        a = net.add_access("a", ca, 1, std::move(a_sends)).fr;
        b = net.add_access("b", cb, 1, std::move(b_sends)).fr;
        s = net.add_switch("s", cs);
        REQUIRE(net.link(a, 0, s, 0, SimTime{}));
        REQUIRE(net.link(s, 1, b, 0, SimTime{}));
    }
};

}  // namespace

TEST_CASE("the threshold set is checked and the defaults are the reference's",
          "[framerelay][congestion]") {
    CongestionThresholds t;
    CHECK(t.enable_congestion == 0.7);
    CHECK(t.start_discarding_de == 0.8);
    CHECK(t.start_discarding_all == 0.9);
    CHECK(t.stop_discarding_all == 0.7);
    CHECK(t.stop_discarding_de == 0.6);
    CHECK(t.disable_congestion == 0.5);
    CHECK(t.problems().empty());
    // A ladder that is not monotone is reported rather than silently "fixed": the reference
    // does not check it at all, and we must still be able to reproduce its behaviour.
    CongestionThresholds bad;
    bad.enable_congestion = 0.9;
    bad.start_discarding_de = 0.2;
    CHECK_FALSE(bad.problems().empty());
    CongestionThresholds out_of_range;
    out_of_range.start_discarding_all = 1.5;
    CHECK_FALSE(out_of_range.problems().empty());
}

TEST_CASE("BECN appears on the reverse direction while the forward direction is congested",
          "[framerelay][congestion]") {
    // A offers 300 frames of 1000 bits in 30 ms (10 Mbit/s) - far above the DS0 that drains the
    // switch - and B sends one frame every 20 ms for a second. The B -> A frames arrive on the
    // switch port whose *outgoing* buffer is the congested one, which is exactly the condition
    // the reference uses to set BECN: congestion in the direction opposite to the frame's.
    Bottleneck n({SendSpec{0.1, 300, 0.0001, 928, 0}}, {SendSpec{0.1, 50, 0.02, 928, 0}});
    REQUIRE(n.net.run(sec(1.5)));

    const AppHooks& at_a = *n.net.access("a").hooks;  // B -> A traffic, the reverse direction
    const AppHooks& at_b = *n.net.access("b").hooks;  // A -> B traffic, the forward direction
    REQUIRE_FALSE(at_a.rx.empty());
    REQUIRE_FALSE(at_b.rx.empty());

    // The reverse direction carries BECN and no FECN: the congestion is not in its own path.
    const auto becn = std::count_if(at_a.rx.begin(), at_a.rx.end(), [](const Rx& x) { return x.becn; });
    CHECK(becn > 0);
    CHECK(std::none_of(at_a.rx.begin(), at_a.rx.end(), [](const Rx& x) { return x.fecn; }));
    // The very first reverse frame got through before the buffer filled, so BECN is not simply
    // on every frame: it tracks the buffer.
    CHECK_FALSE(at_a.rx.front().becn);
    // And it stops once the buffer has drained below the uncongested threshold.
    CHECK_FALSE(at_a.rx.back().becn);

    // The forward direction carries FECN and no BECN.
    const auto fecn = std::count_if(at_b.rx.begin(), at_b.rx.end(), [](const Rx& x) { return x.fecn; });
    CHECK(fecn > 0);
    CHECK(std::none_of(at_b.rx.begin(), at_b.rx.end(), [](const Rx& x) { return x.becn; }));
    CHECK_FALSE(at_b.rx.front().fecn);

    const FrSwitch* sw = n.net.switch_process("s");
    REQUIRE(sw != nullptr);
    CHECK(sw->counters().becn_set == static_cast<std::uint64_t>(becn));
    CHECK(sw->counters().fecn_set > 0);
    // No notification frame was generated for any of this: every BECN and FECN rode on a frame
    // that was already travelling. The switch forwarded and dropped frames, and created none.
    CHECK(sw->counters().frames_in == sw->counters().frames_out + sw->counters().dropped_total());
}

TEST_CASE("the network sets DE above the congestion threshold, and only then",
          "[framerelay][congestion]") {
    Bottleneck n({SendSpec{0.1, 200, 0.0001, 928, 0}}, {}, /*network_de=*/true, /*a_policed=*/true);
    REQUIRE(n.net.run(sec(1.5)));
    const AppHooks& at_b = *n.net.access("b").hooks;
    REQUIRE_FALSE(at_b.rx.empty());
    const FrSwitch* sw = n.net.switch_process("s");
    REQUIRE(sw != nullptr);
    CHECK(sw->counters().de_set_by_network > 0);
    // The first frames went through an empty buffer, so they carry no DE; later ones do.
    CHECK_FALSE(at_b.rx.front().de);
    CHECK(std::any_of(at_b.rx.begin(), at_b.rx.end(), [](const Rx& x) { return x.de; }));

    // With the attribute off the switch marks nothing, and the same offered load produces no DE
    // at all - which also shows the DE in the run above came from the switch and not from the
    // access policer.
    Bottleneck off({SendSpec{0.1, 200, 0.0001, 928, 0}}, {}, /*network_de=*/false, /*a_policed=*/true);
    REQUIRE(off.net.run(sec(1.5)));
    const FrSwitch* sw_off = off.net.switch_process("s");
    REQUIRE(sw_off != nullptr);
    CHECK(sw_off->counters().de_set_by_network == 0);
    const AppHooks& off_b = *off.net.access("b").hooks;
    CHECK(std::none_of(off_b.rx.begin(), off_b.rx.end(), [](const Rx& x) { return x.de; }));
}

TEST_CASE("a DE-marked frame is discarded before an unmarked one", "[framerelay][congestion]") {
    // A's PVC is zero-CIR, so its own policer marks every frame DE before it ever reaches the
    // switch. The switch's DE-discard threshold (0.8) is below its discard-everything one
    // (0.9), so these frames are refused earlier than unmarked ones would be: the drops are
    // counted as DE drops, not as buffer-full drops.
    Bottleneck n({SendSpec{0.1, 400, 0.0001, 928, 0}}, {});
    REQUIRE(n.net.run(sec(2.0)));
    const FrSwitch* sw = n.net.switch_process("s");
    REQUIRE(sw != nullptr);
    CHECK(sw->counters().dropped_de > 0);
    CHECK(sw->counters().dropped_total() > 0);
    CHECK(sw->counters().dropped_total() == sw->counters().dropped_de + sw->counters().dropped_buffer_full +
                                                sw->counters().dropped_no_pvc +
                                                sw->counters().dropped_queue_refused +
                                                sw->counters().dropped_bad_port);
    // Nothing was lost or invented: in = out + dropped (plus whatever is still queued at the
    // end of the run).
    CHECK(sw->counters().frames_in >= sw->counters().frames_out + sw->counters().dropped_total());
}

TEST_CASE("the congestion status statistic is a step function of the buffer",
          "[framerelay][congestion]") {
    Bottleneck n({SendSpec{0.1, 300, 0.0001, 928, 0}}, {});
    REQUIRE(n.net.run(sec(3.0)));
    const auto samples = n.net.network().global_stat(stat_name::kNetworkCongestionStatus);
    REQUIRE(samples.size() >= 3);
    // It starts at 0 (written once at registration), rises to 1 and comes back to 0 when the
    // buffer has drained below `Disable congestion status`.
    CHECK(samples.front().value == 0.0);
    CHECK(std::any_of(samples.begin(), samples.end(), [](const Sample& s) { return s.value == 1.0; }));
    CHECK(samples.back().value == 0.0);
    // Consecutive samples always differ: only changes are written.
    for (std::size_t k = 1; k < samples.size(); ++k) CHECK(samples[k].value != samples[k - 1].value);
    // The switch ended uncongested.
    const FrSwitch* sw = n.net.switch_process("s");
    REQUIRE(sw != nullptr);
    CHECK_FALSE(sw->congested(0));
    CHECK_FALSE(sw->congested(1));
}

TEST_CASE("the receiving FRAD records FECN, BECN and DE as status series",
          "[framerelay][congestion]") {
    Bottleneck n({SendSpec{0.1, 200, 0.0001, 928, 0}}, {SendSpec{0.1, 40, 0.02, 928, 0}});
    REQUIRE(n.net.run(sec(1.5)));
    // One sample per arriving frame, each 0 or 1 - a status, not a count. The reference's own
    // variable comment calls it a count; its code writes the per-frame value, and the code is
    // what runs.
    const auto becn = n.net.stat(n.a, stat_name::kPvcBecnStatus, 0);
    const auto tput = n.net.stat(n.a, stat_name::kPvcThroughputPackets, 0);
    REQUIRE_FALSE(becn.empty());
    CHECK(becn.size() == tput.size());
    for (const Sample& s : becn) CHECK((s.value == 0.0 || s.value == 1.0));
    CHECK(std::any_of(becn.begin(), becn.end(), [](const Sample& s) { return s.value == 1.0; }));
    // The FRAD does not react to a received BECN: it offers exactly as many frames afterwards
    // as its script asked for.
    const FrAccess* acc = n.net.access_process("b");
    REQUIRE(acc != nullptr);
    CHECK(acc->counters(0).frames_offered == 40);
    CHECK(acc->counters(0).frames_sent == 40);
}
