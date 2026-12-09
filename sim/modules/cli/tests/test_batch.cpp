// `netlab batch`: seed sweeps, sequentially and in parallel processes, and the aggregation of a
// sweep against the hand computation.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "helpers.hpp"
#include "netlab/results/reader.hpp"

using Catch::Approx;
using namespace netlab;
using namespace netlab::cli::test;

namespace {

constexpr const char* kReceived = "Traffic Sink.Traffic Received (packets/sec)";

double received_of(const std::filesystem::path& run_dir) {
    auto s = results::ScalarReader::open(run_dir / "scalars.bin");
    REQUIRE(s.has_value());
    const auto* rec = s->find("n1.proc", kReceived);
    REQUIRE(rec != nullptr);
    return rec->value;
}

}  // namespace

TEST_CASE("a sequential sweep writes one directory per seed plus the index") {
    TempDir tmp("batch_seq");
    const auto model_path = write_model(chain_model(0.01, 1024, 7, 0.5, 1e-4), tmp / "chain.nlm");
    const auto out = (tmp / "sweep").string();
    const auto r = run_cli({"batch", model_path, "--out", out, "--seeds", "3,1,2"});
    CAPTURE(r.out, r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);

    // The table lists the seeds in the order they were given, not sorted.
    const auto first = r.out.find("3");
    CHECK(first != std::string::npos);
    CHECK(r.out.find("\n1 ") > first);
    for (const char* seed : {"seed-1", "seed-2", "seed-3"}) {
        CHECK(std::filesystem::exists(std::filesystem::path(out) / seed / "scalars.bin"));
        CHECK(std::filesystem::exists(std::filesystem::path(out) / seed / "meta.bin"));
    }
    CHECK(std::filesystem::exists(std::filesystem::path(out) / "sweep.json"));

    const auto index = read_text(std::filesystem::path(out) / "sweep.json");
    CHECK(index.find("\"sweep_version\": 1") != std::string::npos);
    // The runs appear in sweep order, with their run ids.
    const auto p3 = index.find("\"seed\": 3");
    const auto p1 = index.find("\"seed\": 1");
    const auto p2 = index.find("\"seed\": 2");
    CHECK(p3 < p1);
    CHECK(p1 < p2);
    CHECK(index.find("\"status\": \"failed\"") == std::string::npos);

    // run_id is the index in the sweep, so meta.bin identifies the run inside the sweep.
    auto m = results::read_meta(std::filesystem::path(out) / "seed-1" / "meta.bin");
    REQUIRE(m.has_value());
    CHECK(m->seed == 1);
    CHECK(m->run_id == 1);
}

TEST_CASE("the seeds really change the results") {
    TempDir tmp("batch_random");
    const auto model_path = write_model(chain_model(0.01, 1024, 7, 0.5, 2e-4), tmp / "chain.nlm");
    const auto out = (tmp / "sweep").string();
    REQUIRE(run_cli({"batch", model_path, "--out", out, "--seeds", "1,2,3,4,5"}).code == cli::ExitCode::Ok);
    std::vector<double> values;
    for (int s = 1; s <= 5; ++s) values.push_back(received_of(std::filesystem::path(out) / ("seed-" + std::to_string(s))));
    CHECK(std::adjacent_find(values.begin(), values.end(), std::not_equal_to<>()) != values.end());
    // ... and every run of the same seed is reproducible.
    const auto again = (tmp / "again").string();
    REQUIRE(run_cli({"batch", model_path, "--out", again, "--seeds", "1,2,3,4,5"}).code == cli::ExitCode::Ok);
    std::string diff;
    for (int s = 1; s <= 5; ++s) {
        const std::string d = "seed-" + std::to_string(s);
        CHECK(dirs_identical(std::filesystem::path(out) / d, std::filesystem::path(again) / d, diff));
        CAPTURE(diff);
    }
}

TEST_CASE("a parallel sweep is byte-identical to the sequential one") {
    TempDir tmp("batch_par");
    const auto model_path = write_model(chain_model(0.01, 1024, 7, 0.4, 1e-4), tmp / "chain.nlm");
    const auto seq = (tmp / "seq").string();
    const auto par = (tmp / "par").string();
    const auto a = run_cli({"batch", model_path, "--out", seq, "--seed-count", "6", "--jobs", "1"});
    const auto b = run_cli({"batch", model_path, "--out", par, "--seed-count", "6", "--jobs", "4"});
    CAPTURE(a.err, b.err);
    REQUIRE(a.code == cli::ExitCode::Ok);
    REQUIRE(b.code == cli::ExitCode::Ok);
    // The printed table carries only per-seed facts, so it cannot depend on --jobs.
    CHECK(a.out == b.out);
    CHECK(read_text(std::filesystem::path(seq) / "sweep.json") ==
          read_text(std::filesystem::path(par) / "sweep.json"));
    for (int s = 1; s <= 6; ++s) {
        const std::string d = "seed-" + std::to_string(s);
        std::string diff;
        CHECK(dirs_identical(std::filesystem::path(seq) / d, std::filesystem::path(par) / d, diff));
        CAPTURE(d, diff);
    }
}

TEST_CASE("--seed-count and --seed-base generate consecutive seeds") {
    TempDir tmp("batch_count");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 0.2), tmp / "chain.nlm");
    const auto out = (tmp / "s").string();
    REQUIRE(run_cli({"batch", model_path, "--out", out, "--seed-count", "3", "--seed-base", "100"}).code ==
            cli::ExitCode::Ok);
    for (const char* d : {"seed-100", "seed-101", "seed-102"})
        CHECK(std::filesystem::exists(std::filesystem::path(out) / d / "meta.bin"));
}

TEST_CASE("sweep aggregation matches the hand computation over the sweep's own runs") {
    TempDir tmp("batch_agg");
    const auto model_path = write_model(chain_model(0.01, 1024, 7, 0.5, 2e-4), tmp / "chain.nlm");
    const auto out = (tmp / "sweep").string();
    REQUIRE(run_cli({"batch", model_path, "--out", out, "--seeds", "1,2,3,4,5"}).code == cli::ExitCode::Ok);

    std::vector<std::string> dirs;
    std::vector<double> values;
    for (int s = 1; s <= 5; ++s) {
        dirs.push_back((std::filesystem::path(out) / ("seed-" + std::to_string(s))).string());
        values.push_back(received_of(dirs.back()));
    }
    // Hand computation: unbiased sample mean and standard deviation of the five run values.
    double sum = 0;
    for (double v : values) sum += v;
    const double mean = sum / 5.0;
    double ss = 0;
    for (double v : values) ss += (v - mean) * (v - mean);
    const double stddev = std::sqrt(ss / 4.0);
    // t_{0.975, 4} = 2.776445105198631 (Student's t, 4 degrees of freedom).
    const double half = 2.776445105198631 * stddev / std::sqrt(5.0);

    std::vector<std::string> args{"stats", "--aggregate", "--filter", std::string("n1.proc:") + kReceived,
                                 "--format", "csv"};
    args.insert(args.end(), dirs.begin(), dirs.end());
    const auto r = run_cli(args);
    CAPTURE(r.out, r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);
    // owner,name,runs,mean,stddev,ci_lo,ci_hi,half_width,min,max
    const auto rows = parse_csv(r.out);
    REQUIRE(rows.size() == 2);
    const auto& fields = rows[1];
    REQUIRE(fields.size() == 10);
    CHECK(fields[0] == "n1.proc");
    CHECK(fields[2] == "5");
    CHECK(std::stod(fields[3]) == Approx(mean).epsilon(1e-15));
    CHECK(std::stod(fields[4]) == Approx(stddev).epsilon(1e-15));
    CHECK(std::stod(fields[7]) == Approx(half).epsilon(1e-9));
    CHECK(std::stod(fields[5]) == Approx(mean - half).epsilon(1e-9));
    CHECK(std::stod(fields[6]) == Approx(mean + half).epsilon(1e-9));
    CHECK(std::stod(fields[8]) == Approx(*std::min_element(values.begin(), values.end())));
    CHECK(std::stod(fields[9]) == Approx(*std::max_element(values.begin(), values.end())));
}

TEST_CASE("batch usage errors") {
    TempDir tmp("batch_usage");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 0.1), tmp / "chain.nlm");
    CHECK(run_cli({"batch", model_path, "--out", (tmp / "a").string()}).code == cli::ExitCode::Usage);
    CHECK(run_cli({"batch", model_path, "--seeds", "1"}).code == cli::ExitCode::Usage);
    CHECK(run_cli({"batch", model_path, "--out", (tmp / "b").string(), "--seeds", "1", "--seed-count", "2"}).code ==
          cli::ExitCode::Usage);
    const auto seed_err = run_cli({"batch", model_path, "--out", (tmp / "c").string(), "--seed", "1"});
    CHECK(seed_err.code == cli::ExitCode::Usage);
    CHECK(seed_err.err.find("not a batch option") != std::string::npos);
    CHECK(run_cli({"batch", model_path, "--out", (tmp / "d").string(), "--seed-count", "0"}).code ==
          cli::ExitCode::Usage);
    CHECK(run_cli({"batch", model_path, "--out", (tmp / "e").string(), "--seeds", "1", "--jobs", "0"}).code ==
          cli::ExitCode::Usage);
}

TEST_CASE("a failing run is reported per seed and the sweep exit code says so") {
    TempDir tmp("batch_fail");
    auto m = chain_model(0.1, 1024, 7, 0.2);
    m.scenarios.clear();  // no duration anywhere -> every run is a usage error
    const auto model_path = write_model(m, tmp / "chain.nlm");
    const auto r = run_cli({"batch", model_path, "--out", (tmp / "s").string(), "--seeds", "1,2"});
    CHECK(r.code == cli::ExitCode::Usage);
    CHECK(r.out.find("failed") != std::string::npos);
    const auto index = read_text(tmp / "s" / "sweep.json");
    CHECK(index.find("\"status\": \"failed\"") != std::string::npos);
    CHECK(index.find("\"error\": \"no simulation duration") != std::string::npos);
}

TEST_CASE("`run --seeds` is the same sweep as `batch`") {
    TempDir tmp("batch_runseeds");
    const auto model_path = write_model(chain_model(0.01, 1024, 7, 0.3, 1e-4), tmp / "chain.nlm");
    const auto a = run_cli({"run", model_path, "--out", (tmp / "a").string(), "--seeds", "1,2"});
    const auto b = run_cli({"batch", model_path, "--out", (tmp / "b").string(), "--seeds", "1,2"});
    CAPTURE(a.err, b.err);
    REQUIRE(a.code == cli::ExitCode::Ok);
    REQUIRE(b.code == cli::ExitCode::Ok);
    CHECK(a.out == b.out);
    std::string diff;
    CHECK(dirs_identical(tmp / "a" / "seed-1", tmp / "b" / "seed-1", diff));
    CAPTURE(diff);
    // Without --out a sweep has nowhere to put the runs.
    CHECK(run_cli({"run", model_path, "--seeds", "1,2"}).code == cli::ExitCode::Usage);
}
