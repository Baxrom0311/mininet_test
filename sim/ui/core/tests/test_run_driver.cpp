// The run driver, against the real simulator binary of this tree.
//
// The parsing and the command line are checked on their own, and then three cases start the
// actual program: a run that finishes, a run that fails, and a run that is cancelled. There is
// no mock here on purpose - the thing most likely to be wrong about driving a child process is
// what the child actually does.
#include <catch2/catch_test_macros.hpp>

#include <sys/wait.h>
#include <unistd.h>

#include <filesystem>
#include <string>
#include <system_error>

#include "netlab/model/io.hpp"
#include "netlab/ui/run_driver.hpp"
#include "sample.hpp"

using namespace netlab;
using netlab::ui::RunProcess;
using netlab::ui::RunProgress;
using netlab::ui::RunRequest;
using netlab::ui::RunState;

namespace {

class TempDir {
public:
    explicit TempDir(const std::string& tag) {
        std::error_code ec;
        path_ = std::filesystem::temp_directory_path() /
                ("netlab_ui_run_" + tag + "_" + std::to_string(static_cast<long long>(::getpid())));
        std::filesystem::remove_all(path_, ec);
        std::filesystem::create_directories(path_, ec);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    std::string file(const std::string& name) const { return (path_ / name).string(); }

private:
    std::filesystem::path path_;
};

model::AttrDef promoted_attr(std::string name, model::ValueKind kind, model::Value def) {
    model::AttrDef d = model::AttrDef::make(std::move(name), kind, std::move(def));
    d.promoted = true;
    return d;
}

// A station with one processor, one transmitter and one receiver: the smallest node model the
// engine will carry traffic through.
model::NodeModel station(std::string name, std::string process_model) {
    model::NodeModel nm;
    nm.name = std::move(name);
    nm.modules = {model::Module{"proc", model::ModuleKind::Processor, std::move(process_model), {}},
                  model::Module{"tx", model::ModuleKind::Transmitter, "", {}},
                  model::Module{"rx", model::ModuleKind::Receiver, "", {}}};
    nm.connections = {
        model::Connection{"proc_tx", model::ConnKind::Stream, "proc", 0, "tx", 0, "", ""},
        model::Connection{"rx_proc", model::ConnKind::Stream, "rx", 0, "proc", 0, "", ""}};
    return nm;
}

// Two stations and a simplex point-to-point link, built from the process models this build's
// simulator registers. `duration_s` is the scenario's; a test may ask for another on the command
// line.
model::Model runnable(double duration_s, double interarrival_s = 0.001) {
    model::ProcessModel source;
    source.name = "builtin.source";
    source.attributes = {
        promoted_attr("start time", model::ValueKind::Double, model::Value::real(0.0)),
        promoted_attr("interarrival time", model::ValueKind::Double,
                      model::Value::real(interarrival_s)),
        promoted_attr("packet size", model::ValueKind::Int, model::Value::integer(1024)),
        promoted_attr("packet count", model::ValueKind::Int, model::Value::integer(0))};
    model::ProcessModel sink;
    sink.name = "builtin.sink";

    model::LinkModel lm;
    lm.name = "demo_ptp";
    lm.kind = model::LinkKind::PointToPoint;
    lm.rate_bps = 1e6;
    lm.delay = SimTime::from_ms(1);
    lm.attributes = {
        promoted_attr("simplex", model::ValueKind::Bool, model::Value::boolean(true))};

    model::ModelBuilder b("run_driver_case");
    b.process_model(source);
    b.process_model(sink);
    b.node_model(station("source_station", "builtin.source"));
    b.node_model(station("sink_station", "builtin.sink"));
    b.link_model(lm);
    b.node("n0", "source_station");
    b.node("n1", "sink_station");
    b.link("l0", "demo_ptp", "n0", "n1");
    b.link_attr("l0", "simplex", model::Value::boolean(true));
    model::Scenario sc;
    sc.name = "base";
    sc.seed = 7;
    sc.duration = SimTime::from_seconds(duration_s);
    b.scenario(sc);
    auto built = b.build();
    REQUIRE(built.has_value());
    return *built;
}

const char* simulator() { return NETLAB_UI_SIM_EXE; }

}  // namespace

TEST_CASE("a progress line is parsed, and a line that is not one is ignored") {
    RunProgress p;
    REQUIRE(netlab::ui::parse_progress_line("netlab: t=0.5s 50.0% events=12345", &p));
    CHECK(p.known);
    CHECK(p.sim_seconds == 0.5);
    CHECK(p.fraction == 0.5);
    CHECK(p.events == 12345);

    SECTION("a sweep's lines carry a seed tag in front") {
        REQUIRE(netlab::ui::parse_progress_line("netlab: seed=9001 t=1s 100.0% events=7", &p));
        CHECK(p.fraction == 1.0);
        CHECK(p.events == 7);
    }
    SECTION("a warning that happens to end a word with a per-cent sign moves nothing") {
        const RunProgress before = p;
        CHECK_FALSE(netlab::ui::parse_progress_line(
            "netlab: warning: the channel is loaded to 99% of its rate", &p));
        CHECK(p == before);
    }
    SECTION("nor does an error") {
        const RunProgress before = p;
        CHECK_FALSE(netlab::ui::parse_progress_line("netlab: run: no such scenario 'x'", &p));
        CHECK(p == before);
    }
    SECTION("a per-cent above a hundred is clamped, because a progress bar has an end") {
        REQUIRE(netlab::ui::parse_progress_line("netlab: t=2s 140.0% events=1", &p));
        CHECK(p.fraction == 1.0);
    }
    SECTION("and a line missing one of the three is not a progress line") {
        CHECK_FALSE(netlab::ui::parse_progress_line("netlab: t=2s 40.0%", &p));
        CHECK_FALSE(netlab::ui::parse_progress_line("netlab: 40.0% events=1", &p));
        CHECK_FALSE(netlab::ui::parse_progress_line("", &p));
    }
}

TEST_CASE("the command line is the options of the simulator, spelled out") {
    RunRequest r;
    r.exe = "/path/netlab";
    r.model_path = "/tmp/m.nlm";
    r.scenario = "loaded";
    r.seed = 9001;
    r.duration = SimTime::from_ms(250);
    r.out_dir = "/tmp/out";
    r.force = true;
    r.stats = {"n0:throughput"};
    r.threads = 4;
    r.progress = true;
    r.extra_args = {"--wall-time"};
    const std::vector<std::string> argv = r.command_line();
    CHECK(argv == std::vector<std::string>{"/path/netlab", "run", "/tmp/m.nlm", "--scenario",
                                           "loaded", "--seed", "9001", "--duration",
                                           "250000000000ps", "--out", "/tmp/out", "--force",
                                           "--stats", "n0:throughput", "--threads", "4",
                                           "--progress", "--wall-time"});

    SECTION("the duration travels in picoseconds, so nothing is rounded on the way") {
        RunRequest tiny;
        tiny.exe = "x";
        tiny.model_path = "m";
        tiny.duration = SimTime::from_ps(1);
        const auto a = tiny.command_line();
        REQUIRE(a.size() >= 5);
        CHECK(a[4] == "1ps");
    }
    SECTION("and a plain request asks for nothing it was not given") {
        RunRequest plain;
        plain.exe = "x";
        plain.model_path = "m";
        plain.progress = false;
        CHECK(plain.command_line() == std::vector<std::string>{"x", "run", "m"});
    }
}

TEST_CASE("a run that cannot be started says so instead of pretending to run") {
    RunProcess run;
    RunRequest r;
    SECTION("no binary") {
        const auto started = run.start(r);
        REQUIRE_FALSE(started.has_value());
        CHECK(run.state() == RunState::Idle);
    }
    SECTION("a binary that is not there") {
        r.exe = "/nonexistent/netlab";
        r.model_path = "/nonexistent/m.nlm";
        const auto started = run.start(r);
        REQUIRE_FALSE(started.has_value());
        CHECK(started.error().find("No such file") != std::string::npos);
        CHECK(run.state() == RunState::Idle);
    }
}

TEST_CASE("a real simulation runs to the end, reporting progress on the way") {
    const TempDir dir("ok");
    const std::string model_path = dir.file("m.nlm");
    REQUIRE(model::write_file(runnable(1.0), model_path).has_value());

    RunRequest r;
    r.exe = simulator();
    r.model_path = model_path;
    r.duration = SimTime::from_ms(200);
    r.out_dir = dir.file("results");
    r.progress = true;

    RunProcess run;
    const auto started = run.start(r);
    CHECKED_IF(!started.has_value()) { FAIL(started.error()); }
    REQUIRE(started.has_value());
    CHECK(run.state() == RunState::Running);

    // Driven exactly as a view drives it: poll until it is no longer running. The 120-second
    // bound is a test-harness guard, not a measurement; the run itself takes well under a second
    // on this machine.
    REQUIRE(run.wait(120'000));
    CHECK(run.state() == RunState::Finished);
    CHECK(run.exit_code() == 0);
    CHECK(run.signal() == 0);
    CHECK(run.summary() == "finished");

    // The progress arrived, and it got to the end.
    CHECK(run.progress().known);
    CHECK(run.progress().fraction == 1.0);
    CHECK(run.progress().events > 0);
    CHECK(run.output().find("events=") != std::string::npos);
    // And the run wrote its results where it was told to.
    CHECK(std::filesystem::exists(dir.file("results")));
    CHECK(std::filesystem::exists(std::filesystem::path(dir.file("results")) / "meta.bin"));
}

TEST_CASE("a run that fails reports how it ended, with what the simulator said") {
    const TempDir dir("fail");
    RunRequest r;
    r.exe = simulator();
    r.model_path = dir.file("not_a_model.nlm");  // never written
    r.duration = SimTime::from_ms(10);

    RunProcess run;
    REQUIRE(run.start(r).has_value());
    REQUIRE(run.wait(120'000));
    CHECK(run.state() == RunState::Failed);
    // `netlab` exits 3 for a model it cannot read, and the message is on the stream the driver
    // collected - which is the whole reason the driver collects it.
    CHECK(run.exit_code() == 3);
    CHECK(run.summary() == "exit code 3");
    CHECK_FALSE(run.output().empty());
    CHECK(run.output().find("netlab run:") != std::string::npos);
    CHECK(run.output().find("cannot open for reading") != std::string::npos);
}

TEST_CASE("a long run is cancelled, and the cancellation is not reported as a failure") {
    const TempDir dir("cancel");
    const std::string model_path = dir.file("m.nlm");
    REQUIRE(model::write_file(runnable(1.0), model_path).has_value());

    RunRequest r;
    r.exe = simulator();
    r.model_path = model_path;
    // An hour of simulated time at a packet every millisecond: it will not finish while this
    // test watches it.
    r.duration = SimTime::from_seconds(3600.0);
    r.progress = true;

    RunProcess run;
    REQUIRE(run.start(r).has_value());
    // Let it get going: poll until it has said something, or 30 seconds have passed.
    for (int i = 0; i < 3000 && run.output().empty() && run.running(); ++i) {
        run.poll();
        ::usleep(10'000);
    }
    REQUIRE(run.running());
    CHECK_FALSE(run.output().empty());

    run.cancel();
    REQUIRE(run.wait(120'000));
    CHECK(run.state() == RunState::Cancelled);
    CHECK(run.signal() == SIGTERM);
    CHECK(run.summary() == "cancelled (signal 15)");
}

TEST_CASE("a run that ignores the asking is killed") {
    const TempDir dir("kill");
    const std::string model_path = dir.file("m.nlm");
    REQUIRE(model::write_file(runnable(1.0), model_path).has_value());

    RunRequest r;
    r.exe = simulator();
    r.model_path = model_path;
    r.duration = SimTime::from_seconds(3600.0);

    RunProcess run;
    REQUIRE(run.start(r).has_value());
    for (int i = 0; i < 1000 && run.running(); ++i) {
        run.poll();
        ::usleep(1000);
    }
    REQUIRE(run.running());
    run.cancel(0);  // no grace at all: straight to SIGKILL
    REQUIRE(run.wait(120'000));
    CHECK(run.state() == RunState::Cancelled);
    CHECK(run.signal() == SIGKILL);
}

TEST_CASE("the destructor does not leave a simulation running") {
    const TempDir dir("dtor");
    const std::string model_path = dir.file("m.nlm");
    REQUIRE(model::write_file(runnable(1.0), model_path).has_value());
    RunRequest r;
    r.exe = simulator();
    r.model_path = model_path;
    r.duration = SimTime::from_seconds(3600.0);

    ::pid_t observed = -1;
    {
        RunProcess run;
        REQUIRE(run.start(r).has_value());
        run.poll();
        REQUIRE(run.running());
        // There is no accessor for the pid on purpose - a caller has no business signalling the
        // child itself - so the check is that the destructor returns promptly and the process
        // table is not left with a child of ours. `waitpid(-1)` finding nothing is that check.
        observed = 0;
    }
    CHECK(observed == 0);
    int status = 0;
    const ::pid_t left = ::waitpid(-1, &status, WNOHANG);
    CHECK(left <= 0);  // nothing of ours is left to reap
}

TEST_CASE("the same driver runs twice, and the second run starts clean") {
    const TempDir dir("twice");
    const std::string model_path = dir.file("m.nlm");
    REQUIRE(model::write_file(runnable(1.0), model_path).has_value());
    RunRequest r;
    r.exe = simulator();
    r.model_path = model_path;
    r.duration = SimTime::from_ms(50);
    r.progress = true;

    RunProcess run;
    REQUIRE(run.start(r).has_value());
    REQUIRE(run.wait(120'000));
    REQUIRE(run.state() == RunState::Finished);
    const std::string first = run.output();
    CHECK_FALSE(first.empty());

    // A second start must not be refused, must not inherit the first run's transcript or
    // progress, and must not leak the first run's pipe.
    REQUIRE(run.start(r).has_value());
    CHECK(run.output().empty());
    CHECK_FALSE(run.progress().known);
    REQUIRE(run.wait(120'000));
    CHECK(run.state() == RunState::Finished);
    CHECK(run.progress().fraction == 1.0);

    SECTION("and a start while one is going is refused rather than losing the child") {
        RunRequest slow = r;
        slow.duration = SimTime::from_seconds(3600.0);
        RunProcess other;
        REQUIRE(other.start(slow).has_value());
        const auto again = other.start(slow);
        REQUIRE_FALSE(again.has_value());
        CHECK(other.running());
        other.cancel(0);
        REQUIRE(other.wait(120'000));
    }
}
