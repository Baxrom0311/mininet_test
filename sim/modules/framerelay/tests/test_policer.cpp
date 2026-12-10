// The policer in isolation: the bit usage counter, the strict boundaries, the interval lattice.
#include <catch2/catch_test_macros.hpp>

#include <vector>

#include "netlab/framerelay/policer.hpp"
#include "netlab/framerelay/pvc.hpp"

using namespace netlab::framerelay;
using netlab::SimTime;

namespace {
PvcRate rate(double cir, double bc, double be) { return PvcRate{cir, bc, be}; }
SimTime sec(double s) { return SimTime::from_seconds(s); }
}  // namespace

TEST_CASE("T = Bc / CIR", "[framerelay][policer]") {
    // 64 kbit/s with Bc = 64 kbit is a one-second interval; Bc = 8 kbit is 125 ms, which is the
    // interval the reference's own shaping defaults are built around.
    CHECK(measurement_interval(rate(64000, 64000, 0)) == sec(1.0));
    CHECK(measurement_interval(rate(64000, 8000, 0)) == sec(0.125));
    CHECK(measurement_interval(rate(1544000, 154400, 0)) == sec(0.1));
}

TEST_CASE("the mode classification matches the reference's four cases", "[framerelay][policer]") {
    CHECK(classify(rate(64000, 64000, 16000)) == RateMode::Policed);
    CHECK(classify(rate(64000, 64000, 0)) == RateMode::Policed);
    // Every parameter zero: zero CIR, and the interval is "never".
    CHECK(classify(rate(0, 0, 0)) == RateMode::ZeroCir);
    CHECK(measurement_interval(rate(0, 0, 0)) == SimTime::max());
    // CIR zero with a burst configured: zero CIR with the network-dependent 1 s default.
    CHECK(classify(rate(0, 8000, 0)) == RateMode::ZeroCir);
    CHECK(measurement_interval(rate(0, 8000, 0)) == sec(1.0));
    // CIR above zero with Bc zero has no interval to measure over: the reference logs it and
    // coerces the PVC to zero CIR.
    CHECK(classify(rate(64000, 0, 0)) == RateMode::Invalid);
    CHECK(classify(rate(-1, 1, 1)) == RateMode::Invalid);
    Policer p(rate(64000, 0, 0), SimTime{});
    CHECK(p.mode() == RateMode::ZeroCir);
    CHECK(p.rate().cir_bps == 0);
}

TEST_CASE("zero CIR tags everything and discards nothing", "[framerelay][policer]") {
    Policer p(rate(0, 0, 0), SimTime{});
    for (int k = 0; k < 100; ++k) CHECK(p.offer(sec(0.001 * k), 10'000) == PolicerVerdict::Excess);
    CHECK(p.counters().frames_tagged == 100);
    CHECK(p.counters().frames_discarded == 0);
    CHECK(p.counters().frames_conforming == 0);
}

TEST_CASE("the buckets start full: the whole Bc + Be allowance is there at t = 0", "[framerelay][policer]") {
    // Bc = 1000, Be = 500. The first interval may carry 1500 bits before anything is dropped.
    Policer p(rate(1000, 1000, 500), SimTime{});
    CHECK(p.interval() == sec(1.0));
    CHECK(p.bit_usage_counter() == 0);
    CHECK(p.bits_to_bc() == 1000);
    CHECK(p.bits_to_bc_plus_be() == 1500);
    CHECK(p.offer(SimTime{}, 1000) == PolicerVerdict::Conforming);  // exactly Bc: not tagged
    CHECK(p.offer(SimTime{}, 500) == PolicerVerdict::Excess);       // exactly Bc + Be: not dropped
    CHECK(p.offer(SimTime{}, 1) == PolicerVerdict::Discard);
}

TEST_CASE("the comparisons are strict", "[framerelay][policer]") {
    {
        Policer p(rate(1000, 1000, 0), SimTime{});
        CHECK(p.offer(SimTime{}, 999) == PolicerVerdict::Conforming);
        CHECK(p.offer(SimTime{}, 1) == PolicerVerdict::Conforming);  // counter == Bc exactly
        CHECK(p.offer(SimTime{}, 1) == PolicerVerdict::Discard);     // Be is 0, so over Bc is over all
    }
    {
        Policer p(rate(1000, 1000, 100), SimTime{});
        CHECK(p.offer(SimTime{}, 1001) == PolicerVerdict::Excess);  // one bit past Bc
        CHECK(p.offer(SimTime{}, 99) == PolicerVerdict::Excess);    // counter == Bc + Be exactly
        CHECK(p.offer(SimTime{}, 1) == PolicerVerdict::Discard);
    }
}

TEST_CASE("a discarded frame keeps its bits in the counter", "[framerelay][policer]") {
    Policer p(rate(1000, 1000, 0), SimTime{});
    CHECK(p.offer(SimTime{}, 1500) == PolicerVerdict::Discard);
    CHECK(p.bit_usage_counter() == 1500);  // not rolled back
    // A one-bit frame now cannot get through either, however small: the counter never comes back
    // down inside an interval. A token bucket would have let it through.
    CHECK(p.offer(SimTime{}, 1) == PolicerVerdict::Discard);
    CHECK(p.bit_usage_counter() == 1501);
    // Only the next interval clears it.
    CHECK(p.offer(sec(1.0), 1) == PolicerVerdict::Conforming);
    CHECK(p.bit_usage_counter() == 1);
}

TEST_CASE("the interval lattice is anchored at the start, not at the first frame", "[framerelay][policer]") {
    Policer p(rate(1000, 1000, 0), sec(5.0));
    CHECK(p.interval_start() == sec(5.0));
    CHECK(p.next_interval_start() == sec(6.0));
    // A frame at 5.9 s is in the first interval; one at 6.0 s opens the second.
    CHECK(p.offer(sec(5.9), 1000) == PolicerVerdict::Conforming);
    CHECK(p.offer(sec(5.95), 1) == PolicerVerdict::Discard);
    CHECK(p.offer(sec(6.0), 1000) == PolicerVerdict::Conforming);
    CHECK(p.interval_start() == sec(6.0));
    // A long silence skips whole intervals in one step, and lands on the lattice.
    CHECK(p.offer(sec(100.25), 1000) == PolicerVerdict::Conforming);
    CHECK(p.interval_start() == sec(100.0));
    CHECK(p.counters().intervals_closed == 1 + 94);
}

TEST_CASE("the timer and the lazy path agree", "[framerelay][policer]") {
    // Driving the policer with a Tc timer and driving it only from arrivals must give the same
    // verdicts; only `efficient_intervals` tells them apart.
    Policer timed(rate(1000, 1000, 0), SimTime{});
    Policer lazy(rate(1000, 1000, 0), SimTime{});
    std::vector<PolicerVerdict> a, b;
    for (int k = 0; k < 40; ++k) {
        const SimTime t = sec(0.25 * static_cast<double>(k));
        // The timer fires at every whole second before the frame of that instant.
        if (k > 0 && k % 4 == 0) (void)timed.close_interval(t);
        a.push_back(timed.offer(t, 400));
        b.push_back(lazy.offer(t, 400));
    }
    CHECK(a == b);
    CHECK(timed.counters().efficient_intervals == 0);
    CHECK(lazy.counters().efficient_intervals == 9);
    CHECK(timed.counters().frames_discarded == lazy.counters().frames_discarded);
}

TEST_CASE("close_interval returns the value the counter reached", "[framerelay][policer]") {
    Policer p(rate(1000, 1000, 1000), SimTime{});
    (void)p.offer(sec(0.1), 700);
    (void)p.offer(sec(0.2), 700);
    CHECK(p.bit_usage_counter() == 1400);
    CHECK(p.close_interval(sec(1.0)) == 1400);
    CHECK(p.bit_usage_counter() == 0);
    CHECK(p.interval_start() == sec(1.0));
    CHECK(p.close_interval(sec(2.0)) == 0);
}

TEST_CASE("the counters account for every offered frame", "[framerelay][policer]") {
    Policer p(rate(1000, 1000, 500), SimTime{});
    for (int k = 0; k < 10; ++k) (void)p.offer(sec(0.01 * k), 300);
    const PolicerCounters& c = p.counters();
    CHECK(c.frames_offered == 10);
    CHECK(c.frames_conforming + c.frames_tagged + c.frames_discarded == 10);
    CHECK(c.bits_offered == 3000);
    CHECK(c.bits_forwarded + c.bits_discarded == c.bits_offered);
    // 1000 of Bc covers three 300-bit frames (900) and the fourth lands at 1200 > 1000, so it is
    // tagged; the fifth at 1500 == Bc + Be is still tagged; the sixth at 1800 is dropped.
    CHECK(c.frames_conforming == 3);
    CHECK(c.frames_tagged == 2);
    CHECK(c.frames_discarded == 5);
}

TEST_CASE("would_offer never changes the policer", "[framerelay][policer]") {
    Policer p(rate(1000, 1000, 0), SimTime{});
    for (int k = 0; k < 5; ++k) CHECK(p.would_offer(SimTime{}, 1000) == PolicerVerdict::Conforming);
    CHECK(p.bit_usage_counter() == 0);
    CHECK(p.counters().frames_offered == 0);
    CHECK(p.offer(SimTime{}, 1000) == PolicerVerdict::Conforming);
    CHECK(p.would_offer(SimTime{}, 1) == PolicerVerdict::Discard);
    CHECK(p.would_offer(sec(1.0), 1) == PolicerVerdict::Conforming);
    CHECK(p.interval_start() == SimTime{});
}

TEST_CASE("the shaping parameters the reference computes on auto", "[framerelay][policer]") {
    // Byte increment = max(Bc/8, 125); limit = increment + Be/8.
    CHECK(auto_byte_increment(rate(64000, 8000, 0)) == 1000);
    CHECK(auto_byte_increment(rate(64000, 400, 0)) == 125);  // the 125-byte floor
    CHECK(auto_traffic_limit(rate(64000, 8000, 4000), 1000) == 1500);
}
