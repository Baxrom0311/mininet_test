// Unit tests of the pipeline building blocks: delays, error sampling, curves, geometry.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <numbers>

#include "netlab/netmodel/geometry.hpp"
#include "netlab/netmodel/pipeline.hpp"

using namespace netlab;
using namespace netlab::netmodel;
using Catch::Matchers::WithinRel;

TEST_CASE("transmission delay is exact in picoseconds for integral rates", "[pipeline]") {
    REQUIRE(stages::transmission_delay(8000, 1e6).ps() == 8'000'000'000);  // 8 ms
    REQUIRE(stages::transmission_delay(1000, 1e9).ps() == 1'000'000);      // 1 us
    REQUIRE(stages::transmission_delay(1, 3.0).ps() == 333'333'333'333);   // round half up of 1/3 s
    REQUIRE(stages::transmission_delay(2, 3.0).ps() == 666'666'666'667);
    REQUIRE(stages::transmission_delay(12'000, 1'544'000).ps() == 7'772'020'725);  // 12000/1544000 s = 7.772020725... ms
    REQUIRE(stages::transmission_delay(0, 1e6).ps() == 0);
    REQUIRE(stages::transmission_delay(100, 0.0).ps() == 0);
    // non-integral rate: nearest ps of the double quotient
    REQUIRE(stages::transmission_delay(1000, 2.5).ps() == 400'000'000'000'000);
}

TEST_CASE("bit error sampling edge cases and mean", "[pipeline]") {
    rng::Rng r(7);
    REQUIRE(stages::sample_bit_errors(r, 1000, 0.0) == 0);
    REQUIRE(stages::sample_bit_errors(r, 1000, 1.0) == 1000);
    REQUIRE(stages::sample_bit_errors(r, 0, 0.5) == 0);
    REQUIRE(stages::sample_bit_errors(r, 1000, -1.0) == 0);
    // Mean of 2000 draws of Binomial(1000, 0.01): 10 +- 4 sigma / sqrt(n)
    double sum = 0;
    for (int i = 0; i < 2000; ++i) sum += static_cast<double>(stages::sample_bit_errors(r, 1000, 0.01));
    const double mean = sum / 2000.0;
    const double sigma = std::sqrt(1000 * 0.01 * 0.99) / std::sqrt(2000.0);
    REQUIRE(std::abs(mean - 10.0) < 4 * sigma);
    // BER > 0.5 (complement path)
    double sum2 = 0;
    for (int i = 0; i < 2000; ++i) sum2 += static_cast<double>(stages::sample_bit_errors(r, 1000, 0.9));
    REQUIRE(std::abs(sum2 / 2000.0 - 900.0) < 4 * std::sqrt(1000 * 0.9 * 0.1) / std::sqrt(2000.0));
}

TEST_CASE("modulation curves: textbook values and interpolation", "[pipeline]") {
    auto t = ModulationTable::standard();
    const auto* bpsk = t.find("bpsk");
    REQUIRE(bpsk != nullptr);
    // BPSK at Eb/N0 = 10 dB: 0.5 erfc(sqrt(10)) = 3.872e-6
    REQUIRE_THAT(bpsk->ber(10.0), WithinRel(3.872e-6, 1e-2));
    REQUIRE(bpsk->ber(-50.0) == bpsk->ber(-20.0));  // clamped below
    REQUIRE(bpsk->ber(60.0) == bpsk->ber(40.0));    // clamped above
    REQUIRE(bpsk->ber(5.25) < bpsk->ber(5.0));
    REQUIRE(bpsk->ber(5.25) > bpsk->ber(5.5));
    REQUIRE(t.find("dpsk") != nullptr);
    REQUIRE(t.find("qam64") != nullptr);
    REQUIRE(t.find("nonsense") == nullptr);

    auto custom = ModulationCurve::from_points({{0.0, 0.1}, {10.0, 0.001}});
    REQUIRE(custom.has_value());
    REQUIRE_THAT(custom->ber(5.0), WithinRel(0.01, 1e-9));  // log-linear midpoint
    REQUIRE_FALSE(ModulationCurve::from_points({}).has_value());
    REQUIRE_FALSE(ModulationCurve::from_points({{0.0, 2.0}}).has_value());
    REQUIRE_FALSE(ModulationCurve::from_points({{0.0, 0.1}, {0.0, 0.2}}).has_value());
}

TEST_CASE("band overlap and Friis helper", "[pipeline]") {
    REQUIRE(stages::band_overlap(100, 10, 100, 10) == 1.0);
    REQUIRE(stages::band_overlap(100, 10, 105, 10) == 0.5);
    REQUIRE(stages::band_overlap(100, 10, 120, 10) == 0.0);
    REQUIRE(stages::band_overlap(100, 0, 95, 10) == 1.0);
    REQUIRE(stages::band_overlap(100, 0, 101, 10) == 0.0);
    const double f = 2.4e9, d = 1000.0, pt = 0.1;
    const double lambda = kSpeedOfLight / f;
    const double expect = pt * std::pow(lambda / (4 * std::numbers::pi * d), 2);
    REQUIRE_THAT(stages::friis_power_w(pt, 0, 0, f, d), WithinRel(expect, 1e-12));
    REQUIRE_THAT(stages::friis_power_w(pt, 3.0, 3.0, f, d), WithinRel(expect * std::pow(10.0, 0.6), 1e-12));
    REQUIRE(stages::friis_power_w(pt, 0, 0, f, 0.0) == pt);
    // background noise: NF * k * 290 K * B + 1e-26 W/Hz * B. The thermal floor k T0 B is present
    // for an ideal receiver (NF 1); NF 2 doubles it (+3 dB).
    const double kT0B = 290 * 1.379e-23 * 1e6;
    REQUIRE_THAT(stages::background_noise_w(1.0, 1e6), WithinRel(kT0B + 1e-20, 1e-12));
    REQUIRE_THAT(stages::background_noise_w(2.0, 1e6), WithinRel(2 * kT0B + 1e-20, 1e-12));
    REQUIRE(stages::background_noise_w(1.0, 1e6) > 1e3 * 1e-20);  // not just the ambient term
    REQUIRE(stages::background_noise_w(0.5, 1e6) == stages::background_noise_w(1.0, 1e6));  // NF clamped to >= 1
}

TEST_CASE("trajectory interpolation", "[geometry]") {
    auto tr = Trajectory::make({{SimTime::from_seconds(10), {100, 0, 0}}, {SimTime::from_seconds(20), {100, 50, 10}}});
    REQUIRE(tr.has_value());
    const Position init{0, 0, 0};
    REQUIRE(tr->at(SimTime{}, init) == init);
    REQUIRE(tr->at(SimTime::from_seconds(5), init) == Position{50, 0, 0});
    REQUIRE(tr->at(SimTime::from_seconds(10), init) == Position{100, 0, 0});
    REQUIRE(tr->at(SimTime::from_seconds(15), init) == Position{100, 25, 5});
    REQUIRE(tr->at(SimTime::from_seconds(99), init) == Position{100, 50, 10});
    REQUIRE_FALSE(Trajectory::make({{SimTime{}, {1, 1, 1}}}).has_value());
    REQUIRE_FALSE(Trajectory::make({{SimTime::from_seconds(2), {}}, {SimTime::from_seconds(1), {}}}).has_value());
    REQUIRE(distance({0, 0, 0}, {3, 4, 12}) == 13.0);
}

TEST_CASE("default ptp stages compute delays and accept/reject", "[pipeline]") {
    auto p = default_ptp_pipeline();
    TxChannelAttrs tx;
    tx.data_rate_bps = 0.0;
    RxChannelAttrs rx;
    rx.ecc_threshold = 0.0;
    LinkAttrs la;
    la.data_rate_bps = 1e6;
    la.delay = SimTime::from_ms(2);
    la.ber = 0.0;
    TransmissionData td;
    td.size_bits = 8000;
    td.tx_attrs = &tx;
    td.rx_attrs = &rx;
    td.link_attrs = &la;
    rng::Rng r(1);
    StageContext sc{SimTime{}, &r, nullptr, nullptr};
    p.txdel(td, sc);
    REQUIRE(td.tx_delay == SimTime::from_ms(8));
    p.propdel(td, sc);
    REQUIRE(td.prop_delay == SimTime::from_ms(2));
    p.error(td, sc);
    REQUIRE(td.num_errors == 0);
    p.ecc(td, sc);
    REQUIRE(td.accept);
    td.num_errors = 1;
    p.ecc(td, sc);
    REQUIRE_FALSE(td.accept);
    rx.ecc_threshold = 0.001;
    p.ecc(td, sc);
    REQUIRE(td.accept);  // 1/8000 <= 0.001
    // channel rate overrides link rate
    tx.data_rate_bps = 2e6;
    p.txdel(td, sc);
    REQUIRE(td.tx_delay == SimTime::from_ms(4));
    // distance based delay
    la.distance_based = true;
    la.propagation_speed_mps = 2e8;
    td.tx_pos = {0, 0, 0};
    td.rx_pos = {0, 2000, 0};
    p.propdel(td, sc);
    REQUIRE(td.prop_delay == SimTime::from_us(10));
}

TEST_CASE("bus coll stage: overlap collides, back-to-back does not", "[pipeline]") {
    auto p = default_bus_pipeline();
    TransmissionData prev, arriv;
    prev.end_rx = SimTime::from_ms(5);
    StageContext sc{SimTime::from_ms(3), nullptr, nullptr, nullptr};
    p.coll(prev, arriv, sc);
    REQUIRE(prev.num_colls == 1);
    REQUIRE(arriv.num_colls == 1);
    TransmissionData prev2, arriv2;
    prev2.end_rx = SimTime::from_ms(5);
    StageContext sc2{SimTime::from_ms(5), nullptr, nullptr, nullptr};
    p.coll(prev2, arriv2, sc2);
    REQUIRE(prev2.num_colls == 0);
    REQUIRE(arriv2.num_colls == 0);
    RxChannelAttrs rx;
    arriv.rx_attrs = &rx;
    p.ecc(arriv, sc);
    REQUIRE_FALSE(arriv.accept);
    arriv2.rx_attrs = &rx;
    arriv2.size_bits = 10;
    p.ecc(arriv2, sc2);
    REQUIRE(arriv2.accept);
}

TEST_CASE("radio chanmatch classifies by band, rate, code and modulation", "[pipeline]") {
    auto p = default_radio_pipeline();
    TxChannelAttrs tx;
    tx.data_rate_bps = 1e6;
    tx.bandwidth_hz = 20e6;
    tx.min_frequency_hz = 2.4e9;
    tx.modulation = "bpsk";
    RxChannelAttrs rx = {};
    rx.data_rate_bps = 1e6;
    rx.bandwidth_hz = 20e6;
    rx.min_frequency_hz = 2.4e9;
    rx.modulation = "bpsk";
    TransmissionData td;
    td.tx_attrs = &tx;
    td.rx_attrs = &rx;
    StageContext sc{SimTime{}, nullptr, nullptr, nullptr};
    p.chanmatch(td, sc);
    REQUIRE(td.match == MatchStatus::Valid);
    rx.data_rate_bps = 2e6;
    p.chanmatch(td, sc);
    REQUIRE(td.match == MatchStatus::Noise);
    rx.data_rate_bps = 1e6;
    rx.modulation = "qpsk";
    p.chanmatch(td, sc);
    REQUIRE(td.match == MatchStatus::Noise);
    rx.modulation = "bpsk";
    rx.min_frequency_hz = 2.5e9;
    p.chanmatch(td, sc);
    REQUIRE(td.match == MatchStatus::Ignore);
    rx.min_frequency_hz = 2.41e9;  // half overlap -> still a match, power scaled by overlap
    p.chanmatch(td, sc);
    REQUIRE(td.match == MatchStatus::Valid);
    tx.power_w = 1.0;
    td.distance_m = 0.0;
    p.power(td, sc);
    REQUIRE_THAT(td.rcvd_power_w, WithinRel(0.5, 1e-12));
}

TEST_CASE("standard modulation curves match committed reference values", "[pipeline]") {
    // The seven textbook curves are generated from libm (erfc/exp/pow) at start-up, so their
    // sampled points are not guaranteed bit-identical across libm implementations (documented in
    // sim/docs/netmodel.md §8). These reference values, computed with glibc and committed here,
    // pin the formulas: a changed formula or a grossly different libm fails this test instead of
    // silently shifting every radio BER.
    auto t = ModulationTable::standard();
    struct Ref {
        const char* name;
        double snr_db;
        double ber;
    };
    // 0.5 erfc(sqrt(g)) for bpsk/qpsk/msk, 0.5 exp(-g) for dpsk, 0.5 exp(-g/2) for fsk,
    // 0.75 Q(sqrt(4g/5)) for qam16, (7/12) Q(sqrt(6g/21)) for qam64; g = 10^(snr_db/10).
    constexpr Ref refs[] = {
        {"bpsk", 0.0, 0.078649603525142567},      {"bpsk", 4.0, 0.012500818040737554},
        {"bpsk", 10.0, 3.872108215522037e-06},    {"qpsk", 10.0, 3.872108215522037e-06},
        {"msk", 6.0, 0.0023882907809328071},      {"dpsk", 10.0, 2.2699964881242427e-05},
        {"fsk", 10.0, 0.0033689734995427335},     {"qam16", 10.0, 0.0017541506178927247},
        {"qam64", 10.0, 0.026532609826146018},
    };
    for (const auto& r : refs) {
        const auto* c = t.find(r.name);
        REQUIRE(c != nullptr);
        // The grid holds every 0.5 dB, so the reference SNRs are exact grid points.
        REQUIRE_THAT(c->ber(r.snr_db), WithinRel(r.ber, 1e-12));
    }
}
