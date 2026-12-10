// The reference simulator's side: process plumbing, the graceful-failure contract when the VM is
// not there, and the whole capture path (fetch -> parse -> map -> reference file) against a test
// double of the scripts (tests/data/fake-tools).
#include <unistd.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "netlab/validate/case.hpp"
#include "netlab/validate/vm.hpp"

using namespace netlab;
using namespace netlab::validate;
using Catch::Matchers::WithinRel;

namespace {

namespace fs = std::filesystem;

fs::path source_dir() { return fs::path(NETLAB_VALIDATE_SOURCE_DIR); }
fs::path fake_tools() { return source_dir() / "tests" / "data" / "fake-tools"; }

fs::path temp_dir(const char* name) {
    const auto p = fs::temp_directory_path() / ("netlab-validate-tests-" + std::to_string(::getpid())) / name;
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p;
}

// A VmOptions wired to the test double: the scripts are the fakes, and winrun and the share are
// stand-ins that merely have to exist, because the fakes never touch them.
VmOptions fake_options(const fs::path& sandbox) {
    VmOptions o;
    o.tools = fake_tools();
    o.winrun = sandbox / "winrun";
    o.share = sandbox / "share";
    o.probe_timeout_s = 10;
    o.run_timeout_s = 20;
    std::error_code ec;
    fs::create_directories(o.share / "agent" / "in", ec);
    fs::create_directories(o.share / "agent" / "out", ec);
    std::ofstream(o.winrun) << "#!/bin/sh\nexit 0\n";
    fs::permissions(o.winrun, fs::perms::owner_all, ec);
    return o;
}

// A fake script that is always available (the tests that need the probe to pass run it through
// the fake tools directory).
struct EnvGuard {
    explicit EnvGuard(const char* name, const char* value) : name_(name) {
        if (const char* old = std::getenv(name)) {
            had_ = true;
            old_ = old;
        }
        ::setenv(name, value, 1);
    }
    ~EnvGuard() {
        if (had_)
            ::setenv(name_, old_.c_str(), 1);
        else
            ::unsetenv(name_);
    }
    EnvGuard(const EnvGuard&) = delete;
    EnvGuard& operator=(const EnvGuard&) = delete;
    const char* name_;
    bool had_ = false;
    std::string old_;
};

}  // namespace

TEST_CASE("run_command captures output, exit codes and enforces its timeout", "[validate][vm]") {
    auto r = run_command({"/bin/sh", "-c", "printf 'hello\\n'; printf 'to stderr\\n' >&2; exit 0"}, 10);
    REQUIRE(r.has_value());
    CHECK(r->exit_code == 0);
    CHECK_FALSE(r->timed_out);
    CHECK(r->output.find("hello") != std::string::npos);
    CHECK(r->output.find("to stderr") != std::string::npos);

    auto bad = run_command({"/bin/sh", "-c", "exit 7"}, 10);
    REQUIRE(bad.has_value());
    CHECK(bad->exit_code == 7);

    auto missing = run_command({"/definitely/not/a/program"}, 10);
    REQUIRE(missing.has_value());
    CHECK(missing->exit_code == 127);  // the child could not exec

    // A command that never finishes is killed, not waited for: this is what keeps the harness
    // from hanging on a half-dead VM.
    auto slow = run_command({"/bin/sh", "-c", "sleep 30"}, 1);
    REQUIRE(slow.has_value());
    CHECK(slow->timed_out);

    CHECK_FALSE(run_command({}, 10).has_value());
    CHECK_FALSE(run_command({"/bin/true"}, 0).has_value());
}

TEST_CASE("run_command survives a threaded parent and a child that will not stop", "[validate][vm]") {
    SECTION("forking while other threads allocate") {
        // Between fork() and exec, the child may not touch the allocator: only the forking thread
        // survives the fork, so a malloc lock held by any other thread at that instant is held for
        // ever in the child. The harness links a kernel with a worker pool, so this is the real
        // situation; the argv array is therefore built by the parent. The symptom of getting it
        // wrong is a child that never exec's, a parent that waits out its whole timeout and a
        // "the VM did not answer" for a local bug.
        std::atomic<bool> stop{false};
        std::vector<std::thread> churn;
        for (int t = 0; t < 4; ++t)
            churn.emplace_back([&stop] {
                while (!stop.load(std::memory_order_relaxed)) {
                    std::vector<std::string> junk;
                    for (int i = 0; i < 256; ++i) junk.emplace_back(64 + (i % 97), 'x');
                }
            });
        bool all_ok = true;
        for (int i = 0; i < 40 && all_ok; ++i) {
            auto r = run_command({"/bin/sh", "-c", "printf 'ok\n'"}, 20);
            all_ok = r.has_value() && !r->timed_out && r->exit_code == 0 &&
                     r->output.find("ok") != std::string::npos;
        }
        stop.store(true, std::memory_order_relaxed);
        for (auto& t : churn) t.join();
        CHECK(all_ok);
    }
    SECTION("a child that floods the pipe and ignores SIGPIPE is killed, not waited for") {
        // Leaving the read loop on the output cap used to fall into an undeadlined waitpid(). A
        // child that ignores SIGPIPE then never exits and `capture-reference` hangs for ever
        // instead of reporting - the one thing sim/docs/validation.md section 5 promises it will
        // not do.
        auto r = run_command({"/bin/sh", "-c", "trap '' PIPE; while :; do printf '%0999d\n' 0; done"}, 120);
        REQUIRE(r.has_value());
        CHECK_FALSE(r->timed_out);
        INFO(r->abnormal);
        CHECK(r->abnormal.find("MiB of output") != std::string::npos);
        CHECK(r->output.find("[output truncated]") != std::string::npos);
    }
    SECTION("a timeout says so in `abnormal` as well") {
        auto r = run_command({"/bin/sh", "-c", "trap '' PIPE; sleep 30"}, 1);
        REQUIRE(r.has_value());
        CHECK(r->timed_out);
        CHECK(r->abnormal.find("did not finish within 1 s") != std::string::npos);
    }
}

TEST_CASE("probe_vm names the missing prerequisite and how to fix it", "[validate][vm]") {
    const auto sandbox = temp_dir("vm-probe");

    SECTION("no scripts") {
        VmOptions o = fake_options(sandbox);
        o.tools = sandbox / "nowhere";
        const VmStatus s = probe_vm(o);
        CHECK_FALSE(s.available);
        INFO(s.detail << " / " << s.remedy);
        CHECK(s.detail.find("helper scripts") != std::string::npos);
        CHECK(s.remedy.find("NETLAB_OPNET_TOOLS") != std::string::npos);
    }
    SECTION("a scripts directory without the scripts") {
        VmOptions o = fake_options(sandbox);
        o.tools = sandbox / "empty-tools";
        std::error_code ec;
        fs::create_directories(o.tools, ec);
        const VmStatus s = probe_vm(o);
        CHECK_FALSE(s.available);
        INFO(s.detail);
        CHECK(s.detail.find("probe_vm.sh") != std::string::npos);
    }
    SECTION("no winrun helper") {
        VmOptions o = fake_options(sandbox);
        o.winrun = sandbox / "no-such-winrun";
        const VmStatus s = probe_vm(o);
        CHECK_FALSE(s.available);
        INFO(s.detail);
        CHECK(s.detail.find("winrun") != std::string::npos);
    }
    SECTION("a winrun helper that is not executable") {
        VmOptions o = fake_options(sandbox);
        o.winrun = sandbox / "plain-file";
        std::ofstream(o.winrun) << "not executable\n";
        std::error_code ec;
        fs::permissions(o.winrun, fs::perms::owner_read | fs::perms::owner_write, ec);
        const VmStatus s = probe_vm(o);
        CHECK_FALSE(s.available);
        INFO(s.detail);
        CHECK(s.detail.find("not executable") != std::string::npos);
    }
    SECTION("no shared folder") {
        VmOptions o = fake_options(sandbox);
        o.share = sandbox / "no-share";
        const VmStatus s = probe_vm(o);
        CHECK_FALSE(s.available);
        INFO(s.detail);
        CHECK(s.detail.find("shared folder") != std::string::npos);
    }
    SECTION("everything in place but the poller inside the VM is dead") {
        EnvGuard down("NETLAB_FAKE_VM_DOWN", "1");
        const VmStatus s = probe_vm(fake_options(sandbox));
        CHECK_FALSE(s.available);
        INFO(s.detail << " / " << s.remedy);
        CHECK(s.detail.find("did not answer") != std::string::npos);
        CHECK(s.remedy.find("poller") != std::string::npos);
        CHECK(s.remedy.find("analytic") != std::string::npos);  // say what happens instead
    }
    SECTION("everything in place and the VM answers") {
        const VmStatus s = probe_vm(fake_options(sandbox));
        INFO(s.detail);
        CHECK(s.available);
    }
}

TEST_CASE("fetching reference numbers fails gracefully when the VM is unavailable", "[validate][vm]") {
    const auto sandbox = temp_dir("vm-fetch-down");
    EnvGuard down("NETLAB_FAKE_VM_DOWN", "1");
    FetchRequest req;
    req.scenario = "demo-mm1";
    req.seeds = {1, 2};
    req.duration_s = 100;
    req.record_gstats = true;
    req.patterns = {"...Traffic Sink.End-to-End Delay (seconds)"};
    req.staging_dir = sandbox / "staging";
    auto r = fetch_opnet_exports(req, fake_options(sandbox));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == Errc::Unavailable);
    INFO(r.error().message);
    CHECK(r.error().message.find("poller") != std::string::npos);
}

TEST_CASE("a fetch request is checked before anything is started", "[validate][vm]") {
    const auto sandbox = temp_dir("vm-fetch-args");
    const VmOptions o = fake_options(sandbox);
    FetchRequest ok;
    ok.scenario = "demo";
    ok.seeds = {1};
    ok.patterns = {"..."};
    ok.record_gstats = true;
    ok.staging_dir = sandbox / "s";

    FetchRequest no_scenario = ok;
    no_scenario.scenario.clear();
    auto r1 = fetch_opnet_exports(no_scenario, o);
    REQUIRE_FALSE(r1.has_value());
    CHECK(r1.error().message.find("scenario") != std::string::npos);

    FetchRequest no_seeds = ok;
    no_seeds.seeds.clear();
    CHECK_FALSE(fetch_opnet_exports(no_seeds, o).has_value());

    FetchRequest no_patterns = ok;
    no_patterns.patterns.clear();
    CHECK_FALSE(fetch_opnet_exports(no_patterns, o).has_value());

    FetchRequest no_selection = ok;
    no_selection.record_gstats = false;
    auto r2 = fetch_opnet_exports(no_selection, o);
    REQUIRE_FALSE(r2.has_value());
    CHECK(r2.error().message.find("statistic selection") != std::string::npos);

    // A simulation attribute becomes -"<name>" <value> on the batch runner's command line, so a
    // quote in either half or an empty value would shift the whole command line by one argument
    // and the run would be a different run than the one the case declares.
    FetchRequest quoted = ok;
    quoted.sim_attrs = {{"RIP \"Sim\" Efficiency", "0"}};
    auto r3 = fetch_opnet_exports(quoted, o);
    REQUIRE_FALSE(r3.has_value());
    CHECK(r3.error().message.find("double quote") != std::string::npos);

    FetchRequest no_value = ok;
    no_value.sim_attrs = {{"RIP Sim Efficiency", ""}};
    auto r4 = fetch_opnet_exports(no_value, o);
    REQUIRE_FALSE(r4.has_value());
    CHECK(r4.error().message.find("no value") != std::string::npos);

    FetchRequest no_name = ok;
    no_name.sim_attrs = {{"", "0"}};
    CHECK_FALSE(fetch_opnet_exports(no_name, o).has_value());
}

TEST_CASE("the whole capture path works against a test double of the scripts", "[validate][vm]") {
    const auto sandbox = temp_dir("vm-capture");
    const VmOptions o = fake_options(sandbox);
    const auto reference_root = sandbox / "reference";

    // A real case, with the reference scenario name replaced by this test's own: the shipped
    // single-server-queue case now names the scenario its real capture ran against, and a test
    // double must not be reached under that name.
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase* base = cat.find("mm1-queue");
    REQUIRE(base != nullptr);
    ValidationCase c = *base;
    c.opnet_scenario = "demo-mm1";
    // The shipped case names a probe file, which is the other way to select statistics and the one
    // its real capture uses; this test drives the record-every-global-statistic path instead, and
    // the two are mutually exclusive (a SECTION below is exactly that refusal).
    c.opnet_probe.clear();
    c.opnet_record_gstats = true;  // how the run is told to record anything at all
    // Six runs, and NOT six consecutive seeds: a case with a reference scenario and five or more
    // seeds on one arithmetic ladder is refused by ValidationCase::validate() (the lattice of
    // sim/docs/validation.md 12.1), and capture_reference validates the case it is given. The
    // gate biting here is the gate working.
    c.seeds = {1001, 1002, 1004, 1007, 1011, 1016};

    auto file = capture_reference(c, reference_root, o);
    REQUIRE(file.has_value());
    CHECK(*file == reference_file(reference_root, c.id, ReferenceKind::Opnet));
    CHECK(fs::exists(*file));

    auto ref = load_reference(*file);
    REQUIRE(ref.has_value());
    CHECK(ref->case_id == "mm1-queue");
    CHECK(ref->kind == ReferenceKind::Opnet);
    CHECK(ref->meta_value("runs") == "6");
    CHECK(ref->meta_value("net_name") == "demo-mm1");
    CHECK_FALSE(ref->meta_value("command").empty());  // provenance: exactly what was run
    CHECK_FALSE(ref->meta_value("captured-by").empty());
    CHECK(ref->meta_value("statistic-selection") == "record_gstats TRUE");
    CHECK(ref->meta_value("selection") == "gstats");  // as the staging files declared it
    // Harness-derived numbers are skipped: they have no single counterpart to export and keep
    // their analytic reference.
    std::size_t capturable = 0;
    for (const auto& t : c.stats)
        if (!t.derived) ++capturable;
    CHECK(capturable + 1 == c.stats.size());
    REQUIRE(ref->entries.size() == capturable);
    for (const auto& t : c.stats)
        if (t.derived) CHECK(ref->find(t.key.to_string()) == nullptr);

    // The numbers the double produced, reduced over the case's measurement window.
    const ReferenceEntry* delay = ref->find("srv.sink|Traffic Sink.End-to-End Delay (seconds)|mean");
    REQUIRE(delay != nullptr);
    REQUIRE(delay->samples.size() == 6);
    CHECK(delay->samples.front().first == 1001);
    CHECK_THAT(*delay->value, WithinRel(0.4276666666666667, 2e-3));
    const ReferenceEntry* thr = ref->find("srv.sink|Traffic Sink.Traffic Received (bits/sec)|sum-per-time");
    REQUIRE(thr != nullptr);
    CHECK_THAT(*thr->value, WithinRel(7200.0, 2e-3));

    // And it is a drop-in reference: the bundle now prefers it over the analytic file.
    auto analytic = load_reference(reference_file(std::filesystem::path(NETLAB_VALIDATE_REFERENCE_DIR), c.id,
                                                 ReferenceKind::Analytic));
    REQUIRE(analytic.has_value());
    REQUIRE(save_reference(*analytic, reference_file(reference_root, c.id, ReferenceKind::Analytic)).has_value());
    auto bundle = load_reference_bundle(reference_root, c.id);
    REQUIRE(bundle.has_value());
    CHECK(bundle->best_for("srv.sink|Traffic Sink.End-to-End Delay (seconds)|mean")->kind == ReferenceKind::Opnet);

    SECTION("a case without a reference scenario says so instead of guessing one") {
        ValidationCase no_scenario = c;
        no_scenario.opnet_scenario.clear();
        auto r = capture_reference(no_scenario, reference_root, o);
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("reference scenario") != std::string::npos);
    }
    SECTION("a case that selects no statistic in the reference run is refused, not run") {
        // The batch runner records vectors only for the probes of a probe file or - if asked - for
        // every global statistic. With neither, a full-length run per seed would produce an empty
        // result container and the conversion step would fail at the very end.
        ValidationCase no_selection = c;
        no_selection.opnet_record_gstats = false;
        no_selection.opnet_probe.clear();
        auto r = capture_reference(no_selection, reference_root, o);
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("opnet_probe") != std::string::npos);
        CHECK(r.error().message.find("record") != std::string::npos);
    }
    SECTION("a probe file and record-every-global-statistic are mutually exclusive") {
        ValidationCase both = c;
        both.opnet_probe = "demo";  // a result-set NAME, which is what -probe takes
        auto r = capture_reference(both, reference_root, o);
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("mutually exclusive") != std::string::npos);
    }
    SECTION("a pattern that cannot survive the converter's list syntax is refused") {
        FetchRequest req;
        req.scenario = "demo-mm1";
        req.seeds = {1, 2};
        req.record_gstats = true;
        req.patterns = {"...Traffic Sink.Something, with a comma"};
        req.staging_dir = sandbox / "staging-comma";
        auto r = fetch_opnet_exports(req, o);
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("comma") != std::string::npos);
    }
    SECTION("a case with nothing but derived statistics has nothing to capture") {
        ValidationCase all_derived = c;
        for (auto& t : all_derived.stats) t.derived = true;
        auto r = capture_reference(all_derived, reference_root, o);
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("nothing to capture") != std::string::npos);
    }
    SECTION("a statistic without a reference-side pattern cannot be captured") {
        ValidationCase no_pattern = c;
        no_pattern.stats[0].opnet_pattern.clear();
        auto r = capture_reference(no_pattern, reference_root, o);
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("reference-side pattern") != std::string::npos);
    }
}

TEST_CASE("the shipped scripts build the commands we expect", "[validate][vm]") {
    // The scripts cannot be run against the real VM here, but their command construction is pure
    // text and is checked in a dry run.
    const auto tools = fs::path(NETLAB_VALIDATE_TOOLS_DIR);
    REQUIRE(fs::is_regular_file(tools / "probe_vm.sh"));
    REQUIRE(fs::is_regular_file(tools / "fetch_reference.sh"));
    REQUIRE(fs::is_regular_file(tools / "lib.sh"));
    EnvGuard dry("NETLAB_DRY_RUN", "1");

    auto probe = run_command({(tools / "probe_vm.sh").string(), "5"}, 30);
    REQUIRE(probe.has_value());
    CHECK(probe->exit_code == 0);
    INFO(probe->output);
    CHECK(probe->output.find("op_runsim.exe") != std::string::npos);

    // A case's simulation attributes reach the batch runner and are recorded in the staging
    // header. MEASURED 2026-12-10: an unknown -name value pair on this runner's command line
    // becomes a model preference, which is where op_ima_sim_attr_get finds a simulation
    // attribute, so this is how a scenario configured by one can be captured at all. The two in
    // this check are rip-convergence's own: without the first the reference's RIP goes silent at
    // 65 s, and without the second no router writes its forwarding table anywhere a batch run
    // can read it.
    {
        auto with_attrs = run_command({(tools / "fetch_reference.sh").string(), "NLRIP5", "1", "330.005",
                                       "vector_data", "RIP.Traffic Sent (bits/sec)", "/dev/null", "900",
                                       "probe=NLRIP5", "150.005:330.005",
                                       // The merged wire format between the harness and this
                                       // script: 'name=value' items separated by ';'. The script
                                       // does the quoting, which is why neither half may carry a
                                       // quote, a separator or a cmd.exe metacharacter.
                                       "RIP Sim Efficiency=0;IP Routing Table Export/Import=1"},
                                      30);
        REQUIRE(with_attrs.has_value());
        INFO(with_attrs->output);
        CHECK(with_attrs->exit_code == 0);
        // On the command line, after everything the harness itself sets...
        const auto run_at = with_attrs->output.find("op_runsim.exe");
        // The script quotes both halves, which is what lets a value with a space in it survive.
        const auto attr_at = with_attrs->output.find("-\"RIP Sim Efficiency\" \"0\"");
        const auto export_at = with_attrs->output.find("-\"IP Routing Table Export/Import\" \"1\"");
        const auto probe_at = with_attrs->output.find("-probe \"NLRIP5\"");
        REQUIRE(run_at != std::string::npos);
        REQUIRE(attr_at != std::string::npos);
        REQUIRE(export_at != std::string::npos);
        REQUIRE(probe_at != std::string::npos);
        CHECK(probe_at < attr_at);
        CHECK(attr_at < export_at);
        // ... and in the staging header, so a capture can be audited for them.
        CHECK(with_attrs->output.find("#@sim-attrs RIP Sim Efficiency=0;"
                                      "IP Routing Table Export/Import=1") != std::string::npos);
    }
    // Without them the line carries no stray preference and the header no stray key.
    const std::string fetch_sh = (tools / "fetch_reference.sh").string();
    auto fetch = run_command({fetch_sh, "proj-mm1", "1001", "2000", "vector_data",
                              "...sink.Traffic Sink.End-to-End Delay (seconds);...sink.Traffic Sink.Traffic Received "
                              "(bits/sec)",
                              "/dev/null", "900", "gstats", "200:2000"},
                             30);
    REQUIRE(fetch.has_value());
    INFO(fetch->output);
    CHECK(fetch->exit_code == 0);
    CHECK(fetch->output.find("op_runsim.exe") != std::string::npos);
    CHECK(fetch->output.find("-net_name \"proj-mm1\"") != std::string::npos);
    CHECK(fetch->output.find("-seed 1001") != std::string::npos);
    CHECK(fetch->output.find("-duration 2000") != std::string::npos);
    CHECK(fetch->output.find("op_cvov.exe") != std::string::npos);
    CHECK(fetch->output.find("-vector_data_format HOS#") != std::string::npos);
    // The declared column format in the staging header must be the one handed to the converter,
    // because that is the only thing the parser trusts.
    CHECK(fetch->output.find("#@format   HOS#") != std::string::npos);
    CHECK(fetch->output.find("#@seed     1001") != std::string::npos);
    // The run has to be told to record something: without a probe file or record_gstats the batch
    // runner collects no vectors at all and the export would be empty.
    CHECK(fetch->output.find("-record_gstats TRUE") != std::string::npos);
    CHECK(fetch->output.find("#@selection gstats") != std::string::npos);
    CHECK(fetch->output.find("#@sim-attrs") == std::string::npos);
    // MEASURED 2026-12-09: both `-ov_file` and the converter's `m` preference are result-set
    // *names* resolved against the model directory, not paths. Given a path the run completes and
    // writes no container at all, so the conversion fails after the simulation has been paid for.
    // Neither carries a directory or the .ov extension, and both tools run with the current
    // directory set to the model directory.
    CHECK(fetch->output.find("cd /d \"C:\\Users\\Docker\\op_models\"") != std::string::npos);
    CHECK(fetch->output.find("-ov_file \"proj-mm1-s1001\"") != std::string::npos);
    CHECK(fetch->output.find("-m \"proj-mm1-s1001\"") != std::string::npos);
    CHECK(fetch->output.find("-ov_file \"proj-mm1-s1001.ov\"") == std::string::npos);
    CHECK(fetch->output.find("-m \"proj-mm1-s1001.ov\"") == std::string::npos);
    // Each seed cleans up its own result set: the model directory is the only directory the
    // simulator looks in, so a seed list would fill it with one container per seed.
    CHECK(fetch->output.find("del /q \"proj-mm1-s1001.ov\"") != std::string::npos);
    // MEASURED 2026-12-10: the converter takes exactly ONE pattern per invocation. A
    // comma-separated value - which a <string list> preference was assumed to take - exports
    // nothing at all, and repeating the flag is a second assignment of the same preference so
    // only the last pattern survives. So a two-statistic capture is two conversions of the same
    // result container, into two files, whose bodies are concatenated into one staging file.
    CHECK(fetch->output.find("-vector_patterns \"...sink.Traffic Sink.End-to-End Delay (seconds)\"") !=
          std::string::npos);
    CHECK(fetch->output.find("-vector_patterns \"...sink.Traffic Sink.Traffic Received (bits/sec)\"") !=
          std::string::npos);
    CHECK(fetch->output.find("(seconds),...sink") == std::string::npos);
    CHECK(fetch->output.find("proj-mm1-s1001.1.txt") != std::string::npos);
    CHECK(fetch->output.find("proj-mm1-s1001.2.txt") != std::string::npos);
    // The series export is not clipped: the harness reduces it over the window itself and needs
    // the sample before the window start for a time average.
    CHECK(fetch->output.find("-vector_min_time") == std::string::npos);

    // MEASURED 2026-12-09: a series export of *every* vector aborted the converter. That is
    // refused with a usage status before anything is run.
    for (const char* pat : {"", "*", "...", "...*.*..."}) {
        auto bad = run_command({fetch_sh, "proj-mm1", "7", "10", "vector_data", pat, "/dev/null", "900", "gstats"}, 30);
        REQUIRE(bad.has_value());
        INFO(std::string("pattern '") + pat + "': " + bad->output);
        CHECK(bad->exit_code == 64);
    }

    // MEASURED 2026-12-10: `-probe` is a result-set NAME resolved against the model directory,
    // exactly like `-ov_file`, and it is the only route that reaches a LOCAL statistic. The
    // branch previously recorded that it "aborted the run" and refused the route entirely; the
    // run does not abort, it prints a recoverable error, completes, and records nothing. So the
    // name form is the supported one and every shape that can only be a path is refused up front,
    // before a simulation is paid for.
    for (const char* bad_name : {"\\\\vm\\share\\proj-mm1.pb.m", "C:\\models\\proj-mm1",
                                 "/home/user/proj-mm1.pb.m", "proj-mm1.pb.m"}) {
        auto refused = run_command(
            {fetch_sh, "proj-mm1", "7", "10", "vector_data", "a.b", "/dev/null", "900",
             std::string("probe=") + bad_name, "0:10"},
            30);
        REQUIRE(refused.has_value());
        INFO(std::string("probe '") + bad_name + "': " + refused->output);
        CHECK(refused->exit_code == 64);
        CHECK(refused->output.find("result-set name") != std::string::npos);
    }

    auto probe_mode = run_command({fetch_sh, "proj-mm1", "7", "10", "vector_data", "a.b", "/dev/null", "900",
                                   "probe=proj-mm1", "0:10"},
                                  30);
    REQUIRE(probe_mode.has_value());
    CHECK(probe_mode->exit_code == 0);
    INFO(probe_mode->output);
    CHECK(probe_mode->output.find("-probe \"proj-mm1\"") != std::string::npos);
    CHECK(probe_mode->output.find("-record_gstats") == std::string::npos);
    CHECK(probe_mode->output.find("#@selection probe=proj-mm1") != std::string::npos);
    // The run still happens with the current directory set to the model directory, which is what
    // makes a bare name resolve at all.
    CHECK(probe_mode->output.find("cd /d \"C:\\Users\\Docker\\op_models\"") != std::string::npos);

    auto header_mode = run_command({fetch_sh, "proj-mm1", "7", "2000", "vector_header", "...", "/dev/null", "900",
                                    "gstats", "200:2000"},
                                   30);
    REQUIRE(header_mode.has_value());
    CHECK(header_mode->exit_code == 0);
    INFO(header_mode->output);
    CHECK(header_mode->output.find("-vector_header_format HOSF#tT-vsmM") != std::string::npos);
    CHECK(header_mode->output.find("#@format   HOSF#tT-vsmM") != std::string::npos);
    // A summary export describes the whole file, so it must be clipped to the measurement window
    // and must say so, or it would answer a windowed question with whole-run numbers.
    CHECK(header_mode->output.find("-vector_min_time 200 -vector_max_time 2000") != std::string::npos);
    CHECK(header_mode->output.find("#@window   200 2000") != std::string::npos);

    // Scalars live in the output-vector container, so the batch route to them is op_cvov -scalar;
    // op_cvos reads a separate .os file that a batch run never writes (see sim/docs/validation.md).
    auto scalar_mode = run_command({fetch_sh, "proj-mm1", "7", "10", "scalar_text", "...", "/dev/null", "900",
                                    "gstats", "0:10"},
                                   30);
    REQUIRE(scalar_mode.has_value());
    CHECK(scalar_mode->exit_code == 0);
    INFO(scalar_mode->output);
    CHECK(scalar_mode->output.find("op_cvov.exe") != std::string::npos);
    CHECK(scalar_mode->output.find("-scalar") != std::string::npos);
    CHECK(scalar_mode->output.find("op_cvos") == std::string::npos);
    CHECK(scalar_mode->output.find("#@tool     op_cvov") != std::string::npos);

    auto bad_mode = run_command({fetch_sh, "p", "1", "10", "nonsense", "...", "/dev/null", "900", "gstats"}, 30);
    REQUIRE(bad_mode.has_value());
    CHECK(bad_mode->exit_code == 64);

    // No statistic selection: refused before anything is run, because a run without one records
    // nothing.
    auto no_selection = run_command({fetch_sh, "p", "1", "10", "vector_data", "...", "/dev/null"}, 30);
    REQUIRE(no_selection.has_value());
    CHECK(no_selection->exit_code == 64);
    INFO(no_selection->output);
    CHECK(no_selection->output.find("selection") != std::string::npos);

    auto bad_window = run_command({fetch_sh, "p", "1", "10", "vector_header", "...", "/dev/null", "900", "gstats",
                                   "nonsense"},
                                  30);
    REQUIRE(bad_window.has_value());
    CHECK(bad_window->exit_code == 64);

    // Simulation attributes: the batch runner's own command line is how a scenario property that
    // is not in the model files gets set. MEASURED 2026-12-10: a router interface's
    // `Routing Protocol(s)` defaults to RIP, so a scenario that wants OSPF has to pass
    // `IP Dynamic Routing Protocol` = OSPF this way, and the same four-router scenario runs 758
    // events without it and 5003 with it.
    auto attrs = run_command({fetch_sh, "proj-ospf", "1", "240", "vector_data", "a.b", "/dev/null", "900",
                              "probe=proj-ospf", "60:240",
                              "IP Dynamic Routing Protocol=OSPF;Routing Activity Idle Timer=5.0"},
                             30);
    REQUIRE(attrs.has_value());
    CHECK(attrs->exit_code == 0);
    INFO(attrs->output);
    CHECK(attrs->output.find("-\"IP Dynamic Routing Protocol\" \"OSPF\"") != std::string::npos);
    CHECK(attrs->output.find("-\"Routing Activity Idle Timer\" \"5.0\"") != std::string::npos);
    // Part of the provenance: a capture whose behaviour depends on a simulation attribute is not
    // reproducible from the model files alone, so the staging header records it.
    CHECK(attrs->output.find("#@sim-attrs IP Dynamic Routing Protocol=OSPF;Routing Activity Idle Timer=5.0") !=
          std::string::npos);
    // ... and the attributes land on the RUN, not on the conversion.
    CHECK(attrs->output.find("op_cvov.exe") != std::string::npos);
    CHECK(attrs->output.find("#@command  cd /d \"C:\\Users\\Docker\\op_models\" && \"C:\\Program "
                             "Files\\OPNET\\14.5.A\\sys\\pc_intel_win32\\bin\\op_cvov.exe\" -m "
                             "\"proj-ospf-s1\" -vector_data") != std::string::npos);

    // Anything that could end an argument or start a second command inside the VM is refused
    // before a simulation is paid for. This is the last of three places that refuse it (the case
    // definition and fetch_opnet_exports are the other two) and the one where the string would
    // actually become a command.
    for (const char* bad_attr : {"a=b\"c", "a=b&dir", "a=b|dir", "a=b>c", "a=b^c", "a=b%c", "a=b(c)",
                                 "a=b'c", "a=b\\c", "=v", "novalue"}) {
        auto refused = run_command({fetch_sh, "p", "1", "10", "vector_data", "a.b", "/dev/null", "900",
                                    "probe=p", "0:10", bad_attr},
                                   30);
        REQUIRE(refused.has_value());
        INFO(std::string("attribute '") + bad_attr + "': " + refused->output);
        CHECK(refused->exit_code == 64);
    }

    auto no_args = run_command({fetch_sh}, 30);
    REQUIRE(no_args.has_value());
    CHECK(no_args->exit_code == 64);
}

// The provenance a reference file carries beyond the converter's own output. Both routes to an
// opnet.ref must write it: `capture_reference`, which runs the VM, and
// `netlab-validate parse-export --case <id>`, which re-derives the same numbers offline from
// staged converter text. The second route used to write none of it, and `run_case` then had to
// warn that it could not check the capture's run length against the case's - for the rest of that
// file's life, since nothing downstream can recover a line the writer never wrote.
TEST_CASE("case provenance is shared by both routes to a captured reference", "[validate][vm]") {
    const auto value_of = [](const ReferenceSet& b, std::string_view key) {
        for (const auto& [k, v] : b.meta)
            if (k == key) return v;
        return std::string("<absent>");
    };
    const auto has = [](const ReferenceSet& b, std::string_view key) {
        for (const auto& [k, v] : b.meta)
            if (k == key) return true;
        return false;
    };

    ValidationCase c;
    c.id = "prov";
    c.duration_s = 240.005;
    c.warmup_s = 60.005;
    c.opnet_probe = "NLOSPF-conv4";
    c.opnet_sim_attrs = {{"IP Dynamic Routing Protocol", "OSPF"}, {"IP Routing Table Export/Import", "1"}};

    ReferenceSet ref;
    add_case_provenance(ref, c);
    // The run length run_case compares against: six decimals, the same spelling `meta window`
    // uses, so a window or duration edit after a capture is a named error and not a silent
    // mismatch.
    CHECK(value_of(ref, "case-duration") == "240.005000 s");
    CHECK(value_of(ref, "statistic-selection") == "probe NLOSPF-conv4");
    CHECK(value_of(ref, "simulation-attributes") ==
          "IP Dynamic Routing Protocol = OSPF, IP Routing Table Export/Import = 1");

    // A case with no probe records the other recording route, and a case with no simulation
    // attributes writes no line at all rather than an empty one.
    ValidationCase g;
    g.id = "prov-gstats";
    g.duration_s = 100.0;
    g.opnet_record_gstats = true;
    ReferenceSet gref;
    add_case_provenance(gref, g);
    CHECK_FALSE(has(gref, "simulation-attributes"));
    CHECK(value_of(gref, "statistic-selection") == "record_gstats TRUE");
    CHECK(value_of(gref, "case-duration") == "100.000000 s");
}

TEST_CASE("the default VM options follow the environment", "[validate][vm]") {
    EnvGuard w("NETLAB_WINRUN", "/tmp/netlab-test-winrun");
    EnvGuard s("NETLAB_WIN_SHARE", "/tmp/netlab-test-share");
    EnvGuard t("NETLAB_OPNET_TOOLS", "/tmp/netlab-test-tools");
    const VmOptions o = default_vm_options();
    CHECK(o.winrun == fs::path("/tmp/netlab-test-winrun"));
    CHECK(o.share == fs::path("/tmp/netlab-test-share"));
    CHECK(o.tools == fs::path("/tmp/netlab-test-tools"));
}
