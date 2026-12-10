// The `eth-coax-collisions` case: its operating-point arithmetic recomputed from the declared
// parameters, the structural rules that make its capture route work, the band-sizing rule checked
// against the captured spread itself, and the claims the case makes about the contention regime
// checked on the captured reference data.
//
// Nothing here is a measurement of our simulator - that is what `netlab-validate run` does. These
// are the checks that the case cannot drift away from what sim/validation/cases/
// eth-coax-collisions.md says about it.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "../src/case_eth_coax_collisions.hpp"
#include "netlab/ethernet/builder.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/ethernet/shared.hpp"
#include "netlab/process/module.hpp"
#include "netlab/validate/reference.hpp"
#include "netlab/validate/report.hpp"
#include "netlab/validate/runner.hpp"

using namespace netlab;
using namespace netlab::validate;
using Catch::Matchers::WithinRel;

namespace {

namespace fs = std::filesystem;

fs::path shipped_reference_root() { return fs::path(NETLAB_VALIDATE_REFERENCE_DIR); }

const ValidationCase& shipped() {
    static const CaseCatalogue cat = builtin_cases();
    const ValidationCase* c = cat.find("eth-coax-collisions");
    REQUIRE(c != nullptr);
    return *c;
}

RunOptions options(const char* name) {
    RunOptions o;
    o.work_dir = fs::temp_directory_path() / ("netlab-collisions-tests-" + std::to_string(::getpid())) / name;
    std::error_code ec;
    fs::remove_all(o.work_dir, ec);
    fs::create_directories(o.work_dir, ec);
    o.reference_root = shipped_reference_root();
    return o;
}

// Sample mean and sample standard deviation of a captured statistic's per-seed numbers.
struct Spread {
    std::size_t n = 0;
    double mean = 0;
    double sd = 0;
    // The standard error of this sample's own mean. The band in the case is three standard errors
    // of the DIFFERENCE, se(difference) = sqrt(sd_ours^2 + sd_reference^2)/sqrt(n), and this test
    // holds only the captured sample - but sqrt(a^2 + b^2) >= a, so this is a true LOWER bound on
    // that quantity whatever our own spread turns out to be, which is what the check below needs.
    double se_mean() const { return n < 2 ? 0.0 : sd / std::sqrt(static_cast<double>(n)); }
};

Spread spread_of(const ReferenceEntry& e) {
    Spread s;
    s.n = e.samples.size();
    if (s.n == 0) return s;
    for (const auto& [seed, v] : e.samples) s.mean += v;
    s.mean /= static_cast<double>(s.n);
    if (s.n < 2) return s;
    double acc = 0;
    for (const auto& [seed, v] : e.samples) acc += (v - s.mean) * (v - s.mean);
    s.sd = std::sqrt(acc / static_cast<double>(s.n - 1));
    return s;
}

}  // namespace

TEST_CASE("the two operating points are the arithmetic of the declared parameters",
          "[validate][cases][collisions]") {
    const ValidationCase& c = shipped();
    const Params& p = c.model.params;

    // Recomputed here independently of coax_load_point(), from the numbers in the case.
    const double stations = p.at("stations");
    const double rate = p.at("data_rate_bps");
    const double payload = p.at("payload_bits");
    const double tap = p.at("tap_delay_s");
    const double header = static_cast<double>(ethernet::kMacHeaderSize);
    const double ifs = static_cast<double>(ethernet::kIfsSize) / rate;
    CHECK(stations == 6.0);
    CHECK(rate == 1e7);
    CHECK(payload == 8000.0);   // 1000 bytes, well above the 512-bit minimum frame: no padding
    CHECK(tap == 1.5e-7);       // 30 m of coax at 5 ns/m; five hops span 150 m, inside 10Base2's 185 m
    CHECK(header == 208.0);     // 144 bits of MAC fields plus the 64-bit preamble
    CHECK_THAT(ifs, WithinRel(9.6e-6, 1e-15));

    const double frame = payload + header;             // 8208 bits
    const double frame_time = frame / rate;            // 820.8 us
    CHECK(frame == 8208.0);
    CHECK_THAT(frame_time, WithinRel(820.8e-6, 1e-15));

    struct Expect {
        const char* key;
        double interval;
        double frame_util;
        double channel_util;
    };
    // The two declared intervals, and the utilisations they produce. Both are short exact decimals
    // so that the identical value can be passed to the reference-side generator verbatim.
    const Expect expect[2] = {
        {"interval_a_s", 0.0168, 6 * 820.8e-6 / 0.0168, 6 * 830.4e-6 / 0.0168},
        {"interval_b_s", 0.0072, 6 * 820.8e-6 / 0.0072, 6 * 830.4e-6 / 0.0072},
    };
    for (int s = 0; s < 2; ++s) {
        INFO("segment " << s);
        CHECK(p.at(expect[s].key) == expect[s].interval);
        auto lp = coax_load_point(p, s);
        REQUIRE(lp.has_value());
        CHECK(lp->interval_s == expect[s].interval);
        CHECK_THAT(lp->frame_bits, WithinRel(frame, 1e-15));
        CHECK_THAT(lp->frame_time_s, WithinRel(frame_time, 1e-15));
        CHECK_THAT(lp->ifs_s, WithinRel(ifs, 1e-15));
        CHECK_THAT(lp->offered_frame_util, WithinRel(expect[s].frame_util, 1e-15));
        CHECK_THAT(lp->offered_channel_util, WithinRel(expect[s].channel_util, 1e-15));
        CHECK_THAT(lp->offered_payload_bps, WithinRel(payload / expect[s].interval, 1e-15));
        // The floor of the delay statistic: a frame that finds the medium free, never collides and
        // travels exactly one tap spacing. Every captured delay sample must be above it.
        CHECK_THAT(lp->min_delay_s, WithinRel(frame_time + tap, 1e-15));
    }

    // What the case says about the two points, in the numbers: about 30 % and about 69 % of the
    // channel including the interframe gap, and the loaded one more than twice the light one.
    auto lo = coax_load_point(p, 0);
    auto hi = coax_load_point(p, 1);
    REQUIRE(lo.has_value());
    REQUIRE(hi.has_value());
    CHECK_THAT(lo->offered_channel_util, WithinRel(0.2965714285714286, 1e-12));
    CHECK_THAT(hi->offered_channel_util, WithinRel(0.6920000000000000, 1e-12));
    CHECK(hi->offered_channel_util > 2.0 * lo->offered_channel_util);
    // Both inside the window the runner enforces: above a tenth of the channel, below 90 % of the
    // 1-persistent CSMA/CD efficiency bound 1/(1 + 5a) for this geometry.
    const double a = tap * (stations - 1) / frame_time;
    const double capacity = 1.0 / (1.0 + 5.0 * a);
    CHECK(lo->offered_channel_util > 0.1);
    CHECK(hi->offered_channel_util < 0.9 * capacity);

    CHECK(coax_station_name(0, 2) == "a2");
    CHECK(coax_station_name(1, 5) == "b5");
    CHECK_FALSE(coax_load_point(p, 2).has_value());
    CHECK_FALSE(coax_load_point(Params{}, 0).has_value());
}

TEST_CASE("the case's shape is the one its capture route needs", "[validate][cases][collisions]") {
    const ValidationCase& c = shipped();
    REQUIRE(c.validate().has_value());
    CHECK(c.state == CaseState::Ready);
    CHECK(c.model.builder == "eth-coax-collisions");
    CHECK(builtin_runners().find(c.model.builder) != nullptr);

    // Twenty widely separated seeds, fixed before any number of either side was looked at. The
    // quantities here are random on both sides, so the seed count is what the bands are divided
    // by; 20 is the same count the M/M/1 case uses and well above the twelve this harness treats
    // as the floor for a stochastic case.
    CHECK(c.seeds.size() == 20);
    for (std::size_t i = 0; i < c.seeds.size(); ++i) CHECK(c.seeds[i] == 1 + 4000 * i);
    CHECK(c.duration_s == 30.0);
    CHECK(c.warmup_s == 5.0);
    // Two independent segments, so this is the first bus case in the catalogue that can be cut in
    // two - the medium and its taps must share a partition, but the two media share nothing.
    CHECK(c.partitions == 2);
    CHECK(c.threads == 2);

    // The reference side is captured through the probe route: every statistic here is one the
    // reference simulator registers LOCALLY, which `-record_gstats TRUE` never reaches.
    CHECK(c.opnet_scenario == "NLCOL-load2");
    CHECK(c.opnet_probe == "NLCOL-load2");
    CHECK_FALSE(c.opnet_record_gstats);

    REQUIRE(c.stats.size() == 10);
    int per_owner[2] = {0, 0};
    for (std::size_t i = 0; i < c.stats.size(); ++i) {
        const StatTarget& t = c.stats[i];
        INFO(t.key.to_string());
        const int segment = i < 5 ? 0 : 1;
        const std::string node = coax_station_name(segment, 2);
        CHECK(t.key.owner == node + ".mac");
        ++per_owner[segment];
        // MEASURED: a probe-collected local statistic is named
        // <subnet>.<node>.<module>.<group>.<statistic> when the probe names a module. A pattern
        // written without the module matches nothing, and a pattern that matches nothing is where
        // a silent zero would come from.
        CHECK(t.opnet_pattern == "..." + node + ".mac." + t.key.name);
        CHECK(t.opnet_pattern.find(".mac.Ethcoax.") != std::string::npos);
        CHECK_FALSE(t.derived);
        CHECK_FALSE(t.opnet_unreachable);
        CHECK(t.band.relative > 0.0);
        CHECK(t.band.absolute == 0.0);  // every quantity here is a magnitude, not a time offset
        CHECK_FALSE(t.comment.empty());
        // THE CAPTURE-ROUTE CONSTRAINT. These numbers come from a SUMMARY export clipped to the
        // measurement window, whose columns are a count, a sample mean and the extremes;
        // `header_value()` refuses sum-per-time, count-per-time and time-average from one, because
        // its columns describe a file and not a window. So a rate is compared as the window's sum.
        CHECK((t.key.reduction == Reduction::Sum || t.key.reduction == Reduction::Mean));
    }
    CHECK(per_owner[0] == 5);
    CHECK(per_owner[1] == 5);

    // The five statistics, in the case's own order, twice.
    const std::vector<std::string> names{"Ethcoax.Load (bits/sec)", "Ethcoax.Traffic Received (bits/sec)",
                                         "Ethcoax.Collision Count", "Ethcoax.Transmission Attempts",
                                         "Ethcoax.Delay (sec)"};
    for (std::size_t i = 0; i < names.size(); ++i) {
        CHECK(c.stats[i].key.name == names[i]);
        CHECK(c.stats[i + 5].key.name == names[i]);
    }
    // Exactly one of the five has a closed form, and the other four say in their comment that they
    // have none. That is the honest state of 1-persistent CSMA/CD with a Poisson offered process,
    // and it is pinned here so that nobody later quietly promotes a textbook approximation to a
    // reference.
    for (std::size_t i = 0; i < c.stats.size(); ++i) {
        const bool is_load = c.stats[i].key.name == "Ethcoax.Load (bits/sec)";
        INFO(c.stats[i].key.to_string());
        CHECK(is_load == (c.stats[i].comment.find("NO analytic reference") == std::string::npos));
    }
}

TEST_CASE("the runner refuses an operating point outside the contention regime",
          "[validate][cases][collisions]") {
    const RunnerRegistry runners = builtin_runners();
    const CaseRunner* r = runners.find("eth-coax-collisions");
    REQUIRE(r != nullptr);
    const RunOptions opt = options("guard");

    const auto run_with = [&](double interval_a, double interval_b) {
        ValidationCase c = shipped();
        c.duration_s = 0.5;
        c.warmup_s = 0.1;
        c.seeds = {1};
        c.model.params["interval_a_s"] = interval_a;
        c.model.params["interval_b_s"] = interval_b;
        RunRequest rq;
        rq.kase = &c;
        rq.seed = 1;
        rq.partitions = 1;
        rq.threads = 1;
        rq.out_dir = opt.work_dir / "run";
        return (*r)(rq);
    };

    // Too light: at a hundredth of the channel the collision counter is too sparse to carry a
    // comparison, and this case exists for the contention regime. (`eth-coax-bus-csmacd` is the
    // case for the other end, and its runner refuses the opposite condition.)
    auto light = run_with(0.5, 0.0072);
    REQUIRE_FALSE(light.has_value());
    CHECK(light.error().message.find("segment a offers less than 10%") != std::string::npos);

    // Too loaded: above the channel's own efficiency bound the queue is not stationary and the
    // delay statistic measures the run length instead of the model.
    auto heavy = run_with(0.0168, 0.0008);
    REQUIRE_FALSE(heavy.has_value());
    CHECK(heavy.error().message.find("segment b offers more than 90%") != std::string::npos);
}

TEST_CASE("the loaded coax model is deterministic over partitions and threads",
          "[validate][cases][collisions][determinism]") {
    // Two independent segments: the medium and its taps of ONE segment must share a partition, but
    // the two segments exchange no events, so this model really is cut in two - which is one
    // partition more than any other shared-medium case in the catalogue can offer. A reduced
    // variant, because the point is bit-identity and not the numbers.
    ValidationCase c = shipped();
    c.seeds = {1, 4001};
    c.warmup_s = 0.2;
    c.duration_s = 1.0;
    for (auto& t : c.stats) t.band = EquivalenceBand{.relative = 0.5};
    const std::vector<DeterminismConfig> configs{{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 4}, {4, 8}};
    auto r = check_determinism(c, builtin_runners(), options("det-collisions"), configs);
    INFO((r.has_value() ? r->summary() : r.error().message));
    REQUIRE(r.has_value());
    // Two partitions is the whole model: beyond that there is nothing left to cut, and the gate
    // must report what it ran rather than what it was asked for.
    CHECK(r->max_partitions == 2);
    CHECK(r->max_threads == 8);
    CHECK(r->requested == configs.size());
    CHECK(r->configurations.size() < configs.size());
}

TEST_CASE("the captured reference is paired, in the contention regime, and sized the bands",
          "[validate][cases][collisions][opnet]") {
    const ValidationCase& c = shipped();
    auto bundle = load_reference_bundle(shipped_reference_root(), c.id);
    REQUIRE(bundle.has_value());
    // The captured file is the evidence this case rests on. Four of its five quantities per
    // segment have no closed form at all, so if it is renamed, deleted or emptied the case does
    // not fall back to anything - it stops being a comparison. That is what this check is for.
    REQUIRE(bundle->opnet.has_value());
    CHECK(bundle->opnet->kind == ReferenceKind::Opnet);
    // The analytic file carries the two offered-load controls and nothing else.
    REQUIRE(bundle->analytic.has_value());
    CHECK(bundle->analytic->entries.size() == 2);

    std::map<std::string, Spread> sp;
    for (const auto& t : c.stats) {
        const std::string key = t.key.to_string();
        INFO(key);
        const ReferenceEntry* e = bundle->opnet->find(key);
        REQUIRE(e != nullptr);
        // Paired replications: one reference run per seed of ours, the same seeds in the same
        // order. Unpaired samples would still compare, but the claim would read stronger than it is.
        std::vector<std::uint64_t> seeds;
        for (const auto& [seed, v] : e->samples) seeds.push_back(seed);
        CHECK(seeds == c.seeds);
        const Spread s = spread_of(*e);
        REQUIRE(s.n == c.seeds.size());
        CHECK(s.sd > 0.0);  // nothing here is deterministic, on either side

        // THE BAND-SIZING RULE, checked against the spread it was sized from rather than against a
        // number copied into a comment. The rule is band = 3 * se(difference) / |reference mean|,
        // and se(difference) is at least the captured sample's own standard error, so:
        //   * the LOWER bound is exact - a band below three of those would call the reference
        //     sample's own noise a disagreement, whatever our spread is;
        //   * the UPPER bound is loose, because this test cannot see our spread. 12 is what the
        //     ten shipped bands need: it catches a band widened by an order of magnitude to make a
        //     comparison pass, which is the thing worth catching, and does not pretend to catch
        //     less than that.
        const double rel_se = s.se_mean() / std::fabs(s.mean);
        INFO("relative se(reference mean) " << rel_se << ", band " << t.band.relative);
        CHECK(t.band.relative >= 3.0 * rel_se);
        CHECK(t.band.relative <= 12.0 * rel_se);
        sp[key] = s;
    }

    // What the reference data says about the regime, which is the case's reason to exist. Per
    // seed, not on the mean: a single run that did not contend would be averaged away.
    const auto entry = [&](int segment, const char* name) {
        const std::string owner = coax_station_name(segment, 2) + ".mac";
        const auto* e = bundle->opnet->find(owner + "|" + name);
        REQUIRE(e != nullptr);
        return e;
    };
    for (int segment = 0; segment < 2; ++segment) {
        INFO("segment " << segment);
        auto lp = coax_load_point(c.model.params, segment);
        REQUIRE(lp.has_value());
        for (const auto& [seed, v] : entry(segment, "Ethcoax.Transmission Attempts|mean")->samples) {
            INFO("seed " << seed);
            CHECK(v > 1.0);  // a collision-free run would read exactly 1, as the sibling case does
        }
        for (const auto& [seed, v] : entry(segment, "Ethcoax.Collision Count|sum")->samples) {
            INFO("seed " << seed);
            CHECK(v > 0.0);
        }
        // The delay cannot be below the frame time plus one tap spacing, whatever the contention.
        for (const auto& [seed, v] : entry(segment, "Ethcoax.Delay (sec)|mean")->samples) {
            INFO("seed " << seed);
            CHECK(v > lp->min_delay_s);
        }
    }

    // The curve, per seed: every contention quantity is larger at the loaded point than at the
    // light one, in the SAME run. That is the one thing a two-point case can say that a one-point
    // case cannot, and it is a paired comparison, so it does not depend on the spread at all.
    for (const char* name : {"Ethcoax.Collision Count|sum", "Ethcoax.Transmission Attempts|mean",
                             "Ethcoax.Delay (sec)|mean"}) {
        INFO(name);
        const auto& lo = entry(0, name)->samples;
        const auto& hi = entry(1, name)->samples;
        REQUIRE(lo.size() == hi.size());
        auto a = lo.begin();
        auto b = hi.begin();
        for (; a != lo.end(); ++a, ++b) {
            INFO("seed " << a->first);
            CHECK(a->first == b->first);
            CHECK(b->second > a->second);
        }
    }
}

// ---- isolation: does our CSMA/CD actually collide when it must? ---------------------------------
//
// The capture found a disagreement (sim/docs/ethernet.md, issue E-V6): the reference simulator's
// stations collide several times more often than ours at the same offered load. These two tests
// are the smallest scenarios that can tell WHERE such a difference could live, and they are
// checked against a number derived by hand rather than against the reference - so they keep their
// meaning whatever the reference does.
//
// The hand derivation, used by both: when exactly two stations start transmitting at the same
// instant they collide, each writes one sample to `Ethcoax.Collision Count`, each backs off by
// `uniform{0 .. 2^k - 1}` slots after its k-th attempt, and they collide again precisely when they
// draw the same number. So the expected number of collision samples one of them writes per forced
// event is
//
//     1 + 1/2 + (1/2)(1/4) + (1/2)(1/4)(1/8) + ... = 1 + 0.5 + 0.125 + 0.015625 + ... = 1.6416
//
// A model that collides correctly lands on that; a model that never collides lands on 0, and a
// model whose backoff window is wrong lands somewhere else in a way this number can name.
namespace {

struct BusProbe {
    std::vector<double> collisions;  // per station, number of Collision Count samples
    std::vector<double> frames;      // per station, frames handed to the MAC
    std::vector<double> attempts;    // per station, mean attempts per transmitted frame
    // Per station, the length of every completed deference interval. The deference process writes
    // one sample per interval, so this says how long a station waited each time it found the
    // medium busy - which is how the audit below tells "never sensed the carrier" apart from
    // "sensed it again at the instant its own deference expired".
    std::vector<std::vector<double>> deference_s;
};

// `offsets` gives each station's generator start relative to 0.1 s, so a station can be made to
// fire in the middle of another station's frame and therefore to DEFER rather than to transmit.
BusProbe run_forced_bus(const std::vector<double>& offsets, double interval_s, double duration_s,
                        double tap_delay_s) {
    const int n = static_cast<int>(offsets.size());
    process::Network net({.seed = 7, .partitions = 1, .threads = 1});
    ethernet::EthShared shared;
    ethernet::EthBuilder b(net, shared);
    auto bus = b.add_bus("coax", n, ethernet::kRate10M, 0);
    std::vector<ethernet::CoaxStation> st;
    for (int i = 0; i < n; ++i) {
        b.set_tap_offset(bus, i, SimTime::from_seconds(tap_delay_s * i));
        ethernet::StationOptions opt;
        opt.address = i;
        opt.with_traffic_stack = true;
        opt.interarrival = "constant (" + std::to_string(interval_s) + ")";
        opt.packet_size = "constant (8000)";
        opt.start_time = 0.1 + offsets[static_cast<std::size_t>(i)];
        st.push_back(b.add_coax_station("s" + std::to_string(i), bus, i, opt, 0));
    }
    for (int i = 0; i < n; ++i) {
        const std::int64_t dest = (i + 1) % n;
        net.set_attr(st[static_cast<std::size_t>(i)].mac_if, "low dest address", process::AttrValue{dest});
        net.set_attr(st[static_cast<std::size_t>(i)].mac_if, "high dest address", process::AttrValue{dest});
    }
    REQUIRE(net.run_until(SimTime::from_seconds(duration_s)).has_value());
    REQUIRE(net.errors().empty());
    BusProbe out;
    for (int i = 0; i < n; ++i) {
        const process::ObjId mac = st[static_cast<std::size_t>(i)].mac;
        const auto* coll = net.local_stat(mac, "Ethcoax.Collision Count");
        const auto* load = net.local_stat(mac, "Ethcoax.Load (packets)");
        const auto* att = net.local_stat(mac, "Ethcoax.Transmission Attempts");
        out.collisions.push_back(coll == nullptr ? 0.0 : static_cast<double>(coll->size()));
        double frames = 0;
        if (load != nullptr)
            for (const auto& s : *load) frames += s.value;
        out.frames.push_back(frames);
        double sum = 0;
        if (att != nullptr)
            for (const auto& s : *att) sum += s.value;
        out.attempts.push_back(att == nullptr || att->empty() ? 0.0 : sum / static_cast<double>(att->size()));
        const auto* def = net.local_stat(st[static_cast<std::size_t>(i)].defer, "Ethcoax.Deference Time (sec)");
        std::vector<double> intervals;
        if (def != nullptr)
            for (const auto& s : *def) intervals.push_back(s.value);
        out.deference_s.push_back(std::move(intervals));
    }
    return out;
}

constexpr double kForcedCollisionsPerEvent = 1.6416;

}  // namespace

TEST_CASE("two stations that start together collide, back off and separate",
          "[validate][cases][collisions][isolation]") {
    // Both generators fire at the same instants, 10 ms apart, so every period is one forced
    // collision between exactly two stations and nothing else: the frame is 820.8 us, so a period
    // always has room for both frames and the backoff.
    const int periods = 200;
    const double interval = 0.01;
    const BusProbe p = run_forced_bus({0.0, 0.0}, interval, 0.1 + periods * interval + 0.005, 1.5e-7);
    for (std::size_t i = 0; i < 2; ++i) {
        INFO("station " << i << ": " << p.frames[i] << " frames, " << p.collisions[i]
                        << " collisions, attempts " << p.attempts[i]);
        REQUIRE(p.frames[i] >= periods - 1);
        const double per_event = p.collisions[i] / p.frames[i];
        // Wide on purpose: this checks that the mechanism works and that the backoff window is the
        // right size, not a precision measurement. 0 would mean we never collide, 1.0 that the
        // retry always separates on the first draw; the derivation above says 1.64.
        CHECK(std::fabs(per_event - kForcedCollisionsPerEvent) < 0.35);
        // Every frame costs at least one extra attempt, so the mean is well above 1.
        CHECK(p.attempts[i] > 1.3);
    }
}


// Three stations, one of which transmits first while the other two arrive 400 us into its 820.8 us
// frame: both find the medium busy, both defer, and both are released one interframe gap after it
// goes free. That is the path the loaded case's collisions actually come from - at any real
// offered load almost every collision is between stations that deferred to the same frame, not
// between two that happened to arrive at the same instant - and it is the path our model gets
// wrong. The three geometries below differ only in where the taps are, and that is the whole
// finding: see issue E-V6 in sim/docs/ethernet.md.
TEST_CASE("deferring stations collide only when they are equidistant from the transmitter",
          "[validate][cases][collisions][isolation]") {
    const int periods = 200;
    const double interval = 0.01;
    const double run_s = 0.1 + periods * interval + 0.005;

    SECTION("equidistant, on opposite sides: the collision happens, and it is the right size") {
        // s1 (tap 1) transmits; s0 (tap 0) and s2 (tap 2) defer and are 150 ns away on either
        // side, so the carrier leaves them at the same instant, their deference expires at the
        // same instant and they start together. 300 ns apart, each one's carrier needs 300 ns to
        // reach the other, so neither can suppress the other.
        const BusProbe p = run_forced_bus({4e-4, 0.0, 4e-4}, interval, run_s, 1.5e-7);
        INFO("s0 " << p.collisions[0] << "/" << p.frames[0] << ", s1 " << p.collisions[1] << "/"
                   << p.frames[1] << ", s2 " << p.collisions[2] << "/" << p.frames[2]);
        CHECK(p.collisions[1] == 0.0);  // the transmitter always has the medium to itself
        CHECK(p.attempts[1] == 1.0);
        for (std::size_t i : {std::size_t{0}, std::size_t{2}}) {
            REQUIRE(p.frames[i] >= periods - 1);
            const double per_event = p.collisions[i] / p.frames[i];
            INFO("station " << i << " collisions per frame " << per_event);
            CHECK(std::fabs(per_event - kForcedCollisionsPerEvent) < 0.35);
            CHECK(p.attempts[i] > 1.3);
        }
    }

    // ---- PINNED DEFECT E-V6 --------------------------------------------------------------------
    // The two sections below record what our model does TODAY, which is wrong, so that the suite
    // stays green while the defect is documented and so that fixing it fails loudly here. The
    // right value in both is the same 1.64 collisions per frame as above; ours is 0.
    //
    // What goes wrong, in one sentence: the deferring station is released by its own
    // deference-off self interrupt, and whenever the other station's carrier reaches its tap at
    // EXACTLY the instant that deference expires, our event order lets the carrier win, the
    // deference process cancels its own pending release, and the station defers again instead of
    // transmitting into the collision. At the instant the carrier arrives 802.3 says both stations
    // are already transmitting: the collision is the defining event of that instant, not something
    // to be avoided by a tie-break.
    //
    // NOT a missing propagation delay, which an earlier wording of this comment claimed and the
    // audit below falsifies: `BusMedium` schedules each tap's carrier boundary at `now + |tap
    // offset difference|`, so carrier sense really is delayed by the tap-to-tap distance (the test
    // "the medium delays carrier sense by the tap-to-tap distance" measures it). What has no delay
    // is the statistic wire from the medium to the deference process once the carrier HAS arrived,
    // and that is correct - a tap's own carrier state cannot lag itself. The defect is purely the
    // tie, and the tie is reached for a geometric reason, not a numerical one.
    //
    // The two geometries where that tie is reached are not exotic. They are (1) taps at the same
    // place, and (2) the earlier-released station lying BETWEEN the transmitter and the later one
    // - which on a line, given a transmitter Z and two deferring stations, is every pair on the
    // same side of Z, because then d(Z, far) = d(Z, near) + d(near, far) exactly.
    SECTION("co-located taps: PINNED DEFECT - they never collide") {
        const BusProbe p = run_forced_bus({0.0, 4e-4, 4e-4}, interval, run_s, 0.0);
        INFO("s0 " << p.collisions[0] << "/" << p.frames[0] << ", s1 " << p.collisions[1] << "/"
                   << p.frames[1] << ", s2 " << p.collisions[2] << "/" << p.frames[2]);
        REQUIRE(p.frames[1] >= periods - 1);
        CHECK(p.collisions[1] == 0.0);  // should be about 1.64 * frames
        CHECK(p.collisions[2] == 0.0);  // should be about 1.64 * frames
        CHECK(p.attempts[1] == 1.0);    // should be above 1.3
        CHECK(p.attempts[2] == 1.0);
    }

    SECTION("the earlier station lies between the transmitter and the later one: PINNED DEFECT") {
        // s0 (tap 0) transmits, s1 (tap 1) and s2 (tap 2) defer. s1 is released 150 ns before s2
        // and its carrier needs exactly those 150 ns to cover the extra hop, so it arrives at s2
        // at the instant s2's deference expires.
        const BusProbe p = run_forced_bus({0.0, 4e-4, 4e-4}, interval, run_s, 1.5e-7);
        INFO("s0 " << p.collisions[0] << "/" << p.frames[0] << ", s1 " << p.collisions[1] << "/"
                   << p.frames[1] << ", s2 " << p.collisions[2] << "/" << p.frames[2]);
        REQUIRE(p.frames[1] >= periods - 1);
        CHECK(p.collisions[0] == 0.0);  // correct: the transmitter is alone
        CHECK(p.collisions[1] == 0.0);  // should be about 1.64 * frames
        CHECK(p.collisions[2] == 0.0);  // should be about 1.64 * frames
    }
}

// ---- the independent audit of E-V6's stated cause (2026-12-10) ----------------------------------
//
// The write-up of E-V6 used to say that the medium signals the carrier to a station "with no
// propagation delay". These two tests were written to check that claim rather than to repeat it,
// and the first one FALSIFIES it: the per-tap carrier boundary really is scheduled at the tap-to-
// tap distance. What is left is a same-instant tie, which the second test observes directly in the
// suppressed station's deference intervals - it is not that the station never senses the carrier,
// it is that it senses it exactly when its own deference expires and therefore defers again.
TEST_CASE("the medium delays carrier sense by the tap-to-tap distance",
          "[validate][cases][collisions][isolation]") {
    // Two stations, 20 us of cable apart, the second firing 10 us into the first one's frame. A
    // model that signalled the carrier instantly would have the second station DEFER (it would
    // sense a carrier that is still 10 us of cable away) and never collide. A model that delays
    // carrier sense by the distance has it transmit, because at 10 us the carrier has not arrived
    // yet, and the two collide. 10 us is inside one slot time (51.2 us), so the collision is not a
    // late one on either side.
    const int periods = 40;
    const double interval = 0.01;
    const double run_s = 0.1 + periods * interval + 0.005;

    const BusProbe far_apart = run_forced_bus({0.0, 1e-5}, interval, run_s, 2e-5);
    INFO("20 us apart: s0 " << far_apart.collisions[0] << "/" << far_apart.frames[0] << ", s1 "
                            << far_apart.collisions[1] << "/" << far_apart.frames[1]);
    REQUIRE(far_apart.frames[0] >= periods - 1);
    CHECK(far_apart.collisions[0] > 0.5 * far_apart.frames[0]);
    CHECK(far_apart.collisions[1] > 0.5 * far_apart.frames[1]);

    // The control, which is the same scenario with the two taps in the same place: now the carrier
    // IS there the moment it is emitted, the second station defers, and nothing collides.
    const BusProbe co_located = run_forced_bus({0.0, 1e-5}, interval, run_s, 0.0);
    INFO("co-located: s0 " << co_located.collisions[0] << ", s1 " << co_located.collisions[1]);
    REQUIRE(co_located.frames[1] >= periods - 1);
    CHECK(co_located.collisions[0] == 0.0);
    CHECK(co_located.collisions[1] == 0.0);
}

TEST_CASE("the suppressed station defers through the whole frame it should have collided with",
          "[validate][cases][collisions][isolation]") {
    // The "between" geometry of E-V6, read through the deference statistic instead of through the
    // collision counter. s0 (tap 0) transmits an 820.8 us frame, s1 (tap 1) and s2 (tap 2) arrive
    // 400 us into it and defer. With F the frame time, g the interframe gap and d = 150 ns the hop:
    //
    //   * s2's carrier goes on at 2d and off at F + 2d, so a CORRECT model releases it at
    //     F + 2d + g and its deference interval is F + g = 830.4 us. It then transmits into s1's
    //     frame, which started at F + d + g, and both record a collision;
    //   * ours suppresses that release, because s1's carrier reaches s2 at (F + d + g) + d, the
    //     same instant. s2 stays deferring until s1's frame has also finished and its carrier has
    //     cleared s2's tap one more gap later: the interval becomes 2F + 2g = 1660.8 us.
    //
    // So the measured interval says which of the two happened, and it is 2F + 2g: the station does
    // sense the carrier and defers a second time. A model that simply never sensed s1 at all would
    // show F + g here and still no collision, and that is the reading this test rules out.
    const int periods = 40;
    const double interval = 0.01;
    const double run_s = 0.1 + periods * interval + 0.005;
    const BusProbe p = run_forced_bus({0.0, 4e-4, 4e-4}, interval, run_s, 1.5e-7);

    const double frame_s = (8000.0 + static_cast<double>(ethernet::kMacHeaderSize)) / ethernet::kRate10M;
    const double gap_s = static_cast<double>(ethernet::kIfsSize) / ethernet::kRate10M;
    const double one_frame = frame_s + gap_s;           // 830.4 us: the correct release
    const double two_frames = 2 * frame_s + 2 * gap_s;  // 1660.8 us: what ours does

    REQUIRE(p.deference_s.size() == 3);
    REQUIRE(p.deference_s[2].size() >= static_cast<std::size_t>(periods - 1));
    // s2 records two deference intervals per period and they are both exactly predictable: the
    // 2F + 2g one above, and an F + g one while s2 itself transmits - a tap's own carrier is
    // signalled to it like anybody else's, which is what carrier sense means. So the assertion is
    // that the long interval happens once per period, and that nothing else does.
    int long_intervals = 0;
    int self_intervals = 0;
    for (double v : p.deference_s[2]) {
        if (std::fabs(v - two_frames) < 1e-9)
            ++long_intervals;
        else if (std::fabs(v - one_frame) < 1e-9)
            ++self_intervals;
    }
    INFO("s2 deference intervals: " << p.deference_s[2].size() << ", of which " << long_intervals
                                    << " are 2F + 2g = " << two_frames << " s and " << self_intervals
                                    << " are F + g = " << one_frame << " s");
    CHECK(long_intervals >= periods - 1);
    CHECK(static_cast<std::size_t>(long_intervals + self_intervals) == p.deference_s[2].size());
    CHECK(p.collisions[2] == 0.0);  // PINNED DEFECT E-V6, as in the sections above
}
