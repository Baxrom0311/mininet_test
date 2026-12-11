// The hidden terminal: two senders that cannot hear each other, both in range of one receiver.
// Carrier sense cannot help them, so this is the scenario RTS/CTS exists for, and the test is
// that turning RTS/CTS on fixes what carrier sense cannot.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "test_helpers.hpp"

using Catch::Approx;
using namespace netlab;
using namespace netlab::wireless;
using namespace netlab::wireless::test;

namespace {

// The geometry: A at -400, the receiver R at 0, B at +400. With closure limited to 500 m, A and
// B are 800 m apart and so are outside each other's receiver group entirely - neither can sense
// the other at all, by construction and not by a power margin. Both are 400 m from R and well
// inside its range.
constexpr double kHalf = 400.0;
constexpr double kRange = 500.0;

struct Topology {
    StationNode a, b, r;
};

Topology build(Scenario& s, std::int64_t rts_threshold_octets, double load_interarrival) {
    PipelineDefaults d;
    d.max_range_m = kRange;
    s.s().install_standard_pipeline(d);

    auto sender = [&](const char* name, double x, std::int64_t address) {
        StationOptions o;
        o.address = address;
        o.bss_id = kBssidNotUsed;
        o.position = Position{x, 0, 0};
        o.data_rate_bps = 11'000'000.0;
        o.transmit_power_w = 0.005;
        o.rx_power_threshold_dbm = -95.0;
        o.traffic_destination = 3;  // both send to R
        // 2046-octet MSDUs. The frame size matters to the result: the RTS/CTS exchange costs a
        // fixed 676 us (352 + 304 and two SIFS, control frames going at the 1 Mbit/s minimum
        // mandatory rate), so the longer the data frame it protects, the better the trade.
        o.packet_size = "constant (16368)";
        // A negative value asks for an exponential interarrival of that mean.
        o.interarrival = (load_interarrival < 0.0)
                             ? "exponential (" + std::to_string(-load_interarrival) + ")"
                             : "constant (" + std::to_string(load_interarrival) + ")";
        o.start_time = 0.1;
        o.buffer_bits = 10'000'000;
        o.rts_threshold_octets = rts_threshold_octets;
        o.short_retry_limit = 7;
        return s.b().add_station(name, o);
    };
    const StationNode a = sender("a", -kHalf, 1);
    const StationNode b = sender("b", +kHalf, 2);

    StationOptions ro;
    ro.address = 3;
    ro.bss_id = kBssidNotUsed;
    ro.position = Position{0, 0, 0};
    ro.data_rate_bps = 11'000'000.0;
    ro.transmit_power_w = 0.005;
    ro.rx_power_threshold_dbm = -95.0;
    ro.traffic_destination = 1;
    ro.interarrival = "constant (1000.0)";
    ro.start_time = -1.0;
    ro.rts_threshold_octets = rts_threshold_octets;
    const StationNode r = s.b().add_station("r", ro);
    return {a, b, r};
}

}  // namespace

TEST_CASE("the two senders really are hidden from each other", "[wireless][hidden]") {
    // Before measuring what RTS/CTS fixes, prove the scenario is what it claims to be: A never
    // sees any power from B and vice versa, so physical carrier sense carries no information
    // about the other sender at all.
    Scenario s;
    const Topology t = build(s, kThresholdNone, 0.002);
    REQUIRE(s.n().run_until(SimTime::from_seconds(1.0)).has_value());
    CHECK(s.n().errors().empty());

    // A's receiver only ever sees A's own transmissions (power 0.005 W at zero distance) and
    // R's ACKs (0.005 * (lambda / 4 pi 400)^2 = 3.057e-10 W). It never sees anything at B's
    // 800 m level (7.64e-11 W), because B is not in A's receiver group at all.
    auto levels = [&](ObjId rx) {
        std::vector<double> out;
        const auto* sm = s.n().local_stat(rx, stat::kRadioRxPower);
        REQUIRE(sm != nullptr);
        for (const auto& x : *sm)
            if (x.value > 0.0) out.push_back(x.value);
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    };
    const double lambda = netmodel::kSpeedOfLight / 2'412'000'000.0;
    const double at_400 = 0.005 * std::pow(lambda / (4.0 * 3.14159265358979323846 * 400.0), 2.0);
    const double at_800 = 0.005 * std::pow(lambda / (4.0 * 3.14159265358979323846 * 800.0), 2.0);
    // lambda = 299 792 458 / 2.412e9 = 0.12429206... m, so lambda / (4 pi * 400) = 2.47286e-5,
    // squared 6.1150e-10, times 5 mW = 3.0575e-12 W. At 800 m it is a quarter of that.
    CHECK(at_400 == Approx(3.057152425162276e-12).epsilon(1e-9));
    CHECK(at_800 == Approx(7.64288106290569e-13).epsilon(1e-9));

    for (const ObjId rx : {t.a.rx, t.b.rx}) {
        const auto seen = levels(rx);
        REQUIRE(!seen.empty());
        for (const double v : seen) {
            // Either the station's own transmitter, or R at 400 m, or the two summed. Never the
            // other sender's 800 m level on its own.
            const bool own = v == Approx(0.005).epsilon(1e-9);
            const bool r_at_400 = v == Approx(at_400).epsilon(1e-9);
            const bool both = v == Approx(0.005 + at_400).epsilon(1e-9);
            CHECK((own || r_at_400 || both));
            CHECK(v != Approx(at_800).epsilon(1e-9));
        }
    }
    // And R sees both senders at the same 400 m level, which is why their frames destroy each
    // other when they overlap: equal power is the worst case for SINR.
    const auto at_r = levels(t.r.rx);
    REQUIRE(!at_r.empty());
    bool saw_one = false, saw_two = false;
    for (const double v : at_r) {
        if (v == Approx(at_400).epsilon(1e-9)) saw_one = true;
        if (v == Approx(2.0 * at_400).epsilon(1e-9)) saw_two = true;
    }
    CHECK(saw_one);
    CHECK(saw_two);  // both senders on the air at once, at exactly equal power
}

TEST_CASE("RTS/CTS fixes what carrier sense cannot - and costs when there is nothing to fix",
          "[wireless][hidden]") {
    // The same topology four ways: saturated and lightly loaded, each with RTS/CTS off and on.
    // Both results are real 802.11 results and both are worth pinning:
    //   * saturated, the hidden senders destroy each other's frames and the reservation in the
    //     CTS - which each sender CAN hear, because it comes from the receiver both are in range
    //     of - is the only thing that can silence the other one;
    //   * lightly loaded, there is almost nothing to collide with, and the RTS/CTS exchange is
    //     pure overhead that makes throughput worse.
    struct Outcome {
        std::uint64_t delivered, sent, drops, rts, cts;
        double throughput, success_rate;
    };
    auto run = [](std::int64_t threshold, double interarrival, double seconds) {
        Scenario s;
        const Topology t = build(s, threshold, interarrival);
        REQUIRE(s.n().run_until(SimTime::from_seconds(seconds + 0.1)).has_value());
        CHECK(s.n().errors().empty());
        WlanMac* ma = s.mac_of(t.a);
        WlanMac* mb = s.mac_of(t.b);
        WlanMac* mr = s.mac_of(t.r);
        Outcome o{};
        o.delivered = mr->msdus_delivered();
        o.sent = ma->fragments_sent() + mb->fragments_sent();
        o.drops = ma->dropped_retry() + mb->dropped_retry();
        o.rts = ma->rts_sent() + mb->rts_sent();
        o.cts = mr->cts_sent();
        o.throughput = static_cast<double>(mr->bits_delivered()) / seconds;
        o.success_rate = static_cast<double>(o.delivered) / static_cast<double>(o.sent);
        return o;
    };

    // 1023-octet payloads, so a threshold of 256 octets protects every one of them and
    // "None" protects none.
    SECTION("saturated, where the hidden terminal bites") {
        const Outcome bare = run(kThresholdNone, 0.0005, 3.0);
        const Outcome prot = run(256, 0.0005, 3.0);

        CHECK(bare.rts == 0);  // with the threshold at None there is no handshake at all
        CHECK(bare.cts == 0);
        CHECK(prot.rts > 0);
        CHECK(prot.cts > 0);
        // Every RTS that got through was answered, so the receiver is not the bottleneck.
        CHECK(prot.cts >= prot.delivered);

        // MEASURED by this test, 3 s of saturated load from each hidden sender, 2046-octet
        // MSDUs at 11 Mbit/s:
        //   RTS/CTS off: 1524 transmissions,  704 delivered (0.462), 3.841 Mbit/s, 62 dropped
        //   RTS/CTS on:   920 transmissions,  915 delivered (0.995), 4.992 Mbit/s, 17 dropped
        // Without the reservation more than half of everything sent is destroyed, because
        // neither sender can hear the other and physical carrier sense is therefore blind. With
        // it, each sender hears the receiver's CTS - which it CAN hear, the receiver being in
        // range of both - takes a NAV from it, and stays quiet for the reservation.
        CHECK(bare.success_rate < 0.6);
        CHECK(prot.success_rate > 0.95);
        CHECK(prot.success_rate > bare.success_rate * 1.8);
        // And here the reservation pays for itself in throughput as well as in frames.
        CHECK(prot.throughput > bare.throughput * 1.15);
        // Fewer MSDUs have to be given up to the retry limit.
        CHECK(bare.drops > 0);
        CHECK(prot.drops < bare.drops);
    }

    SECTION("the two senders share the medium evenly") {
        // A fairness check, and the reason it is here: an earlier version of the backoff code
        // re-armed a frozen backoff timer while the medium was still busy, so the timer expired
        // inside somebody else's frame, the transition refused it, and nothing re-armed it. One
        // station then held the medium for the whole run - 1818 transmissions against 24 - and
        // every aggregate number still looked plausible. Fairness is the cheapest way to see it.
        Scenario s;
        const Topology t = build(s, kThresholdNone, 0.0005);
        REQUIRE(s.n().run_until(SimTime::from_seconds(3.1)).has_value());
        const std::uint64_t sent_a = s.mac_of(t.a)->fragments_sent();
        const std::uint64_t sent_b = s.mac_of(t.b)->fragments_sent();
        REQUIRE(sent_a > 100);
        REQUIRE(sent_b > 100);
        const double ratio = static_cast<double>(sent_a) / static_cast<double>(sent_b);
        CHECK(ratio > 0.6);
        CHECK(ratio < 1.7);
        // Both stations freeze their backoff on the receiver's frames and both resume it: a
        // station that never froze, or never resumed, would show up here as a count of zero.
        CHECK(s.mac_of(t.a)->backoff_freezes() > 0);
        CHECK(s.mac_of(t.b)->backoff_freezes() > 0);
        CHECK(s.mac_of(t.a)->backoff_completions() > 0);
        CHECK(s.mac_of(t.b)->backoff_completions() > 0);
    }

    SECTION("lightly loaded, where RTS/CTS is only overhead") {
        // Exponential rather than constant interarrivals here. With two senders on identical
        // constant timers and identical start times, their arrivals stay locked together for
        // the whole run and every single transmission collides - which measures the arrival
        // pattern, not the protocol.
        const Outcome bare = run(kThresholdNone, -0.2, 10.0);
        const Outcome prot = run(256, -0.2, 10.0);
        // At 5 MSDUs per second each - about 3% of the medium - the chance that one sender is
        // on the air during the other's 1.7 ms frame is a couple of percent, so almost nothing
        // collides and both schemes deliver essentially everything offered. Note how little
        // headroom a hidden terminal needs before it starts to hurt: at 50 MSDUs per second
        // each, a third of the medium, the unprotected success rate is already 0.67.
        CHECK(bare.success_rate > 0.9);
        CHECK(prot.success_rate > 0.9);
        // The RTS and CTS still have to be sent, so the protected run puts more on the air for
        // the same delivered payload. That is the cost the threshold attribute exists to let you
        // avoid, and it is why the measured default is None.
        CHECK(prot.rts >= prot.delivered);
        CHECK(bare.rts == 0);
    }
}

TEST_CASE("the hidden sender is silenced by the CTS it can hear, not the RTS it cannot",
          "[wireless][hidden]") {
    // The mechanism, not just the outcome. B's NAV must be advanced by frames B receives from R
    // (CTS and ACK), and B must never receive an RTS from A at all - A is hidden from it.
    Scenario s;
    const Topology t = build(s, 256, 0.004);
    REQUIRE(s.n().run_until(SimTime::from_seconds(2.0)).has_value());
    CHECK(s.n().errors().empty());

    WlanMac* mb = s.mac_of(t.b);
    WlanMac* mr = s.mac_of(t.r);
    REQUIRE(mb != nullptr);
    REQUIRE(mr != nullptr);
    CHECK(mb->frames_received() > 0);
    CHECK(mb->nav_updates_from_others() > 0);
    CHECK(mr->cts_sent() > 0);
    CHECK(s.mac_of(t.a)->rts_sent() > 0);
    CHECK(mb->rts_sent() > 0);

    // The reservation a CTS carries: the RTS's reservation less a SIFS and the CTS's own air
    // time. The RTS reserves SIFS + CTS + SIFS + DATA + SIFS + ACK, so the CTS carries
    // SIFS + DATA + SIFS + ACK. For a 2046-octet payload at 11 Mbit/s with control at 1 Mbit/s,
    // DATA is 192 us + (16368 + 224) / 11e6 = 192 + 1508.3636 = 1700.3636 us, so the exact
    // reservation is 10 + 1700.3636 + 10 + 304 = 2024.3636 us.
    //
    // But the duration field is 16 bits of WHOLE MICROSECONDS, as in the standard, and this
    // model rounds a reservation up so that it never under-reserves. The RTS carries
    // ceil(10 + 304 + 2024.3636) = 2339 us and the CTS carries 2339 - 10 - 304 = 2025 us.
    const SimTime data_air =
        SimTime::from_ps(192'000'000 + 16'592LL * 1'000'000'000'000LL / 11'000'000);
    CHECK(data_air.ps() == 1'700'363'636);
    const SimTime exact = SimTime::from_ps(10'000'000) + data_air + SimTime::from_ps(10'000'000) +
                          SimTime::from_ps(304'000'000);
    CHECK(exact.ps() == 2'024'363'636);
    CHECK(mr->last_cts_duration().ps() == 2'025'000'000);
    CHECK(mr->last_cts_duration() > exact);                     // never under-reserves
    CHECK((mr->last_cts_duration() - exact).ps() < 1'000'000);  // by under one microsecond
}
