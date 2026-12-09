// Determinism of the driver: the same seed produces byte-identical run directories, and neither
// the partition count nor the thread count may change a single byte of the results.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

#include "helpers.hpp"
#include "netlab/results/reader.hpp"

using namespace netlab;
using namespace netlab::cli::test;

namespace {

// Everything a run writes, as raw bytes, keyed by the file's relative path.
std::vector<std::pair<std::string, std::vector<std::uint8_t>>> dir_bytes(const std::filesystem::path& dir) {
    std::vector<std::pair<std::string, std::vector<std::uint8_t>>> out;
    for (const auto& rel : list_files(dir)) out.emplace_back(rel, read_bytes(dir / rel));
    return out;
}

}  // namespace

TEST_CASE("the same command twice writes byte-identical run directories") {
    TempDir tmp("det_same");
    const auto model_path = write_model(chain_model(0.01, 1024, 7, 1.0), tmp / "chain.nlm");
    const std::vector<std::string> stats{"--stats", "*:*"};
    auto args = [&](const char* out) {
        std::vector<std::string> a{"run", model_path, "--out", (tmp / out).string(), "--trace"};
        a.insert(a.end(), stats.begin(), stats.end());
        return a;
    };
    REQUIRE(run_cli(args("a")).code == cli::ExitCode::Ok);
    REQUIRE(run_cli(args("b")).code == cli::ExitCode::Ok);
    std::string diff;
    CHECK(dirs_identical(tmp / "a", tmp / "b", diff));
    CAPTURE(diff);
    // Every vector that was asked for is there, and the fixed files are exactly these three
    // plus the trace: nothing that could carry a timestamp or a host name.
    const auto files = list_files(tmp / "a");
    std::vector<std::string> fixed;
    for (const auto& f : files)
        if (!f.starts_with("vectors/")) fixed.push_back(f);
    CHECK(fixed == std::vector<std::string>{"manifest.json", "meta.bin", "scalars.bin", "trace.txt"});
    CHECK(files.size() > fixed.size());
}

TEST_CASE("different seeds produce different results but the same file set") {
    TempDir tmp("det_seed");
    const auto model_path = write_model(chain_model(0.01, 1024, 7, 0.5), tmp / "chain.nlm");
    REQUIRE(run_cli({"run", model_path, "--out", (tmp / "s1").string(), "--seed", "1"}).code == cli::ExitCode::Ok);
    REQUIRE(run_cli({"run", model_path, "--out", (tmp / "s2").string(), "--seed", "2"}).code == cli::ExitCode::Ok);
    CHECK(list_files(tmp / "s1") == list_files(tmp / "s2"));
    // The seed and the configuration hash are recorded, so the two runs are distinguishable.
    auto m1 = results::read_meta(tmp / "s1" / "meta.bin");
    auto m2 = results::read_meta(tmp / "s2" / "meta.bin");
    REQUIRE(m1.has_value());
    REQUIRE(m2.has_value());
    CHECK(m1->seed == 1);
    CHECK(m2->seed == 2);
    CHECK(m1->config_hash != m2->config_hash);
}

TEST_CASE("results are independent of the partition count and the thread count") {
    TempDir tmp("det_par");
    // A line of eight stations: the partitioner can split it many ways. The links have a bit
    // error rate, so the run really draws from the per-module random streams - the property most
    // at risk when the run is split across partitions and threads. Without it the model's event
    // sequence is fixed whatever the streams do, and this matrix would pass even if partitioning
    // corrupted every one of them.
    const auto model_path = write_model(line_model(8, 0.005, 11, 0.5, 1e-4), tmp / "line.nlm");

    REQUIRE(run_cli({"run", model_path, "--out", (tmp / "ref").string(), "--stats", "*:*"}).code ==
            cli::ExitCode::Ok);
    const auto reference = dir_bytes(tmp / "ref");
    REQUIRE_FALSE(reference.empty());

    // Randomness was really drawn, and it really changed the run: bit errors were sampled per
    // packet and some packets were hit. If this ever degrades to a deterministic model again, the
    // matrix below stops testing what it claims to test.
    {
        auto scalars = results::ScalarReader::open(tmp / "ref" / "scalars.bin");
        REQUIRE(scalars.has_value());
        std::uint64_t draws = 0;
        double worst = 0;
        for (const auto& r : scalars->records())
            if (r.name.find("bit errors per packet") != std::string::npos && r.stat) {
                draws += r.stat->count();
                worst = std::max(worst, r.stat->max());
            }
        CHECK(draws > 100);
        CHECK(worst > 0.0);
    }

    for (const char* partitions : {"1", "2", "4", "8"}) {
        for (const char* threads : {"1", "2", "4", "8"}) {
            const std::string out = (tmp / (std::string("p") + partitions + "t" + threads)).string();
            const auto r = run_cli({"run", model_path, "--out", out, "--partitions", partitions, "--threads",
                                    threads, "--stats", "*:*"});
            CAPTURE(partitions, threads, r.err);
            REQUIRE(r.code == cli::ExitCode::Ok);
            // The run really was split and really used that many threads - otherwise this test
            // would compare sixteen identical sequential runs. `threads` is the number of worker
            // threads the kernel created, which is min(request, partitions) because a partition
            // is never worked on by two threads; asserting the echo of the request instead would
            // make this check self-fulfilling.
            const auto effective = std::min(std::stoul(partitions), std::stoul(threads));
            CHECK(r.out.find(std::string("partitions: ") + partitions + "\n") != std::string::npos);
            CHECK(r.out.find("threads: " + std::to_string(effective) + "\n") != std::string::npos);
            CHECK(r.out.find(std::string("threads_requested: ") + threads + "\n") != std::string::npos);
            // Everything but the manifest - scalars, every vector and even meta.bin with its
            // configuration hash - must be bit-identical; only the manifest records how the run
            // was scheduled.
            auto a = list_files(out);
            auto b = list_files(tmp / "ref");
            REQUIRE(a == b);
            for (const auto& rel : a) {
                if (rel == "manifest.json") continue;
                CAPTURE(rel);
                CHECK(read_bytes(std::filesystem::path(out) / rel) == read_bytes(tmp / "ref" / rel));
            }
        }
    }
}

TEST_CASE("the manifest differs from the reference only in the configuration it records") {
    TempDir tmp("det_manifest");
    const auto model_path = write_model(line_model(4, 0.01, 5, 0.2), tmp / "line.nlm");
    REQUIRE(run_cli({"run", model_path, "--out", (tmp / "a").string()}).code == cli::ExitCode::Ok);
    REQUIRE(run_cli({"run", model_path, "--out", (tmp / "b").string(), "--partitions", "4", "--threads", "4"}).code ==
            cli::ExitCode::Ok);
    const auto a = read_text(tmp / "a" / "manifest.json");
    const auto b = read_text(tmp / "b" / "manifest.json");
    CHECK(a != b);
    CHECK(a.find("\"partitions\": 1") != std::string::npos);
    CHECK(b.find("\"partitions\": 4") != std::string::npos);
    CHECK(a.find("\"threads\": 1") != std::string::npos);
    CHECK(b.find("\"threads\": 4") != std::string::npos);
    // The manifest records both: what the kernel really ran with, and what was asked for.
    REQUIRE(run_cli({"run", model_path, "--out", (tmp / "c").string(), "--partitions", "1", "--threads", "8"})
                .code == cli::ExitCode::Ok);
    const auto c = read_text(tmp / "c" / "manifest.json");
    CHECK(c.find("\"threads\": 1") != std::string::npos);
    CHECK(c.find("\"threads_requested\": 8") != std::string::npos);
    // The event count is a property of the model, not of the schedule.
    const auto events_of = [](const std::string& text) {
        const auto at = text.find("\"events\": ");
        REQUIRE(at != std::string::npos);
        return text.substr(at, text.find(',', at) - at);
    };
    CHECK(events_of(a) == events_of(b));
    // Nothing in the manifest looks like a wall-clock timestamp or a host name.
    for (const char* forbidden : {"wall", "time_utc", "host", "user", "date", "pid"})
        CHECK(a.find(forbidden) == std::string::npos);
}

TEST_CASE("a json model and the equivalent nlm model give identical results") {
    TempDir tmp("det_json");
    const auto m = chain_model(0.01, 1024, 7, 0.3);
    const auto nlm = write_model(m, tmp / "chain.nlm");
    const auto json = write_model(m, tmp / "chain.json");
    REQUIRE(run_cli({"run", nlm, "--out", (tmp / "a").string()}).code == cli::ExitCode::Ok);
    REQUIRE(run_cli({"run", json, "--out", (tmp / "b").string()}).code == cli::ExitCode::Ok);
    CHECK(read_bytes(tmp / "a" / "scalars.bin") == read_bytes(tmp / "b" / "scalars.bin"));
    // Same model, same configuration => same hash, whatever the file format it came from.
    auto ma = results::read_meta(tmp / "a" / "meta.bin");
    auto mb = results::read_meta(tmp / "b" / "meta.bin");
    REQUIRE(ma.has_value());
    REQUIRE(mb.has_value());
    CHECK(ma->config_hash == mb->config_hash);
}

// --progress must change nothing but stderr. Stepping the kernel every hundredth of the duration
// used to overflow the int64 picosecond clock for a duration near its end (the step clock was a
// plain signed addition, and duration/100 is floored, so the loop stepped past `until`): the
// wrapped negative time was refused by the kernel, so `--progress` turned an exit-0 run into
// exit 4 and wrote no run directory at all.
TEST_CASE("--progress changes nothing, even at the end of the picosecond clock") {
    TempDir tmp("det_progress_clock");
    // Five packets, so the run is over long before the scenario is.
    const auto model_path = write_model(chain_model(1.0, 1024, 7, 1.0, 0.0, 5), tmp / "tiny.nlm");
    const char* duration = "9199999999999998976ps";  // 9.2e18 ps, not a multiple of 100
    const auto a = run_cli({"run", model_path, "--duration", duration, "--out", (tmp / "a").string()});
    const auto b =
        run_cli({"run", model_path, "--duration", duration, "--out", (tmp / "b").string(), "--progress"});
    CAPTURE(a.err, b.err.substr(0, 400));
    REQUIRE(a.code == cli::ExitCode::Ok);
    REQUIRE(b.code == cli::ExitCode::Ok);
    std::string diff;
    CHECK(dirs_identical(tmp / "a", tmp / "b", diff));
    CAPTURE(diff);
    CHECK(b.err.find("netlab: t=") != std::string::npos);
}
