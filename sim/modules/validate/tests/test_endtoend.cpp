// End to end: build the model, run our simulator over a seed list, extract the numbers, compare
// them with the checked-in reference numbers, and prove that the numbers do not depend on how the
// run was partitioned or threaded.
#include <unistd.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <fstream>
#include <ios>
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

    SECTION("a runner may hand over a derived number instead of a statistic") {
        // Some analytic references need a quantity that is not a statistic of the model (the load
        // actually offered to a shared medium, say). A runner can put it in RunOutcome::derived,
        // and that takes precedence over the run directory.
        RunOutcome o;
        o.seed = base.seeds.front();
        o.dir = keep.work_dir / base.id / ("seed-" + std::to_string(base.seeds.front()));
        o.derived[base.stats[1].key.to_string()] = 42.0;
        auto m = measure_run(base, o);
        REQUIRE(m.has_value());
        CHECK(m->at(base.stats[1].key.to_string()) == 42.0);                         // handed over
        CHECK_THAT(m->at(base.stats[0].key.to_string()), WithinRel(100000.0, 1e-9));  // read from disk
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
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::Statistic);
        INFO(r.error().message);
        CHECK(r.error().message.find("no such statistic") != std::string::npos);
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

TEST_CASE("a pending case is reported but not run", "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    for (const char* id : {"ip-forward-chain", "tcp-transfer"}) {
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
    SECTION("the shared bus, where every station draws from its own stream") {
        ValidationCase c = shrink(shipped(cat, "aloha-bus-collisions"), 2, 2.0, 10.0, 0.2);
        c.model.params["stations"] = 30;
        auto r = check_determinism(c, builtin_runners(), options("det-bus", shipped_reference_root()), configs);
        INFO((r.has_value() ? std::string{"deterministic"} : r.error().message));
        CHECK(r.has_value());
    }
    SECTION("the check itself can fail") {
        // A model whose numbers depend on the thread count would be reported like this; here the
        // check is fed a case with a single configuration, which it refuses.
        const ValidationCase c = shipped(cat, "ptp-link-throughput-delay");
        auto r = check_determinism(c, builtin_runners(), options("det-one", shipped_reference_root()), {{1, 1}});
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("at least two configurations") != std::string::npos);
        auto p = check_determinism(shipped(cat, "tcp-transfer"), builtin_runners(),
                                   options("det-pending", shipped_reference_root()), configs);
        REQUIRE_FALSE(p.has_value());
        CHECK(p.error().message.find("pending") != std::string::npos);
    }
}
