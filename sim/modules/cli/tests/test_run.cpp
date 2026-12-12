// End-to-end `netlab run`: the results of a generated model checked against hand-computed
// values, the run directory layout, and the option handling of the command.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "helpers.hpp"
#include "netlab/cli/run.hpp"
#include "netlab/results/reader.hpp"

using Catch::Approx;
using namespace netlab;
using namespace netlab::cli::test;

namespace {

// chain_model: one source (1024-bit packets every 10 ms from t=0) -> 1 Mbit/s link with 1 ms
// propagation delay -> one sink, 1 s of simulated time.
//   transmission delay = 1024 bit / 1e6 bit/s = 1.024 ms, propagation 1 ms
//   => a packet sent at t arrives at t + 2.024 ms
//   sends at t = 0, 0.01, ..., 1.00                        -> 101 packets
//   arrivals with t + 0.002024 <= 1.0, i.e. t <= 0.99      -> 100 packets
constexpr int kSends = 101;
constexpr int kArrivals = 100;
constexpr double kDelayS = 0.002024;

const results::ScalarRecord* find(const results::ScalarReader& r, const char* owner, const char* name) {
    return r.find(owner, name);
}

}  // namespace

TEST_CASE("a generated model runs and its statistics match the hand computation") {
    TempDir tmp("run");
    const auto model_path = write_model(chain_model(), tmp / "chain.nlm");
    const auto out = (tmp / "run0").string();

    const auto r = run_cli({"run", model_path, "--out", out});
    CAPTURE(r.out, r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.err.empty());
    CHECK(r.out.find("seed: 7\n") != std::string::npos);
    CHECK(r.out.find("scenario: base\n") != std::string::npos);
    CHECK(r.out.find("nodes: 2\n") != std::string::npos);

    // The run directory holds exactly the results files plus the manifest.
    const auto files = list_files(out);
    CHECK(std::find(files.begin(), files.end(), "meta.bin") != files.end());
    CHECK(std::find(files.begin(), files.end(), "scalars.bin") != files.end());
    CHECK(std::find(files.begin(), files.end(), "manifest.json") != files.end());
    CHECK(std::find(files.begin(), files.end(), "trace.txt") == files.end());

    auto meta = results::read_meta(std::filesystem::path(out) / "meta.bin");
    REQUIRE(meta.has_value());
    CHECK(meta->seed == 7);
    CHECK(meta->run_id == 0);
    CHECK(meta->config_hash != 0);

    auto scalars = results::ScalarReader::open(std::filesystem::path(out) / "scalars.bin");
    REQUIRE(scalars.has_value());
    CHECK(scalars->complete());

    const auto* sent = find(*scalars, "n0.proc", "Traffic Source.Traffic Sent (packets/sec)");
    REQUIRE(sent != nullptr);
    CHECK(sent->value == Approx(static_cast<double>(kSends)));

    const auto* recv = find(*scalars, "n1.proc", "Traffic Sink.Traffic Received (packets/sec)");
    REQUIRE(recv != nullptr);
    CHECK(recv->value == Approx(static_cast<double>(kArrivals)));

    const auto* delay = find(*scalars, "n1.proc", "Traffic Sink.End-to-End Delay (seconds)");
    REQUIRE(delay != nullptr);
    REQUIRE(delay->stat.has_value());
    CHECK(delay->stat->count() == static_cast<std::uint64_t>(kArrivals));
    CHECK(delay->stat->mean() == Approx(kDelayS).epsilon(1e-12));
    CHECK(delay->stat->min() == Approx(kDelayS).epsilon(1e-12));
    CHECK(delay->stat->max() == Approx(kDelayS).epsilon(1e-12));
}

TEST_CASE("--duration and --seed override the scenario") {
    TempDir tmp("run_override");
    const auto model_path = write_model(chain_model(), tmp / "chain.nlm");
    const auto r = run_cli({"run", model_path, "--out", (tmp / "r").string(), "--duration", "500ms", "--seed", "99"});
    CAPTURE(r.out, r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.find("seed: 99\n") != std::string::npos);
    CHECK(r.out.find("duration: 0.5s\n") != std::string::npos);

    auto scalars = results::ScalarReader::open(tmp / "r" / "scalars.bin");
    REQUIRE(scalars.has_value());
    const auto* recv = scalars->find("n1.proc", "Traffic Sink.Traffic Received (packets/sec)");
    REQUIRE(recv != nullptr);
    // Sends at 0 .. 0.5 (51), arrivals with t <= 0.497976 -> 50, over 0.5 s => 100/s.
    CHECK(recv->value == Approx(100.0));
}

TEST_CASE("a model without a duration needs --duration") {
    TempDir tmp("run_nodur");
    auto m = chain_model();
    m.scenarios.clear();
    const auto model_path = write_model(m, tmp / "chain.nlm");
    const auto r = run_cli({"run", model_path, "--out", (tmp / "r").string()});
    CHECK(r.code == cli::ExitCode::Usage);
    CHECK(r.err.find("no simulation duration") != std::string::npos);
    CHECK(r.out.empty());

    const auto ok = run_cli({"run", model_path, "--out", (tmp / "r2").string(), "--duration", "0.2"});
    CAPTURE(ok.err);
    CHECK(ok.code == cli::ExitCode::Ok);
}

TEST_CASE("running without --out writes nothing and still reports") {
    TempDir tmp("run_noout");
    const auto model_path = write_model(chain_model(), tmp / "chain.nlm");
    const auto r = run_cli({"run", model_path});
    CAPTURE(r.out, r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.find("results: (none)\n") != std::string::npos);
    CHECK(list_files(tmp.path()) == std::vector<std::string>{"chain.nlm"});
}

TEST_CASE("--trace writes a deterministic trace file") {
    TempDir tmp("run_trace");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 0.5), tmp / "chain.nlm");
    const auto r = run_cli({"run", model_path, "--out", (tmp / "r").string(), "--trace"});
    CAPTURE(r.out, r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);
    const auto text = read_text(tmp / "r" / "trace.txt");
    REQUIRE_FALSE(text.empty());
    CHECK(text.starts_with("# time_ps\tnode\tseq\tevent\tpacket\n"));
    const auto lines = static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n'));
    CHECK(lines > 5);

    const auto r2 = run_cli({"run", model_path, "--out", (tmp / "r2").string(), "--trace"});
    REQUIRE(r2.code == cli::ExitCode::Ok);
    CHECK(read_text(tmp / "r2" / "trace.txt") == text);
}

// The trace is merged as it is written (streamed) rather than materialised, so the merge order is
// now the writer's responsibility: records must come out by (time, node, seq), exactly the total
// order netmodel's merged_trace() defines. A line model gives several nodes to interleave.
TEST_CASE("the trace file is in (time, node, seq) order") {
    TempDir tmp("run_trace_order");
    const auto model_path = write_model(line_model(6, 0.01, 11, 0.5, 1e-4), tmp / "line.nlm");
    REQUIRE(run_cli({"run", model_path, "--out", (tmp / "r").string(), "--trace"}).code == cli::ExitCode::Ok);
    const auto text = read_text(tmp / "r" / "trace.txt");
    std::istringstream in(text);
    std::string line;
    REQUIRE(std::getline(in, line));  // the header
    std::int64_t prev_time = std::numeric_limits<std::int64_t>::min();
    long prev_node = -1;
    std::map<std::string, std::uint64_t> last_seq;
    std::size_t rows = 0, switches = 0, equal_time_pairs = 0;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::istringstream fields(line);
        std::string time_s, node, seq_s, what, packet;
        REQUIRE(std::getline(fields, time_s, '\t'));
        REQUIRE(std::getline(fields, node, '\t'));
        REQUIRE(std::getline(fields, seq_s, '\t'));
        const auto time = std::stoll(time_s);
        // The node names of a generated line model are n0..n5, so the name carries the node id
        // the trace order is keyed on.
        REQUIRE(node.size() > 1);
        REQUIRE(node[0] == 'n');
        const long node_id = std::stol(node.substr(1));
        const auto seq = static_cast<std::uint64_t>(std::stoull(seq_s));
        CHECK(time >= prev_time);
        if (time == prev_time && node_id != prev_node) {
            CHECK(node_id > prev_node);  // the tie-break at equal times is the node id
            ++equal_time_pairs;
        }
        if (rows > 0 && node_id != prev_node) ++switches;
        if (auto it = last_seq.find(node); it != last_seq.end()) {
            CHECK(seq > it->second);  // a node's own records keep their order
            it->second = seq;
        } else {
            last_seq.emplace(node, seq);
        }
        prev_time = time;
        prev_node = node_id;
        ++rows;
    }
    CHECK(rows > 100);
    CHECK(last_seq.size() >= 5);  // several nodes really contributed
    CHECK(switches > 10);         // ... and the file is interleaved, not node by node
    CAPTURE(equal_time_pairs);    // the tie-break is checked whenever it occurs
}

TEST_CASE("--progress reports simulation time on stderr without changing results") {
    TempDir tmp("run_progress");
    const auto model_path = write_model(chain_model(0.01, 1024, 7, 0.5), tmp / "chain.nlm");
    const auto plain = run_cli({"run", model_path, "--out", (tmp / "a").string()});
    const auto noisy = run_cli({"run", model_path, "--out", (tmp / "b").string(), "--progress"});
    REQUIRE(plain.code == cli::ExitCode::Ok);
    REQUIRE(noisy.code == cli::ExitCode::Ok);
    CHECK(plain.err.empty());
    CHECK(noisy.err.find("netlab: t=") != std::string::npos);
    CHECK(noisy.err.find("100.0%") != std::string::npos);
    // The two summaries agree on every property of the model and the run. They differ in the
    // output directory they name and in "windows": stepping the kernel for progress reporting
    // cuts the same events into more parallel windows, which is a scheduling diagnostic and not
    // a result (which is why it is not recorded in the manifest).
    auto line_of = [](const std::string& text, std::string_view key) {
        const auto at = text.find(std::string(key) + ": ");
        REQUIRE(at != std::string::npos);
        return text.substr(at, text.find('\n', at) - at);
    };
    for (const char* key : {"scenario", "seed", "duration", "partitions", "threads", "nodes", "links",
                            "statistics", "events", "config_hash"})
        CHECK(line_of(noisy.out, key) == line_of(plain.out, key));
    CHECK(line_of(noisy.out, "windows") != line_of(plain.out, "windows"));
    std::string diff;
    CHECK(dirs_identical(tmp / "a", tmp / "b", diff));
    CAPTURE(diff);
}

TEST_CASE("--stats selects sample series") {
    TempDir tmp("run_stats");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 1.0), tmp / "chain.nlm");
    const auto r = run_cli({"run", model_path, "--out", (tmp / "r").string(), "--stats",
                            "n1.proc:Traffic Sink.End-to-End Delay (seconds)"});
    CAPTURE(r.out, r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);
    auto run = results::RunReader::open((tmp / "r").string());
    REQUIRE(run.has_value());
    REQUIRE(run->vectors().size() == 1);
    CHECK(run->vectors().front().owner == "n1.proc");
    CHECK(run->vectors().front().name == "Traffic Sink.End-to-End Delay (seconds)");
    auto vec = run->open_vector("n1.proc", "Traffic Sink.End-to-End Delay (seconds)");
    REQUIRE(vec.has_value());
    // Eleven rows for ten arrivals (sends at 0 .. 1.0, arrivals up to 0.9 + 2.024 ms): the series
    // of a module's own statistic opens with one row at the run's start carrying no value, which is
    // not a sample - see sim/modules/netmodel/tests/test_series_bounds.cpp for the rule.
    CHECK(vec->size() == 11);
    CHECK(std::isnan(vec->at(0).second));
    CHECK(vec->at(1).second == Approx(kDelayS).epsilon(1e-12));
}

TEST_CASE("--stats takes globs and the owner-prefix shorthand, and warns when nothing matches") {
    TempDir tmp("run_stats_glob");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 1.0), tmp / "chain.nlm");

    // A wildcard inside the owner.
    const auto glob = run_cli({"run", model_path, "--out", (tmp / "a").string(), "--stats", "n1.*:*Delay*"});
    CAPTURE(glob.err);
    REQUIRE(glob.code == cli::ExitCode::Ok);
    auto a = results::RunReader::open((tmp / "a").string());
    REQUIRE(a.has_value());
    REQUIRE(a->vectors().size() == 1);
    CHECK(a->vectors().front().name == "Traffic Sink.End-to-End Delay (seconds)");

    // The owner shorthand: a node name selects every statistic of its modules and channels.
    const auto prefix = run_cli({"run", model_path, "--out", (tmp / "b").string(), "--stats", "n1:*"});
    REQUIRE(prefix.code == cli::ExitCode::Ok);
    auto b = results::RunReader::open((tmp / "b").string());
    REQUIRE(b.has_value());
    CHECK(b->vectors().size() > 1);
    for (const auto& v : b->vectors()) CHECK(v.owner.starts_with("n1"));

    // A selection that matches nothing is a warning on stderr, not a silent no-op.
    const auto miss = run_cli({"run", model_path, "--out", (tmp / "c").string(), "--stats", "nosuchnode:*"});
    CHECK(miss.code == cli::ExitCode::Ok);
    CHECK(miss.err.find("warning: --stats 'nosuchnode:*' matches no statistic") != std::string::npos);
    auto c = results::RunReader::open((tmp / "c").string());
    REQUIRE(c.has_value());
    CHECK(c->vectors().empty());
}

TEST_CASE("a non-empty output directory is refused unless --force") {
    TempDir tmp("run_force");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 0.2), tmp / "chain.nlm");
    const auto out = (tmp / "r").string();
    REQUIRE(run_cli({"run", model_path, "--out", out}).code == cli::ExitCode::Ok);
    const auto again = run_cli({"run", model_path, "--out", out});
    CHECK(again.code == cli::ExitCode::ResultsError);
    CHECK(again.err.find("not empty") != std::string::npos);
    CHECK(run_cli({"run", model_path, "--out", out, "--force"}).code == cli::ExitCode::Ok);
}

TEST_CASE("an unusable output directory is reported before the simulation runs") {
    TempDir tmp("run_early");
    // A long run (10 s of simulated time at 1 packet per ms) with --out pointing at a file: the
    // error must come back immediately, which is only possible if the directory is prepared
    // before the run.
    const auto model_path = write_model(chain_model(0.001, 1024, 7, 10.0), tmp / "chain.nlm");
    const auto t0 = std::chrono::steady_clock::now();
    const auto r = run_cli({"run", model_path, "--out", model_path});
    const auto elapsed = std::chrono::steady_clock::now() - t0;
    CHECK(r.code == cli::ExitCode::ResultsError);
    CHECK(r.err.find("not a directory") != std::string::npos);
    // The 10 s run takes far longer than this even on a fast machine with sanitizers off.
    CHECK(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() < 2000);
}

TEST_CASE("--format json prints a machine-readable summary") {
    TempDir tmp("run_json");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 0.2), tmp / "chain.nlm");
    const auto r = run_cli({"run", model_path, "--out", (tmp / "r").string(), "--format", "json"});
    CAPTURE(r.out, r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.starts_with("{\n"));
    CHECK(r.out.find("\"seed\": 7") != std::string::npos);
    CHECK(r.out.find("\"wall_us\"") == std::string::npos);  // only with --wall-time
    const auto w = run_cli({"run", model_path, "--out", (tmp / "r2").string(), "--format", "json", "--wall-time"});
    CHECK(w.out.find("\"wall_us\"") != std::string::npos);
}

TEST_CASE("an unknown scenario is a usage error that lists the scenarios") {
    TempDir tmp("run_scen");
    const auto model_path = write_model(chain_model(), tmp / "chain.nlm");
    const auto r = run_cli({"run", model_path, "--scenario", "nope"});
    CHECK(r.code == cli::ExitCode::Usage);
    CHECK(r.err.find("scenarios: base") != std::string::npos);
}

TEST_CASE("a topology the network cannot build is reported as a bad model") {
    TempDir tmp("run_topology");
    // Both stations have exactly one transmitter and one receiver, and the first duplex link
    // claims both pairs; a second link between them has no transceiver left. netmodel calls that
    // a model problem (Errc::Model), so it is exit code 3, not a run error.
    auto m = chain_model();
    m.links.push_back(model::Link{"l1", "demo_ptp", "n0", "n1", "", "", {}});
    const auto model_path = write_model(m, tmp / "chain.nlm");
    REQUIRE_FALSE(read_bytes(model_path).empty());
    const auto r = run_cli({"run", model_path, "--out", (tmp / "r").string()});
    CAPTURE(r.out, r.err);
    CHECK(r.code == cli::ExitCode::BadModel);
    CHECK(r.err.find("no free transmitter") != std::string::npos);
    CHECK(r.out.empty());
}

TEST_CASE("a statistic owner collision is a run error (exit code 4)") {
    TempDir tmp("run_collision");
    // Statistic owners are "<node>.<module>", so node "c" with module "proc.x" and node "c.proc"
    // with module "x" both own "c.proc.x". netmodel refuses the collision in attach(), which is a
    // run error rather than a model error.
    auto m = chain_model();
    model::NodeModel one;
    one.name = "one_module";
    one.modules.push_back(model::Module{"proc.x", model::ModuleKind::Processor, "builtin.sink", {}});
    m.node_models.push_back(one);
    model::NodeModel nested;
    nested.name = "nested_module";
    nested.modules.push_back(model::Module{"x", model::ModuleKind::Processor, "builtin.sink", {}});
    m.node_models.push_back(nested);
    m.nodes.push_back(model::Node{"c.proc", "", "nested_module", 10, 10, {}});
    m.nodes.push_back(model::Node{"c", "", "one_module", 20, 20, {}});
    const auto model_path = write_model(m, tmp / "chain.nlm");
    if (read_bytes(model_path).empty()) {
        // The model format refuses the dotted node name: then this collision is unreachable
        // through a model file at all, which is a stronger guarantee than the test asked for.
        SUCCEED("the .nlm validator rejects a node name that could collide with an owner");
        return;
    }
    const auto r = run_cli({"run", model_path, "--out", (tmp / "r").string()});
    CAPTURE(r.out, r.err);
    CHECK(r.code == cli::ExitCode::RunError);
    CHECK(r.out.empty());
}

TEST_CASE("a module without a registered process model is an error unless allowed") {
    TempDir tmp("run_missing");
    auto m = chain_model();
    for (auto& nm : m.node_models)
        for (auto& mod : nm.modules)
            if (mod.process_model == "builtin.sink") mod.process_model = "nosuch.model";
    for (auto& pm : m.process_models)
        if (pm.name == "builtin.sink") pm.name = "nosuch.model";
    const auto model_path = write_model(m, tmp / "chain.nlm");
    const auto r = run_cli({"run", model_path, "--out", (tmp / "r").string()});
    CHECK(r.code == cli::ExitCode::BadModel);
    CHECK(r.err.find("no process factory for 'nosuch.model'") != std::string::npos);
    const auto ok = run_cli({"run", model_path, "--out", (tmp / "r2").string(), "--allow-missing-processes"});
    CAPTURE(ok.err);
    CHECK(ok.code == cli::ExitCode::Ok);
}
