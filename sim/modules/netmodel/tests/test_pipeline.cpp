#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <numbers>

#include "netlab/netmodel/geometry.hpp"
#include "netlab/netmodel/pipeline.hpp"
#include "netlab/rng/generator.hpp"

using namespace netlab;
using namespace netlab::netmodel;
using Catch::Approx;

TEST_CASE("transmission delay rounds bits/rate to picoseconds") {
    CHECK(transmission_delay(1000, 1e6).ps() == 1'000'000'000);  // 1 ms
    CHECK(transmission_delay(1, 3e9).ps() == 333);                // 0.333.. ns -> 333 ps
    CHECK(transmission_delay(0, 1e6).ps() == 0);
    CHECK(transmission_delay(10, 0.0).ps() == 0);
}

TEST_CASE("ptp stages: txdel, propdel, ecc") {
    PtpRecord r;
    r.size_bits = 1000;
    r.tx_data_rate = 1e6;
    r.link_delay = SimTime::from_us(7);
    stages::ptp_txdel(r);
    stages::ptp_propdel(r);
    CHECK(r.tx_delay == SimTime::from_ms(1));
    CHECK(r.prop_delay == SimTime::from_us(7));
    r.num_errors = 1;
    r.ecc_threshold = 0.0;
    stages::ptp_ecc(r);
    CHECK_FALSE(r.accept);
    r.ecc_threshold = 0.001;
    stages::ptp_ecc(r);
    CHECK(r.accept);
    r.node_failed = true;
    stages::ptp_ecc(r);
    CHECK_FALSE(r.accept);
    PtpRecord empty;
    empty.num_errors = 0;
    stages::ptp_ecc(empty);
    CHECK(empty.accept);
}

TEST_CASE("error sampling: degenerate cases and the binomial mean") {
    rng::Rng g(42);
    CHECK(sample_bit_errors(g, 1000, 0.0) == 0);
    CHECK(sample_bit_errors(g, 0, 0.5) == 0);
    CHECK(sample_bit_errors(g, 1000, 1.0) == 1000);
    CHECK(sample_bit_errors(g, 1000, 2.0) == 1000);
    double sum = 0;
    const int n = 5000;
    for (int i = 0; i < n; ++i) sum += static_cast<double>(sample_bit_errors(g, 1000, 0.01));
    // mean 10, sd per sample sqrt(1000*0.01*0.99)=3.15; 4 sigma of the mean = 4*3.15/sqrt(5000)
    CHECK(sum / n == Approx(10.0).margin(4 * 3.15 / std::sqrt(static_cast<double>(n))));
}

TEST_CASE("bus stages: propdel per metre, collisions and back-to-back packets, ecc rejects collisions") {
    BusRecord a, b;
    a.unit_delay_s_per_m = 5e-9;
    a.distance_m = 200.0;
    stages::bus_propdel(a);
    CHECK(a.prop_delay == SimTime::from_us(1));
    a.end_rx = SimTime::from_ms(2);
    stages::bus_coll(a, b, SimTime::from_ms(1));
    CHECK(a.num_colls == 1);
    CHECK(b.num_colls == 1);
    BusRecord c, d;
    c.end_rx = SimTime::from_ms(2);
    stages::bus_coll(c, d, SimTime::from_ms(2));  // earlier ends exactly now: no collision
    CHECK(c.num_colls == 0);
    CHECK(d.num_colls == 0);
    a.size_bits = 10;
    stages::bus_ecc(a);
    CHECK_FALSE(a.accept);
    c.size_bits = 10;
    stages::bus_ecc(c);
    CHECK(c.accept);
    stages::bus_closure(c);
    CHECK(c.closure);
}

TEST_CASE("radio chanmatch classifies valid / noise / ignore") {
    ModulationRegistry reg = ModulationRegistry::builtin();
    RadioRecord r;
    r.tx.min_frequency_hz = 2.4e9;
    r.tx.bandwidth_hz = 1e6;
    r.tx.data_rate_bps = 1e6;
    r.rx = r.tx;
    r.tx_table = r.rx_table = reg.find("bpsk");
    stages::radio_chanmatch(r);
    CHECK(r.match == MatchStatus::Valid);
    r.rx.data_rate_bps = 2e6;
    stages::radio_chanmatch(r);
    CHECK(r.match == MatchStatus::Noise);
    r.rx = r.tx;
    r.rx.min_frequency_hz = 2.4e9 + 0.5e6;  // overlapping but shifted band
    stages::radio_chanmatch(r);
    CHECK(r.match == MatchStatus::Noise);
    r.rx.min_frequency_hz = 2.5e9;  // disjoint
    stages::radio_chanmatch(r);
    CHECK(r.match == MatchStatus::Ignore);
    r.rx = r.tx;
    r.rx_table = reg.find("qpsk");
    stages::radio_chanmatch(r);
    CHECK(r.match == MatchStatus::Noise);
    r.rx_table = r.tx_table;
    r.rx.spreading_code = 7.0;
    stages::radio_chanmatch(r);
    CHECK(r.match == MatchStatus::Noise);
}

TEST_CASE("radio power is Friis free space with band overlap and gains; lock turns a second valid packet into noise") {
    RadioRecord r;
    r.tx.min_frequency_hz = 2.4e9;
    r.tx.bandwidth_hz = 1e6;
    r.tx.power_w = 1.0;
    r.rx = r.tx;
    r.start_dist = 1000.0;
    RadioRxState st;
    stages::radio_power(r, st);
    const double lambda = 3.0e8 / (2.4e9 + 0.5e6);
    const double expected = 1.0 * lambda * lambda / (16.0 * std::numbers::pi * std::numbers::pi * 1000.0 * 1000.0);
    CHECK(r.rcvd_power_w == Approx(expected).epsilon(1e-12));
    CHECK(st.signal_lock);
    CHECK(r.match == MatchStatus::Valid);
    RadioRecord r2 = r;
    stages::radio_power(r2, st);
    CHECK(r2.match == MatchStatus::Noise);  // channel already locked
    // half-overlapping receiver band gets half the power
    RadioRecord r3 = r;
    r3.rx.min_frequency_hz = 2.4e9 + 0.5e6;
    RadioRxState st3;
    stages::radio_power(r3, st3);
    CHECK(r3.rcvd_power_w == Approx(expected / 2.0).epsilon(1e-12));
    // gains in dB
    RadioRecord r4 = r;
    r4.tx_gain_db = 3.0;
    r4.rx_gain_db = -3.0;
    RadioRxState st4;
    stages::radio_power(r4, st4);
    CHECK(r4.rcvd_power_w == Approx(expected).epsilon(1e-12));
    // zero distance: path loss 1
    RadioRecord r5 = r;
    r5.start_dist = 0.0;
    RadioRxState st5;
    stages::radio_power(r5, st5);
    CHECK(r5.rcvd_power_w == Approx(1.0));
    // failed node: valid -> noise, no lock
    RadioRecord r6 = r;
    r6.node_failed = true;
    RadioRxState st6;
    stages::radio_power(r6, st6);
    CHECK(r6.match == MatchStatus::Noise);
    CHECK_FALSE(st6.signal_lock);
    stages::radio_ecc(r, st);
    CHECK_FALSE(st.signal_lock);
}

TEST_CASE("radio bkgnoise, snr and inoise") {
    RadioRecord r;
    r.rx.noise_figure = 1.0;
    r.rx.bandwidth_hz = 1e6;
    stages::radio_bkgnoise(r);
    CHECK(r.bkgnoise_w == Approx(290.0 * 1e6 * 1.379e-23 + 1e6 * 1e-26).epsilon(1e-12));
    r.rx.noise_figure = 3.0;
    stages::radio_bkgnoise(r);
    CHECK(r.bkgnoise_w == Approx((2 * 290.0 + 290.0) * 1e6 * 1.379e-23 + 1e6 * 1e-26).epsilon(1e-12));
    r.rcvd_power_w = 1e-9;
    r.noise_accum_w = 0.0;
    stages::radio_snr(r, SimTime::from_us(5));
    CHECK(r.snr_db == Approx(10.0 * std::log10(1e-9 / r.bkgnoise_w)));
    CHECK(r.snr_calc_time == SimTime::from_us(5));
    RadioRecord a, b;
    a.match = MatchStatus::Valid;
    b.match = MatchStatus::Noise;
    a.rcvd_power_w = 1e-9;
    b.rcvd_power_w = 2e-9;
    a.end_rx = SimTime::from_ms(5);
    stages::radio_inoise(a, b, SimTime::from_ms(1));
    CHECK(a.num_colls == 1);
    CHECK(b.num_colls == 1);
    CHECK(a.noise_accum_w == Approx(2e-9));
    CHECK(b.noise_accum_w == 0.0);  // noise packets accumulate nothing
    stages::radio_inoise(a, b, SimTime::from_ms(5));  // ends exactly now: nothing
    CHECK(a.num_colls == 1);
}

TEST_CASE("modulation tables: clamping, interpolation, monotone built-ins") {
    ModulationTable t;
    t.name = "x";
    t.ebno_min_db = 0.0;
    t.spacing_db = 1.0;
    t.ber = {0.4, 0.2, 0.1};
    CHECK(t.lookup(-5.0) == Approx(0.4));
    CHECK(t.lookup(10.0) == Approx(0.1));
    CHECK(t.lookup(0.5) == Approx(0.3));
    CHECK(t.lookup(1.5) == Approx(0.15));
    CHECK(t.lookup(2.0) == Approx(0.1));
    ModulationRegistry reg = ModulationRegistry::builtin();
    for (const auto& name : {"bpsk", "qpsk", "dpsk", "fsk2", "fsk2_ncoh", "msk", "psk8", "qam16", "qam64"}) {
        const ModulationTable* m = reg.find(name);
        REQUIRE(m != nullptr);
        REQUIRE(m->ber.size() == 100);
        for (std::size_t i = 1; i < m->ber.size(); ++i) CHECK(m->ber[i] <= m->ber[i - 1]);
        CHECK(m->ber.front() > 0.1);
        CHECK(m->ber.back() < 1e-6);
    }
    // bpsk at 0 dB: Q(sqrt 2) = 0.0786
    CHECK(reg.find("bpsk")->lookup(0.0) == Approx(0.0786).margin(1e-4));
    CHECK(reg.find("nope") == nullptr);
}

TEST_CASE("radio ber and error stage: segment length, short-circuit, actual ber") {
    ModulationRegistry reg = ModulationRegistry::builtin();
    RadioRecord r;
    r.rx_table = reg.find("bpsk");
    r.snr_db = 0.0;
    r.processing_gain_db = 10.0;
    stages::radio_ber(r);
    CHECK(r.ber == Approx(reg.find("bpsk")->lookup(10.0)));
    r.size_bits = 1000;
    r.rx.data_rate_bps = 1e6;
    r.rx.ecc_threshold = 0.0;
    r.snr_calc_time = SimTime{};
    r.ber = 0.0;
    rng::Rng g(1);
    stages::radio_error(r, g, SimTime::from_ms(1));
    CHECK(r.num_errors == 0);
    CHECK(r.actual_ber == 0.0);
    r.ber = 0.5;
    stages::radio_error(r, g, SimTime::from_ms(1));
    CHECK(r.num_errors >= 1);  // short-circuits once the threshold is exceeded
    CHECK(r.num_errors <= 1000);
    const auto before = r.num_errors;
    stages::radio_error(r, g, SimTime::from_ms(1));  // already over threshold: untouched
    CHECK(r.num_errors == before);
    RadioRecord e;
    e.ber = 0.3;
    e.rx.data_rate_bps = 1e6;
    e.size_bits = 1000;
    stages::radio_error(e, g, SimTime{});  // empty segment: actual ber = ber
    CHECK(e.num_errors == 0);
    CHECK(e.actual_ber == Approx(0.3));
    RadioRxState st{true};
    r.num_errors = 0;
    stages::radio_ecc(r, st);
    CHECK(r.accept);
    CHECK_FALSE(st.signal_lock);
}

TEST_CASE("trajectory interpolation and clamping") {
    auto t = Trajectory::make({{SimTime::from_ms(0), {0, 0, 0}}, {SimTime::from_ms(10), {100, 0, 10}}, {SimTime::from_ms(20), {100, 50, 10}}});
    REQUIRE(t);
    CHECK(t->at(SimTime::from_ms(-5)) == Position{0, 0, 0});
    CHECK(t->at(SimTime::from_ms(5)) == Position{50, 0, 5});
    CHECK(t->at(SimTime::from_ms(10)) == Position{100, 0, 10});
    CHECK(t->at(SimTime::from_ms(15)) == Position{100, 25, 10});
    CHECK(t->at(SimTime::from_ms(99)) == Position{100, 50, 10});
    CHECK_FALSE(Trajectory::make({{SimTime::from_ms(1), {}}, {SimTime::from_ms(1), {}}}));
    CHECK(distance({0, 0, 0}, {3, 4, 12}) == Approx(13.0));
}

TEST_CASE("radio propdel uses start and end distances at 3e8 m/s") {
    RadioRecord r;
    r.start_dist = 300.0;
    r.end_dist = 600.0;
    stages::radio_propdel(r);
    CHECK(r.start_propdel == SimTime::from_us(1));
    CHECK(r.end_propdel == SimTime::from_us(2));
    r.tx_pos_start.altitude = -1.0;
    stages::radio_closure(r);
    CHECK_FALSE(r.closure);
    r.tx_pos_start.altitude = 0.0;
    stages::radio_closure(r);
    CHECK(r.closure);
}
