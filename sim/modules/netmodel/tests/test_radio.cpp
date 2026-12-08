#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <numbers>

#include "helpers.hpp"

using namespace nmtest;
using Catch::Approx;

namespace {
TransmitterConfig radio_tx(double rate = 1e6, double power_w = 1.0, double fmin_mhz = 2400.0, double bw_khz = 1000.0) {
    TransmitterConfig t;
    t.medium = Medium::Radio;
    t.channels[0].data_rate_bps = rate;
    t.channels[0].power_w = power_w;
    t.channels[0].min_frequency_mhz = fmin_mhz;
    t.channels[0].bandwidth_khz = bw_khz;
    return t;
}
ReceiverConfig radio_rx(double rate = 1e6, double fmin_mhz = 2400.0, double bw_khz = 1000.0) {
    ReceiverConfig r;
    r.medium = Medium::Radio;
    r.channels[0].data_rate_bps = rate;
    r.channels[0].min_frequency_mhz = fmin_mhz;
    r.channels[0].bandwidth_khz = bw_khz;
    return r;
}
double friis(double p_w, double fmin_hz, double bw_hz, double d) {
    const double lambda = 3.0e8 / (fmin_hz + bw_hz / 2.0);
    return p_w * lambda * lambda / (16.0 * std::numbers::pi * std::numbers::pi * d * d);
}
}  // namespace

TEST_CASE("radio two-node link budget matches the Friis equation; reception timing from distances") {
    std::vector<Received> got;
    Network net;
    auto a = net.add_node("a", {0, 0, 0});
    auto b = net.add_node("b", {1000, 0, 0});
    auto src = net.add_processor(a, "src", source({Send{SimTime{}, 1000}}));
    auto atx = net.add_transmitter(a, "tx", radio_tx());
    auto brx = net.add_receiver(b, "rx", radio_rx());
    auto snk = net.add_processor(b, "sink", sink(got));
    REQUIRE(net.add_stream(a, src, 0, atx, 0));
    REQUIRE(net.add_stream(b, brx, 0, snk, 0));
    net.stats().enable_all();
    REQUIRE(net.start({}));
    REQUIRE(net.run_until(SimTime::from_ms(10)));
    REQUIRE_FALSE(net.first_error());
    REQUIRE(got.size() == 1);
    // 1000 m / 3e8 = 3.3333 us -> 3'333'333 ps (rounded); end distance equal
    CHECK(got[0].time == ms(1) + ps(3'333'333));
    const std::string owner = Network::channel_owner("b", "rx", 0);
    const auto& pw = net.stats().samples(owner, "received power (W)");
    REQUIRE(pw.size() == 2);
    CHECK(pw[0].time == ps(3'333'333));
    CHECK(pw[0].value == Approx(friis(1.0, 2.4e9, 1e6, 1000.0)).epsilon(1e-12));
    CHECK(pw[1].value == 0.0);
    const auto& snr = net.stats().samples(owner, "signal/noise ratio (dB)");
    REQUIRE(snr.size() == 1);
    const double noise = 290.0 * 1e6 * 1.379e-23 + 1e6 * 1e-26;
    CHECK(snr[0].value == Approx(10.0 * std::log10(pw[0].value / noise)).epsilon(1e-9));
    CHECK(net.stats().samples(owner, "packet loss ratio").back().value == 0.0);
    CHECK(net.stats().samples(owner, "bit error rate").back().value == 0.0);
    CHECK(net.stats().current(owner, "utilization") == Approx(100.0 * 1e-3 / (1e-3 + 3.333333e-6)).epsilon(1e-6));
}

TEST_CASE("radio: distance and SNR drive BER; a far receiver rejects the packet, processing gain helps") {
    auto run = [](double dist, std::optional<double> pg, double ecc) {
        std::vector<Received> got;
        Network net;
        auto a = net.add_node("a", {0, 0, 0});
        auto b = net.add_node("b", {dist, 0, 0});
        auto src = net.add_processor(a, "src", source({Send{SimTime{}, 1000}}));
        auto atx = net.add_transmitter(a, "tx", radio_tx(1e6, 1.0));
        auto rx = radio_rx();
        rx.channels[0].processing_gain_db = pg;
        rx.ecc_threshold = ecc;
        auto brx = net.add_receiver(b, "rx", rx);
        auto snk = net.add_processor(b, "sink", sink(got));
        REQUIRE(net.add_stream(a, src, 0, atx, 0));
        REQUIRE(net.add_stream(b, brx, 0, snk, 0));
        net.stats().enable_all();
        REQUIRE(net.start({}));
        REQUIRE(net.run_until(SimTime::from_ms(10)));
        return std::make_pair(got.size(), net.stats().current(Network::channel_owner("b", "rx", 0), "bit error rate"));
    };
    auto [near_ok, near_ber] = run(100.0, std::nullopt, 0.0);  // ~64 dB SNR
    CHECK(near_ok == 1);
    CHECK(near_ber == 0.0);
    auto [far_ok, far_ber] = run(200'000.0, std::nullopt, 0.0);  // ~ -2 dB SNR: BER ~0.13
    CHECK(far_ok == 0);
    CHECK(far_ber > 0.0);  // the default error stage stops counting once the threshold is exceeded
    auto [far_pg_ok, far_pg_ber] = run(200'000.0, 40.0, 0.0);  // 40 dB processing gain -> ~38 dB
    CHECK(far_pg_ok == 1);
    CHECK(far_pg_ber == 0.0);
    auto [far_lenient_ok, far_lenient_ber] = run(200'000.0, std::nullopt, 0.5);
    CHECK(far_lenient_ok == 1);
    CHECK(far_lenient_ber == Approx(0.133).margin(0.05));
}

TEST_CASE("radio chanmatch at the network level: disjoint bands are ignored, mismatched rates are noise") {
    auto run = [](double rx_fmin, double rx_rate) {
        std::vector<Received> got;
        Network net;
        auto a = net.add_node("a", {0, 0, 0});
        auto b = net.add_node("b", {100, 0, 0});
        auto src = net.add_processor(a, "src", source({Send{SimTime{}, 1000}}));
        auto atx = net.add_transmitter(a, "tx", radio_tx());
        auto brx = net.add_receiver(b, "rx", radio_rx(rx_rate, rx_fmin));
        auto snk = net.add_processor(b, "sink", sink(got));
        REQUIRE(net.add_stream(a, src, 0, atx, 0));
        REQUIRE(net.add_stream(b, brx, 0, snk, 0));
        net.stats().enable_all();
        REQUIRE(net.start({}));
        REQUIRE(net.run_until(SimTime::from_ms(10)));
        const std::string owner = Network::channel_owner("b", "rx", 0);
        return std::make_tuple(got.size(), net.stats().samples(owner, "received power (W)").size(),
                               net.stats().samples(owner, "busy").size());
    };
    auto [ok1, pw1, busy1] = run(2400.0, 1e6);
    CHECK(ok1 == 1);
    CHECK(pw1 == 2);
    auto [ok2, pw2, busy2] = run(2500.0, 1e6);  // disjoint: ignored entirely
    CHECK(ok2 == 0);
    CHECK(pw2 == 0);
    CHECK(busy2 == 0);
    auto [ok3, pw3, busy3] = run(2400.0, 2e6);  // noise: occupies the channel, no delivery
    CHECK(ok3 == 0);
    CHECK(pw3 == 2);
    CHECK(busy3 == 2);
}

TEST_CASE("radio interference: a second valid packet becomes noise, lowers the SNR and is counted as a collision") {
    std::vector<Received> got;
    Network net;
    auto a = net.add_node("a", {0, 0, 0});
    auto c = net.add_node("c", {100, 100, 0});  // also 100 m from b: equal received power
    auto b = net.add_node("b", {100, 0, 0});
    auto src_a = net.add_processor(a, "src", source({Send{SimTime{}, 1000}}));
    auto src_c = net.add_processor(c, "src", source({Send{us(300), 100}}));  // 100 us burst inside a's packet
    auto atx = net.add_transmitter(a, "tx", radio_tx(1e6, 1.0));
    auto ctx = net.add_transmitter(c, "tx", radio_tx(1e6, 1.0));
    auto brx = net.add_receiver(b, "rx", radio_rx());
    auto snk = net.add_processor(b, "sink", sink(got));
    REQUIRE(net.add_stream(a, src_a, 0, atx, 0));
    REQUIRE(net.add_stream(c, src_c, 0, ctx, 0));
    REQUIRE(net.add_stream(b, brx, 0, snk, 0));
    net.stats().enable_all();
    REQUIRE(net.start(run_opts(3, 3)));  // radio nodes are co-located in one partition
    REQUIRE(net.run_until(SimTime::from_ms(10)));
    REQUIRE_FALSE(net.first_error());
    CHECK(net.assignment()[a] == net.assignment()[b]);
    CHECK(net.assignment()[c] == net.assignment()[b]);
    const std::string owner = Network::channel_owner("b", "rx", 0);
    const auto& snr = net.stats().samples(owner, "signal/noise ratio (dB)");
    REQUIRE(snr.size() == 3);  // start, interferer arrives (new segment), interferer leaves (new segment)
    CHECK(snr[0].value > 60.0);
    CHECK(snr[1].value == Approx(0.0).margin(1e-4));  // equal-power interferer: S/(S+N) ~ 0 dB
    CHECK(snr[2].value == Approx(snr[0].value).margin(1e-6));
    CHECK(snr[1].time == us(300) + ps(333'333));
    CHECK(snr[2].time == us(400) + ps(333'333));
    const auto& coll = net.stats().samples(owner, "collision status");
    REQUIRE(coll.size() == 2);
    CHECK(coll[0].value == 1.0);
    CHECK(coll[0].time == us(300) + ps(333'333));
    CHECK(coll[1].value == 0.0);
    CHECK(coll[1].time == us(400) + ps(333'333));
    const auto& ber = net.stats().samples(owner, "bit error rate");
    REQUIRE(ber.size() == 3);  // three segments of the valid packet
    CHECK(ber[0].value == 0.0);
    CHECK(ber[1].value > 0.0);  // 100 bits at BER 0.0786
    CHECK(got.empty());  // the first packet is rejected (threshold 0); the second was noise
    const auto& loss = net.stats().samples(owner, "packet loss ratio");
    REQUIRE(loss.size() == 1);  // only the valid packet is judged
    CHECK(loss[0].value == 1.0);
}

TEST_CASE("radio mobility: start and end propagation delays follow the trajectory") {
    std::vector<Received> got;
    Network net;
    auto a = net.add_node("a", {0, 0, 0});
    auto b = net.add_node("b", {300, 0, 0});
    // b moves away at 300 m/s: at the end of the 1 ms transmission it is 0.3 m farther
    REQUIRE(net.add_processor(a, "src", source({Send{SimTime{}, 1000}})) == 0);
    auto atx = net.add_transmitter(a, "tx", radio_tx());
    auto brx = net.add_receiver(b, "rx", radio_rx());
    auto snk = net.add_processor(b, "sink", sink(got));
    net.set_trajectory(b, *Trajectory::make({{SimTime{}, {300, 0, 0}}, {SimTime::from_seconds(1.0), {600, 0, 0}}}));
    REQUIRE(net.add_stream(a, 0, 0, atx, 0));
    REQUIRE(net.add_stream(b, brx, 0, snk, 0));
    net.stats().enable_all();
    REQUIRE(net.start({}));
    REQUIRE(net.run_until(SimTime::from_ms(10)));
    REQUIRE(got.size() == 1);
    CHECK(got[0].time == ms(1) + ps(1'001'000));  // 300.3 m / 3e8
    const auto& busy = net.stats().samples(Network::channel_owner("b", "rx", 0), "busy");
    REQUIRE(busy.size() == 2);
    CHECK(busy[0].time == us(1));  // 300 m / 3e8
    CHECK(net.position(b, SimTime::from_ms(1)).x == Approx(300.3));
}

TEST_CASE("radio with a minimum-distance promise may cross partitions") {
    std::vector<Received> got;
    Network net;
    auto a = net.add_node("a", {0, 0, 0});
    auto b = net.add_node("b", {3000, 0, 0});
    auto src = net.add_processor(a, "src", source({Send{SimTime{}, 1000}, Send{ms(2), 1000}}));
    auto atx = net.add_transmitter(a, "tx", radio_tx());
    auto brx = net.add_receiver(b, "rx", radio_rx());
    auto snk = net.add_processor(b, "sink", sink(got));
    REQUIRE(net.add_stream(a, src, 0, atx, 0));
    REQUIRE(net.add_stream(b, brx, 0, snk, 0));
    net.set_radio_min_distance(3000.0);
    REQUIRE(net.zero_lookahead_pairs().empty());
    REQUIRE(net.start(run_opts(2, 2)));
    CHECK(net.assignment()[a] != net.assignment()[b]);
    REQUIRE(net.run_until(SimTime::from_ms(10)));
    REQUIRE_FALSE(net.first_error());
    REQUIRE(got.size() == 2);
    CHECK(got[0].time == ms(1) + us(10));
}

TEST_CASE("custom pipeline stages and NONE stages are honoured") {
    std::vector<Received> got;
    Network net;
    auto a = net.add_node("a", {0, 0, 0});
    auto b = net.add_node("b", {100, 0, 0});
    auto src = net.add_processor(a, "src", source({Send{SimTime{}, 1000}}));
    auto tx = radio_tx();
    tx.radio.propdel = [](RadioRecord& r) {
        r.start_propdel = SimTime::from_us(50);
        r.end_propdel = SimTime::from_us(50);
    };
    tx.radio.tagain = nullptr;  // NONE
    auto rx = radio_rx();
    rx.radio.bkgnoise = nullptr;  // NONE: no noise -> 1000 dB SNR
    rx.radio.ragain = [](RadioRecord& r) { r.rx_gain_db = 10.0; };
    auto atx = net.add_transmitter(a, "tx", tx);
    auto brx = net.add_receiver(b, "rx", rx);
    auto snk = net.add_processor(b, "sink", sink(got));
    REQUIRE(net.add_stream(a, src, 0, atx, 0));
    REQUIRE(net.add_stream(b, brx, 0, snk, 0));
    net.stats().enable_all();
    REQUIRE(net.start({}));
    REQUIRE(net.run_until(SimTime::from_ms(10)));
    REQUIRE(got.size() == 1);
    CHECK(got[0].time == ms(1) + us(50));
    const std::string owner = Network::channel_owner("b", "rx", 0);
    CHECK(net.stats().samples(owner, "signal/noise ratio (dB)")[0].value == 1000.0);
    CHECK(net.stats().samples(owner, "received power (W)")[0].value == Approx(10.0 * friis(1.0, 2.4e9, 1e6, 100.0)).epsilon(1e-12));
}
