// End to end: build the model, run our simulator over a seed list, extract the numbers, compare
// them with the checked-in reference numbers, and prove that the numbers do not depend on how the
// run was partitioned or threaded.
#include <unistd.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <string>

#include "netlab/validate/case.hpp"
#include "netlab/validate/reference.hpp"
#include "netlab/validate/report.hpp"
#include "netlab/validate/runner.hpp"

using namespace netlab;
using namespace netlab::validate;
using Catch::Matchers::WithinRel;

namespace {

namespace fs = std::filesystem;

fs::path shipped_reference_root() { return fs::path(NETLAB_VALIDATE_REFERENCE_DIR); }

fs::path work_dir(const char* name) {
    const auto p = fs::temp_directory_path() / ("netlab-validate-tests-" + std::to_string(::getpid())) / name;
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p;
}

RunOptions options(const char* name, const fs::path& reference_root) {
    RunOptions o;
    o.work_dir = work_dir(name);
    o.reference_root = reference_root;
    return o;
}

const ValidationCase& shipped(const CaseCatalogue& cat, const char* id) {
    const ValidationCase* c = cat.find(id);
    REQUIRE(c != nullptr);
    return *c;
}

// A faster variant of a shipped case: fewer seeds, a shorter horizon, and a band wide enough for
// the resulting noise. The reference numbers are the same closed forms, so the test still compares
// against theory and not against itself.
ValidationCase shrink(ValidationCase c, std::size_t seeds, double warmup_s, double duration_s, double band) {
    c.seeds.resize(seeds);
    c.warmup_s = warmup_s;
    c.duration_s = duration_s;
    for (auto& t : c.stats) t.band = EquivalenceBand{.absolute = t.band.absolute, .relative = band};
    return c;
}

void expect_pass(const CaseResult& r) {
    INFO(render_text(summarize_suite({r})));
    CHECK(r.verdict == Verdict::Pass);
    for (const auto& cmp : r.comparisons) {
        INFO(cmp.stat << ": " << cmp.note);
        CHECK(cmp.verdict == Verdict::Pass);
    }
}

}  // namespace

TEST_CASE("the point-to-point case reproduces its exact reference numbers", "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase& c = shipped(cat, "ptp-link-throughput-delay");
    auto r = run_case(c, builtin_runners(), options("e2e-ptp", shipped_reference_root()));
    REQUIRE(r.has_value());
    expect_pass(*r);
    REQUIRE(r->comparisons.size() == 2);
    for (const auto& cmp : r->comparisons) {
        CHECK(cmp.kind == ReferenceKind::Analytic);
        CHECK(cmp.ours.n == c.seeds.size());
        // Deterministic model: every seed gives the same number, so there is nothing to average.
        CHECK(cmp.ours.stddev == 0.0);
        CHECK(cmp.note.find("deterministic quantity") != std::string::npos);
    }
    CHECK_THAT(r->comparisons[0].ours.mean, WithinRel(100000.0, 1e-9));  // bits/s on the link
    CHECK_THAT(r->comparisons[1].ours.mean, WithinRel(0.003, 1e-9));     // end-to-end delay
    // The warning tells the reader this is theory, not a measurement of the reference simulator.
    CHECK(r->warnings.size() == 2);
    for (const auto& w : r->warnings) CHECK(w.find("analytic ground truth") != std::string::npos);
}

TEST_CASE("the M/M/1 case agrees with queueing theory", "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    // 10 seeds over a 1000 s window instead of 20 over 1800 s; the band is widened to match the
    // larger standard error (the shipped case keeps the tighter band).
    const ValidationCase c = shrink(shipped(cat, "mm1-queue"), 10, 100.0, 1100.0, 0.12);
    auto r = run_case(c, builtin_runners(), options("e2e-mm1", shipped_reference_root()));
    REQUIRE(r.has_value());
    expect_pass(*r);
    REQUIRE(r->comparisons.size() == 4);  // delay, bit rate, packet rate, mean number in system
    // The occupancy is a derived number: the runner computes it, so it exercises the hand-over
    // path as well as queueing theory. Little's law must hold between it and the sojourn time.
    const Comparison* delay = nullptr;
    const Comparison* occupancy = nullptr;
    const Comparison* rate = nullptr;
    for (const auto& cmp : r->comparisons) {
        if (cmp.stat.find("End-to-End Delay") != std::string::npos) delay = &cmp;
        if (cmp.stat.find("Mean number in system") != std::string::npos) occupancy = &cmp;
        if (cmp.stat.find("Received (packets/sec)") != std::string::npos) rate = &cmp;
    }
    REQUIRE(delay != nullptr);
    REQUIRE(occupancy != nullptr);
    REQUIRE(rate != nullptr);
    CHECK_THAT(occupancy->ours.mean, WithinRel(rate->ours.mean * delay->ours.mean, 0.02));
    for (const auto& cmp : r->comparisons) {
        CHECK(cmp.ours.n == 10);
        CHECK(cmp.ours.stddev > 0.0);  // a stochastic model: the replications must differ
        CHECK(cmp.equivalence_test.defined);
        CHECK(cmp.difference_test.defined);
    }
}

TEST_CASE("the shared-bus case agrees with the ALOHA formula", "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    ValidationCase c = shrink(shipped(cat, "aloha-bus-collisions"), 6, 5.0, 25.0, 0.08);
    c.model.params["stations"] = 40;  // fewer stations keeps the run short
    auto r = run_case(c, builtin_runners(), options("e2e-bus", shipped_reference_root()));
    REQUIRE(r.has_value());
    expect_pass(*r);
    REQUIRE(r->comparisons.size() == 2);
    // The loss ratio must be the lion's share of the offered load at G = 0.4, not a rounding
    // error: this is the check that collisions are really happening.
    const Comparison* loss = nullptr;
    for (const auto& cmp : r->comparisons)
        if (cmp.stat.find("packet loss ratio") != std::string::npos) loss = &cmp;
    REQUIRE(loss != nullptr);
    CHECK(loss->ours.mean > 0.4);
    CHECK(loss->ours.mean < 0.7);
}

TEST_CASE("a case can take its model from an .nlm file on disk", "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase& base = shipped(cat, "ptp-link-throughput-delay");

    // Run the built-in case once with the run directories kept: the builder leaves the serialised
    // model next to the results, which is the file the .nlm path then loads.
    RunOptions keep = options("e2e-nlm", shipped_reference_root());
    keep.keep_runs = true;
    auto first = run_case(base, builtin_runners(), keep);
    REQUIRE(first.has_value());
    const fs::path nlm = keep.work_dir / base.id / ("seed-" + std::to_string(base.seeds.front())) / "model.nlm";
    REQUIRE(fs::is_regular_file(nlm));
    CHECK(fs::file_size(nlm) > 0);

    ValidationCase from_file = base;
    from_file.model.kind = ModelKind::Nlm;
    from_file.model.nlm_path = nlm.string();
    from_file.model.scenario = "base";
    auto r = run_case(from_file, builtin_runners(), options("e2e-nlm-run", shipped_reference_root()));
    REQUIRE(r.has_value());
    expect_pass(*r);

    SECTION("a runner may hand over a number only for a statistic the case marks derived") {
        // Some analytic references need a quantity that is not a statistic of the model (the mean
        // number in an M/M/1 system, say). A runner can put it in RunOutcome::derived - but only
        // for a statistic the *case* declares derived. Anything else would let a runner report a
        // number the simulator never recorded as if it were a measurement.
        RunOutcome o;
        o.seed = base.seeds.front();
        o.dir = keep.work_dir / base.id / ("seed-" + std::to_string(base.seeds.front()));
        o.derived[base.stats[1].key.to_string()] = 42.0;

        ValidationCase declared = base;
        declared.stats[1].derived = true;
        auto m = measure_run(declared, o);
        REQUIRE(m.has_value());
        CHECK(m->at(base.stats[1].key.to_string()) == 42.0);                         // handed over
        CHECK_THAT(m->at(base.stats[0].key.to_string()), WithinRel(100000.0, 1e-9));  // read from disk

        // The same outcome against the case as shipped, where stats[1] is a real measurement.
        auto refused = measure_run(base, o);
        REQUIRE_FALSE(refused.has_value());
        INFO(refused.error().message);
        CHECK(refused.error().code == Errc::Statistic);
        CHECK(refused.error().message.find("does not mark derived") != std::string::npos);

        // And a derived statistic the runner forgot to fill says exactly that, instead of looking
        // for a statistic that was never meant to be in the run directory.
        RunOutcome empty;
        empty.seed = o.seed;
        empty.dir = o.dir;
        auto missing = measure_run(declared, empty);
        REQUIRE_FALSE(missing.has_value());
        INFO(missing.error().message);
        CHECK(missing.error().message.find("derived but the runner produced no value") != std::string::npos);
    }
    SECTION("a missing .nlm file is reported, not ignored") {
        ValidationCase missing = from_file;
        missing.model.nlm_path = (keep.work_dir / "no-such-model.nlm").string();
        auto bad = run_case(missing, builtin_runners(), options("e2e-nlm-missing", shipped_reference_root()));
        REQUIRE_FALSE(bad.has_value());
        CHECK(bad.error().code == Errc::Io);
    }
    std::error_code ec;
    fs::remove_all(keep.work_dir, ec);
}

TEST_CASE("run directories are cleaned up unless they are asked for", "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase& c = shipped(cat, "ptp-link-throughput-delay");
    RunOptions o = options("e2e-cleanup", shipped_reference_root());
    REQUIRE(run_case(c, builtin_runners(), o).has_value());
    CHECK_FALSE(fs::exists(o.work_dir / c.id));

    RunOptions keep = options("e2e-cleanup-keep", shipped_reference_root());
    keep.keep_runs = true;
    REQUIRE(run_case(c, builtin_runners(), keep).has_value());
    for (std::uint64_t seed : c.seeds) {
        const fs::path dir = keep.work_dir / c.id / ("seed-" + std::to_string(seed));
        CHECK(fs::is_regular_file(dir / "meta.bin"));
        CHECK(fs::is_regular_file(dir / "scalars.bin"));
        CHECK(fs::is_directory(dir / "vectors"));
    }
    std::error_code ec;
    fs::remove_all(keep.work_dir, ec);
}

TEST_CASE("the harness refuses to invent numbers", "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase& base = shipped(cat, "ptp-link-throughput-delay");

    SECTION("a statistic the model does not produce is an error, not a zero") {
        ValidationCase c = base;
        c.stats[0].key = StatKey{"l1", "no such statistic", Reduction::Mean};
        auto r = run_case(c, builtin_runners(), options("e2e-missing-stat", shipped_reference_root()));
        // The case still reports - the statistic that could not be measured is the one that fails,
        // with the reason, and it never acquires a number.
        REQUIRE(r.has_value());
        REQUIRE(r->comparisons.size() == c.stats.size());
        CHECK(r->comparisons[0].verdict == Verdict::Error);
        CHECK(r->comparisons[0].ours.n == 0);
        INFO(r->comparisons[0].note);
        CHECK(r->comparisons[0].note.find("no such statistic") != std::string::npos);
        CHECK(r->verdict == Verdict::Error);
        CHECK(suite_exit_code(summarize_suite({*r})) == 1);
    }
    SECTION("a statistic with no reference number is reported as such") {
        ValidationCase c = base;
        c.stats[0].key.reduction = Reduction::Max;  // nothing in the reference file for this
        auto r = run_case(c, builtin_runners(), options("e2e-no-ref", shipped_reference_root()));
        REQUIRE(r.has_value());
        CHECK(r->verdict == Verdict::NoReference);
        CHECK(r->comparisons[0].verdict == Verdict::NoReference);
        CHECK(r->comparisons[0].ours.n == c.seeds.size());  // but the number was still measured
    }
    SECTION("an unknown runner is named") {
        ValidationCase c = base;
        c.model.builder = "no-such-builder";
        auto r = run_case(c, builtin_runners(), options("e2e-no-runner", shipped_reference_root()));
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::NotFound);
        INFO(r.error().message);
        CHECK(r.error().message.find("no-such-builder") != std::string::npos);
    }
    SECTION("a malformed case never runs") {
        ValidationCase c = base;
        c.seeds = {1};
        auto r = run_case(c, builtin_runners(), options("e2e-bad-case", shipped_reference_root()));
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::InvalidArgument);
    }
    SECTION("a parameter a byte count cannot hold is a named error, not undefined behaviour") {
        // Every case parameter is a double and most of tcp-transfer's are byte counts. Until
        // 2026-12-10 the runner cast them to `std::uint64_t` BEFORE validating them, so a
        // negative or non-finite value was undefined behaviour rather than a refusal - and had
        // it survived the cast it would have read as a huge positive and passed the `> 0` guards
        // that follow. Not reachable from the catalogue, which is why it is tested here.
        const ValidationCase& tcp = shipped(cat, "tcp-transfer");
        struct Bad {
            const char* key;
            double value;
        };
        for (const Bad& bad : {Bad{"file_bytes", -584000.0}, Bad{"mss_bytes", 1460.5},
                               Bad{"recv_buffer_bytes", std::numeric_limits<double>::quiet_NaN()},
                               Bad{"link_header_bytes", 1e300}, Bad{"server_port", 70000.0},
                               Bad{"start_s", std::numeric_limits<double>::infinity()}}) {
            ValidationCase c = tcp;
            c.model.params[bad.key] = bad.value;
            auto r = run_case(c, builtin_runners(), options("e2e-bad-param", shipped_reference_root()));
            INFO(bad.key);
            REQUIRE_FALSE(r.has_value());
            CHECK(r.error().code == Errc::InvalidArgument);
            INFO(r.error().message);
            // The refusal has to be the parameter reader's own, naming the parameter: a later
            // guard that happens to mention the same parameter (the divisibility check names
            // `file_bytes` too) would not say that the value was rejected rather than used.
            CHECK(r.error().message.find("case parameter '" + std::string(bad.key) + "'") != std::string::npos);
        }
    }
    SECTION("a broken reference file stops the comparison") {
        const auto root = work_dir("e2e-bad-ref");
        const auto file = reference_file(root, base.id, ReferenceKind::Analytic);
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        std::ofstream(file) << "version 1\ncase " << base.id << "\nsource analytic\nnonsense\n";
        RunOptions o;
        o.work_dir = work_dir("e2e-bad-ref-work");
        o.reference_root = root;
        auto r = run_case(base, builtin_runners(), o);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::Parse);
    }
}

TEST_CASE("a captured reference is refused when it was reduced over another window or duration",
          "[validate][e2e][opnet]") {
    // `capture_reference` records the measurement window and the run length behind every captured
    // number (`meta window`, `meta case-duration`) and nothing used to read them back. A seed-list
    // change was warned about; a window change was not, although it is the one that makes the two
    // numbers incomparable - ours reduced over the new window, the reference's over the old one.
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase base = shrink(shipped(cat, "ptp-link-throughput-delay"), 2, 10.0, 30.0, 1e-9);
    const std::string real_window = std::to_string(base.window().start.seconds()) + ".." +
                                    std::to_string(base.window().end.seconds()) + " s";
    const std::string real_duration = std::to_string(base.duration_s) + " s";

    // A captured-style reference built from the case's own closed forms, so the comparison itself
    // is sound and the only thing under test is the provenance check. Both numbers of this case
    // are window-independent, which is why it can be shortened for speed.
    auto analytic = load_reference(reference_file(shipped_reference_root(), base.id, ReferenceKind::Analytic));
    REQUIRE(analytic.has_value());
    const auto captured_root = [&](const char* dir, const std::string& window, const std::string& duration) {
        const auto root = work_dir(dir);
        ReferenceSet r;
        r.case_id = base.id;
        r.kind = ReferenceKind::Opnet;
        r.meta.emplace_back("tool", "op_cvov");
        if (!window.empty()) r.meta.emplace_back("window", window);
        if (!duration.empty()) r.meta.emplace_back("case-duration", duration);
        for (const auto& t : base.stats) {
            const std::string key = t.key.to_string();
            const ReferenceEntry* e = analytic->find(key);
            REQUIRE(e != nullptr);
            REQUIRE(e->value.has_value());
            r.set_value(key, *e->value);
            for (std::uint64_t seed : base.seeds) r.add_sample(key, seed, *e->value);
        }
        REQUIRE(save_reference(r, reference_file(root, base.id, ReferenceKind::Opnet)).has_value());
        return root;
    };

    SECTION("a reference reduced over a different window is an error, not a quiet comparison") {
        const auto root = captured_root("e2e-scope-window", "0.000000..30.000000 s", real_duration);
        auto r = run_case(base, builtin_runners(), options("e2e-scope-window-run", root));
        REQUIRE(r.has_value());
        INFO(render_text(summarize_suite({*r})));
        CHECK(r->verdict == Verdict::Error);
        REQUIRE_FALSE(r->comparisons.empty());
        for (const auto& cmp : r->comparisons) {
            INFO(cmp.stat << ": " << cmp.note);
            CHECK(cmp.verdict == Verdict::Error);
            CHECK(cmp.note.find("not comparable") != std::string::npos);
            CHECK(cmp.note.find("0.000000") != std::string::npos);
        }
    }
    SECTION("a reference from runs of a different length is an error too") {
        const auto root = captured_root("e2e-scope-duration", real_window, "100.000000 s");
        auto r = run_case(base, builtin_runners(), options("e2e-scope-duration-run", root));
        REQUIRE(r.has_value());
        CHECK(r->verdict == Verdict::Error);
        for (const auto& cmp : r->comparisons) {
            INFO(cmp.stat << ": " << cmp.note);
            CHECK(cmp.verdict == Verdict::Error);
            CHECK(cmp.note.find("100.000000 s") != std::string::npos);
        }
    }
    SECTION("the same window and duration compare normally") {
        const auto root = captured_root("e2e-scope-ok", real_window, real_duration);
        auto r = run_case(base, builtin_runners(), options("e2e-scope-ok-run", root));
        REQUIRE(r.has_value());
        expect_pass(*r);
        for (const auto& cmp : r->comparisons) CHECK(cmp.kind == ReferenceKind::Opnet);
    }
    SECTION("a reference that does not say is compared, but says so") {
        // A hand-written or pre-2026-12 captured file carries neither line. That cannot be checked,
        // so it is a warning rather than a refusal - the numbers may well be right.
        const auto root = captured_root("e2e-scope-silent", "", "");
        auto r = run_case(base, builtin_runners(), options("e2e-scope-silent-run", root));
        REQUIRE(r.has_value());
        expect_pass(*r);
        bool warned = false;
        for (const auto& w : r->warnings)
            if (w.find("no 'meta window'") != std::string::npos) warned = true;
        CHECK(warned);
    }
}

TEST_CASE("one unmeasurable statistic costs its own comparison, not the report", "[validate][e2e]") {
    // A statistic that cannot be measured used to abort the whole run: run_case returned an error,
    // the CLI printed nothing and the results of every case that had already finished were thrown
    // away. Now the comparison is Verdict::Error with the reason, the rest of the case still
    // compares, and the suite exits 1.
    const CaseCatalogue cat = builtin_cases();
    ValidationCase c = shipped(cat, "ptp-link-throughput-delay");
    StatTarget impossible = c.stats.front();
    impossible.key = StatKey{"r1.sink", "Traffic Sink.No Such Statistic", Reduction::Mean};
    impossible.opnet_pattern.clear();
    impossible.title = "a statistic no module publishes";
    c.stats.push_back(impossible);

    auto r = run_case(c, builtin_runners(), options("e2e-one-bad-stat", shipped_reference_root()));
    REQUIRE(r.has_value());
    INFO(render_text(summarize_suite({*r})));
    REQUIRE(r->comparisons.size() == 3);
    CHECK(r->comparisons[0].verdict == Verdict::Pass);
    CHECK(r->comparisons[1].verdict == Verdict::Pass);
    const Comparison& bad = r->comparisons[2];
    CHECK(bad.verdict == Verdict::Error);
    INFO(bad.note);
    CHECK(bad.note.find("is not in the results") != std::string::npos);
    CHECK(bad.note.find("No Such Statistic") != std::string::npos);
    CHECK(r->verdict == Verdict::Error);

    // The suite still renders and the exit status says "a failure or an error".
    const SuiteResult suite = summarize_suite({*r});
    CHECK(suite.errored == 1);
    CHECK(suite.passed == 2);
    CHECK(suite_exit_code(suite) == 1);
    CHECK_FALSE(render_text(suite).empty());
    CHECK(render_ci(suite).find("\terror\n") != std::string::npos);
}

TEST_CASE("a pending case is reported but not run", "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    for (const char* id : {"ip-forward-chain"}) {
        const ValidationCase& c = shipped(cat, id);
        // Its runner does not exist, so reaching the run would fail; it must not be reached.
        auto r = run_case(c, builtin_runners(), options("e2e-pending", shipped_reference_root()));
        REQUIRE(r.has_value());
        CHECK(r->verdict == Verdict::NoReference);
        CHECK(r->state == CaseState::Pending);
        CHECK(r->note.find("pending") != std::string::npos);
        REQUIRE(r->comparisons.size() == c.stats.size());
        for (const auto& cmp : r->comparisons) {
            CHECK(cmp.verdict == Verdict::NoReference);
            CHECK(cmp.note.find(c.blocked_by) != std::string::npos);
        }
    }
}

// ---- determinism -------------------------------------------------------------------------------

TEST_CASE("the numbers are identical for 1/2/4 partitions and 1/2/4/8 threads", "[validate][e2e][determinism]") {
    const std::vector<DeterminismConfig> configs{{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 4}, {4, 8}};
    const CaseCatalogue cat = builtin_cases();

    SECTION("four independent point-to-point links, so four real partitions") {
        ValidationCase c = shipped(cat, "ptp-link-throughput-delay");
        c.model.params["pairs"] = 4;  // 8 nodes, 4 links: the partitioner has something to cut
        c.duration_s = 20;
        c.warmup_s = 2;
        c.seeds = {1, 2};
        auto r = check_determinism(c, builtin_runners(), options("det-ptp", shipped_reference_root()), configs);
        INFO((r.has_value() ? std::string{"deterministic"} : r.error().message));
        CHECK(r.has_value());
    }
    SECTION("M/M/1, where the random streams and the queue are on different nodes") {
        const ValidationCase c = shrink(shipped(cat, "mm1-queue"), 3, 10.0, 120.0, 0.2);
        auto r = check_determinism(c, builtin_runners(), options("det-mm1", shipped_reference_root()), configs);
        INFO((r.has_value() ? std::string{"deterministic"} : r.error().message));
        CHECK(r.has_value());
    }
    SECTION("four independent M/M/1 chains, so a *stochastic* model cut four ways") {
        // The risk the contract is about is per-node random streams and event ordering changing
        // when the partitioner cuts a randomised model several ways. With one chain the M/M/1 case
        // only ever occupies two partitions however many are asked for, and the only model that
        // reached four was the point-to-point one, which has no randomness at all. Four chains
        // spread over 2i / 2i+1 give every one of four partitions work and a cross-partition
        // stream, with twelve independent random streams in play.
        ValidationCase c = shrink(shipped(cat, "mm1-queue"), 3, 10.0, 120.0, 0.2);
        c.model.params["chains"] = 4;
        c.stats.clear();
        for (int i = 1; i <= 4; ++i) {
            const std::string owner = "srv" + std::to_string(i) + ".sink";
            StatTarget delay;
            delay.key = StatKey{owner, "Traffic Sink.End-to-End Delay (seconds)", Reduction::Mean};
            delay.title = "sojourn time of chain " + std::to_string(i);
            delay.unit = "sec";
            delay.band = EquivalenceBand{.relative = 0.2};
            c.stats.push_back(delay);
            StatTarget rate = delay;
            rate.key = StatKey{owner, "Traffic Sink.Traffic Received (packets/sec)", Reduction::SumPerTime};
            rate.title = "packet rate of chain " + std::to_string(i);
            rate.unit = "packets/sec";
            c.stats.push_back(rate);
        }
        auto r = check_determinism(c, builtin_runners(), options("det-mm1-chains", shipped_reference_root()), configs);
        INFO((r.has_value() ? std::string{"deterministic"} : r.error().message));
        CHECK(r.has_value());

        SECTION("and the four chains really are four different random streams") {
            // A determinism check passes trivially if every chain produces the same number, so
            // show that they do not.
            auto one = run_case(c, builtin_runners(), options("det-mm1-chains-run", shipped_reference_root()));
            REQUIRE(one.has_value());
            REQUIRE(one->comparisons.size() == 8);
            CHECK(one->comparisons[0].ours.mean != one->comparisons[2].ours.mean);
            CHECK(one->comparisons[0].ours.mean != one->comparisons[4].ours.mean);
            for (const auto& cmp : one->comparisons) CHECK(cmp.ours.n == c.seeds.size());
        }
    }
    SECTION("the shared bus, where every station draws from its own stream") {
        ValidationCase c = shrink(shipped(cat, "aloha-bus-collisions"), 2, 2.0, 10.0, 0.2);
        c.model.params["stations"] = 30;
        auto r = check_determinism(c, builtin_runners(), options("det-bus", shipped_reference_root()), configs);
        INFO((r.has_value() ? std::string{"deterministic"} : r.error().message));
        CHECK(r.has_value());
    }
    SECTION("the TCP bulk transfer, the one case compared against the reference simulator") {
        // Six of this case's eight verdicts take the exact `|d| <= band` branch, and that branch
        // rests on our side giving the same number on every run - a claim about the engine as
        // much as about the tcp module (CONTRACT.md: same seed => bit-identical results,
        // independent of the thread count). Nothing in ctest checked it for this case until the
        // review of 2026-12-10 pointed out that the case had been removed from this test when it
        // stopped being the pending example; `netlab-validate determinism tcp-transfer` checked
        // it by hand and reported six effective configurations identical.
        //
        // Two seeds are enough, because this case is deterministic BY CONSTRUCTION - no loss, no
        // random sizes, a fixed start time - so here a seed is a repetition and the
        // configuration is the variable. Its duration and warmup are left alone, unlike the
        // other sections': the transfer needs the whole 15 s window, and the runner refuses a
        // run in which the transfer did not complete exactly once.
        ValidationCase c = shipped(cat, "tcp-transfer");
        c.seeds = {1, 9001};
        auto r = check_determinism(c, builtin_runners(), options("det-tcp", shipped_reference_root()),
                                   {{1, 1}, {2, 2}, {2, 8}});
        INFO((r.has_value() ? std::string{"deterministic"} : r.error().message));
        REQUIRE(r.has_value());
        // Two nodes and one link, so the second partition really is occupied and the comparison
        // crosses it; the statistics compared against the reference come out of both.
        CHECK(r->max_partitions == 2);
        CHECK(r->duplicates == 0);
        CHECK(r->configurations == std::vector<std::string>{"1p/1t", "2p/2t", "2p/8t"});
    }
    SECTION("the report names the configurations that really ran, not the ones requested") {
        // The coax case cannot be cut: its medium and every tap must share a partition, so all
        // seven requested configurations collapse onto four effective ones (1p with 1/2/4/8
        // threads). The gate used to print "1/2/4 partitions and 1/2/4/8 threads (7
        // configurations)" for exactly this case - three of those seven runs were bit-for-bit
        // repeats of another configuration, and the partition count never reached the engine.
        ValidationCase c = shrink(shipped(cat, "eth-coax-bus-csmacd"), 2, 0.5, 3.0, 0.2);
        auto r = check_determinism(c, builtin_runners(), options("det-coax", shipped_reference_root()), configs);
        INFO((r.has_value() ? std::string{"deterministic"} : r.error().message));
        REQUIRE(r.has_value());
        CHECK(r->requested == 7);
        CHECK(r->max_partitions == 1);
        CHECK(r->configurations == std::vector<std::string>{"1p/1t", "1p/2t", "1p/4t", "1p/8t"});
        CHECK(r->duplicates == 3);
        INFO(r->summary());
        CHECK(r->summary().find("4 effective configurations") != std::string::npos);
        CHECK(r->summary().find("1p/1t") != std::string::npos);
        CHECK(r->summary().find("3 of the 7 requested") != std::string::npos);

        // And the report is not simply hardwired to one partition: a model the partitioner CAN cut
        // reports what it used.
        ValidationCase p = shipped(cat, "ptp-link-throughput-delay");
        p.model.params["pairs"] = 4;
        p.duration_s = 20;
        p.warmup_s = 2;
        p.seeds = {1, 2};
        auto pr = check_determinism(p, builtin_runners(), options("det-ptp-report", shipped_reference_root()),
                                    {{1, 1}, {4, 4}});
        REQUIRE(pr.has_value());
        CHECK(pr->max_partitions == 4);
        CHECK(pr->duplicates == 0);
        CHECK(pr->configurations == std::vector<std::string>{"1p/1t", "4p/4t"});
    }
    SECTION("the check itself can fail") {
        // A model whose numbers depend on the thread count would be reported like this; here the
        // check is fed a case with a single configuration, which it refuses.
        const ValidationCase c = shipped(cat, "ptp-link-throughput-delay");
        auto r = check_determinism(c, builtin_runners(), options("det-one", shipped_reference_root()), {{1, 1}});
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("at least two configurations") != std::string::npos);
        auto p = check_determinism(shipped(cat, "ip-forward-chain"), builtin_runners(),
                                   options("det-pending", shipped_reference_root()), configs);
        REQUIRE_FALSE(p.has_value());
        CHECK(p.error().message.find("pending") != std::string::npos);
    }
}
