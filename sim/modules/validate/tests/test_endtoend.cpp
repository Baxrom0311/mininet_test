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

// A reference root holding only the case's ANALYTIC file, for a test that shortens the case.
// Needed once a case has been captured: `run_case` refuses a captured reference whose `meta
// window` or `meta case-duration` no longer matches the case (that refusal is itself tested
// below), and a shortened variant changes both. So a test that wants to compare a shortened run
// against the closed form has to compare it in a root of its own - which is also what makes it a
// theory check rather than a check of the capture against itself.
fs::path analytic_only_root(const char* name, const std::string& case_id) {
    const auto root = work_dir(name);
    const auto dst = reference_file(root, case_id, ReferenceKind::Analytic);
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    fs::copy_file(reference_file(shipped_reference_root(), case_id, ReferenceKind::Analytic), dst,
                  fs::copy_options::overwrite_existing, ec);
    REQUIRE_FALSE(ec);
    return root;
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
    REQUIRE(r->comparisons.size() == 9);
    for (const auto& cmp : r->comparisons) {
        INFO(cmp.stat);
        // The case is compared against a real capture of the reference simulator, not against its
        // own closed forms: the analytic file is still there and still checked by test_cases.cpp,
        // but it is no longer what the case rests on.
        CHECK(cmp.kind == ReferenceKind::Opnet);
        CHECK(cmp.ours.n == c.seeds.size());
        // Deterministic model: every seed gives the same number, so there is nothing to average.
        CHECK(cmp.ours.stddev == 0.0);
    }
    // In the order the case declares them. The two queuing-delay rows joined on 2026-12-12, when
    // issue N-V2 was settled: the statistic is the wait plus the transmitted packet's own
    // transmission time, so at this operating point - where nothing ever waits - it is the 1 ms
    // transmission time of a 1000-bit packet at 1 Mbit/s. Under the definition this project used
    // before that date both numbers would be 0, which is why they are asserted by value here and
    // not only counted.
    CHECK_THAT(r->comparisons[0].ours.mean, WithinRel(100000.0, 1e-9));  // bits/s on the link
    CHECK_THAT(r->comparisons[1].ours.mean, WithinRel(100.0, 1e-9));     // packets/s on the link
    CHECK_THAT(r->comparisons[2].ours.mean, WithinRel(10.0, 1e-9));      // percent utilization
    CHECK_THAT(r->comparisons[3].ours.mean, WithinRel(0.001, 1e-9));     // mean link queuing delay
    CHECK_THAT(r->comparisons[4].ours.mean, WithinRel(0.001, 1e-9));     // worst link queuing delay
    CHECK_THAT(r->comparisons[5].ours.mean, WithinRel(0.003, 1e-9));     // mean end-to-end delay
    CHECK_THAT(r->comparisons[6].ours.mean, WithinRel(0.003, 1e-9));     // worst end-to-end delay
    CHECK_THAT(r->comparisons[7].ours.mean, WithinRel(100.0, 1e-9));     // packets delivered
    CHECK_THAT(r->comparisons[8].ours.mean, WithinRel(100.0, 1e-9));     // packets offered
    // Nothing is compared against theory any more, so the warning that used to say so is gone.
    CHECK(r->warnings.empty());
}

TEST_CASE("the M/M/1 case agrees with queueing theory", "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    // 10 seeds over a 1000 s window instead of 20 over 1800 s; the band is widened to match the
    // larger standard error (the shipped case keeps the tighter band).
    const ValidationCase c = shrink(shipped(cat, "mm1-queue"), 10, 100.0, 1100.0, 0.12);
    // The case has a captured reference since 2026-12-10, and a shortened variant may not be
    // compared against it: a theory check needs a root with the analytic file alone.
    auto r = run_case(c, builtin_runners(),
                      options("e2e-mm1", analytic_only_root("e2e-mm1-ref", "mm1-queue")));
    REQUIRE(r.has_value());
    expect_pass(*r);
    // interarrival time, packet size, delay, bit rate, packet rate, mean number in system: the
    // first two joined the case when it gained its reference scenario, because the arrival process
    // and the size distribution have to be pinned where they are drawn and not only through their
    // effect on the queue.
    REQUIRE(r->comparisons.size() == 6);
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
    // Only the seed list is shrunk, and the bands are widened to match the larger standard error.
    // The WINDOW and the STATION COUNT have to stay as shipped: eight of this case's twelve
    // numbers are a count or a sum over the window rather than a rate, so the checked-in analytic
    // values scale with both, and shrinking either would compare our short run against a long
    // run's theory.
    const ValidationCase c = shrink(shipped(cat, "aloha-bus-collisions"), 6, 5.0, 45.0, 0.08);
    auto r = run_case(c, builtin_runners(), options("e2e-bus", shipped_reference_root()));
    REQUIRE(r.has_value());
    expect_pass(*r);
    REQUIRE(r->comparisons.size() == 12);  // four numbers at each of three offered loads
    // The loss must rise with the offered load and must be the lion's share of the traffic at the
    // top: this is the check that collisions are really happening, and that they get worse rather
    // than better as the medium fills. Only the `mean` reduction of the loss-ratio statistic is a
    // ratio; its `count` reduction is the offered-packet control.
    std::vector<double> loss;
    for (const auto& cmp : r->comparisons)
        if (cmp.stat.find("packet loss ratio|mean") != std::string::npos) loss.push_back(cmp.ours.mean);
    REQUIRE(loss.size() == 3);  // G = 0.25, 0.5, 1, in that order
    CHECK(loss[0] > 0.3);
    CHECK(loss[0] < loss[1]);
    CHECK(loss[1] < loss[2]);
    CHECK(loss[2] > 0.8);
}

TEST_CASE("the switched-LAN case reproduces its store-and-forward closed form", "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    // A short variant of the shipped case: both window ends keep the 0.0005 s offset off the
    // sources' write instants and the window stays a whole number of intervals (10 s = 1000 of
    // them), which is what makes the four sums exact. The relative band is irrelevant here - the
    // numbers are exact - but shrink() needs one.
    //
    // The warm-up has to clear more than the start transient, and the amount is measured rather
    // than guessed: the FIRST frame of each pair is flooded, because the bridge has not learned
    // its destination yet. With start_s = 5 s those are s0's frame at 5.0 and s2's at 5.005, and
    // a warm-up of 5.0005 s - past the first but not the second - makes the bridge's forwarded
    // frame rate read 400.2 instead of 400 and port 1's load 120920.8 instead of 120800, because
    // s2's flooded frame costs three forwarded copies instead of one and puts one of them on
    // port 1. 6.0005 s clears both. (The shipped case's 10.0005 s clears them with room to
    // spare; this is what the margin is for.)
    const ValidationCase c = shrink(shipped(cat, "eth-switched-lan"), 3, 6.0005, 16.0005, 1e-9);
    // Against the closed form in a root of its own, not against the capture: the shipped root now
    // holds ten runs of the reference simulator reduced over [10.0005, 100.0005) s, and a captured
    // reference reduced over another window is rightly refused rather than compared.
    auto r = run_case(c, builtin_runners(),
                      options("e2e-switch", analytic_only_root("e2e-switch-ref", c.id)));
    REQUIRE(r.has_value());
    expect_pass(*r);
    REQUIRE(r->comparisons.size() == 6);
    for (const auto& cmp : r->comparisons) {
        INFO(cmp.stat);
        CHECK(cmp.kind == ReferenceKind::Analytic);
        CHECK(cmp.ours.stddev == 0.0);  // nothing here is statistical: three seeds, one number
    }

    const auto find = [&](std::string_view needle) -> const Comparison* {
        for (const auto& cmp : r->comparisons)
            if (cmp.stat.find(needle) != std::string::npos) return &cmp;
        return nullptr;
    };
    // The three claims the case exists for, asserted on the numbers rather than on the verdict.
    //
    // 1. The delay is a STORE-AND-FORWARD delay: two transmissions, two propagations and one
    //    relay service time. A one-hop delay (what a model that restarted the submit instant at
    //    the bridge port, or that cut through instead of storing, would report) is 121.3 us, and
    //    half of 244.6 us is 122.3 us - both are a factor of two away, so this is not a tolerance
    //    check but a structural one.
    const Comparison* delay = find("Ethernet.Delay (sec)");
    REQUIRE(delay != nullptr);
    const double frame_s = (1000.0 + 208.0) / 1e7;
    CHECK_THAT(delay->ours.mean, WithinRel(2 * frame_s + 2 * 5e-7 + 1.0 / 500000, 1e-12));
    CHECK(delay->ours.stddev == 0.0);  // every frame takes the same time: the switch never queues
    CHECK(delay->ours.mean > 2 * frame_s);

    // 2. `Load` counts a PAYLOAD at the station and a whole FRAME at the switch port, so the two
    //    differ by exactly the 208-bit MAC header. The ratio is the claim; a model that handed the
    //    relay a payload, or that re-encapsulated on the egress port, would break it.
    const Comparison* st_load = find("s0.mac|Ethernet.Load");
    const Comparison* sw_load = find("sw.mac_1|Ethernet.Load");
    REQUIRE(st_load != nullptr);
    REQUIRE(sw_load != nullptr);
    CHECK_THAT(sw_load->ours.mean / st_load->ours.mean, WithinRel(1208.0 / 1000.0, 1e-12));

    // 3. One forwarded copy per frame: every destination was learned, so nothing was flooded.
    //    Flooding to the other three ports would treble the frame rate, and the ratio of the
    //    bridge's forwarded bit rate to its frame rate is the frame size, which says no frame
    //    changed size crossing the bridge.
    const Comparison* fwd_pk = find("Traffic Forwarded (packets/sec)");
    const Comparison* fwd_bit = find("Traffic Forwarded (bits/sec)");
    REQUIRE(fwd_pk != nullptr);
    REQUIRE(fwd_bit != nullptr);
    CHECK_THAT(fwd_pk->ours.mean, WithinRel(4.0 * st_load->ours.mean / 1000.0, 1e-12));
    CHECK_THAT(fwd_bit->ours.mean / fwd_pk->ours.mean, WithinRel(1208.0, 1e-12));
}

TEST_CASE("the switched-LAN builder refuses an operating point its reference cannot describe",
          "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    const RunnerRegistry runners = builtin_runners();
    const CaseRunner* run = runners.find("eth-switched-lan");
    REQUIRE(run != nullptr);

    const auto refuse = [&](auto mutate) {
        ValidationCase c = shrink(shipped(cat, "eth-switched-lan"), 2, 6.0005, 8.0005, 1e-9);
        mutate(c);
        RunRequest rq;
        rq.kase = &c;
        rq.seed = 1;
        rq.out_dir = std::filesystem::temp_directory_path() / "netlab-switch-refuse";
        auto r = (*run)(rq);
        REQUIRE_FALSE(r.has_value());
        return r.error().message;
    };

    // The analytic reference is only true while the switch is never busy when a frame arrives.
    // An interarrival that no longer guarantees that has to be refused, or the case would keep
    // reporting a closed form that stopped describing it.
    INFO(refuse([](ValidationCase& c) { c.model.params["interval_s"] = 1e-4; }));
    CHECK(refuse([](ValidationCase& c) { c.model.params["interval_s"] = 1e-4; })
              .find("congestion-free") != std::string::npos);
    // ... and a start time inside the spanning tree's convergence would put filtered frames in
    // the window.
    CHECK(refuse([](ValidationCase& c) { c.model.params["start_s"] = 1.0; }).find("forward delay") !=
          std::string::npos);
    // ... and a warm-up inside the flooding transient would count a flooded frame's extra copies.
    CHECK(refuse([](ValidationCase& c) { c.warmup_s = 5.0005; }).find("flooding") != std::string::npos);
    // The pairing needs an even station count, and the port map an integral one.
    CHECK(refuse([](ValidationCase& c) { c.model.params["stations"] = 3; }).find("pairs") != std::string::npos);
    CHECK(refuse([](ValidationCase& c) { c.model.params["stations"] = 4.5; }).find("whole number") !=
          std::string::npos);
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
    REQUIRE(r->comparisons.size() == c.stats.size());
    for (std::size_t i = 0; i + 1 < r->comparisons.size(); ++i) {
        INFO(r->comparisons[i].stat);
        CHECK(r->comparisons[i].verdict == Verdict::Pass);
    }
    const Comparison& bad = r->comparisons.back();
    CHECK(bad.verdict == Verdict::Error);
    INFO(bad.note);
    CHECK(bad.note.find("is not in the results") != std::string::npos);
    CHECK(bad.note.find("No Such Statistic") != std::string::npos);
    CHECK(r->verdict == Verdict::Error);

    // The suite still renders and the exit status says "a failure or an error".
    const SuiteResult suite = summarize_suite({*r});
    CHECK(suite.errored == 1);
    CHECK(suite.passed == c.stats.size() - 1);
    CHECK(suite_exit_code(suite) == 1);
    CHECK_FALSE(render_text(suite).empty());
    CHECK(render_ci(suite).find("\terror\n") != std::string::npos);
}

TEST_CASE("a pending case is reported but not run", "[validate][e2e]") {
    const CaseCatalogue cat = builtin_cases();
    // Every SHIPPED case is ready now that ip-forward-chain has its runner and its reference
    // numbers, so the pending path is exercised on a case built here instead of on a catalogue
    // entry that happens to be unfinished. The case keeps a real statistic list and a real
    // `blocked_by`, and is given a builder name no registry holds - which is a stronger version
    // of what the shipped pending case used to provide, since that one's runner merely did not
    // exist YET.
    for (const char* id : {"eth-coax-bus-csmacd"}) {
        ValidationCase c = shipped(cat, id);
        c.state = CaseState::Pending;
        c.blocked_by = "the imaginary module";
        c.model.builder = "no-such-runner";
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
    SECTION("a switched LAN, where the stations are cut away from the bridge") {
        // This is the Ethernet model that the partitioner CAN cut, which the coax case cannot be:
        // the switch's modules share the bridge's state and stay together, but each station sits
        // behind a full-duplex point-to-point link and may live on a partition of its own. One
        // simulated second only - the inter-partition lookahead is the 500 ns link delay, so a
        // conservative cut is expensive per simulated second and the point here is the cut, not
        // the length of the run.
        ValidationCase c = shrink(shipped(cat, "eth-switched-lan"), 2, 6.0005, 7.0005, 1e-9);
        auto r = check_determinism(c, builtin_runners(), options("det-switch", shipped_reference_root()),
                                   {{1, 1}, {2, 2}, {4, 4}});
        INFO((r.has_value() ? std::string{"deterministic"} : r.error().message));
        REQUIRE(r.has_value());
        // Four stations, so four partitions really are occupied: this is partition coverage of an
        // Ethernet model, which the other Ethernet case cannot provide.
        CHECK(r->max_partitions == 4);
        CHECK(r->configurations == std::vector<std::string>{"1p/1t", "2p/2t", "4p/4t"});
        CHECK(r->duplicates == 0);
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
        // And a PENDING case is refused before anything runs. No shipped case is pending any
        // more - ip-forward-chain was the last one, and it stood here - so the pending case is
        // built here, from a real one, exactly as in "a pending case is reported but not run".
        ValidationCase blocked = shipped(cat, "ptp-link-throughput-delay");
        blocked.state = CaseState::Pending;
        blocked.blocked_by = "the imaginary module";
        blocked.model.builder = "no-such-runner";
        auto p = check_determinism(blocked, builtin_runners(),
                                   options("det-pending", shipped_reference_root()), configs);
        REQUIRE_FALSE(p.has_value());
        CHECK(p.error().message.find("pending") != std::string::npos);
    }
}
