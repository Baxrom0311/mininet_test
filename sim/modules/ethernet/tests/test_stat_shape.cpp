// The SHAPE of the MAC's traffic statistics: how many rows per frame, with what values, at what
// instants. Four numbers can agree over a window while the two signals behind them disagree
// completely, and a time average or a `last` reads the signal, not the sample set - so the shape
// is part of each statistic's meaning. Issues E-V5, E-V7 and E-V8 of sim/docs/ethernet.md were
// each a shape difference that no reduction of a validation case could see.
#include <algorithm>
#include <cstdint>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/ethernet/bus.hpp"
#include "netlab/ethernet/transceiver.hpp"
#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;

namespace {

// Rows of one statistic, as (instant, value) pairs, so a test can assert the instants and not
// only the count.
struct Rows {
    std::vector<process::Sample> s;
    std::size_t size() const { return s.size(); }
    double value(std::size_t i) const { return s[i].value; }
    SimTime at(std::size_t i) const { return s[i].time; }
};

Rows rows_of(process::Network& net, process::ObjId mod, std::string_view name) {
    return Rows{stat(net, mod, name)};
}

// The time average of a 0/1-style level over [0, end): the integral of the held value divided by
// the window. A level and an impulse carrying the same values differ here by the whole quantity,
// which is the measurement E-V5 is about.
double time_average(const Rows& r, SimTime end) {
    double integral = 0.0;
    for (std::size_t i = 0; i + 1 <= r.size(); ++i) {
        const SimTime from = r.at(i);
        const SimTime to = i + 1 < r.size() ? r.at(i + 1) : end;
        if (to <= from) continue;
        integral += r.value(i) * (to - from).seconds();
    }
    return end.ps() == 0 ? 0.0 : integral / end.seconds();
}

struct OneCoax {
    Scenario s;
    BusNode bus;
    std::vector<CoaxStation> st;
    OneCoax() {
        bus = s.build->add_bus("coax", 2, kRate10M);
        for (int i = 0; i < 2; ++i) {
            s.build->set_tap_offset(bus, i, SimTime{});
            st.push_back(add_test_coax_station(s, std::string("S") + std::to_string(i), bus, i));
        }
    }
};

}  // namespace

// ---- E-V5: the coax MAC's Load is a level, not an impulse ---------------------------------------

TEST_CASE("E-V5: the coax Load level is held for the frame's time on the wire", "[bus][stats][shape]") {
    // One station, one frame, no contention: the smallest scenario that can show the shape. A
    // 1000-bit payload at 10 Mbit/s occupies the medium for (1000 + 208) / 1e7 = 120.8 us, so the
    // rising edge is written when the MAC accepts the payload and the falling edge exactly that
    // much later - at the instant the frame is finished with and `Transmission Attempts` is
    // written for it.
    const std::uint64_t payload = 1000;
    const SimTime frame = bit_time(payload + kMacHeaderSize, kRate10M);
    CHECK(frame == SimTime::from_seconds(120.8e-6));
    OneCoax c;
    set_injector(c.s.n(), c.st[0].mac_if, payload, 1, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(c.s.n(), c.st[0].mac_if, t0, 1);
    const SimTime end = SimTime::from_seconds(2.0);
    REQUIRE(c.s.n().run_until(end).has_value());
    REQUIRE(c.s.n().errors().empty());

    const Rows bitsec = rows_of(c.s.n(), c.st[0].mac, "Ethcoax.Load (bits/sec)");
    REQUIRE(bitsec.size() == 2);
    CHECK(bitsec.value(0) == 1000.0);
    CHECK(bitsec.at(0) == t0);
    CHECK(bitsec.value(1) == 0.0);
    CHECK(bitsec.at(1) == t0 + frame);  // 120.8 us later, not at the same instant

    const Rows pksec = rows_of(c.s.n(), c.st[0].mac, "Ethcoax.Load (packets/sec)");
    REQUIRE(pksec.size() == 2);
    CHECK(pksec.value(0) == 1.0);
    CHECK(pksec.at(0) == t0);
    CHECK(pksec.value(1) == 0.0);
    CHECK(pksec.at(1) == t0 + frame);

    // The two cumulative variants carry the rising edge alone: one row per frame, no zero.
    const Rows bits = rows_of(c.s.n(), c.st[0].mac, "Ethcoax.Load (bits)");
    REQUIRE(bits.size() == 1);
    CHECK(bits.value(0) == 1000.0);
    CHECK(bits.at(0) == t0);
    const Rows pk = rows_of(c.s.n(), c.st[0].mac, "Ethcoax.Load (packets)");
    REQUIRE(pk.size() == 1);
    CHECK(pk.value(0) == 1.0);

    // What the shape is worth, in the one reduction that can see it: a level of 1000 bits/s held
    // for 120.8 us in a 2 s run time-averages to 1000 * 120.8e-6 / 2 = 0.0604. An impulse of zero
    // width averages to 0 - the whole quantity.
    CHECK(time_average(bitsec, end) == 1000.0 * frame.seconds() / end.seconds());
    CHECK(time_average(bitsec, end) > 0.0);

    // And what it is NOT worth: every reduction the validation cases use is untouched, because the
    // same values are written the same number of times, only at different instants.
    CHECK(stat_sum(c.s.n(), c.st[0].mac, "Ethcoax.Load (bits/sec)") == 1000.0);
    CHECK(stat_sum(c.s.n(), c.st[0].mac, "Ethcoax.Load (bits)") == 1000.0);
}

TEST_CASE("E-V5: the coax Load level falls when the frame COMPLETES, not a frame time after accept",
          "[bus][stats][shape]") {
    // The measurement that fixes the rule rather than a plausible guess: on the reference install
    // 123 of 172 frames of a loaded segment show exactly 820.8 us between the rising and the
    // falling edge, and the other 49 show 847.2 us to 2.8 ms - the frames that deferred or
    // collided. So the falling edge marks the instant the frame is done with the medium, and the
    // held interval is a transmission TIME, not a frame length. A second consequence is that the
    // pairs interleave: the MAC takes the next payload from its higher layer while the current
    // frame is still queued, so a frame's 0 can land after the next frame's rising edge.
    //
    // Here S0 transmits an 8000-bit payload and S1 is handed one in the middle of it, so S1
    // defers: its level must be held for the remaining frame time plus the interframe gap plus
    // its own transmission, and its two rows must straddle S0's second rising edge.
    const std::uint64_t payload = 8000;
    const SimTime frame = bit_time(payload + kMacHeaderSize, kRate10M);
    const SimTime gap = bit_time(kIfsSize, kRate10M);
    OneCoax c;
    for (int i = 0; i < 2; ++i)
        set_injector(c.s.n(), c.st[static_cast<std::size_t>(i)].mac_if, payload, (i + 1) % 2, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    const SimTime offset = SimTime::from_seconds(4e-4);
    inject(c.s.n(), c.st[0].mac_if, t0, 1);
    inject(c.s.n(), c.st[0].mac_if, t0 + frame + gap + frame, 1);  // S0's second frame
    inject(c.s.n(), c.st[1].mac_if, t0 + offset, 1);
    REQUIRE(c.s.n().run_until(SimTime::from_seconds(1.1)).has_value());
    REQUIRE(c.s.n().errors().empty());

    // S0's first frame went out unimpeded: exactly one frame time.
    const Rows s0 = rows_of(c.s.n(), c.st[0].mac, "Ethcoax.Load (bits/sec)");
    REQUIRE(s0.size() == 4);
    CHECK(s0.at(0) == t0);
    CHECK(s0.at(1) == t0 + frame);

    // S1 deferred. Its level is held from the accept instant until its own transmission ends,
    // which is (frame end - accept) + gap + frame - strictly longer than one frame time, and the
    // test says so both ways: the exact arithmetic, and the inequality the measurement showed.
    const Rows s1 = rows_of(c.s.n(), c.st[1].mac, "Ethcoax.Load (bits/sec)");
    REQUIRE(s1.size() == 2);
    CHECK(s1.value(0) == 8000.0);
    CHECK(s1.at(0) == t0 + offset);
    CHECK(s1.value(1) == 0.0);
    CHECK(s1.at(1) == t0 + frame + gap + frame);
    CHECK(s1.at(1) - s1.at(0) > frame);

    // And the pairs interleave: S0's second rising edge falls strictly inside S1's held level.
    CHECK(s0.at(2) > s1.at(0));
    CHECK(s0.at(2) <= s1.at(1));
}

TEST_CASE("E-V5: a point-to-point or hub MAC's Load stays an impulse", "[hdx][stats][shape]") {
    // Measured on the reference side and not a defect: the non-coax MAC writes the value and the
    // 0 at the same instant, on all four variants. The fix for E-V5 is mode-dependent and this is
    // the control that says so.
    Scenario s;
    auto a = add_test_station(s, "A", true);
    auto b = add_test_station(s, "B", true);
    LinkSpec spec;
    spec.rate = kRate100M;
    spec.delay = SimTime::from_seconds(5e-7);
    s.build->connect(a.port, b.port, spec);
    set_injector(s.n(), a.mac_if, 1000, 1, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(s.n(), a.mac_if, t0, 1);
    REQUIRE(s.n().run_until(SimTime::from_seconds(2.0)).has_value());
    REQUIRE(s.n().errors().empty());
    for (const char* name : {"Ethernet.Load (bits/sec)", "Ethernet.Load (packets/sec)",
                             "Ethernet.Load (bits)", "Ethernet.Load (packets)"}) {
        const Rows r = rows_of(s.n(), a.mac, name);
        INFO(name << " has " << r.size() << " rows");
        // Two rows per frame plus the two of the end-of-run flush (E-V8 below).
        REQUIRE(r.size() == 4);
        CHECK(r.at(0) == t0);
        CHECK(r.at(1) == t0);  // the falling edge at the SAME instant: an impulse
        CHECK(r.value(1) == 0.0);
    }
}

// ---- E-V7: three rows per decapsulated reception on the two per-second variants ------------------

TEST_CASE("E-V7: a decapsulating reception writes three rows to the per-second Traffic Received",
          "[hdx][stats][shape]") {
    // One station receiving one frame: the value and TWO zeros on `(bits/sec)` and
    // `(packets/sec)`, the value and one zero on the cumulative pair. All at the same instant -
    // this statistic is an impulse on both media; what differs is how many rows it has, which a
    // `mean` or a `count` reduction reads as a 50 % difference.
    Scenario s;
    auto a = add_test_station(s, "A", true);
    auto b = add_test_station(s, "B", true);
    LinkSpec spec;
    spec.rate = kRate100M;
    spec.delay = SimTime::from_seconds(5e-7);
    s.build->connect(a.port, b.port, spec);
    set_injector(s.n(), a.mac_if, 1000, 1, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(s.n(), a.mac_if, t0, 1);
    const SimTime end = SimTime::from_seconds(2.0);
    REQUIRE(s.n().run_until(end).has_value());
    REQUIRE(s.n().errors().empty());

    const auto& rx = llc_of(s.n(), b.mac_if)->received();
    REQUIRE(rx.size() == 1);
    const SimTime arrival = rx[0].time;

    for (const char* name : {"Ethernet.Traffic Received (bits/sec)", "Ethernet.Traffic Received (packets/sec)"}) {
        const Rows r = rows_of(s.n(), b.mac, name);
        INFO(name << " has " << r.size() << " rows");
        // Three rows for the frame, then the two of the end-of-run flush.
        REQUIRE(r.size() == 5);
        CHECK(r.at(0) == arrival);
        CHECK(r.at(1) == arrival);
        CHECK(r.at(2) == arrival);
        CHECK(r.value(1) == 0.0);
        CHECK(r.value(2) == 0.0);
    }
    for (const char* name : {"Ethernet.Traffic Received (bits)", "Ethernet.Traffic Received (packets)"}) {
        const Rows r = rows_of(s.n(), b.mac, name);
        INFO(name << " has " << r.size() << " rows");
        REQUIRE(r.size() == 4);  // two for the frame, two for the flush
        CHECK(r.at(0) == arrival);
        CHECK(r.at(1) == arrival);
    }

    // The third row is a zero, so a sum cannot see it; a mean and a count can.
    CHECK(stat_sum(s.n(), b.mac, "Ethernet.Traffic Received (bits/sec)") == 1000.0);
}

TEST_CASE("E-V7: a bridge port relaying a data frame writes two rows, not three",
          "[bridge][stats][shape]") {
    // The third row belongs to the decapsulating path. A switch port that hands a data frame to
    // its relay without decapsulating writes the shared pattern only - which is also where it
    // writes no delay sample, the asymmetry section 5.3 of the spec already carried.
    Scenario s;
    auto a = add_test_station(s, "A", true);
    auto b = add_test_station(s, "B", true);
    auto sw = s.build->add_switch("sw", 2, 0, SwitchOptions{FastStart::Default});
    LinkSpec spec;
    spec.rate = kRate100M;
    spec.delay = SimTime::from_seconds(5e-7);
    s.build->connect(a.port, sw.ports[0], spec);
    s.build->connect(b.port, sw.ports[1], spec);
    set_injector(s.n(), a.mac_if, 1000, 1, kProtoIp);
    inject(s.n(), a.mac_if, SimTime::from_seconds(10.0), 1);
    REQUIRE(s.n().run_until(SimTime::from_seconds(11.0)).has_value());
    REQUIRE(s.n().errors().empty());
    const Rows r = rows_of(s.n(), sw.macs[0], "Ethernet.Traffic Received (bits/sec)");
    // One relayed data frame: two rows, plus the two of the end-of-run flush. A third row per
    // frame would make five.
    CHECK(r.size() == 4);
}

// ---- E-V8: the end-of-run flush -----------------------------------------------------------------

TEST_CASE("E-V8: the station MAC closes its rate statistics at t = duration", "[hdx][stats][shape]") {
    // The flush is what makes a time average or a `last` over a window that ends at the run length
    // read the level the signal really has there. It runs the ordinary update pattern with an empty
    // packet, so the two bit-counting variants get two zeros and the two packet-counting ones a 1
    // and a 0.
    Scenario s;
    auto a = add_test_station(s, "A", true);
    auto b = add_test_station(s, "B", true);
    LinkSpec spec;
    spec.rate = kRate100M;
    spec.delay = SimTime::from_seconds(5e-7);
    s.build->connect(a.port, b.port, spec);
    set_injector(s.n(), a.mac_if, 1000, 1, kProtoIp);
    inject(s.n(), a.mac_if, SimTime::from_seconds(1.0), 1);
    const SimTime end = SimTime::from_seconds(2.0);
    REQUIRE(s.n().run_until(end).has_value());
    REQUIRE(s.n().errors().empty());

    for (const char* name : {"Ethernet.Load (bits/sec)", "Ethernet.Load (bits)",
                             "Ethernet.Traffic Received (bits/sec)", "Ethernet.Traffic Received (bits)"}) {
        const Rows r = rows_of(s.n(), name[9] == 'L' ? a.mac : b.mac, name);
        REQUIRE(r.size() >= 2);
        INFO(name << ": last two rows at " << r.at(r.size() - 2).seconds() << " and "
                  << r.at(r.size() - 1).seconds());
        CHECK(r.at(r.size() - 2) == end);
        CHECK(r.at(r.size() - 1) == end);
        CHECK(r.value(r.size() - 2) == 0.0);
        CHECK(r.value(r.size() - 1) == 0.0);
    }
    for (const char* name : {"Ethernet.Load (packets/sec)", "Ethernet.Load (packets)"}) {
        const Rows r = rows_of(s.n(), a.mac, name);
        REQUIRE(r.size() >= 2);
        CHECK(r.at(r.size() - 2) == end);
        CHECK(r.at(r.size() - 1) == end);
        CHECK(r.value(r.size() - 2) == 1.0);
        CHECK(r.value(r.size() - 1) == 0.0);
    }

    // Exactly two rows per statistic, written once: a run is flushed once however many states the
    // MAC passed through at the end.
    CHECK(rows_of(s.n(), a.mac, "Ethernet.Load (bits/sec)").size() == 4);
}

TEST_CASE("E-V8: a flush at exactly t = duration is outside a half-open measurement window",
          "[hdx][stats][shape]") {
    // Every validation case reduces over `[warmup, duration)`, half-open at the top, so a row at
    // exactly `duration` cannot reach a compared number. This is the test that says so, because
    // the flush writes a 1.0 to the packet counters and a `sum` over a CLOSED window would pick it
    // up.
    Scenario s;
    auto a = add_test_station(s, "A", true);
    auto b = add_test_station(s, "B", true);
    LinkSpec spec;
    spec.rate = kRate100M;
    spec.delay = SimTime::from_seconds(5e-7);
    s.build->connect(a.port, b.port, spec);
    set_injector(s.n(), a.mac_if, 1000, 1, kProtoIp);
    inject(s.n(), a.mac_if, SimTime::from_seconds(1.0), 1);
    const SimTime end = SimTime::from_seconds(2.0);
    REQUIRE(s.n().run_until(end).has_value());

    const Rows r = rows_of(s.n(), a.mac, "Ethernet.Load (packets)");
    double in_window = 0.0;
    std::size_t rows_in_window = 0;
    for (std::size_t i = 0; i < r.size(); ++i) {
        if (r.at(i) >= end) continue;  // half-open at the top
        in_window += r.value(i);
        ++rows_in_window;
    }
    CHECK(rows_in_window == 2);  // the frame's own value and 0
    CHECK(in_window == 1.0);     // one packet offered, and the flush's 1.0 is outside
}

TEST_CASE("E-V8: the coax MAC does not flush", "[bus][stats][shape]") {
    // Measured on the reference side: the coax MAC's rate vectors end at their last real write.
    // The flush belongs to the station/switch-port MAC model alone.
    const std::uint64_t payload = 1000;
    const SimTime frame = bit_time(payload + kMacHeaderSize, kRate10M);
    OneCoax c;
    set_injector(c.s.n(), c.st[0].mac_if, payload, 1, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(c.s.n(), c.st[0].mac_if, t0, 1);
    const SimTime end = SimTime::from_seconds(2.0);
    REQUIRE(c.s.n().run_until(end).has_value());
    for (const char* name : {"Ethcoax.Load (bits/sec)", "Ethcoax.Load (packets/sec)",
                             "Ethcoax.Load (bits)", "Ethcoax.Load (packets)"}) {
        const Rows r = rows_of(c.s.n(), c.st[0].mac, name);
        REQUIRE(r.size() >= 1);
        INFO(name << " ends at " << r.at(r.size() - 1).seconds());
        CHECK(r.at(r.size() - 1) < end);
    }
    const Rows bitsec = rows_of(c.s.n(), c.st[0].mac, "Ethcoax.Load (bits/sec)");
    CHECK(bitsec.at(bitsec.size() - 1) == t0 + frame);
    const Rows rcv = rows_of(c.s.n(), c.st[1].mac, "Ethcoax.Traffic Received (bits/sec)");
    REQUIRE(rcv.size() == 2);  // the value and one zero, both at the arrival instant
    CHECK(rcv.at(0) == rcv.at(1));
    CHECK(rcv.at(1) < end);
}
