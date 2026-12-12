// The `ip-forward-chain` case: its arithmetic, the rules its parameters must keep, the guards its
// runner enforces, and one real end-to-end run of the chain checked against the closed form to the
// picosecond.
//
// The point of this file is that nothing about the case is taken on trust. The closed form is
// recomputed; the equivalence bands are pinned to the argument that sized them; the window is
// checked against the design rule it was placed by; and the chain is run at a second, different
// length so that the "one more hop costs one more link plus one more router" claim is a measured
// statement about the model and not an arithmetic identity.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "case_ip_forward_chain.hpp"
#include "netlab/ip/types.hpp"
#include "netlab/results/reader.hpp"
#include "netlab/validate/reduction.hpp"
#include "netlab/validate/reference.hpp"

using namespace netlab;
using namespace netlab::validate;
using Catch::Approx;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

std::filesystem::path reference_root() { return std::filesystem::path(NETLAB_VALIDATE_REFERENCE_DIR); }

const ValidationCase& chain_case() {
    static const ValidationCase c = ip_forward_chain();
    return c;
}

// Runs the case's runner once with an overridden parameter set and a short duration, and reduces
// one statistic of the resulting run directory over the whole run.
struct ShortRun {
    ValidationCase kase;
    std::filesystem::path dir;
    RunOutcome outcome;

    ShortRun(Params params, double duration_s, std::uint64_t seed, const std::string& tag) {
        kase = ip_forward_chain();
        kase.model.params = std::move(params);
        kase.duration_s = duration_s;
        kase.warmup_s = 0.0;
        dir = std::filesystem::temp_directory_path() /
              ("netlab-ipchain-test-" + std::to_string(::getpid()) + "-" + tag);
        std::filesystem::remove_all(dir);
        RunRequest rq;
        rq.kase = &kase;
        rq.seed = seed;
        rq.partitions = 1;
        rq.threads = 1;
        rq.out_dir = dir;
        auto r = run_ip_forward_chain(rq);
        REQUIRE(r.has_value());
        outcome = *r;
    }
    ~ShortRun() { std::filesystem::remove_all(dir); }
    ShortRun(const ShortRun&) = delete;
    ShortRun& operator=(const ShortRun&) = delete;

    // How many of h1's generated datagrams can have reached a measurement point `offset` seconds
    // downstream before the run ended. Derived from the generator's OWN write instants rather
    // than from arithmetic on the start time, so a test never has to guess where the run's tail
    // cuts the pipeline - and so that the count it asserts is itself a statement about the
    // closed-form latency to that point.
    std::size_t reachable(double offset) const {
        std::size_t n = 0;
        for (const Sample& s : samples("h1.traf_gen", "IP Traffic Generator.Traffic Sent (packets/sec)"))
            if (s.value == 1.0 && s.time.seconds() + offset <= kase.duration_s + 1e-12) ++n;
        return n;
    }

    // The SAMPLES of a statistic, which is not every row of its series: an object-attached
    // statistic opens with one row at t = 0 carrying no value, exactly as the reference's own
    // export does, and that row is not a sample on either side (`reduce` drops it too - see
    // netlab/results/series_bounds.hpp and sim/docs/validation.md section 22).
    std::vector<Sample> samples(const std::string& owner, const std::string& name) const {
        auto reader = results::RunReader::open(dir);
        REQUIRE(reader.has_value());
        auto v = reader->open_vector(owner, name);
        REQUIRE(v.has_value());
        std::vector<Sample> out;
        v->for_each([&](std::int64_t t_ps, double value) {
            if (!std::isnan(value)) out.push_back(Sample{SimTime::from_ps(t_ps), value});
        });
        return out;
    }
};

Params base_params() { return ip_forward_chain().model.params; }

// The closed-form value of every statistic the case declares, keyed the way the case keys them.
// `test_cases.cpp` derives the same numbers a second time straight from the parameters, without
// `ip_forward_chain_closed_form()`, so a mistake in that helper cannot check out against itself.
std::map<std::string, double> closed_forms_of_the_chain(const ValidationCase& c) {
    const IpChainClosedForm cf = ip_forward_chain_closed_form(c.model.params);
    return {
        {"h2.traf_gen|IP Traffic Generator.Delay (secs)|mean", cf.end_to_end_s},
        {"h2.traf_gen|IP Traffic Generator.Traffic Received (packets/sec)|sum-per-time", cf.packet_rate},
        {"h2.traf_gen|IP Traffic Generator.Traffic Received (bits/sec)|sum-per-time", cf.sink_bits_per_s},
        {"(global)|IP.Number of Hops|mean", cf.hops},
        {"r2.ip|IP.Processing Delay (sec)|mean", cf.router_service_s},
        {"r2.ip|IP.Traffic Received (packets/sec)|sum-per-time", cf.packet_rate},
        {"r2.ip|IP.Traffic Sent (packets/sec)|sum-per-time", cf.packet_rate},
    };
}

}  // namespace

TEST_CASE("the closed form is the sum of the per-hop terms", "[validate][ipchain]") {
    const IpChainClosedForm cf = ip_forward_chain_closed_form(base_params());
    // Recomputed by hand from the case's parameters, so this is a second, independent statement of
    // the derivation the reference file carries.
    CHECK(cf.routers == 3.0);
    CHECK(cf.links == 4.0);
    CHECK(cf.dgram_bits == 4160.0);             // 500 bytes of payload + 20 bytes of IPv4 header
    CHECK(cf.frame_bits == 4216.0);             // + the 56-bit PPP header the interface adds
    CHECK_THAT(cf.transmission_s, WithinRel(0.004216, 1e-15));
    CHECK_THAT(cf.per_link_s, WithinRel(0.005216, 1e-15));
    CHECK_THAT(cf.router_service_s, WithinRel(1e-5, 1e-15));
    CHECK_THAT(cf.end_to_end_s, WithinRel(0.020894, 1e-15));
    CHECK(cf.packet_rate == 50.0);
    CHECK(cf.sink_bits_per_s == 200000.0);
    CHECK(cf.hops == 4.0);
    CHECK_THAT(cf.link_utilisation, WithinRel(0.2108, 1e-15));

    SECTION("the datagram counts the IPv4 header exactly once") {
        CHECK(cf.dgram_bits == 8.0 * 500.0 + static_cast<double>(ip::kIpv4HeaderBits));
    }
    SECTION("the wire carries one PPP header per datagram, and the payload rate does not") {
        // MEASURED on the reference side: 4 * 56 bits = 224 us of the end-to-end delay, which is
        // what a scenario whose interfaces were not declared PPP was missing. The sink's
        // throughput is the payload alone, so neither header appears in it.
        CHECK(cf.frame_bits == cf.dgram_bits + static_cast<double>(ip::kPppHeaderBits));
        CHECK_THAT(cf.end_to_end_s - (cf.links * (1e-3 + cf.dgram_bits / 1e6) + cf.routers * cf.router_service_s),
                   WithinRel(4.0 * 56.0 / 1e6, 1e-12));
        CHECK(cf.sink_bits_per_s == 8.0 * 500.0 / 0.02);
    }
    SECTION("one more router costs one more link plus one more service") {
        Params p = base_params();
        p["routers"] = 4.0;
        const IpChainClosedForm more = ip_forward_chain_closed_form(p);
        CHECK_THAT(more.end_to_end_s - cf.end_to_end_s, WithinRel(cf.per_link_s + cf.router_service_s, 1e-12));
        CHECK(more.hops == cf.hops + 1.0);
    }
    SECTION("the operating point really is below congestion on both resources") {
        CHECK(cf.link_utilisation < 0.25);                             // 20.8 % of the link
        CHECK(cf.router_service_s / base_params().at("interval_s") < 1e-3);  // 0.05 % of the CPU
    }
}

TEST_CASE("the case's own numbers agree with the closed form it declares", "[validate][ipchain]") {
    const ValidationCase& c = chain_case();
    const IpChainClosedForm cf = ip_forward_chain_closed_form(c.model.params);
    const std::map<std::string, double> expected = closed_forms_of_the_chain(c);
    REQUIRE(c.stats.size() == expected.size());
    for (const auto& t : c.stats) {
        INFO(t.key.to_string());
        CHECK(expected.contains(t.key.to_string()));
    }
    // The middle router is the one that neither originates nor delivers: that is why its
    // statistics are the ones compared, and a chain of three routers is the smallest one in which
    // such a node exists.
    CHECK(cf.routers == 3.0);
}

TEST_CASE("the seven compared statistics are four quantities", "[validate][ipchain]") {
    // The accounting the case notes now state, machine-checked so the prose and the arithmetic
    // cannot drift apart (sim/validation/cases/ip-forward-chain.md, "how many independent
    // quantities are really compared"). None of this is a property of our model - that is the
    // point of stating it: it is what the seven rows are worth.
    const ValidationCase& c = chain_case();
    const IpChainClosedForm cf = ip_forward_chain_closed_form(c.model.params);
    const auto forms = closed_forms_of_the_chain(c);

    SECTION("the sink's throughput is the sink's packet rate times a constant payload") {
        // So row 3 carries no quantity row 2 does not: every datagram of this flow is the same
        // size, on both sides. It is kept for the statistic's spelling and impulse-pair shape.
        const double payload_bits = 8.0 * c.model.params.at("payload_bytes");
        CHECK(forms.at("h2.traf_gen|IP Traffic Generator.Traffic Received (bits/sec)|sum-per-time") ==
              forms.at("h2.traf_gen|IP Traffic Generator.Traffic Received (packets/sec)|sum-per-time") *
                  payload_bits);
    }
    SECTION("the three packet rates are one quantity measured at three places") {
        CHECK(forms.at("r2.ip|IP.Traffic Received (packets/sec)|sum-per-time") == cf.packet_rate);
        CHECK(forms.at("r2.ip|IP.Traffic Sent (packets/sec)|sum-per-time") == cf.packet_rate);
        CHECK(forms.at("h2.traf_gen|IP Traffic Generator.Traffic Received (packets/sec)|sum-per-time") ==
              cf.packet_rate);
    }
    SECTION("the delay contains the per-hop forwarding delay three times") {
        const double service = forms.at("r2.ip|IP.Processing Delay (sec)|mean");
        CHECK_THAT(cf.end_to_end_s - cf.routers * service, WithinRel(cf.links * cf.per_link_s, 1e-15));
    }
    SECTION("and the rest of the delay is the constant this case supplies to the engine") {
        // 99.86 %: `hop_delay` in the runner is exactly `per_link_s`, because there is no
        // transmitter module. The band is tight on purpose - if a future change makes our side
        // compute a hop instead of being handed it, this number moves and the notes must be
        // rewritten with it.
        const double constant_fraction = cf.links * cf.per_link_s / cf.end_to_end_s;
        CHECK(constant_fraction > 0.9985);
        CHECK(constant_fraction < 0.9987);
    }
}

TEST_CASE("the two time bands are the ulp argument that sized them", "[validate][ipchain]") {
    const ValidationCase& c = chain_case();
    // Both sides compute a time sample as the difference of two absolute simulation times held as
    // doubles, so a sample carries up to ulp(t) and the difference of two window means at most
    // 2 * ulp(duration). The declared band must be at least that and must not be loose: a band an
    // order of magnitude above the bound would stop discriminating.
    const double bound = 2.0 * std::nextafter(c.duration_s, 2.0 * c.duration_s) - 2.0 * c.duration_s;
    CHECK(bound > 2.8e-14);
    CHECK(bound < 2.9e-14);
    for (const auto& t : c.stats) {
        const bool is_time = t.unit == "sec";
        if (!is_time) continue;
        INFO(t.key.to_string());
        CHECK(t.band.absolute >= bound);
        CHECK(t.band.absolute < 10.0 * bound);
        CHECK(t.band.relative == 0.0);  // the noise is ulp(TIME), not a fraction of the quantity
    }
    // And it still refuses every modelling error the case exists to catch.
    const IpChainClosedForm cf = ip_forward_chain_closed_form(c.model.params);
    const double one_bit = 1.0 / c.model.params.at("link_rate_bps");
    CHECK(one_bit > 100.0 * 3e-14);                 // one bit of datagram size
    CHECK(cf.router_service_s > 100.0 * 3e-14);     // one missing forwarding-CPU service
    CHECK(cf.per_link_s > 100.0 * 3e-14);           // one missing hop
}

TEST_CASE("the captured reference is the evidence this case rests on", "[validate][ipchain]") {
    const ValidationCase& c = chain_case();
    auto bundle = load_reference_bundle(reference_root(), c.id);
    REQUIRE(bundle.has_value());
    // Without this the case would silently fall back to its analytic reference if the captured
    // file were renamed, deleted or emptied - which is exactly the regression worth catching,
    // because the report would still say PASS while comparing theory against itself.
    REQUIRE(bundle->opnet.has_value());
    CHECK(bundle->opnet->kind == ReferenceKind::Opnet);
    // Provenance the comparison depends on: the probe route (six of the seven statistics are
    // local to a module, which -record_gstats TRUE cannot reach) and the run length the capture
    // was reduced over, which `run_case` refuses to compare against once the case's own changes.
    CHECK(bundle->opnet->meta_value("statistic-selection") == "probe " + c.opnet_probe);
    CHECK(bundle->opnet->meta_value("case-duration").rfind("100.005", 0) == 0);

    const auto forms = closed_forms_of_the_chain(c);
    for (const auto& t : c.stats) {
        const std::string key = t.key.to_string();
        INFO(key);
        const ReferenceEntry* e = bundle->opnet->find(key);
        REQUIRE(e != nullptr);
        // Paired replications: one reference run per seed of ours, the same seeds in the same
        // order. Unpaired samples would still compare, but the claim would be weaker than it
        // reads.
        std::vector<std::uint64_t> seeds;
        for (const auto& [seed, v] : e->samples) seeds.push_back(seed);
        CHECK(seeds == c.seeds);
        // Three-way agreement, per seed rather than on the mean, so that one disagreeing run
        // cannot be averaged away: every captured replication is inside the case's own band of
        // the number the closed form derives from the parameters.
        const double expect = forms.at(key);
        const double tol = t.band.half_width(expect);
        REQUIRE(tol > 0);
        for (const auto& [seed, v] : e->samples) {
            INFO("seed " << seed << ": reference " << v << " vs closed form " << expect);
            CHECK(std::abs(v - expect) <= tol);
        }
    }
}

TEST_CASE("the measurement window misses every write instant and is a whole number of them",
          "[validate][ipchain]") {
    const ValidationCase& c = chain_case();
    const double interval = c.model.params.at("interval_s");
    const double start = c.model.params.at("start_s");
    const IpChainClosedForm cf = ip_forward_chain_closed_form(c.model.params);

    // (a) the window length is a whole number of interarrivals, so every sum and count over it is
    //     exact (sim/docs/validation.md section 6, "The window edge").
    const double length = c.duration_s - c.warmup_s;
    CHECK_THAT(length / interval, WithinAbs(std::round(length / interval), 1e-9));
    CHECK(std::round(length / interval) == 4500.0);

    // (b) neither edge sits on a generator write instant (start + k * interval), nor on a sink
    //     write instant (that plus the end-to-end delay), nor on the middle router's two. A
    //     quarter of an interarrival is the margin; the hazard the rule guards against is a few
    //     picoseconds wide.
    const double router_offset = 2.0 * cf.per_link_s + cf.router_service_s;  // r2's send instant
    for (const double offset : {0.0, cf.end_to_end_s, router_offset - cf.router_service_s, router_offset}) {
        for (const double edge : {c.warmup_s, c.duration_s}) {
            const double k = (edge - start - offset) / interval;
            const double frac = std::fabs(k - std::round(k));
            INFO("offset " << offset << " edge " << edge << " fractional index " << frac);
            CHECK(frac > 0.1);
        }
    }
}

TEST_CASE("the runner refuses a parameter set whose closed form would stop holding",
          "[validate][ipchain]") {
    const auto run_with = [](Params p) {
        ValidationCase c = ip_forward_chain();
        c.model.params = std::move(p);
        c.duration_s = 2.0;
        c.warmup_s = 0.0;
        RunRequest rq;
        rq.kase = &c;
        rq.seed = 1;
        rq.out_dir = std::filesystem::temp_directory_path() /
                     ("netlab-ipchain-refuse-" + std::to_string(::getpid()));
        std::filesystem::remove_all(rq.out_dir);
        auto r = run_ip_forward_chain(rq);
        std::filesystem::remove_all(rq.out_dir);
        return r;
    };

    SECTION("a chain with no router at all") {
        Params p = base_params();
        p["routers"] = 0.0;
        CHECK_FALSE(run_with(p).has_value());
    }
    SECTION("a fractional packet size, which the reference's generator would truncate") {
        Params p = base_params();
        p["payload_bytes"] = 500.5;
        auto r = run_with(p);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("whole number of bytes") != std::string::npos);
    }
    SECTION("an offered load that congests the link") {
        Params p = base_params();
        p["interval_s"] = 0.005;  // 4160 bits every 5 ms = 832 kbit/s of 1 Mbit/s
        auto r = run_with(p);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("below congestion") != std::string::npos);
    }
    SECTION("an offered load that congests the forwarding CPU") {
        Params p = base_params();
        p["forwarding_rate_pps"] = 60.0;  // two services (33 ms) no longer fit in a 20 ms interval
        p["link_rate_bps"] = 1e9;         // keep the link out of it, so the CPU guard is the one that fires
        auto r = run_with(p);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("forwarding-CPU") != std::string::npos);
    }
    SECTION("a datagram that would be fragmented") {
        Params p = base_params();
        p["payload_bytes"] = 2000.0;
        p["interval_s"] = 1.0;  // keep the link uncongested so the MTU guard is the one that fires
        auto r = run_with(p);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("MTU") != std::string::npos);
    }
    SECTION("the case's own parameters are accepted") { CHECK(run_with(base_params()).has_value()); }
}

TEST_CASE("the chain delivers every datagram with the delay and the hop count the closed form says",
          "[validate][ipchain]") {
    // A short run - 3 s, so about 100 datagrams - reduced by hand over the whole run.
    const ShortRun run(base_params(), 3.0, 2, "base");
    const IpChainClosedForm cf = ip_forward_chain_closed_form(base_params());
    const std::size_t expected_count = run.reachable(cf.end_to_end_s);
    CHECK(expected_count > 90);  // a 3 s run at 50 packets/s: about a hundred datagrams

    const auto delay = run.samples("h2.traf_gen", "IP Traffic Generator.Delay (secs)");
    REQUIRE(delay.size() == expected_count);
    for (const Sample& s : delay) {
        INFO("at " << s.time.seconds());
        // Each sample is a difference of two doubles, so it carries ulp(t) and not more.
        CHECK_THAT(s.value, WithinAbs(cf.end_to_end_s, 1e-13));
    }

    SECTION("every datagram arrives, none is duplicated, at every hop") {
        for (std::size_t j = 1; j <= 3; ++j) {
            const std::string node = "r" + std::to_string(j);
            INFO(node);
            const double to_arrival =
                static_cast<double>(j) * cf.per_link_s + static_cast<double>(j - 1) * cf.router_service_s;
            const double to_departure = to_arrival + cf.router_service_s;
            std::size_t in = 0, out = 0;
            for (const Sample& s : run.samples(node + ".ip", "IP.Traffic Received (packets/sec)"))
                if (s.value == 1.0) ++in;
            for (const Sample& s : run.samples(node + ".ip", "IP.Traffic Sent (packets/sec)"))
                if (s.value == 1.0) ++out;
            CHECK(in == run.reachable(to_arrival));
            CHECK(out == run.reachable(to_departure));
            CHECK(in >= out);  // a datagram arrives before it leaves, never the other way round
        }
    }
    SECTION("nothing is dropped anywhere in the chain") {
        auto reader = results::RunReader::open(run.dir);
        REQUIRE(reader.has_value());
        // A never-written statistic is a series of exactly its opening row, which carries no value:
        // if any node had dropped a datagram, `IP.Traffic Dropped (packets/sec)` would hold a real
        // sample as well.
        for (const char* node : {"h1", "r1", "r2", "r3", "h2"}) {
            auto v = reader->open_vector(std::string(node) + ".ip", "IP.Traffic Dropped (packets/sec)");
            if (!v) continue;
            double sum = 0;
            std::size_t real = 0;
            v->for_each([&](std::int64_t, double value) {
                if (std::isnan(value)) return;
                ++real;
                sum += value;
            });
            INFO(node);
            CHECK(real == 0);
            CHECK(sum == 0.0);
        }
    }
    SECTION("the hop count is the TTL decremented once per transit router") {
        const auto hops = run.samples("(global)", "IP.Number of Hops");
        REQUIRE(hops.size() == expected_count);
        for (const Sample& s : hops) CHECK(s.value == cf.hops);
    }
    SECTION("each router's processing delay is exactly one forwarding-CPU service") {
        for (std::size_t j = 1; j <= 3; ++j) {
            const std::string node = "r" + std::to_string(j);
            INFO(node);
            const double to_departure = static_cast<double>(j) * (cf.per_link_s + cf.router_service_s);
            const auto pd = run.samples(node + ".ip", "IP.Processing Delay (sec)");
            CHECK(pd.size() == run.reachable(to_departure));
            REQUIRE_FALSE(pd.empty());
            for (const Sample& s : pd) CHECK_THAT(s.value, WithinAbs(cf.router_service_s, 1e-15));
        }
    }
    SECTION("the hosts add no forwarding delay, which is what Efficiency Mode means") {
        const auto pd = run.samples("h1.ip", "IP.Processing Delay (sec)");
        REQUIRE_FALSE(pd.empty());
        for (const Sample& s : pd) CHECK(s.value == 0.0);
    }
    SECTION("only h1's generator offers traffic: the other four are silent") {
        auto reader = results::RunReader::open(run.dir);
        REQUIRE(reader.has_value());
        for (const char* node : {"r1", "r2", "r3", "h2"}) {
            INFO(node);
            // A generator with no destination configured writes no `Traffic Sent` sample at all, so
            // the statistic reaches the run directory as its opening row and nothing else - which
            // is exactly the shape the reference produces for a registered-but-never-written
            // statistic, measured on three of its own vectors.
            auto v = reader->open_vector(std::string(node) + ".traf_gen",
                                         "IP Traffic Generator.Traffic Sent (bits/sec)");
            REQUIRE(v.has_value());
            CHECK(v->size() == 1);
            CHECK(v->at(0).first == 0);
            CHECK(std::isnan(v->at(0).second));
        }
    }
}

TEST_CASE("a longer chain costs exactly one more link and one more router per hop",
          "[validate][ipchain]") {
    // The claim the case rests on, measured on the model rather than asserted: five routers must
    // produce a hop count of 6 and an end-to-end delay two links and two services larger than
    // three routers do.
    Params p = base_params();
    p["routers"] = 5.0;
    const ShortRun run(p, 3.0, 2, "long");
    const IpChainClosedForm cf = ip_forward_chain_closed_form(p);
    const IpChainClosedForm base = ip_forward_chain_closed_form(base_params());

    const auto delay = run.samples("h2.traf_gen", "IP Traffic Generator.Delay (secs)");
    REQUIRE_FALSE(delay.empty());
    for (const Sample& s : delay) CHECK_THAT(s.value, WithinAbs(cf.end_to_end_s, 1e-13));
    CHECK_THAT(cf.end_to_end_s - base.end_to_end_s,
               WithinRel(2.0 * (base.per_link_s + base.router_service_s), 1e-12));

    const auto hops = run.samples("(global)", "IP.Number of Hops");
    REQUIRE_FALSE(hops.empty());
    for (const Sample& s : hops) CHECK(s.value == 6.0);

    SECTION("the middle router of the longer chain still forwards everything that reached it") {
        std::size_t out = 0;
        for (const Sample& s : run.samples("r3.ip", "IP.Traffic Sent (packets/sec)"))
            if (s.value == 1.0) ++out;
        CHECK(out == run.reachable(3.0 * (cf.per_link_s + cf.router_service_s)));
        CHECK(out > hops.size());  // more got to the middle than got all the way through
    }
}

TEST_CASE("the chain's numbers do not depend on the seed or on the partition count",
          "[validate][ipchain]") {
    // The case is deterministic by construction (a constant interarrival and a constant packet
    // size into empty queues), so two different seeds must give bit-identical samples. The full
    // partition/thread sweep is `netlab-validate determinism ip-forward-chain`; this is the cheap
    // version that runs in the unit-test suite.
    const ShortRun a(base_params(), 3.0, 2, "seed-a");
    const ShortRun b(base_params(), 3.0, 73002, "seed-b");
    const auto da = a.samples("h2.traf_gen", "IP Traffic Generator.Delay (secs)");
    const auto db = b.samples("h2.traf_gen", "IP Traffic Generator.Delay (secs)");
    REQUIRE(da.size() == db.size());
    for (std::size_t i = 0; i < da.size(); ++i) {
        CHECK(da[i].time == db[i].time);
        CHECK(da[i].value == db[i].value);
    }
}
