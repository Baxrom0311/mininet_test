// The `aloha-bus-collisions` case: the claims its notes make about the captured reference, checked
// against the capture itself rather than against numbers copied into a comment.
//
// Nothing here measures our simulator - that is what `netlab-validate run aloha-bus-collisions`
// does. These are the checks that the case cannot drift away from what
// sim/validation/cases/aloha-bus-collisions.md says about it: the band-sizing rule, the pairing of
// the two seed lists, the seed list's own non-lattice property, the internal consistency of the
// four statistics on the reference side, and the one claim the whole case rests on - that the
// scenario realises UNSLOTTED ALOHA, which the capture decides on its own.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <memory>

#include "../src/case_aloha_bus_collisions.hpp"
#include "netlab/kernel/simulation.hpp"
#include "netlab/netmodel/behaviours.hpp"
#include "netlab/netmodel/network.hpp"
#include "netlab/netmodel/partition.hpp"
#include "netlab/validate/reference.hpp"
#include "netlab/validate/runner.hpp"

using namespace netlab;
using namespace netlab::validate;
using Catch::Matchers::WithinRel;

namespace {

namespace fs = std::filesystem;

const ValidationCase& shipped() {
    static const CaseCatalogue cat = builtin_cases();
    const ValidationCase* c = cat.find("aloha-bus-collisions");
    REQUIRE(c != nullptr);
    return *c;
}

ReferenceBundle bundle() {
    auto b = load_reference_bundle(fs::path(NETLAB_VALIDATE_REFERENCE_DIR), "aloha-bus-collisions");
    REQUIRE(b.has_value());
    REQUIRE(b->opnet.has_value());
    REQUIRE(b->analytic.has_value());
    return *b;
}

struct Spread {
    std::size_t n = 0;
    double mean = 0;
    double sd = 0;
    // The standard error of THIS sample's mean. The case's rule is five standard errors of the
    // difference of the two 24-run means, se(difference) = sqrt(sd_ref^2 + sd_ours^2)/sqrt(n), and
    // this test holds only the captured sample - but sqrt(a^2 + b^2) >= a, so this is a true LOWER
    // bound on it whatever our own spread is, which is what the check below needs.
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

// Returns a pointer rather than a reference on purpose: every caller builds its key as a temporary
// string, and a function returning a reference derived from one of those trips -Wdangling-reference.
const ReferenceEntry* entry(const ReferenceSet& r, const std::string& key) {
    const ReferenceEntry* e = r.find(key);
    INFO(key);
    REQUIRE(e != nullptr);
    return e;
}

// The owner of every compared statistic of load point `pre`.
std::string mon(const char* pre) { return std::string("mon") + pre + ".bus_rx0.channel [0]|bus receiver."; }

constexpr const char* kPrefix[3] = {"a", "b", "c"};

double param(const ValidationCase& c, const char* name) {
    for (const auto& [k, v] : c.model.params)
        if (k == name) return v;
    REQUIRE(false);
    return 0;
}

}  // namespace

TEST_CASE("the ALOHA case's twelve statistics are twelve numbers off one receiver channel",
          "[validate][cases][aloha]") {
    const ValidationCase& c = shipped();
    REQUIRE(c.stats.size() == 12);
    // Four statistics at each of three load points, and every one of them read off the monitor's
    // receiver channel. Not one compared number comes from the bus LINK: that is what keeps issue
    // E-V9 (sim/docs/ethernet.md - our link throughput counts transmissions where the reference's
    // counts accepted receptions) out of this case's verdicts, and it is a property of the case
    // definition rather than a remark, so it is checked here.
    std::size_t per_load[3] = {0, 0, 0};
    for (const auto& t : c.stats) {
        INFO(t.key.to_string());
        CHECK(t.key.owner.find(".bus_rx0.channel [0]") != std::string::npos);
        CHECK(t.key.name.rfind("bus receiver.", 0) == 0);
        CHECK(t.band.relative > 0.0);
        CHECK(t.band.absolute == 0.0);  // every quantity here is a magnitude, not a time offset
        for (std::size_t k = 0; k < 3; ++k)
            if (t.key.owner.rfind(std::string("mon") + kPrefix[k] + ".", 0) == 0) ++per_load[k];
    }
    CHECK(per_load[0] == 4);
    CHECK(per_load[1] == 4);
    CHECK(per_load[2] == 4);
    // The case needs no lattice waiver, because its seed list is not a ladder (see below).
    CHECK(c.seeds_arithmetic_ok.empty());
    CHECK(c.validate().has_value());
}

TEST_CASE("the ALOHA seed list is a sample and not a ladder", "[validate][cases][aloha]") {
    const ValidationCase& c = shipped();
    REQUIRE(c.seeds.size() == 24);
    // The first 24 four-digit blocks of the decimal expansion of e, in order. What matters is not
    // where they come from but that they are not an arithmetic progression: sim/docs/validation.md
    // 12.1 measured that the reference simulator's first random draw of a run is affine in the
    // seed, so an arithmetic list sweeps a rank-1 lattice through the draw instead of sampling it.
    // Every one of this case's twelve numbers has real spread on both sides, so that bias would
    // land on all twelve.
    std::vector<std::uint64_t> uniq = c.seeds;
    std::sort(uniq.begin(), uniq.end());
    CHECK(std::adjacent_find(uniq.begin(), uniq.end()) == uniq.end());  // no repeats

    // L1, no lattice: the longest run of equal successive differences, in list order and sorted.
    // The sorted reading is the one that matters - a rank-1 lattice, sorted, is an arithmetic
    // progression whatever order the capture's files happened to be given in.
    CHECK(longest_arithmetic_run(c.seeds) == 1);
    CHECK(longest_arithmetic_run(uniq) == 1);

    // L2, coverage: the largest gap between adjacent order statistics, as a fraction of the
    // support. The limit rip-convergence declared is 0.30; this list's worst gap is 0.21.
    const double support = static_cast<double>(uniq.back() - uniq.front());
    double worst = 0;
    for (std::size_t i = 1; i < uniq.size(); ++i)
        worst = std::max(worst, static_cast<double>(uniq[i] - uniq[i - 1]) / support);
    INFO("largest order-statistic gap " << worst << " of the support");
    CHECK(worst <= 0.30);
    CHECK(worst > 0.20);  // 0.21, the figure the case notes quote
}

TEST_CASE("the ALOHA capture is paired with our seeds and sized the bands", "[validate][cases][aloha][opnet]") {
    const ValidationCase& c = shipped();
    const ReferenceBundle b = bundle();
    // Both reference files carry all twelve: the capture is what the verdicts are taken against and
    // the closed form is what says the capture itself is right.
    CHECK(b.opnet->entries.size() == 12);
    CHECK(b.analytic->entries.size() == 12);
    CHECK(b.opnet->meta_value("net_name") == "NLAL-aloha3");
    CHECK(b.opnet->meta_value("runs") == "24");

    for (const auto& t : c.stats) {
        const std::string key = t.key.to_string();
        INFO(key);
        const ReferenceEntry& e = *entry(*b.opnet, key);
        // Paired replications: one reference run per seed of ours, and exactly those seeds. The
        // comparison is on the SORTED lists, because `write_reference` emits a statistic's samples
        // in seed order and this case's list is deliberately not ascending (it is the digits of e),
        // so the file's order is not the case's order and neither is wrong. What matters is that
        // the two sets are equal - an unpaired sample would still compare, but the claim would read
        // stronger than it is.
        std::vector<std::uint64_t> seeds;
        for (const auto& [seed, v] : e.samples) seeds.push_back(seed);
        std::sort(seeds.begin(), seeds.end());
        std::vector<std::uint64_t> want = c.seeds;
        std::sort(want.begin(), want.end());
        CHECK(seeds == want);
        const Spread s = spread_of(e);
        REQUIRE(s.n == c.seeds.size());
        CHECK(s.sd > 0.0);  // nothing here is deterministic, on either side

        // THE BAND-SIZING RULE, checked against the spread it was sized from. The rule is
        // band = 5 * se(difference) / |reference mean|, and se(difference) is at least the
        // captured sample's own standard error, so:
        //   * the LOWER bound is exact - a band below five of those would call the reference
        //     sample's own noise a disagreement, whatever our spread is;
        //   * the UPPER bound is not exact, because this test cannot see our spread - it is
        //     5 * se(difference)/se(reference) = 5 * sqrt(1 + (sd_ours/sd_reference)^2), which the
        //     twelve shipped bands put between 6.05 and 8.12. 10 is the limit here: it leaves the
        //     worst of the twelve 23 % of headroom for our spread to move and still catches a band
        //     widened to make a comparison pass, which is the thing worth catching.
        const double rel_se = s.se_mean() / std::fabs(s.mean);
        INFO("relative se(reference mean) " << rel_se << ", band " << t.band.relative);
        CHECK(t.band.relative >= 5.0 * rel_se);
        CHECK(t.band.relative <= 10.0 * rel_se);
    }
}

TEST_CASE("the ALOHA capture's four statistics agree with each other on every seed",
          "[validate][cases][aloha][opnet]") {
    const ReferenceBundle b = bundle();
    for (const char* pre : kPrefix) {
        const ReferenceEntry& offered = *entry(*b.opnet, mon(pre) + "packet loss ratio|count");
        const ReferenceEntry& loss = *entry(*b.opnet, mon(pre) + "packet loss ratio|mean");
        const ReferenceEntry& pkts = *entry(*b.opnet, mon(pre) + "throughput (packets/sec)|sum");
        const ReferenceEntry& bits = *entry(*b.opnet, mon(pre) + "throughput (bits/sec)|sum");
        REQUIRE(offered.samples.size() == 24);
        for (std::size_t i = 0; i < offered.samples.size(); ++i) {
            INFO("load " << pre << ", seed " << offered.samples[i].first);
            // The frame geometry, per seed and not on the mean: the generator's packet format is
            // NONE, so the packet on the wire is unformatted and the monitor accounts for exactly
            // 1024 bits per accepted packet with no MAC header anywhere.
            CHECK_THAT(bits.samples[i].second / pkts.samples[i].second, WithinRel(1024.0, 1e-12));
            // accepted = offered x (1 - loss), which is the statement that the loss ratio's
            // element count IS the offered load and its mean IS the destroyed fraction. The two
            // come from different statistics, so this is a check on the identification of section 4
            // of the case notes and not an identity. It holds to about one packet in 5948 - the
            // element count carries the +1 "Vector end" row the eth-coax-collisions audit measured
            // in the same export format, which is 0.01 % here and two orders inside the band.
            const double implied = offered.samples[i].second * (1.0 - loss.samples[i].second);
            CHECK(std::fabs(implied - pkts.samples[i].second) < 2.0);
        }
    }
}

TEST_CASE("the ALOHA capture decides unslotted against slotted on its own", "[validate][cases][aloha][opnet]") {
    const ValidationCase& c = shipped();
    const ReferenceBundle b = bundle();
    const double n = param(c, "stations");
    // The case's claim is that the scenario realises PURE (unslotted) ALOHA, with a vulnerability
    // period of two packet times. Section 1 of the notes establishes it from the node models'
    // behaviour - a station holds a source and a bus transmitter, no receiver and no MAC, so
    // carrier sense is impossible and nothing could round a start instant up to a slot edge. This
    // test is the independent reading: the capture itself separates the two forms by a margin no
    // band in the case could absorb.
    for (std::size_t k = 0; k < 3; ++k) {
        const double g = param(c, (std::string("offered_load_g_") + kPrefix[k]).c_str());
        const double gp = g * (n - 1.0) / n;  // a station cannot collide with itself
        const double pure = 1.0 - std::exp(-2.0 * gp);
        const double slotted = 1.0 - std::exp(-gp);
        const Spread s = spread_of(*entry(*b.opnet, mon(kPrefix[k]) + "packet loss ratio|mean"));
        const double band = c.stats[4 * k + 1].band.half_width(pure);
        INFO("G=" << g << ": captured loss " << s.mean << ", pure " << pure << ", slotted " << slotted);
        CHECK(std::fabs(s.mean - pure) < band);
        CHECK(std::fabs(s.mean - slotted) > 10.0 * band);
        // Collisions dominate at the third load point, on every seed and not on the mean: that is
        // the regime this case exists to reach, and a capture that had drifted off it would make
        // the whole comparison a light-load one.
        if (k == 2)
            for (const auto& [seed, v] : entry(*b.opnet, mon("c") + "packet loss ratio|mean")->samples) {
                INFO("seed " << seed);
                CHECK(v > 0.85);
            }
    }
}

// ---- isolation: where a bus link's throughput is written (issue E-V9) ---------------------------
//
// E-V9 (sim/docs/ethernet.md) says our bus LINK throughput counts TRANSMISSIONS while the
// reference's counts ACCEPTED RECEPTIONS, so the two are the same number only on a lossless medium.
// The case keeps the link out of its twelve comparisons for that reason. This test is the
// measurement behind the issue, made on our side alone against numbers derived by hand, so it keeps
// its meaning whatever the reference does - and it FAILS the moment the behaviour changes, which is
// what an open issue with a quantified size needs.
//
// The scenario is arithmetic rather than random. Three transmit-only stations and one receive-only
// monitor on one bus, every tap at the same position and the medium's per-metre delay zero. One
// packet time is 1024 bits / 1 Mbit/s = 1.024 ms. Each station sends every 4 ms:
//
//   s0 at 1.000 ms, 5.000 ms, ...   occupies [1.000, 2.024) ms
//   s1 at 1.500 ms, 5.500 ms, ...   occupies [1.500, 2.524) ms  -> always overlaps s0
//   s2 at 3.000 ms, 7.000 ms, ...   occupies [3.000, 4.024) ms  -> never overlaps anything
//
// so of every three transmissions exactly one is accepted, by construction and on every period.
namespace {

class PeriodicSource final : public netmodel::ProcessBehaviour {
public:
    PeriodicSource(double first_s, double period_s, std::uint64_t bits)
        : first_(first_s), period_(period_s), bits_(bits) {}
    void begin(netmodel::ModuleContext& c) override { c.schedule_self(SimTime::from_seconds(first_), 0); }
    void on_self(netmodel::ModuleContext& c, std::uint32_t code, std::uint64_t) override {
        if (code != 0) return;
        (void)c.send(0, packet::Packet::abstract(c.ids(), c.now(), bits_));
        ++sent_;
        c.schedule_self(SimTime::from_seconds(period_), 0);
    }
    std::uint64_t sent() const { return sent_; }

private:
    double first_, period_;
    std::uint64_t bits_;
    std::uint64_t sent_ = 0;
};

}  // namespace

TEST_CASE("E-V9 fixed: a bus link's throughput is its receivers' acceptances, like the reference's",
          "[validate][cases][aloha][isolation]") {
    constexpr double kRate = 1e6;
    constexpr std::uint64_t kBits = 1024;
    constexpr double kPeriod = 0.004;
    // 1.0005 s rather than 1 s: the last of s2's transmissions starts at 999.000 ms and ends at
    // 1000.024 ms, so a 1 s run would leave one reception unclosed and every count below one short
    // (measured: 749 instead of 750). The half-millisecond closes it and starts nothing new - the
    // next scheduled start is s0's at 1001.000 ms.
    constexpr double kDuration = 1.0005;
    const double starts[3] = {0.001, 0.0015, 0.003};

    netmodel::Network net(7);
    netmodel::LinkAttrs ba;
    ba.bus_delay_s_per_m = 0.0;
    auto bus = net.add_bus("bus", ba);
    REQUIRE(bus.has_value());
    std::vector<PeriodicSource*> srcs;
    for (int i = 0; i < 3; ++i) {
        auto n = net.add_node("s" + std::to_string(i));
        REQUIRE(n.has_value());
        auto src = std::make_unique<PeriodicSource>(starts[i], kPeriod, kBits);
        srcs.push_back(src.get());
        auto s = net.add_processor(*n, "src", std::move(src));
        netmodel::TxChannelAttrs ta;
        ta.data_rate_bps = kRate;
        auto tx = net.add_transmitter(*n, "bus_tx0", netmodel::LinkKind::Bus, {ta});
        REQUIRE(s.has_value());
        REQUIRE(tx.has_value());
        REQUIRE(net.add_stream(*n, netmodel::StreamSpec{*s, 0, *tx, 0}).has_value());
        REQUIRE(net.add_bus_tap(*bus, netmodel::Endpoint{*n, *tx, netmodel::kNone}).has_value());
    }
    auto mon = net.add_node("mon");
    REQUIRE(mon.has_value());
    netmodel::RxChannelAttrs ra;
    ra.data_rate_bps = kRate;
    auto rx = net.add_receiver(*mon, "bus_rx0", netmodel::LinkKind::Bus, {ra});
    auto sink = net.add_processor(*mon, "sink", std::make_unique<netmodel::behaviours::Sink>());
    REQUIRE(rx.has_value());
    REQUIRE(sink.has_value());
    REQUIRE(net.add_stream(*mon, netmodel::StreamSpec{*rx, 0, *sink, 0}).has_value());
    REQUIRE(net.add_bus_tap(*bus, netmodel::Endpoint{*mon, netmodel::kNone, *rx}).has_value());

    const auto parts = netmodel::partition_network(net, 1);
    kernel::Simulation sim(kernel::Config{.partitions = 1, .threads = 1});
    REQUIRE(net.attach(sim, parts).has_value());
    REQUIRE(net.run(sim, SimTime::from_seconds(kDuration)).has_value());

    std::uint64_t offered = 0;
    for (const auto* s : srcs) offered += s->sent();
    CHECK(offered == 750);  // 3 stations x 250 periods, by arithmetic and not by measurement

    const auto* loss = net.stats().find("mon.bus_rx0.channel [0]", "bus receiver.packet loss ratio");
    const auto* good = net.stats().find("mon.bus_rx0.channel [0]", "bus receiver.throughput (packets/sec)");
    REQUIRE(loss != nullptr);
    REQUIRE(good != nullptr);
    // The receiver side, which is what the case compares and which is RIGHT: one loss sample per
    // reception whatever its fate, and a throughput sample only for an accepted one.
    CHECK(loss->count() == offered);
    CHECK(good->sum() == 250.0);
    CHECK_THAT(loss->sum() / static_cast<double>(loss->count()), WithinRel(2.0 / 3.0, 1e-12));

    const auto* link_pkts = net.stats().find("bus", "bus.throughput (packets/sec)");
    const auto* link_loss = net.stats().find("bus", "low-level bus.packet loss ratio");
    REQUIRE(link_pkts != nullptr);
    REQUIRE(link_loss != nullptr);
    // E-V9, FIXED 2026-12-11. This assertion used to pin the DEFECT: the link's throughput was
    // written for every TRANSMISSION, so it read the 750 that were sent where the reference's
    // read the 250 the monitor accepted - a factor of 3 here and 7.3 at the case's heaviest
    // load. `netmodel` now writes a BUS link's throughput on the accepted-reception path beside
    // `r.lst->loss`, so the link's two statistics finally share one denominator.
    //
    // What is checked is the reference's own fact, not a number of ours: over three loads and
    // every seed, its bus link series was SAMPLE FOR SAMPLE identical to the monitor receiver's
    // own. So the test is that identity, which is stronger than any single figure - it fails if
    // either series moves without the other.
    CHECK(link_pkts->count() == good->count());
    CHECK(link_pkts->sum() == good->sum());
    CHECK(link_pkts->sum() == 250.0);
    // And the bits series with it, since the fix mirrors both.
    const auto* link_bits = net.stats().find("bus", "bus.throughput (bits/sec)");
    const auto* good_bits =
        net.stats().find("mon.bus_rx0.channel [0]", "bus receiver.throughput (bits/sec)");
    REQUIRE(link_bits != nullptr);
    REQUIRE(good_bits != nullptr);
    CHECK(link_bits->count() == good_bits->count());
    CHECK(link_bits->sum() == good_bits->sum());
    // A point-to-point link keeps the transmitter-side definition, which is a DIFFERENT fact
    // measured on a different case: its reference writes the level at the first bit of a
    // transmission (issue N-V1), where an accepted reception would land a transmission time
    // later. The two link kinds genuinely disagree in the reference, and this module now
    // reproduces both rather than averaging them into one rule.
    // ... and the link's loss ratio is NOT affected, because it is mirrored from the receiver once
    // per reception. That asymmetry inside one link object is the whole of E-V9.
    CHECK(link_loss->count() == offered);
    CHECK_THAT(link_loss->sum() / static_cast<double>(link_loss->count()), WithinRel(2.0 / 3.0, 1e-12));
}
