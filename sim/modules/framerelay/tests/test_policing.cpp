// Rate enforcement driven from a live network, above CIR, over several measurement intervals,
// with the marked / tagged / dropped counts asserted exactly against the arithmetic.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <numeric>

#include "frnet.hpp"

using namespace netlab::framerelay;
using namespace netlab::framerelay::testing;
using Catch::Approx;

namespace {

// One access node and one switch, so that frames which get through are observable at the far
// end and those which do not are observable in the counters.
struct Rig {
    Net net;
    ObjId a = kInvalidObjId, b = kInvalidObjId, s = kInvalidObjId;

    Rig(const AccessPvc& a_pvc, std::vector<SendSpec> sends, std::int32_t b_dlci = 100,
        double line_rate = kRateT1) {
        AccessConfig ca;
        ca.pvcs = {a_pvc};
        ca.default_rate_bps = line_rate;
        AccessConfig cb;
        cb.pvcs = {pvc(b_dlci, 0, 0, 0, 0)};
        cb.default_rate_bps = line_rate;
        SwitchConfig cs;
        cs.port_count = 2;
        cs.default_rate_bps = line_rate;
        cs.table = {{0, a_pvc.dlci, 1, b_dlci}, {1, b_dlci, 0, a_pvc.dlci}};
        a = net.add_access("a", ca, 1, std::move(sends)).fr;
        b = net.add_access("b", cb, 1).fr;
        s = net.add_switch("s", cs);
        REQUIRE(net.link(a, 0, s, 0, SimTime{}));
        REQUIRE(net.link(s, 1, b, 0, SimTime{}));
    }
    const FrAccess* acc() const { return net.access_process("a"); }
    const AppHooks& far() const { return *net.access("b").hooks; }
};

}  // namespace

TEST_CASE("a source above CIR is tagged and then dropped, exactly where the arithmetic says",
          "[framerelay][policing]") {
    // CIR = 64 kbit/s, Bc = 6400 bits, Be = 3200 bits.
    //   T = Bc / CIR = 0.1 s.
    //   A frame is 928 payload bits + 72 overhead = 1000 bits, so an interval holds
    //   Bc = 6400 -> 6 frames conforming (6000 <= 6400) and the 7th lands at 7000 > 6400,
    //   Bc + Be = 9600 -> the 7th, 8th and 9th are tagged (7000, 8000, 9000 all <= 9600) and
    //   the 10th at 10000 > 9600 is dropped, as is every later frame of that interval.
    //
    // The source sends one frame every 5 ms = 200 frames/s = 200 kbit/s, i.e. 3.125x CIR, for
    // 0.5 s: five whole measurement intervals of 20 frames each.
    const AccessPvc p = pvc(16, 64'000, 6400, 3200, 0, "policed");
    Rig r(p, {SendSpec{1.0, 100, 0.005, 928, 0}});
    REQUIRE(r.net.run(sec(2.0)));

    const FrAccess* acc = r.acc();
    REQUIRE(acc != nullptr);
    const PolicerCounters& pc = acc->policer_counters(0);
    CHECK(pc.frames_offered == 100);
    // Five intervals, 20 frames offered in each: 6 conforming, 3 tagged, 11 dropped.
    CHECK(pc.frames_conforming == 5 * 6);
    CHECK(pc.frames_tagged == 5 * 3);
    CHECK(pc.frames_discarded == 5 * 11);
    CHECK(pc.frames_conforming + pc.frames_tagged + pc.frames_discarded == 100);
    // The bits agree too: every frame is 1000 bits.
    CHECK(pc.bits_offered == 100'000);
    CHECK(pc.bits_forwarded == 45 * 1000);
    CHECK(pc.bits_discarded == 55 * 1000);
    // The forwarded bits per interval are exactly Bc + Be - 600, because the 10th frame would
    // have crossed Bc + Be and its bits stay in the counter: 9 * 1000 = 9000 = 9600 - 600.
    CHECK(pc.bits_forwarded / 5 == 9000);

    const AccessPvcCounters& c = acc->counters(0);
    CHECK(c.frames_offered == 100);
    CHECK(c.frames_sent == 45);
    CHECK(c.frames_tagged == 15);
    CHECK(c.frames_discarded == 55);

    // What arrived at the far end: 45 frames, 15 of them DE.
    const AppHooks& far = r.far();
    CHECK(far.rx.size() == 45);
    const auto de_count = static_cast<std::size_t>(
        std::count_if(far.rx.begin(), far.rx.end(), [](const Rx& x) { return x.de; }));
    CHECK(de_count == 15);
    // No congestion anywhere on this run, so no FECN and no BECN.
    CHECK(std::none_of(far.rx.begin(), far.rx.end(), [](const Rx& x) { return x.fecn || x.becn; }));

    // The network-wide Residual Error Rate is destroyed over SENT, not over offered: 55/45, not
    // 55/100. The reference divides by the frames that were sent and keeps a destroyed frame out
    // of the denominator, so the series is deliberately unbounded above 1 -- it is a lower bound
    // on loss and not a fraction of the offered traffic (frms_support_v2.ex.c:180-189). Finding
    // F3. The switch drops nothing on this run - asserted just above - so every sample in the
    // global series is this FRAD's, one per discard (FR-D8).
    const auto rer = r.net.network().global_stat(stat_name::kResidualErrorRate);
    REQUIRE(rer.size() == 55);
    CHECK(rer.back().value == Approx(55.0 / 45.0));
    CHECK(rer.back().value > 1.0);
}

TEST_CASE("the first interval of a run has the full allowance", "[framerelay][policing]") {
    // Nine frames at the very start of the first interval all get through (6 conforming, 3
    // tagged) and the tenth does not: the counter starts at zero, i.e. the buckets start full.
    const AccessPvc p = pvc(16, 64'000, 6400, 3200);
    Rig r(p, {SendSpec{0.0, 12, 0.001, 928, 0}});
    REQUIRE(r.net.run(sec(0.5)));
    const PolicerCounters& pc = r.acc()->policer_counters(0);
    CHECK(pc.frames_conforming == 6);
    CHECK(pc.frames_tagged == 3);
    CHECK(pc.frames_discarded == 3);
}

TEST_CASE("the measurement interval is a hard boundary, not a sliding window",
          "[framerelay][policing]") {
    // Bc = 6400, Be = 0, T = 0.1 s. Seven frames of 1000 bits at 0.099 s and seven at 0.101 s:
    // each burst is its own interval, so each gives 6 through and 1 dropped - 12 through in
    // all. A sliding window of 0.1 s would have dropped most of the second burst.
    const AccessPvc p = pvc(16, 64'000, 6400, 0);
    Rig r(p, {SendSpec{0.099, 7, 0, 928, 0}, SendSpec{0.101, 7, 0, 928, 0}});
    REQUIRE(r.net.run(sec(1.0)));
    const PolicerCounters& pc = r.acc()->policer_counters(0);
    CHECK(pc.frames_offered == 14);
    CHECK(pc.frames_conforming == 12);
    CHECK(pc.frames_tagged == 0);
    CHECK(pc.frames_discarded == 2);
}

TEST_CASE("a dropped frame's bits are not refunded inside the interval", "[framerelay][policing]") {
    // Bc = 2000, Be = 0, T = 1 s. One 1600-bit frame fits; a second 1600-bit frame does not and
    // is dropped - and then even a 72-bit empty frame is dropped, because the counter is at
    // 3200. A token bucket would have let the small one through.
    const AccessPvc p = pvc(16, 2000, 2000, 0);
    Rig r(p, {SendSpec{0.0, 1, 0, 1528, 0}, SendSpec{0.1, 1, 0, 1528, 0}, SendSpec{0.2, 1, 0, 0, 0}});
    REQUIRE(r.net.run(sec(0.5)));
    const PolicerCounters& pc = r.acc()->policer_counters(0);
    CHECK(pc.frames_offered == 3);
    CHECK(pc.frames_conforming == 1);
    CHECK(pc.frames_discarded == 2);
    CHECK(r.acc()->policer(0)->bit_usage_counter() == 1600 + 1600 + 72);
}

TEST_CASE("a zero-CIR PVC tags every frame and drops none", "[framerelay][policing]") {
    const AccessPvc p = pvc(16, 0, 0, 0);
    Rig r(p, {SendSpec{0.0, 50, 0.001, 928, 0}});
    REQUIRE(r.net.run(sec(1.0)));
    const PolicerCounters& pc = r.acc()->policer_counters(0);
    CHECK(pc.frames_offered == 50);
    CHECK(pc.frames_tagged == 50);
    CHECK(pc.frames_conforming == 0);
    CHECK(pc.frames_discarded == 0);
    const AppHooks& far = r.far();
    CHECK(far.rx.size() == 50);
    CHECK(std::all_of(far.rx.begin(), far.rx.end(), [](const Rx& x) { return x.de; }));
}

TEST_CASE("the Bit Usage Counter statistic is the value each interval reached",
          "[framerelay][policing]") {
    // Same parameters as the first case: every interval reaches 20 * 1000 = 20000 bits, because
    // a dropped frame still counts. Five intervals of traffic, and the timer writes one sample
    // at the end of each interval it runs in.
    const AccessPvc p = pvc(16, 64'000, 6400, 3200);
    Rig r(p, {SendSpec{0.0, 100, 0.005, 928, 0}});
    REQUIRE(r.net.run(sec(0.6)));
    const auto samples = r.net.stat(r.a, stat_name::kPvcBitUsageCounter, 0);
    REQUIRE(samples.size() >= 5);
    for (std::size_t k = 0; k < 5; ++k) {
        CHECK(samples[k].time == sec(0.1 * static_cast<double>(k + 1)));
        CHECK(samples[k].value == 20'000.0);
    }
    // After the traffic stops the counter reaches zero and stays there.
    CHECK(samples.back().value == 0.0);
}

TEST_CASE("Load counts what was offered to the network, not what got through",
          "[framerelay][policing]") {
    const AccessPvc p = pvc(16, 64'000, 6400, 3200);
    Rig r(p, {SendSpec{0.0, 20, 0.005, 928, 0}});
    REQUIRE(r.net.run(sec(0.5)));
    // 9 of the 20 frames were handed to the network; Load has one sample per handed frame.
    const auto load_pkts = r.net.stat(r.a, stat_name::kPvcLoadPackets, 0);
    CHECK(load_pkts.size() == 9);
    const auto load_bits = r.net.stat(r.a, stat_name::kPvcLoadBits, 0);
    CHECK(load_bits.size() == 9);
    const double total = std::accumulate(load_bits.begin(), load_bits.end(), 0.0,
                                         [](double s, const Sample& x) { return s + x.value; });
    CHECK(total == 9000.0);
    // The local rate form is a square wave as wide as the frame's own transmission time: the
    // value when the frame is handed to the line and a zero when the last bit leaves it. That
    // is the shape the reference writes, and the shape a "/sec" capture integrates correctly.
    const SimTime tx = SimTime::from_seconds(1000.0 / kRateT1);
    const auto load_bits_sec = r.net.stat(r.a, stat_name::kPvcLoadBitsSec, 0);
    REQUIRE(load_bits_sec.size() == 18);
    for (std::size_t k = 0; k + 1 < load_bits_sec.size(); k += 2) {
        CHECK(load_bits_sec[k].value == 1000.0);
        CHECK(load_bits_sec[k + 1].value == 0.0);
        CHECK(load_bits_sec[k + 1].time == load_bits_sec[k].time + tx);
    }
    // Outbound Utilization carries the same wave as a percentage of the rate the PVC is
    // measured against - here its CIR of 64 kbit/s, so a 1000-bit frame is 1.5625%.
    const auto out_util = r.net.stat(r.a, stat_name::kPvcOutboundUtilization, 0);
    REQUIRE(out_util.size() == 18);
    for (std::size_t k = 0; k + 1 < out_util.size(); k += 2) {
        CHECK(out_util[k].value == 100.0 * 1000.0 / 64'000.0);
        CHECK(out_util[k + 1].value == 0.0);
        CHECK(out_util[k + 1].time == out_util[k].time + tx);
    }
    // Throughput is the other direction and saw nothing on this run.
    CHECK(r.net.stat(r.a, stat_name::kPvcThroughputPackets, 0).empty());
    // And the far end's Throughput saw all nine.
    CHECK(r.net.stat(r.b, stat_name::kPvcThroughputPackets, 0).size() == 9);
}

TEST_CASE("traffic shaping delays frames instead of dropping them", "[framerelay][policing]") {
    // The same offered load as the first case, but shaping: the credit starts at zero and grows
    // by `Byte Increment` every interval, so nothing is dropped - frames wait.
    //
    // CIR = 64 kbit/s, Bc = 6400, Be = 3200, T = 0.1 s. On auto, the byte increment is
    // max(Bc/8, 125) = 800 bytes and the limit is 800 + Be/8 = 1200 bytes. A frame is 125
    // bytes, so each interval releases 800/125 = 6.4 -> 6 frames (and the remainder carries
    // over), with at most 1200 bytes of credit held.
    AccessPvc p = pvc(16, 64'000, 6400, 3200, 0, "shaped");
    p.traffic_shaping = true;
    p.shaping_queue_frames = 0;  // unbounded
    Rig r(p, {SendSpec{0.0, 30, 0.005, 928, 0}});
    REQUIRE(r.net.run(sec(5.0)));

    const FrAccess* acc = r.acc();
    const AccessPvcCounters& c = acc->counters(0);
    CHECK(c.frames_offered == 30);
    CHECK(c.frames_discarded == 0);   // shaping never polices
    CHECK(c.frames_queue_full == 0);  // the queue was unbounded
    CHECK(c.frames_sent == 30);       // every frame eventually left
    // The last frame left well after the last one arrived: 30 frames of 125 bytes = 3750 bytes
    // need 3750/800 = 4.6875 intervals of credit, so the queue drains around t = 0.5 s while
    // the offered burst ended at 0.145 s.
    const AppHooks& far = r.far();
    REQUIRE(far.rx.size() == 30);
    CHECK(far.rx.back().time > sec(0.4));
    CHECK(far.rx.back().time < sec(0.7));
}

TEST_CASE("a bounded shaping queue drops at the tail", "[framerelay][policing]") {
    AccessPvc p = pvc(16, 64'000, 6400, 3200);
    p.traffic_shaping = true;
    p.shaping_queue_frames = 4;
    Rig r(p, {SendSpec{0.0, 20, 0.001, 928, 0}});
    REQUIRE(r.net.run(sec(5.0)));
    const AccessPvcCounters& c = r.acc()->counters(0);
    CHECK(c.frames_offered == 20);
    CHECK(c.frames_discarded == 0);
    // The credit starts at zero, so nothing can leave before t = 0.1 s: the first four frames
    // fill the queue and the other sixteen find it full.
    CHECK(c.frames_queue_full == 16);
    CHECK(c.frames_sent == 4);
}

TEST_CASE("the per-PVC residual error rate is this PVC's own drop ratio", "[framerelay][policing]") {
    const AccessPvc p = pvc(16, 64'000, 6400, 3200);
    Rig r(p, {SendSpec{0.0, 20, 0.005, 928, 0}});
    REQUIRE(r.net.run(sec(0.5)));
    const auto rer = r.net.stat(r.a, stat_name::kPvcResidualErrorRate, 0);
    // One sample per frame the policer tested - all twenty, not only the eleven it dropped:
    // the reference writes this series from the conformance test, once per call. The ratio
    // climbs as drops accumulate and ends at 11/20.
    REQUIRE(rer.size() == 20);
    CHECK(rer.front().value == 0.0);
    CHECK(rer.back().value == 11.0 / 20.0);
    for (std::size_t k = 1; k < rer.size(); ++k) CHECK(rer[k].value >= rer[k - 1].value);
}
