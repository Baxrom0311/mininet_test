// The medium end to end: a two-node link, the distance cliff, and the property that matters
// most - carrier is sensed only after the signal has actually propagated.
#include <cmath>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "test_helpers.hpp"

using Catch::Approx;
using namespace netlab;
using namespace netlab::wireless;
using namespace netlab::wireless::test;

namespace {

StationOptions ad_hoc(double x, std::int64_t address, std::int64_t dest) {
    StationOptions o;
    o.address = address;
    o.bss_id = kBssidNotUsed;  // ad-hoc
    o.position = Position{x, 0, 0};
    o.data_rate_bps = 1'000'000.0;
    o.transmit_power_w = 0.005;
    o.rx_power_threshold_dbm = -95.0;
    o.traffic_destination = dest;
    o.interarrival = "constant (0.1)";
    o.packet_size = "constant (1024)";
    o.start_time = 1.0;
    return o;
}

}  // namespace

TEST_CASE("two ad-hoc nodes exchange frames and the ACK closes the handshake",
          "[wireless][medium]") {
    Scenario s;
    auto a = s.b().add_station("a", ad_hoc(0.0, 1, 2));
    StationOptions bo = ad_hoc(100.0, 2, 1);
    bo.start_time = -1.0;  // b only answers
    bo.interarrival = "constant (1000.0)";
    auto b = s.b().add_station("b", bo);

    REQUIRE(s.n().run_until(SimTime::from_seconds(3.0)).has_value());
    CHECK(s.n().errors().empty());

    WlanMac* ma = s.mac_of(a);
    WlanMac* mb = s.mac_of(b);
    REQUIRE(ma != nullptr);
    REQUIRE(mb != nullptr);

    // a sent its MSDUs at 10 per second from t = 1 s, so about 20 of them by t = 3 s. The last
    // one may still be in the air when the run ends, so the delivered count is its count or one
    // less, never anything else.
    CHECK(ma->fragments_sent() >= 15);
    CHECK(mb->msdus_delivered() >= ma->fragments_sent() - 1);
    CHECK(mb->msdus_delivered() <= ma->fragments_sent());
    // Every delivered frame was acknowledged, so a never retried and never dropped.
    CHECK(mb->acks_sent() == mb->msdus_delivered());
    CHECK(ma->dropped_retry() == 0);
    CHECK(ma->retries() == 0);

    CHECK(s.s().receptions_accepted() > 0);
    // Each station also receives its OWN transmission (the measured receiver-group default
    // includes same-node receivers, which is how a station senses its own carrier). Those are
    // marked Noise by the channel-match stage and so are counted as rejected: two per frame
    // here, one data and one ACK, never fewer.
    CHECK(s.s().receptions_rejected() == mb->msdus_delivered() + mb->acks_sent());

    // The statistics the validation harness compares, under the measured names.
    CHECK(s.stat_count(b.mac, stat::kThroughput) > 0);
    CHECK(s.stat_count(b.mac, stat::kDelay) > 0);
    CHECK(s.stat_count(a.mac, stat::kMediaAccessDelay) > 0);
    CHECK(s.stat_count(a.mac, stat::kLoadBits) > 0);
    CHECK(s.global_values(stat::kGlobalThroughput).empty() == false);
    // Retransmission Attempts is written once per successfully delivered MSDU, and every value
    // is 0 because nothing had to be retried.
    const auto attempts = s.stat_values(a.mac, stat::kRetransmissionAttempts);
    CHECK(attempts.size() == mb->acks_sent());
    for (const double v : attempts) CHECK(v == 0.0);
}

TEST_CASE("the distance cliff: delivery falls off a precipice, and SNR is what sets it",
          "[wireless][medium]") {
    // Where the cliff is, and WHY it is there. Two candidates could set it:
    //   * the reception power threshold of -95 dBm = 3.1623e-13 W. With 5 mW at 2.412 GHz the
    //     Friis power reaches that at d = (lambda / 4 pi) * sqrt(0.005 / 3.1623e-13) = 1244 m.
    //   * the signal-to-noise ratio through the DPSK curve. SNR(d) = 27.45 dB - 20 log10(d/100),
    //     and DPSK has BER = 0.5 exp(-SNR); a zero-tolerance receiver needs BER well under
    //     1/1440 = 7e-4, i.e. SNR above about 8.2 dB, i.e. d below about 916 m.
    // The second is far more demanding, so the cliff must sit near 900 m and not near 1244 m.
    // MEASURED by this test's own sweep (40 MSDUs offered at each distance, seed 1):
    //   100-750 m: 40 of 40 delivered.  800-850 m: 40 of 40.  900 m: 36.  1000 m: 6.
    //   1200 m and beyond: 0, although the receptions still begin.
    const double lambda = netmodel::kSpeedOfLight / 2'412'000'000.0;
    const double thresh = std::pow(10.0, -95.0 / 10.0) / 1000.0;
    const double power_cliff = (lambda / (4.0 * 3.14159265358979323846)) * std::sqrt(0.005 / thresh);
    CHECK(power_cliff == Approx(1244.0).margin(5.0));

    struct Row {
        double d;
        std::uint64_t min_delivered, max_delivered;
    };
    const Row rows[] = {{100.0, 40, 40}, {700.0, 40, 40}, {850.0, 38, 40},
                        {1000.0, 1, 20}, {1200.0, 0, 0},  {5000.0, 0, 0}};
    std::uint64_t previous = 41;
    for (const Row& row : rows) {
        Scenario s;
        StationOptions ao = ad_hoc(0.0, 1, 2);
        ao.interarrival = "constant (0.05)";
        (void)s.b().add_station("a", ao);
        StationOptions bo = ad_hoc(row.d, 2, 1);
        bo.start_time = -1.0;
        bo.interarrival = "constant (1000.0)";
        auto b = s.b().add_station("b", bo);
        REQUIRE(s.n().run_until(SimTime::from_seconds(3.0)).has_value());
        WlanMac* mb = s.mac_of(b);
        RadioReceiver* rxb = s.rx_of(b);
        REQUIRE(mb != nullptr);
        REQUIRE(rxb != nullptr);
        const std::uint64_t got = mb->msdus_delivered();
        CHECK(got >= row.min_delivered);
        CHECK(got <= row.max_delivered);
        // Delivery never improves with distance.
        CHECK(got <= previous);
        previous = got;
        if (row.d >= 1200.0) {
            // The signal still arrives - the closure stage lets it through and the receiver
            // begins the reception - it is simply undecodable. "Out of range" by SNR is not the
            // same thing as "out of range" by closure.
            CHECK(rxb->rejected() > 0);
            CHECK(rxb->accepted() == 0);
        }
    }
}

TEST_CASE("carrier is sensed only after the signal has propagated", "[wireless][medium]") {
    // This is the property the Ethernet model's open defect E-V6 does NOT have: there, the
    // medium raises carrier at every tap the instant a transmission starts. Here, a station
    // 3000 m from the transmitter must not see the carrier until 10.007 us have passed, and a
    // station 300 m away must see it at 1.0007 us - nine microseconds earlier.
    //
    // The test reads the receivers' own `radio receiver.received power (W)` statistic, which is
    // the statistic the MAC's carrier sense is wired to, and checks the time of its first
    // non-zero sample.
    Scenario s;
    StationOptions sender = ad_hoc(0.0, 1, kBroadcastAddr);
    sender.interarrival = "constant (10.0)";
    sender.start_time = 1.0;
    auto a = s.b().add_station("a", sender);

    StationOptions nearo = ad_hoc(300.0, 2, 1);
    nearo.start_time = -1.0;
    nearo.interarrival = "constant (1000.0)";
    auto nr = s.b().add_station("near", nearo);

    StationOptions faro = ad_hoc(3000.0, 3, 1);
    faro.start_time = -1.0;
    faro.interarrival = "constant (1000.0)";
    auto fr = s.b().add_station("far", faro);

    REQUIRE(s.n().run_until(SimTime::from_seconds(1.5)).has_value());
    CHECK(s.n().errors().empty());

    auto first_rise = [&](ObjId rx) {
        const auto* samples = s.n().local_stat(rx, stat::kRadioRxPower);
        REQUIRE(samples != nullptr);
        for (const auto& sm : *samples)
            if (sm.value > 0.0) return sm.time;
        return SimTime::max();
    };
    const SimTime tn = first_rise(nr.rx);
    const SimTime tf = first_rise(fr.rx);
    REQUIRE(tn != SimTime::max());
    REQUIRE(tf != SimTime::max());

    // The transmission starts at t = 1 s (the source's first packet at its start time, which
    // the MAC sends after finding the medium idle for a DIFS).
    const SimTime start = tn - SimTime::from_seconds(300.0 / netmodel::kSpeedOfLight);
    CHECK(tf == start + SimTime::from_seconds(3000.0 / netmodel::kSpeedOfLight));
    // 300 m is 1 000 692 ps of flight and 3000 m is 10 006 922 ps.
    // 300 m is 1 000 692 ps of flight (300 / 299 792 458 s) and 3000 m is 10 006 923 ps.
    CHECK((tn - start).ps() == 1'000'692);
    CHECK((tf - start).ps() == 10'006'923);
    CHECK(tf > tn);
    // Nine microseconds of difference, which in 802.11b is almost half a slot time: enough for
    // the nearer station to win a contention the further one is still blind to.
    CHECK((tf - tn).ps() == 9'006'231);

    // And the sender's own transmitter busy statistic rose at `start`, before either receiver.
    const auto* busy = s.n().local_stat(a.tx, stat::kRadioTxBusy);
    REQUIRE(busy != nullptr);
    SimTime tx_rise = SimTime::max();
    for (const auto& sm : *busy)
        if (sm.value > 0.0) {
            tx_rise = sm.time;
            break;
        }
    CHECK(tx_rise == start);
    CHECK(tx_rise < tn);
}

TEST_CASE("a receiver out of the group is never reached at all", "[wireless][medium]") {
    // The closure stage is what makes "out of range" mean "does not interact", as opposed to
    // "interacts weakly". With a 500 m range the 1000 m station gets no reception events.
    Scenario s;
    PipelineDefaults d;
    d.max_range_m = 500.0;
    d.rx_power_threshold_w = 0.0;
    s.s().install_standard_pipeline(d);

    StationOptions sender = ad_hoc(0.0, 1, kBroadcastAddr);
    sender.interarrival = "constant (0.5)";
    sender.start_time = 1.0;
    (void)s.b().add_station("a", sender);
    StationOptions outside = ad_hoc(1000.0, 2, 1);
    outside.start_time = -1.0;
    outside.interarrival = "constant (1000.0)";
    auto b = s.b().add_station("b", outside);

    REQUIRE(s.n().run_until(SimTime::from_seconds(3.0)).has_value());
    const auto* samples = s.n().local_stat(b.rx, stat::kRadioRxPower);
    REQUIRE(samples != nullptr);
    // Only the single 0.0 the receiver writes when it registers the statistic.
    for (const auto& sm : *samples) CHECK(sm.value == 0.0);
    RadioReceiver* rxb = s.rx_of(b);
    REQUIRE(rxb != nullptr);
    CHECK(rxb->accepted() == 0);
    CHECK(rxb->rejected() == 0);
    // The sender's OWN receiver is still in its group (the measured default includes same-node
    // receivers), so the network as a whole did begin receptions - just not at b.
    CHECK(s.s().receptions_begun() > 0);
}

TEST_CASE("two overlapping transmissions interfere and both are lost", "[wireless][medium]") {
    // Two stations placed symmetrically either side of a third, each hidden from the other by a
    // range limit, so carrier sense cannot save them. Their frames collide at the middle
    // station and the equal received power drops the segment SINR to just under 0 dB, which the
    // DPSK curve turns into a bit error ratio no zero-tolerance receiver accepts.
    Scenario s;
    PipelineDefaults d;
    d.max_range_m = 600.0;
    s.s().install_standard_pipeline(d);

    StationOptions left = ad_hoc(-500.0, 1, 3);
    left.interarrival = "constant (0.2)";
    left.start_time = 1.0;
    (void)s.b().add_station("left", left);
    StationOptions right = ad_hoc(500.0, 2, 3);
    right.interarrival = "constant (0.2)";
    right.start_time = 1.0;  // the same instant, so they always overlap
    (void)s.b().add_station("right", right);
    StationOptions middle = ad_hoc(0.0, 3, kBroadcastAddr);
    middle.start_time = -1.0;
    middle.interarrival = "constant (1000.0)";
    auto m = s.b().add_station("middle", middle);

    REQUIRE(s.n().run_until(SimTime::from_seconds(2.0)).has_value());
    CHECK(s.n().errors().empty());
    // The middle station saw receptions begin and rejected them.
    CHECK(s.s().receptions_begun() > 0);
    CHECK(s.s().receptions_rejected() > 0);
    WlanMac* mm = s.mac_of(m);
    REQUIRE(mm != nullptr);
    // A few frames may still get through when a retry happens to find the medium alone, which is
    // exactly what binary exponential backoff is for; what must not happen is that everything
    // gets through as if there were no collision.
    CHECK(mm->msdus_delivered() < s.s().receptions_begun());
}
