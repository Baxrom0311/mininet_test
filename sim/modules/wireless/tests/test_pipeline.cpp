// Stage-by-stage unit tests of the radio pipeline, every expected value computed by hand (or by
// an independent calculator) from the formula in the stage's contract, never from our own code.
#include <algorithm>
#include <cmath>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "netlab/wireless/pipeline.hpp"

using Catch::Approx;
using namespace netlab;
using namespace netlab::wireless;

namespace {

// 802.11b channel 1: 2401 MHz + 22 MHz bandwidth, so the band centre is 2412 MHz.
constexpr double kF = 2'412'000'000.0;
constexpr double kBw = 22'000'000.0;
constexpr double kMinFreq = 2'401'000'000.0;

TxChannelAttrs tx_attrs(double power_w = 0.005, double rate = 1'000'000.0) {
    TxChannelAttrs a;
    a.data_rate_bps = rate;
    a.bandwidth_hz = kBw;
    a.min_frequency_hz = kMinFreq;
    a.power_w = power_w;
    a.modulation = "dpsk";
    return a;
}

RxChannelAttrs rx_attrs(double rate = 1'000'000.0, double nf = 1.0) {
    RxChannelAttrs a;
    a.data_rate_bps = rate;
    a.bandwidth_hz = kBw;
    a.min_frequency_hz = kMinFreq;
    a.modulation = "dpsk";
    a.noise_figure = nf;
    a.ecc_threshold = 0.0;
    return a;
}

TransmissionData pair_at(double distance_m, const TxChannelAttrs& t, const RxChannelAttrs& r) {
    TransmissionData td;
    td.kind = netmodel::LinkKind::Radio;
    td.tx = ChannelRef{0, 1, 0};
    td.rx = ChannelRef{2, 3, 0};
    td.tx_attrs = &t;
    td.rx_attrs = &r;
    td.tx_pos = Position{0, 0, 0};
    td.rx_pos = Position{distance_m, 0, 0};
    td.tx_pos_end = td.tx_pos;
    td.rx_pos_end = td.rx_pos;
    td.size_bits = 1024;
    return td;
}

}  // namespace

TEST_CASE("the stage set is the reference's, in its order", "[wireless][pipeline]") {
    // MEASURED (facts 1 and 2): the transmitter module lists rxgroup, txdel, closure, chanmatch,
    // tagain, propdel and the receiver module ragain, power, bkgnoise, inoise, snr, ber, error,
    // ecc, in that order. The order is the identity of the pipeline, so it is asserted.
    const StageId order[] = {StageId::RxGroup, StageId::TxDel,  StageId::Closure, StageId::ChanMatch,
                             StageId::TaGain,  StageId::PropDel, StageId::RaGain, StageId::Power,
                             StageId::BkgNoise, StageId::INoise, StageId::Snr,    StageId::Ber,
                             StageId::Error,   StageId::Ecc};
    const char* names[] = {"rxgroup", "txdel",    "closure", "chanmatch", "tagain", "propdel", "ragain",
                           "power",   "bkgnoise", "inoise",  "snr",       "ber",    "error",   "ecc"};
    for (std::size_t i = 0; i < kStageCount; ++i) {
        CHECK(stage_order(order[i]) == i);
        CHECK(stage_name(order[i]) == names[i]);
        CHECK(stage_from_name(names[i]).value() == order[i]);
    }
    // Six transmitter-side stages, eight receiver-side.
    int tx_side = 0;
    for (const StageId s : order) tx_side += stage_is_transmitter_side(s) ? 1 : 0;
    CHECK(tx_side == 6);
    CHECK(stage_from_name("nonsense").has_value() == false);
}

TEST_CASE("every stage is present and independently replaceable", "[wireless][pipeline]") {
    RadioPipeline p = RadioPipeline::standard();
    CHECK(p.complete());
    // Replacing one stage leaves the other twelve alone: the hand-off is by name.
    bool called = false;
    auto st = p.replace("power", [&called](TransmissionData& td, const StageContext&) {
        called = true;
        td.rcvd_power_w = 1.0;
    });
    REQUIRE(st.has_value());
    CHECK(p.complete());
    auto t = tx_attrs();
    auto r = rx_attrs();
    TransmissionData td = pair_at(100.0, t, r);
    StageContext c;
    auto mods = stages::standard_modulations();
    c.modulations = &mods;
    p.run_rx_prologue(td, c);
    CHECK(called);
    CHECK(td.rcvd_power_w == 1.0);

    // rxgroup has its own signature and is refused by name; an unknown name and an empty stage
    // are refused too.
    CHECK_FALSE(p.replace("rxgroup", stages::power()).has_value());
    CHECK_FALSE(p.replace("no_such_stage", stages::power()).has_value());
    CHECK_FALSE(p.replace(StageId::Power, Stage{}).has_value());
    RadioPipeline empty;
    CHECK_FALSE(empty.complete());
}

TEST_CASE("txdel is size over the transmitter rate, in exact picoseconds", "[wireless][pipeline]") {
    RadioPipeline p = RadioPipeline::standard();
    auto t = tx_attrs(0.005, 1'000'000.0);
    auto r = rx_attrs();
    TransmissionData td = pair_at(10.0, t, r);
    td.size_bits = 1024;
    StageContext c;
    p.run_txdel(td, c);
    // 1024 bits at 1 Mbit/s = 1024 us exactly.
    CHECK(td.tx_delay.ps() == 1'024'000'000);

    auto t11 = tx_attrs(0.005, 11'000'000.0);
    TransmissionData td2 = pair_at(10.0, t11, r);
    td2.size_bits = 3360;
    p.run_txdel(td2, c);
    // 3360 bits at 11 Mbit/s = 305.454545... us; round half up to the picosecond.
    CHECK(td2.tx_delay.ps() == 305'454'545'455 / 1000);
}

TEST_CASE("free-space pathloss and Friis power at known distances", "[wireless][pipeline]") {
    // Independently computed: FSPL = 20 log10(4 pi d / lambda), lambda = c / 2.412 GHz.
    CHECK(stages::free_space_pathloss_db(1.0, kF) == Approx(40.09532929124565).epsilon(1e-12));
    CHECK(stages::free_space_pathloss_db(10.0, kF) == Approx(60.09532929124565).epsilon(1e-12));
    CHECK(stages::free_space_pathloss_db(100.0, kF) == Approx(80.09532929124563).epsilon(1e-12));
    CHECK(stages::free_space_pathloss_db(1000.0, kF) == Approx(100.09532929124563).epsilon(1e-12));
    // Doubling the distance costs exactly 6.0206 dB.
    CHECK(stages::free_space_pathloss_db(200.0, kF) - stages::free_space_pathloss_db(100.0, kF) ==
          Approx(6.020599913279624).epsilon(1e-12));
    // Zero distance has no near field in the Friis model.
    CHECK(stages::free_space_pathloss_db(0.0, kF) == 0.0);
    CHECK(stages::band_centre_hz(kMinFreq, kBw) == kF);

    RadioPipeline p = RadioPipeline::standard();
    auto t = tx_attrs(0.005);
    auto r = rx_attrs();
    StageContext c;
    auto mods = stages::standard_modulations();
    c.modulations = &mods;

    struct Row {
        double d, power;
    };
    // P_rx = 0.005 * (lambda / (4 pi d))^2, computed independently.
    const Row rows[] = {{10.0, 4.891443880259642e-09},
                        {100.0, 4.891443880259643e-11},
                        {300.0, 5.434937644732937e-12}};
    for (const Row& row : rows) {
        TransmissionData td = pair_at(row.d, t, r);
        p.run_tx_side(td, c);
        REQUIRE(td.closure);
        REQUIRE(td.match == MatchStatus::Valid);
        CHECK(td.distance_m == Approx(row.d).epsilon(1e-15));
        p.run_rx_prologue(td, c);
        CHECK(td.rcvd_power_w == Approx(row.power).epsilon(1e-12));
    }
}

TEST_CASE("background noise and SNR match the formula", "[wireless][pipeline]") {
    // k_B T0 B + 1e-26 B with k_B = 1.379e-23, T0 = 290 K, B = 22 MHz.
    const double expected_noise = 1.379e-23 * 290.0 * 22.0e6 + 1.0e-26 * 22.0e6;
    CHECK(expected_noise == Approx(8.798042e-14).epsilon(1e-9));

    RadioPipeline p = RadioPipeline::standard();
    auto t = tx_attrs(0.005);
    auto r = rx_attrs();
    StageContext c;
    auto mods = stages::standard_modulations();
    c.modulations = &mods;
    struct Row {
        double d, snr;
    };
    const Row rows[] = {{10.0, 47.45051044335249}, {100.0, 27.450510443352492}, {300.0, 17.908085348959247}};
    for (const Row& row : rows) {
        TransmissionData td = pair_at(row.d, t, r);
        p.run_tx_side(td, c);
        p.run_rx_prologue(td, c);
        CHECK(td.bkg_noise_w == Approx(expected_noise).epsilon(1e-12));
        td.segment_bits = 0;  // no error draw wanted here
        p.run_segment(td, c);
        CHECK(td.snr_db == Approx(row.snr).epsilon(1e-12));
    }
    // A noise figure of 10 raises the floor by very nearly 10 dB (the 1e-26 ambient term is not
    // scaled by it, which is why it is not exactly 10).
    auto r10 = rx_attrs(1'000'000.0, 10.0);
    TransmissionData td = pair_at(100.0, t, r10);
    p.run_tx_side(td, c);
    p.run_rx_prologue(td, c);
    const double floor10 = 10.0 * 1.379e-23 * 290.0 * 22.0e6 + 1.0e-26 * 22.0e6;
    CHECK(td.bkg_noise_w == Approx(floor10).epsilon(1e-12));
    td.segment_bits = 0;
    p.run_segment(td, c);
    CHECK(td.snr_db == Approx(27.450510443352492 - 9.99997).epsilon(1e-5));
}

TEST_CASE("interference pulls the segment SNR down by the expected amount", "[wireless][pipeline]") {
    RadioPipeline p = RadioPipeline::standard();
    auto t = tx_attrs(0.005);
    auto r = rx_attrs();
    StageContext c;
    auto mods = stages::standard_modulations();
    c.modulations = &mods;
    TransmissionData td = pair_at(100.0, t, r);
    p.run_tx_side(td, c);
    p.run_rx_prologue(td, c);
    td.segment_bits = 0;
    p.run_segment(td, c);
    const double clean = td.snr_db;
    // An interferer of exactly the same received power: SINR = P / (N + P). With P/N = 27.45 dB
    // the result is 10 log10(P/(N+P)) = clean - 10 log10(1 + P/N), i.e. just under 0 dB.
    td.noise_accum_w = td.rcvd_power_w;
    p.run_segment(td, c);
    const double ratio = td.rcvd_power_w / td.bkg_noise_w;
    CHECK(td.snr_db == Approx(clean - 10.0 * std::log10(1.0 + ratio)).epsilon(1e-12));
    CHECK(td.snr_db < 0.0);
    CHECK(td.snr_db > -0.01);
}

TEST_CASE("ber comes from the modulation curve and error counts follow it", "[wireless][pipeline]") {
    auto mods = stages::standard_modulations();
    REQUIRE(mods.find("dpsk") != nullptr);
    // MEASURED (fact 4): the reference's WLAN station uses dpsk on both channels, so that is the
    // module's default, not the kernel's bpsk.
    CHECK(stages::kDefaultModulation == "dpsk");

    RadioPipeline p = RadioPipeline::standard();
    auto t = tx_attrs(0.005);
    auto r = rx_attrs();
    StageContext c;
    c.modulations = &mods;
    rng::Rng gen(7, 0);
    c.rng = &gen;

    // At 4 dB the DPSK curve gives a BER well above zero; over 200 000 bits the error count must
    // sit within 5 sigma of n * BER. The seed is fixed, so this either always passes or always
    // fails.
    TransmissionData td = pair_at(100.0, t, r);
    p.run_tx_side(td, c);
    p.run_rx_prologue(td, c);
    td.snr_db = 4.0;
    const auto* curve = mods.find("dpsk");
    const double ber = curve->ber(4.0);
    REQUIRE(ber > 0.0);
    REQUIRE(ber < 0.5);
    constexpr std::uint64_t kBits = 200'000;
    td.size_bits = kBits;
    td.segment_bits = kBits;
    // Only the ber -> error part of the segment chain is wanted; snr would overwrite snr_db, so
    // the two stages are called directly.
    p.stage(StageId::Ber)(td, c);
    CHECK(td.ber == Approx(ber).epsilon(1e-15));
    p.stage(StageId::Error)(td, c);
    const double mean = static_cast<double>(kBits) * ber;
    const double sigma = std::sqrt(static_cast<double>(kBits) * ber * (1.0 - ber));
    CHECK(static_cast<double>(td.num_errors) > mean - 5.0 * sigma);
    CHECK(static_cast<double>(td.num_errors) < mean + 5.0 * sigma);

    // A segment carries only its own bits: two 100 000-bit segments draw twice.
    TransmissionData td2 = pair_at(100.0, t, r);
    td2.size_bits = kBits;
    td2.snr_db = 4.0;
    td2.ber = ber;
    td2.segment_bits = 100'000;
    p.stage(StageId::Error)(td2, c);
    const std::int64_t first = td2.num_errors;
    p.stage(StageId::Error)(td2, c);
    CHECK(td2.num_errors > first);
}

TEST_CASE("ecc accepts on match, power and error ratio together", "[wireless][pipeline]") {
    auto t = tx_attrs(0.005);
    auto r = rx_attrs();
    StageContext c;
    auto mods = stages::standard_modulations();
    c.modulations = &mods;

    // No power threshold: only the match and the error ratio matter.
    Stage ecc = stages::ecc(0.0);
    TransmissionData td = pair_at(100.0, t, r);
    td.match = MatchStatus::Valid;
    td.rcvd_power_w = 1e-11;
    td.size_bits = 1000;
    td.num_errors = 0;
    ecc(td, c);
    CHECK(td.accept);
    CHECK(td.actual_ber == 0.0);

    td.num_errors = 1;
    ecc(td, c);
    CHECK_FALSE(td.accept);
    CHECK(td.actual_ber == Approx(0.001));

    // A receiver that tolerates 1 % of bit errors accepts 10 of 1000.
    RxChannelAttrs tolerant = rx_attrs();
    tolerant.ecc_threshold = 0.01;
    TransmissionData td3 = pair_at(100.0, t, tolerant);
    td3.match = MatchStatus::Valid;
    td3.rcvd_power_w = 1e-11;
    td3.size_bits = 1000;
    td3.num_errors = 10;
    ecc(td3, c);
    CHECK(td3.accept);
    td3.num_errors = 11;
    ecc(td3, c);
    CHECK_FALSE(td3.accept);

    // A reception below the reception power threshold is refused whatever its error ratio: the
    // threshold the reference reads from "Packet Reception-Power Threshold" in dBm.
    Stage strict = stages::ecc(1e-10);
    TransmissionData td4 = pair_at(100.0, t, r);
    td4.match = MatchStatus::Valid;
    td4.rcvd_power_w = 4.891443880259643e-11;  // the Friis power at 100 m, below the threshold
    td4.size_bits = 1000;
    td4.num_errors = 0;
    strict(td4, c);
    CHECK_FALSE(td4.accept);
    td4.rcvd_power_w = 1e-9;
    strict(td4, c);
    CHECK(td4.accept);

    // A Noise match is never accepted, and a failed node never is.
    TransmissionData td5 = pair_at(100.0, t, r);
    td5.match = MatchStatus::Noise;
    td5.rcvd_power_w = 1e-9;
    ecc(td5, c);
    CHECK_FALSE(td5.accept);
    td5.match = MatchStatus::Valid;
    td5.node_failed = true;
    ecc(td5, c);
    CHECK_FALSE(td5.accept);
}

TEST_CASE("closure and chanmatch stop the chain where they should", "[wireless][pipeline]") {
    StageContext c;
    auto mods = stages::standard_modulations();
    c.modulations = &mods;
    auto t = tx_attrs();
    auto r = rx_attrs();

    PipelineDefaults d;
    d.max_range_m = 150.0;
    RadioPipeline p = RadioPipeline::standard(d);
    TransmissionData in = pair_at(100.0, t, r);
    p.run_tx_side(in, c);
    CHECK(in.closure);
    CHECK(in.match == MatchStatus::Valid);
    CHECK(in.prop_delay.ps() > 0);

    TransmissionData out = pair_at(200.0, t, r);
    p.run_tx_side(out, c);
    CHECK_FALSE(out.closure);
    // Nothing after closure ran, so propdel never wrote a delay.
    CHECK(out.prop_delay.ps() == 0);

    // A receiver on a non-overlapping channel is Ignore, and the chain stops there too.
    RxChannelAttrs far_channel = rx_attrs();
    far_channel.min_frequency_hz = 2'500'000'000.0;
    RadioPipeline q = RadioPipeline::standard();
    TransmissionData other = pair_at(10.0, t, far_channel);
    q.run_tx_side(other, c);
    CHECK(other.closure);
    CHECK(other.match == MatchStatus::Ignore);
    CHECK(other.prop_delay.ps() == 0);

    // Overlapping band but a different data rate: Noise, which still propagates (it is
    // interference) but is never delivered.
    RxChannelAttrs other_rate = rx_attrs(2'000'000.0);
    TransmissionData noise = pair_at(10.0, t, other_rate);
    q.run_tx_side(noise, c);
    CHECK(noise.match == MatchStatus::Noise);
    CHECK(noise.prop_delay.ps() > 0);
}

TEST_CASE("propdel is distance over c at both ends of the transmission", "[wireless][pipeline]") {
    StageContext c;
    auto t = tx_attrs();
    auto r = rx_attrs();
    RadioPipeline p = RadioPipeline::standard();
    TransmissionData td = pair_at(300.0, t, r);
    // The receiver has moved to 600 m by the time the last bit leaves.
    td.rx_pos_end = Position{600.0, 0, 0};
    p.run_tx_side(td, c);
    CHECK(td.distance_m == Approx(300.0));
    CHECK(td.end_distance_m == Approx(600.0));
    CHECK(td.prop_delay.ps() == SimTime::from_seconds(300.0 / netmodel::kSpeedOfLight).ps());
    CHECK(td.end_prop_delay.ps() == SimTime::from_seconds(600.0 / netmodel::kSpeedOfLight).ps());
    // 300 m is 1.000692... us of flight; the pipeline must not round it to zero.
    CHECK(td.prop_delay.ps() == 1'000'692);
}

TEST_CASE("the receiver group honours distance and pathloss thresholds", "[wireless][pipeline]") {
    // MEASURED (fact 3): the reference's receiver-group configuration offers a distance
    // threshold, a pathloss threshold, "and"/"or" between them, and an include/exclude for the
    // transmitting node's own receivers whose shipped default is include.
    auto t = tx_attrs();
    auto r = rx_attrs();
    const std::vector<ChannelRef> all = {ChannelRef{0, 2, 0}, ChannelRef{1, 3, 0}, ChannelRef{2, 4, 0},
                                         ChannelRef{3, 5, 0}};
    const double dist[] = {0.0, 50.0, 500.0, 5000.0};
    RxGroupQuery q;
    q.tx = ChannelRef{0, 1, 0};
    q.tx_attrs = &t;
    q.tx_pos = Position{0, 0, 0};
    q.all_rx = all;
    q.position_of = [&](const ChannelRef& ch) { return Position{dist[ch.node], 0, 0}; };
    q.attrs_of = [&](const ChannelRef&) { return &r; };

    RxGroupCriteria crit;
    CHECK(stages::rxgroup(crit)(q).size() == 4);  // everything, same node included

    crit.include_same_node = false;
    auto g = stages::rxgroup(crit)(q);
    REQUIRE(g.size() == 3);
    CHECK(g[0] == ChannelRef{1, 3, 0});

    crit.include_same_node = true;
    crit.max_distance_m = 100.0;
    g = stages::rxgroup(crit)(q);
    REQUIRE(g.size() == 2);
    CHECK(g[0] == ChannelRef{0, 2, 0});
    CHECK(g[1] == ChannelRef{1, 3, 0});

    // The pathloss at 500 m and 2.412 GHz is 94.1 dB; a 95 dB budget keeps it, a 90 dB one does
    // not. With AND both tests must pass, with OR either.
    crit.max_distance_m = 100.0;
    crit.max_pathloss_db = 95.0;
    crit.match = GroupMatch::DistanceAndPathloss;
    CHECK(stages::rxgroup(crit)(q).size() == 2);
    crit.match = GroupMatch::DistanceOrPathloss;
    CHECK(stages::rxgroup(crit)(q).size() == 3);  // the 500 m one joins on pathloss alone
    crit.max_pathloss_db = 90.0;
    CHECK(stages::rxgroup(crit)(q).size() == 2);

    // The result is always sorted by ChannelRef, whatever order the candidates came in.
    std::vector<ChannelRef> reversed(all.rbegin(), all.rend());
    q.all_rx = reversed;
    RxGroupCriteria plain;
    const auto sorted = stages::rxgroup(plain)(q);
    CHECK(std::is_sorted(sorted.begin(), sorted.end()));
}
