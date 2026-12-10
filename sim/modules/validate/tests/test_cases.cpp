// The case catalogue: structural rules, the runners it needs, and - most importantly - that the
// checked-in analytic reference numbers really are the closed forms their derivations claim, as
// computed from each case's own parameters.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "netlab/ethernet/constants.hpp"
#include "netlab/rng/generator.hpp"
#include "netlab/validate/case.hpp"
#include "netlab/validate/opnet_export.hpp"
#include "netlab/validate/reference.hpp"
#include "netlab/validate/runner.hpp"

#include "case_rip_convergence.hpp"

using namespace netlab;
using namespace netlab::validate;
using Catch::Matchers::WithinRel;

namespace {

std::filesystem::path reference_root() { return std::filesystem::path(NETLAB_VALIDATE_REFERENCE_DIR); }

// The closed forms, written out here a second time and independently of the data files, so a
// hand-edited reference number cannot silently drift away from its derivation.
std::map<std::string, double> closed_forms(const ValidationCase& c) {
    const Params& p = c.model.params;
    std::map<std::string, double> out;
    if (c.id == "ptp-link-throughput-delay") {
        const double bits = p.at("packet_bits");
        out["l1|point-to-point.throughput (bits/sec) -->|sum-per-time"] = bits / p.at("interval_s");
        out["r1.sink|Traffic Sink.End-to-End Delay (seconds)|mean"] = bits / p.at("link_rate_bps") + p.at("prop_delay_s");
    } else if (c.id == "mm1-queue") {
        const double lambda = p.at("lambda");
        const double size = p.at("mean_size_bits");
        const double mu = p.at("service_rate_bps") / size;
        out["srv.sink|Traffic Sink.End-to-End Delay (seconds)|mean"] = 1.0 / (mu - lambda) + p.at("stream_delay_s");
        out["srv.sink|Traffic Sink.Traffic Received (bits/sec)|sum-per-time"] = lambda * size;
        out["srv.sink|Traffic Sink.Traffic Received (packets/sec)|sum-per-time"] = lambda;
        // Little's law: the mean number in the system is lambda times the mean time spent in it,
        // and the time in the system here includes the 1 ms stream, exactly as the delay reference
        // does. For M/M/1 that is rho/(1-rho) plus lambda * the stream delay.
        out["mm1|Harness.Mean number in system (packets)|time-average"] =
            lambda * (1.0 / (mu - lambda) + p.at("stream_delay_s"));
    } else if (c.id == "eth-coax-bus-csmacd") {
        // Every number recomputed from the case's own parameters, independently of the file.
        const double payload = p.at("payload_bits");
        const double rate = p.at("data_rate_bps");
        const double frame = payload + static_cast<double>(ethernet::kMacHeaderSize);
        out["(global)|Ethcoax.Delay (sec)|mean"] = frame / rate + p.at("tap_delay_s");
        out["s0.mac|Ethcoax.Load (bits/sec)|sum-per-time"] = payload / p.at("interval_s");
        out["s1.mac|Ethcoax.Traffic Received (bits/sec)|sum-per-time"] = payload / p.at("interval_s");
        out["s0.mac|Ethcoax.Transmission Attempts|mean"] = 1.0;
    } else if (c.id == "rip-convergence") {
        // Recomputed here from the parameters by a route that does not call the case's own
        // helpers: a line of R routers, link k (1-based) joining r(k-1) and r(k), link `broken`
        // failed. Everything below is integer arithmetic.
        const auto routers = static_cast<int>(p.at("routers"));
        const auto broken = static_cast<int>(p.at("break_link"));
        const double window = c.duration_s - c.warmup_s;
        const double rounds = window / p.at("update_interval_s");
        // The hop count router i holds for link k before the break, and after it.
        const auto pre = [&](int i, int k) {
            if (i == k - 1 || i == k) return 0.0;
            return i < k - 1 ? static_cast<double>(k - 1 - i) : static_cast<double>(i - k);
        };
        const auto post = [&](int i, int k) {
            if (k == broken) return kRipAbsentMetric;                   // the failed link itself
            if ((i < broken) != (k < broken)) return kRipAbsentMetric;  // across the partition
            return pre(i, k);
        };
        // The mid-run table: the failed link's own connected route is gone at both of its
        // routers, a prefix on the router's own side of the partition is untouched, and an
        // unreachable prefix is RIP's infinity where the router was TOLD about the break and
        // absent where it detected the failure itself.
        const auto mid = [&](int i, int k) {
            if (k == i || k == i + 1) return k == broken ? kRipAbsentMetric : 0.0;
            if (k != broken && (i < broken) == (k < broken)) return pre(i, k);
            return (i == broken - 1 || i == broken) ? kRipAbsentMetric : kRipPoisonMetric;
        };
        // How many interfaces router i has (1 at the two ends, 2 inside), how many of them still
        // carry traffic, and how many entries its post-break route table holds.
        const auto ifaces = [&](int i) { return (i >= 1 ? 1 : 0) + (i + 1 <= routers - 1 ? 1 : 0); };
        const auto live = [&](int i) {
            int n = 0;
            if (i >= 1 && i != broken) ++n;
            if (i + 1 <= routers - 1 && i + 1 != broken) ++n;
            return n;
        };
        const auto entries = [&](int i) {
            int n = ifaces(i);  // a connected entry always stays, poisoned or not
            for (int k = 1; k <= routers - 1; ++k) {
                if (k == i || k == i + 1) continue;  // already counted as connected
                if (post(i, k) != kRipAbsentMetric) ++n;
            }
            return n;
        };
        const auto bits = [&](int e) { return 32.0 + 160.0 * static_cast<double>(e); };
        double sent = 0, recv = 0;
        for (int i = 0; i < routers; ++i) sent += static_cast<double>(ifaces(i)) * bits(entries(i));
        for (int k = 1; k <= routers - 1; ++k) {
            if (k == broken) continue;
            recv += bits(entries(k - 1)) + bits(entries(k));
        }
        out["(global)|RIP.Traffic Sent (bits/sec)|sum-per-time"] = sent * rounds / window;
        out["(global)|RIP.Traffic Received (bits/sec)|sum-per-time"] = recv * rounds / window;
        for (int i : {0, 1, 3})
            out["r" + std::to_string(i) + ".rip|RIP.Traffic Sent (packets/sec)|sum"] =
                static_cast<double>(ifaces(i)) * rounds;
        for (int i : {0, 4})
            out["r" + std::to_string(i) + ".rip|RIP.Traffic Received (packets/sec)|sum"] =
                static_cast<double>(live(i)) * rounds;
        for (int i = 0; i < routers; ++i)
            for (int k = 1; k <= routers - 1; ++k) {
                // The reference numbers its links from ZERO, so link k carries 192.0.(k-1).0/24.
                // Spelled out here rather than taken from rip_link_prefix(), because this routine
                // exists to recompute the case by a second route.
                const std::string prefix = "192.0." + std::to_string(k - 1) + ".0/24";
                out["r" + std::to_string(i) + ".ip|Harness.FIB metric " + prefix + " (pre-break)|last"] =
                    pre(i, k);
                out["r" + std::to_string(i) + ".ip|Harness.FIB metric " + prefix + " (poisoned)|last"] =
                    mid(i, k);
                out["r" + std::to_string(i) + ".ip|Harness.FIB metric " + prefix + " (post-break)|last"] =
                    post(i, k);
            }
        // The MIDDLE router's convergence time is the only one of the five with a closed form,
        // and it is one the harness can check: r2 is one hop from both neighbours, each
        // neighbour's first update carries that neighbour's connected prefix, and a route is
        // installed the instant the update carrying it arrives (MEASURED on the reference side:
        // 40 one-hop observations, mean lag +0.00012 s, worst 0.00054 s - see analytic.ref's
        // `meta r2-convergence-time`). So the reduction is max of two independent uniform(a, b)
        // start times, whose mean is a + (b - a) * 2/3. Written from the start-time support
        // rather than from the number 8.333 so that a change to the support moves it.
        {
            constexpr double start_lo = 5.0, start_hi = 10.0;  // sim/docs/spec-rip.md, set explicitly
            const int middle = routers / 2;
            // Only true for the middle router of an odd line, which is what this case is; any
            // other router is more than one hop from something it learns.
            REQUIRE(routers % 2 == 1);
            REQUIRE(middle == 2);
            out["r" + std::to_string(middle) + ".ip|Harness.RIP convergence time (pre-break)|last"] =
                start_lo + (start_hi - start_lo) * 2.0 / 3.0;
        }
    } else if (c.id == "aloha-bus-collisions") {
        const double g = p.at("offered_load_g");
        const double tx = p.at("packet_bits") / p.at("data_rate_bps");
        out["mon.rx.channel [0]|bus receiver.throughput (packets/sec)|sum-per-time"] = g * std::exp(-2.0 * g) / tx;
        out["mon.rx.channel [0]|bus receiver.packet loss ratio|mean"] = 1.0 - std::exp(-2.0 * g);
    }
    return out;
}

ValidationCase minimal() {
    ValidationCase c;
    c.id = "demo";
    c.title = "demo";
    c.model.builder = "ptp-link";
    c.seeds = {1, 2};
    c.duration_s = 10;
    c.warmup_s = 1;
    StatTarget t;
    t.key = StatKey{"o", "n", Reduction::Mean};
    t.band = EquivalenceBand{.relative = 0.01};
    c.stats = {t};
    return c;
}

}  // namespace

TEST_CASE("the catalogue holds the expected cases and every one of them is well formed", "[validate][cases]") {
    const CaseCatalogue cat = builtin_cases();
    std::vector<std::string> ids;
    for (const auto& c : cat.all()) ids.push_back(c.id);
    CHECK(ids == std::vector<std::string>{"aloha-bus-collisions", "eth-coax-bus-csmacd", "ip-forward-chain",
                                          "mm1-queue", "ptp-link-throughput-delay", "rip-convergence",
                                          "tcp-transfer"});
    std::size_t ready = 0, pending = 0;
    for (const auto& c : cat.all()) {
        INFO(c.id);
        REQUIRE(c.validate().has_value());
        CHECK_FALSE(c.title.empty());
        CHECK_FALSE(c.description.empty());
        CHECK_FALSE(c.stats.empty());
        for (const auto& t : c.stats) {
            INFO(t.key.to_string());
            CHECK_FALSE(t.title.empty());
            CHECK_FALSE(t.unit.empty());
            CHECK(t.band.declared());
            // Every statistic must name its counterpart on the reference side, otherwise the
            // OPNET capture cannot be reproduced later - unless it is a number the harness derives
            // from several statistics, which has no single counterpart and must say so.
            // Every statistic must either name its counterpart on the reference side or say why it
            // has none: it is a number the harness derives from several statistics, or the
            // reference simulator does not register it at all.
            if (t.derived || t.opnet_unreachable) {
                CHECK_FALSE(t.comment.empty());
                CHECK(t.opnet_pattern.empty());
            } else {
                CHECK_FALSE(t.opnet_pattern.empty());
            }
        }
        if (c.state == CaseState::Pending) {
            ++pending;
            CHECK_FALSE(c.blocked_by.empty());
            // A pending case exists precisely so that the work it needs is written down.
            CHECK(c.description.find("Enable by") != std::string::npos);
        } else {
            ++ready;
            CHECK(c.seeds.size() >= 3);
            CHECK(c.duration_s > c.warmup_s);
            CHECK_FALSE(c.opnet_note.empty());
        }
    }
    CHECK(ready == 5);
    CHECK(pending == 2);
    CHECK(cat.find("no-such-case") == nullptr);
}

TEST_CASE("every ready case has a runner, every pending case names the module it waits for",
          "[validate][cases]") {
    const CaseCatalogue cat = builtin_cases();
    const RunnerRegistry runners = builtin_runners();
    for (const auto& c : cat.all()) {
        INFO(c.id);
        if (c.state == CaseState::Ready) {
            REQUIRE(c.model.kind == ModelKind::Builtin);
            CHECK(runners.find(c.model.builder) != nullptr);
        } else {
            // A pending case deliberately names a runner that does not exist yet.
            CHECK(runners.find(c.model.builder) == nullptr);
            CHECK(c.blocked_by.find("module") != std::string::npos);
        }
    }
    CHECK(runners.names() ==
          std::vector<std::string>{"aloha-bus", "eth-coax-bus", "mm1-queue", "nlm", "ptp-link",
                                   "rip-convergence"});
}

TEST_CASE("the checked-in analytic numbers are the closed forms of the case parameters",
          "[validate][cases]") {
    const CaseCatalogue cat = builtin_cases();
    std::size_t checked = 0;
    for (const auto& c : cat.all()) {
        const auto expected = closed_forms(c);
        if (expected.empty()) {
            CHECK(c.state == CaseState::Pending);
            continue;
        }
        auto bundle = load_reference_bundle(reference_root(), c.id);
        REQUIRE(bundle.has_value());
        REQUIRE(bundle->analytic.has_value());
        // Every statistic the case declares either has a closed form recomputed above, or says in
        // its own comment that it has none. A statistic that quietly fell out of this routine
        // would be a compared number with nothing independent behind it.
        CHECK(expected.size() <= c.stats.size());
        for (const StatTarget& t : c.stats) {
            INFO(c.id << " / " << t.key.to_string());
            CHECK((expected.find(t.key.to_string()) != expected.end()) ==
                  !t.comment.starts_with("no closed form"));
        }
        for (const auto& [key, value] : expected) {
            INFO(c.id << " / " << key);
            const ReferenceEntry* e = bundle->analytic->find(key);
            REQUIRE(e != nullptr);
            REQUIRE(e->value.has_value());
            CHECK_THAT(*e->value, WithinRel(value, 1e-14));
            ++checked;
        }
    }
    // 80 = ptp-link-throughput-delay 2 + mm1-queue 4 + aloha-bus-collisions 2 +
    // eth-coax-bus-csmacd 4 + rip-convergence 68 (67 exact numbers plus r2's convergence-time
    // mean, which 2026-12-10 showed to have a closed form after all). Raising it is how a closed
    // form that silently stopped being recomputed here gets noticed.
    CHECK(checked == 80);
}

TEST_CASE("the coax case's captured reference is paired with our seeds and exact",
          "[validate][cases][opnet]") {
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase* c = cat.find("eth-coax-bus-csmacd");
    REQUIRE(c != nullptr);

    // This is the first case whose reference numbers come from the reference simulator instead of
    // from a closed form, and the capture route is part of the claim rather than an implementation
    // detail: one run per seed of the case's OWN seed list, recorded through a probe file - the
    // only route that reaches a statistic the reference registers locally.
    CHECK(c->opnet_scenario == "NETLAB-ethcoax4");
    CHECK(c->opnet_probe == "NETLAB-ethcoax4");
    CHECK_FALSE(c->opnet_record_gstats);
    for (const auto& t : c->stats) {
        INFO(t.key.to_string());
        // MEASURED: a local statistic is named <subnet>.<node>.<module>.<group>.<statistic> when
        // the probe names a module, so a pattern for a local statistic has to carry the module.
        // Dropping it is the one mistake that makes a pattern match nothing, and a pattern that
        // matches nothing is where a silent zero would come from.
        if (t.opnet_pattern.rfind("...", 0) == 0)
            CHECK(t.opnet_pattern.find(".mac.Ethcoax.") != std::string::npos);
        else
            CHECK(t.opnet_pattern == "Ethcoax.Delay (sec)");
    }

    // The delay band is sized from the ARITHMETIC and not from the margin the capture happened to
    // leave: both sides form the frame delay as the difference of two absolute simulation times
    // held as doubles, so one sample carries up to ulp(t) of rounding error and the difference of
    // the two window means at most 2 * ulp(duration_s). Pinned here because the bound grows with
    // the run: a case that is later lengthened must not keep a band derived for a shorter one.
    // See sim/docs/validation.md section 6, "Where the 6.9e-16 s comes from".
    {
        const StatTarget* delay = c->find_stat("(global)|Ethcoax.Delay (sec)|mean");
        REQUIRE(delay != nullptr);
        const double ulp_t =
            std::nextafter(c->duration_s, std::numeric_limits<double>::infinity()) - c->duration_s;
        CHECK(ulp_t > 0);
        CHECK(delay->band.absolute >= 2 * ulp_t);
        // No relative term: the noise is ulp(TIME) and has nothing to do with the size of the
        // delay, so a relative band would be the wrong shape even where it is numerically inert.
        CHECK(delay->band.relative == 0.0);
        // ... and it still refuses a difference our own picosecond time grid could represent.
        CHECK(delay->band.absolute < 1e-12);
    }

    auto bundle = load_reference_bundle(reference_root(), c->id);
    REQUIRE(bundle.has_value());
    // The captured file is the evidence this case now rests on: if it is renamed, deleted or
    // emptied the case silently falls back to its analytic reference, which is exactly the
    // regression this check exists for.
    REQUIRE(bundle->opnet.has_value());
    CHECK(bundle->opnet->kind == ReferenceKind::Opnet);

    const auto forms = closed_forms(*c);
    REQUIRE(forms.size() == c->stats.size());
    for (const auto& t : c->stats) {
        const std::string key = t.key.to_string();
        INFO(key);
        const ReferenceEntry* e = bundle->opnet->find(key);
        REQUIRE(e != nullptr);
        // Paired replications: one reference run per seed of ours, the same seeds in the same
        // order. Unpaired samples would still compare, but the claim would be weaker than it
        // reads.
        std::vector<std::uint64_t> seeds;
        for (const auto& [seed, v] : e->samples) seeds.push_back(seed);
        CHECK(seeds == c->seeds);
        // Every captured replication is inside the case's own equivalence band of the number the
        // case derives from its parameters. This is the 1:1 claim for this operating point, and
        // it is checked per seed rather than on the mean so that a single disagreeing run cannot
        // be averaged away.
        const double expect = forms.at(key);
        const double tol = t.band.half_width(expect);
        REQUIRE(tol > 0);
        for (const auto& [seed, v] : e->samples) {
            INFO("seed " << seed << ": reference " << v << " vs closed form " << expect);
            CHECK(std::abs(v - expect) <= tol);
        }
    }
}

TEST_CASE("a case definition that cannot be compared is refused", "[validate][cases]") {
    CHECK(minimal().validate().has_value());

    const auto bad = [](auto mutate) {
        ValidationCase c = minimal();
        mutate(c);
        auto r = c.validate();
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::InvalidArgument);
        return r.error().message;
    };

    CHECK(bad([](ValidationCase& c) { c.id = "Not Lowercase"; }).find("[a-z0-9-]") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.id.clear(); }).find("no id") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.title.clear(); }).find("title") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats.clear(); }).find("compares no statistic") != std::string::npos);
    // A single run of a stochastic model proves nothing, so one seed is a definition error.
    CHECK(bad([](ValidationCase& c) { c.seeds = {1}; }).find("at least two seeds") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.seeds = {1, 1}; }).find("repeats a seed") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.warmup_s = c.duration_s; }).find("duration") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.level = 1.0; }).find("confidence level") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.partitions = 0; }).find("partitions") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.model.builder.clear(); }).find("builder") != std::string::npos);
    CHECK(bad([](ValidationCase& c) {
              c.model.kind = ModelKind::Nlm;
          }).find(".nlm") != std::string::npos);
    // No band means no equivalence test, which means the case can never reach a positive verdict.
    CHECK(bad([](ValidationCase& c) { c.stats[0].band = EquivalenceBand{}; }).find("equivalence band") !=
          std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats[0].band = EquivalenceBand{.absolute = -1, .relative = 0.01}; }).find("negative") !=
          std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats.push_back(c.stats[0]); }).find("twice") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats[0].key.owner = "has|pipe"; }).find("'|'") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats[0].key.name = "has\"quote"; }).find("'\"'") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats[0].key.name = "has\nnewline"; }).find("one line") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats[0].key.name.clear(); }).find("empty owner or name") !=
          std::string::npos);
    CHECK(bad([](ValidationCase& c) {
              c.state = CaseState::Pending;
              c.blocked_by.clear();
          }).find("what blocks it") != std::string::npos);

    SECTION("a pending case may skip the run-related rules") {
        ValidationCase c = minimal();
        c.state = CaseState::Pending;
        c.blocked_by = "the fictional module";
        c.seeds.clear();
        c.duration_s = 0;
        CHECK(c.validate().has_value());
    }
    SECTION("the catalogue refuses duplicates and keeps itself sorted") {
        CaseCatalogue cat;
        REQUIRE(cat.add(minimal()).has_value());
        CHECK_FALSE(cat.add(minimal()).has_value());
        ValidationCase other = minimal();
        other.id = "aaa";
        REQUIRE(cat.add(other).has_value());
        CHECK(cat.all()[0].id == "aaa");
        CHECK(cat.all()[1].id == "demo");
        CHECK(cat.find("demo") != nullptr);
    }
    SECTION("window and lookup helpers") {
        const ValidationCase c = minimal();
        CHECK(c.window().start == SimTime::from_seconds(1));
        CHECK(c.window().end == SimTime::from_seconds(10));
        CHECK_THAT(c.window().length_s(), WithinRel(9.0, 1e-12));
        CHECK(c.find_stat("o|n|mean") != nullptr);
        CHECK(c.find_stat("o|n|sum") == nullptr);
    }
    SECTION("parameter lookup") {
        const Params p{{"a", 1.5}};
        CHECK(param_or(p, "a", 9.0) == 1.5);
        CHECK(param_or(p, "b", 9.0) == 9.0);
        CHECK(param(p, "a").has_value());
        auto missing = param(p, "b");
        REQUIRE_FALSE(missing.has_value());
        CHECK(missing.error().message.find("'b'") != std::string::npos);
    }
}

TEST_CASE("the statistic names we compare are the attested spellings", "[validate][cases]") {
    // The whole point of using the reference simulator's own spellings is that a captured export
    // lines up with our owners and names without a translation table. A near miss - "(sec)" where
    // the standard sink registers "(seconds)" - would make the pattern match nothing in a real
    // export and the first capture abort with NotFound, and it would publish one statistic of ours
    // under two names. These are the spellings read off the installed standard models (read-only,
    // ~/opnet_std/std: base/sink.pr.c registers the five sink statistics local and global,
    // traf_gen/simple_source.pr.m the two generator ones), so a new case cannot reintroduce one.
    const std::vector<std::string> attested{
        "Traffic Sink.Traffic Received (bits)",
        "Traffic Sink.Traffic Received (bits/sec)",
        "Traffic Sink.Traffic Received (packets)",
        "Traffic Sink.Traffic Received (packets/sec)",
        "Traffic Sink.End-to-End Delay (seconds)",
        "Generator.Traffic Sent (bits)",
        "Generator.Traffic Sent (bits/sec)",
        "Generator.Traffic Sent (packets)",
        "Generator.Traffic Sent (packets/sec)",
    };
    const auto is_attested = [&](const std::string& name) {
        return std::find(attested.begin(), attested.end(), name) != attested.end();
    };
    const auto guarded = [](const std::string& name) {
        return name.starts_with("Traffic Sink.") || name.starts_with("Generator.");
    };

    std::size_t checked = 0;
    for (const auto& c : builtin_cases().all())
        for (const auto& t : c.stats) {
            if (guarded(t.key.name)) {
                INFO(c.id << " / " << t.key.to_string());
                CHECK(is_attested(t.key.name));
                ++checked;
            }
            // The same for the reference-side pattern: its last items are owner-qualified, so
            // check the tail that starts at the guarded prefix.
            for (const char* prefix : {"Traffic Sink.", "Generator."}) {
                const std::size_t at = t.opnet_pattern.find(prefix);
                if (at == std::string::npos) continue;
                const std::string tail = t.opnet_pattern.substr(at);
                INFO(c.id << " / pattern " << t.opnet_pattern);
                CHECK(is_attested(tail));
                ++checked;
            }
        }
    CHECK(checked >= 6);  // the ready cases alone contribute this many
}

TEST_CASE("a reference-side pattern that selects everything is refused", "[validate][cases]") {
    // `op_cvov -vector_data` aborts when asked for every vector, so a case may not declare a
    // pattern that selects everything - the capture script refuses the same patterns, and catching
    // it in the case definition means it can never be written that way.
    CHECK(pattern_selects_everything("*"));
    CHECK(pattern_selects_everything("..."));
    CHECK(pattern_selects_everything("...*..."));
    CHECK(pattern_selects_everything("...*.*..."));
    CHECK(pattern_selects_everything("*.*"));
    CHECK_FALSE(pattern_selects_everything("Ethcoax.Delay (sec)"));
    CHECK_FALSE(pattern_selects_everything("...sink.Traffic Sink.End-to-End Delay (seconds)"));
    CHECK_FALSE(pattern_selects_everything("top.*.sink"));

    ValidationCase c = minimal();
    c.stats[0].opnet_pattern = "...";
    auto r = c.validate();
    REQUIRE_FALSE(r.has_value());
    INFO(r.error().message);
    CHECK(r.error().message.find("selects every statistic") != std::string::npos);
    c.stats[0].opnet_pattern = "a.b.c";
    CHECK(c.validate().has_value());
}

TEST_CASE("a statistic with no reachable reference counterpart must say so", "[validate][cases]") {
    // A statistic the reference simulator does not register at all cannot be captured. A case may
    // still compare it against theory, but it has to declare that rather than leave the pattern
    // empty silently. (Being an OPC_STAT_LOCAL statistic is not such a case: the probe route
    // reaches those. No shipped case uses this flag any more; the rule is still enforced.)
    ValidationCase c = minimal();
    c.stats[0].opnet_pattern.clear();
    c.stats[0].opnet_unreachable = true;
    auto no_reason = c.validate();
    REQUIRE_FALSE(no_reason.has_value());
    INFO(no_reason.error().message);
    CHECK(no_reason.error().message.find("without saying") != std::string::npos);

    c.stats[0].comment = "the reference model does not register this statistic at all";
    CHECK(c.validate().has_value());

    c.stats[0].opnet_pattern = "a.b";
    auto both = c.validate();
    REQUIRE_FALSE(both.has_value());
    INFO(both.error().message);
    CHECK(both.error().message.find("still") != std::string::npos);

    c.stats[0].opnet_pattern.clear();
    c.stats[0].derived = true;
    auto derived_too = c.validate();
    REQUIRE_FALSE(derived_too.has_value());
    CHECK(derived_too.error().message.find("cannot be both") != std::string::npos);
}

TEST_CASE("the poisoned snapshot tells a held metric-16 route apart from an absent one",
          "[validate][cases][rip]") {
    // The state the break propagates INTO, which the final table has already lost. Checked
    // against the shape of a line rather than against the reference file: the point of these
    // assertions is that the closed form says what the capture measured, not the other way round.
    constexpr std::size_t R = 5, B = 2;  // r0..r4, the r1-r2 link fails

    SECTION("the two routers that own an end of the broken link are the detectors") {
        CHECK_FALSE(rip_hears_poison(R, B - 1, B));  // r1
        CHECK_FALSE(rip_hears_poison(R, B, B));      // r2
        CHECK(rip_hears_poison(R, 0, B));
        CHECK(rip_hears_poison(R, 3, B));
        CHECK(rip_hears_poison(R, 4, B));
    }

    SECTION("the whole table, router by router") {
        // One row per router: the metric it holds for links 1..4 at the mid-run snapshot.
        const double expect[R][R - 1] = {
            {0, 16, 16, 16},  // r0: its own link, then everything behind the break, poisoned
            {0, -1, -1, -1},  // r1: a detector - the dead link's own route and the far side go
            {-1, -1, 0, 1},   // r2: the other detector, keeping its own side untouched
            {16, 16, 0, 0},   // r3: told, so it holds infinity for the far side
            {16, 16, 1, 0},   // r4: told as well, two hops out
        };
        for (std::size_t i = 0; i < R; ++i)
            for (std::size_t link = 1; link <= R - 1; ++link) {
                INFO("r" << i << " -> " << rip_link_prefix(link));
                CHECK(rip_metric_poisoned(R, i, link, B) == expect[i][link - 1]);
            }
    }

    SECTION("a poisoned route is held and an absent one is not, and the two never collide") {
        // kRipPoisonMetric must stay outside the ordinary metric range and away from the absent
        // marker, or "unreachable but still in the table" and "not in the table" become the same
        // number and the snapshot stops saying anything.
        CHECK(kRipPoisonMetric != kRipAbsentMetric);
        CHECK(kRipPoisonMetric > static_cast<double>(R - 1));
        CHECK(kRipAbsentMetric < 0.0);
        for (std::size_t i = 0; i < R; ++i)
            for (std::size_t link = 1; link <= R - 1; ++link) {
                const double m = rip_metric_poisoned(R, i, link, B);
                CHECK((m == kRipAbsentMetric || m == kRipPoisonMetric ||
                       (m >= 0.0 && m <= static_cast<double>(R - 1))));
            }
    }

    SECTION("every prefix that survives the break was already right before it") {
        // The mid-run table may differ from the pre-break one only by the break: a prefix the
        // router can still reach keeps the hop count it had, so a stray re-computation here
        // cannot hide behind the partition.
        for (std::size_t i = 0; i < R; ++i)
            for (std::size_t link = 1; link <= R - 1; ++link) {
                const double m = rip_metric_poisoned(R, i, link, B);
                if (m == kRipAbsentMetric || m == kRipPoisonMetric) continue;
                INFO("r" << i << " -> " << rip_link_prefix(link));
                CHECK(m == rip_metric_pre_break(R, i, link));
                CHECK(m == rip_metric_post_break(R, i, link, B));
            }
    }

    SECTION("the snapshot tags are the ones the reference staging files carry") {
        // These strings are a contract with the capture scripts: the tag in a staging file's
        // #@snapshot is matched against the tail of the statistic name.
        CHECK(rip_snapshot_tag(RipSnapshot::PreBreak) == "pre-break");
        CHECK(rip_snapshot_tag(RipSnapshot::Poisoned) == "poisoned");
        CHECK(rip_snapshot_tag(RipSnapshot::PostBreak) == "post-break");
        CHECK(rip_fib_metric_key(3, 2, RipSnapshot::Poisoned) ==
              "r3.ip|Harness.FIB metric 192.0.1.0/24 (poisoned)|last");
        CHECK(rip_poison_time_key(4) == "r4.ip|Harness.RIP convergence time (poisoned)|last");
    }

    SECTION("a line of three, broken in the middle, has no hearer on one side") {
        // The smallest topology this arithmetic has to survive: r0-r1-r2 with link 2 broken
        // leaves r1 and r2 as the detectors and r0 as the only router that is told.
        CHECK(rip_hears_poison(3, 0, 2));
        CHECK(rip_metric_poisoned(3, 0, 1, 2) == 0.0);
        CHECK(rip_metric_poisoned(3, 0, 2, 2) == kRipPoisonMetric);
        CHECK(rip_metric_poisoned(3, 1, 2, 2) == kRipAbsentMetric);
        CHECK(rip_metric_poisoned(3, 2, 1, 2) == kRipAbsentMetric);
        CHECK(rip_metric_poisoned(3, 2, 2, 2) == kRipAbsentMetric);
    }

    SECTION("the snapshot instant sits inside the interval in which the state is held") {
        // The whole comparison depends on reading the table while every router still holds the
        // poisoned entry. MEASURED on the reference side: a route is flushed exactly 60 s after
        // it was poisoned, and the news takes one uniform(1, 5) s delay per hop. So the snapshot
        // must be later than the slowest arrival and earlier than the earliest flush.
        const CaseCatalogue cat = builtin_cases();
        const ValidationCase* c = cat.find("rip-convergence");
        REQUIRE(c != nullptr);
        const double break_time = c->model.params.at("break_time_s");
        const double snap = c->model.params.at("poison_snapshot_s");
        constexpr double kDelayLo = 1.0, kDelayHi = 5.0, kRouteTimeout = 60.0;
        const double hops = 2.0;  // r4 is the furthest router from the broken link
        CHECK(snap > break_time + hops * kDelayHi);
        CHECK(snap < break_time + kDelayLo + kRouteTimeout);
        // And it must not reach into the measurement window, or the snapshot runs would be
        // comparing a different interval from the statistics runs.
        CHECK(snap < c->warmup_s);
        CHECK(snap > c->model.params.at("snapshot_s"));
    }
}

// ================================================================================================
// The seed lattice: the gate, its scope, and the captured reference it was found in
// ================================================================================================

TEST_CASE("an arithmetic seed list is refused for a case with a reference scenario",
          "[validate][cases][lattice]") {
    // The list that caused all this is NOT an arithmetic progression - it steps 9000 once and
    // 8000 eighteen times - so what is detected is a RUN. The first version of this check tested
    // the whole list and let the real list through; that is why the run form is the one here.
    const std::vector<std::uint64_t> the_real_one{1,     9001,  17001,  25001,  33001,  41001,  49001,
                                                  57001, 65001, 73001,  81001,  89001,  97001,  105001,
                                                  113001, 121001, 129001, 137001, 145001, 153001};
    CHECK(longest_arithmetic_run(the_real_one) == 18);
    CHECK(seeds_contain_arithmetic_run(the_real_one));
    CHECK(seeds_contain_arithmetic_run({1001, 1002, 1003, 1004, 1005}));  // consecutive: a step of 1
    CHECK(seeds_contain_arithmetic_run({50, 40, 30, 20, 10}));            // descending counts too
    CHECK_FALSE(seeds_contain_arithmetic_run({1, 2, 3}));                 // three terms, two steps
    CHECK_FALSE(seeds_contain_arithmetic_run({1, 2, 3, 4}));              // four terms, three steps
    CHECK_FALSE(seeds_contain_arithmetic_run({1415, 9265, 3589, 7932, 3846}));
    CHECK_FALSE(seeds_contain_arithmetic_run({1, 2, 3, 5, 8, 13}));

    ValidationCase c = minimal();
    c.seeds = the_real_one;
    // Without a reference scenario the gate does not bind: our own generator shows no lattice on
    // such a list, which the next test measures.
    CHECK(c.validate().has_value());
    c.opnet_scenario = "SOMENET";
    auto refused = c.validate();
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().message.find("arithmetic ladder") != std::string::npos);
    CHECK(refused.error().message.find("19 of its seeds") != std::string::npos);
    // The escape hatch is an argument, not a flag.
    c.seeds_arithmetic_ok = "every compared statistic here is a constant";
    CHECK(c.validate().has_value());
    // ... and a list with no arithmetic structure needs no argument.
    c.seeds_arithmetic_ok.clear();
    c.seeds = {1415, 9265, 3589, 7932, 3846};
    CHECK(c.validate().has_value());

    SECTION("the shipped cases are on the right side of it") {
        const CaseCatalogue cat = builtin_cases();
        const ValidationCase* rip = cat.find("rip-convergence");
        REQUIRE(rip != nullptr);
        // The case this gate was written for. Its list must stay structureless AND must not carry
        // an excuse: it compares five random quantities, so the excuse would be false.
        CHECK_FALSE(seeds_contain_arithmetic_run(rip->seeds));
        CHECK(rip->seeds_arithmetic_ok.empty());
        const ValidationCase* eth = cat.find("eth-coax-bus-csmacd");
        REQUIRE(eth != nullptr);
        CHECK(seeds_contain_arithmetic_run(eth->seeds));
        CHECK_FALSE(eth->seeds_arithmetic_ok.empty());
    }
}

TEST_CASE("our own first draw is not a lattice over the seed list that latticed theirs",
          "[validate][cases][lattice]") {
    // This is what limits the gate above to cases with a reference scenario, and it is a
    // measurement rather than an assumption. Our generator is xoshiro256** seeded through
    // splitmix64, and a case's per-process stream is Rng(seed, (node << 32) | module, counter) -
    // see process::Module. Over the arithmetic list that made the reference's start times an
    // arithmetic progression, our first draw of every stream must show no ladder at all.
    const std::vector<std::uint64_t> arithmetic{1,     9001,  17001,  25001,  33001,  41001,  49001,
                                                57001, 65001, 73001,  81001,  89001,  97001,  105001,
                                                113001, 121001, 129001, 137001, 145001, 153001};
    REQUIRE(seeds_contain_arithmetic_run(arithmetic));
    for (std::uint64_t node = 0; node < 5; ++node) {
        std::vector<double> first;
        for (std::uint64_t seed : arithmetic) {
            rng::Rng r(seed, (node << 32) | 3u, 0);
            first.push_back(r.uniform01());
        }
        INFO("node " << node);
        const LatticeSignature l = lattice_signature(first);
        CHECK(l.applicable);
        CHECK_FALSE(l.detected);
        // And the draws cover their support the way a sample does: the largest gap between
        // adjacent order statistics stays under the 0.30 the seed criterion of
        // sim/docs/validation.md 12.1 asks of the reference side. The reference's own worst
        // router on this list had 0.45.
        std::vector<double> sorted = first;
        std::sort(sorted.begin(), sorted.end());
        double worst = 1.0 - sorted.back() + sorted.front();
        for (std::size_t i = 1; i < sorted.size(); ++i) worst = std::max(worst, sorted[i] - sorted[i - 1]);
        CHECK(worst <= 0.30);
    }
}

TEST_CASE("the rip case's captured reference is paired with its seeds and exact on every one",
          "[validate][cases][opnet][rip]") {
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase* c = cat.find("rip-convergence");
    REQUIRE(c != nullptr);
    auto bundle = load_reference_bundle(reference_root(), c->id);
    REQUIRE(bundle.has_value());
    REQUIRE(bundle->opnet.has_value());

    // The seed list and the capture must be the same runs. This is the check that catches a
    // reference left behind by a seed-list change - which is exactly what the 2026-12-10
    // re-capture had to do, and doing it by hand is how a stale opnet.ref survives.
    std::vector<std::uint64_t> ours = c->seeds;
    std::sort(ours.begin(), ours.end());
    const auto& first = bundle->opnet->entries.begin()->second;
    std::vector<std::uint64_t> theirs;
    for (const auto& [seed, v] : first.samples) theirs.push_back(seed);
    std::sort(theirs.begin(), theirs.end());
    CHECK(theirs == ours);

    const auto forms = closed_forms(*c);
    std::size_t exact = 0, statistical = 0;
    for (const auto& t : c->stats) {
        const std::string key = t.key.to_string();
        INFO(key);
        const ReferenceEntry* e = bundle->opnet->find(key);
        REQUIRE(e != nullptr);
        CHECK(e->samples.size() == c->seeds.size());
        // "Exact" is not a property of the comment, it is a property of the CAPTURE: every seed
        // gave the same number. That is the claim the case makes about 67 of its 72 statistics,
        // and reading it off the data is what makes this check worth running.
        const bool constant = std::all_of(e->samples.begin(), e->samples.end(), [&](const auto& p) {
            return p.second == e->samples.front().second;
        });
        if (!constant) {
            ++statistical;
            // A sample with spread must not be sitting on an arithmetic ladder: that is the seed
            // lattice of sim/docs/validation.md 12.1, which is what the first capture of this
            // case was and what the re-capture replaced.
            std::vector<double> v;
            for (const auto& [seed, x] : e->samples) v.push_back(x);
            CHECK_FALSE(lattice_signature(v).detected);
            continue;
        }
        // Every exact statistic, checked per seed against the closed form rather than on the
        // mean: an exact number that disagreed on one seed must not be averaged away. This is
        // also the check that says the capture really is seed-independent where the case claims
        // it is.
        ++exact;
        const double expect = forms.at(key);
        const double tol = t.band.half_width(expect);
        REQUIRE(tol > 0);
        for (const auto& [seed, v] : e->samples) {
            INFO("seed " << seed << ": reference " << v << " vs closed form " << expect);
            CHECK(std::abs(v - expect) <= tol);
        }
    }
    // 67 exact (two global traffic figures, three message counts sent, two received, 60 table
    // metrics) and five convergence times. These two numbers are what the case CLAIMS; raising
    // either one is a deliberate act.
    CHECK(exact == 67);
    CHECK(statistical == 5);

    // And the one of those five that has a closed form is within the case's own band of it, on
    // BOTH sides. This is the only statistic of the case where the reference, our model and
    // theory meet; sim/docs/validation.md 12.2 derives it.
    const std::string r2 = "r2.ip|Harness.RIP convergence time (pre-break)|last";
    const ReferenceEntry* e2 = bundle->opnet->find(r2);
    REQUIRE(e2 != nullptr);
    std::vector<double> v2;
    for (const auto& [seed, x] : e2->samples) v2.push_back(x);
    auto s2 = summarize(v2);
    REQUIRE(s2.has_value());
    const double theory = forms.at(r2);
    const StatTarget* t2 = c->find_stat(r2);
    REQUIRE(t2 != nullptr);
    INFO("reference mean " << s2->mean << " vs closed form " << theory);
    CHECK(std::abs(s2->mean - theory) <= t2->band.half_width(theory));
    // The closed form is the maximum of two uniform(5, 10) draws, so the reference's own sample
    // has to live inside that support. A capture that strayed outside it would mean the start
    // times are not what the case says they are.
    CHECK(s2->min >= 5.0);
    CHECK(s2->max <= 10.0);
}

TEST_CASE("the rip case's note counts the capture channels it describes", "[validate][cases][rip]") {
    // The opnet_note is what `netlab-validate show rip-convergence` prints as the scenario's
    // description, and it said "six vector statistics" while the case declared seven for six
    // weeks. A count in prose that contradicts the case is worse than no count.
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase* c = cat.find("rip-convergence");
    REQUIRE(c != nullptr);
    std::size_t probe_collected = 0;
    for (const auto& t : c->stats)
        if (!t.opnet_pattern.empty()) ++probe_collected;
    CHECK(probe_collected == 7);
    static const char* const kNumber[] = {"zero", "one",  "two",   "three", "four",
                                          "five", "six",  "seven", "eight", "nine"};
    REQUIRE(probe_collected < 10);
    const std::string claim = std::string(kNumber[probe_collected]) + " vector statistics";
    INFO(c->opnet_note);
    CHECK(c->opnet_note.find(claim) != std::string::npos);
}
