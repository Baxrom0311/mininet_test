// `netlab stats`: the printing, filtering and aggregation of run directories.
//
// The formatting is pinned with golden files over a synthetic run directory written through
// results::RunWriter, so these tests stay stable when the simulation models change, and the
// numbers are known exactly.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "helpers.hpp"
#include "netlab/cli/format.hpp"
#include "netlab/results/writer.hpp"

using Catch::Approx;
using namespace netlab;
using namespace netlab::cli::test;

namespace {

// A run directory with one of every kind of scalar record plus one vector.
void write_synthetic_run(const std::filesystem::path& dir, std::uint64_t seed, double alpha) {
    results::RunMeta meta;
    meta.run_id = 4;
    meta.seed = seed;
    meta.config_hash = 0xABCDEF0123456789ull;
    auto w = results::RunWriter::create(dir, meta);
    REQUIRE(w.has_value());
    REQUIRE(w->write_scalar("owner.a", "alpha", alpha).has_value());
    REQUIRE(w->write_int("owner.a", "beta", 42).has_value());
    results::SampleStat st;
    st.add(1.0);
    st.add(2.0);
    st.add(6.0);
    REQUIRE(w->write_stat("owner.b", "gamma", st).has_value());
    auto h = results::Histogram::uniform(0.0, 4.0, 4);
    h.add(0.5);
    h.add(1.5);
    h.add(1.5);
    REQUIRE(w->write_histogram("owner.b", "hist", h).has_value());
    auto vec = w->open_vector("owner.a", "series");
    REQUIRE(vec.has_value());
    (*vec)->record(SimTime{}, 1.0);
    (*vec)->record(SimTime::from_ms(1), 2.0);
    (*vec)->record(SimTime::from_ms(2), 3.5);
    REQUIRE(w->close().has_value());
}

std::string golden(const char* name) {
    const std::filesystem::path p = std::filesystem::path(NETLAB_CLI_GOLDEN_DIR) / name;
    std::ifstream f(p, std::ios::binary);
    REQUIRE(f.good());
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

void write_golden(const char* name, const std::string& text) {
    const std::filesystem::path p = std::filesystem::path(NETLAB_CLI_GOLDEN_DIR) / name;
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    REQUIRE(f.good());
    f << text;
}

}  // namespace

// Hidden: run `netlab_cli_tests "[.regen]"` after a deliberate format change, then read the
// diff of sim/modules/cli/tests/golden/ before committing it.
TEST_CASE("regenerate the stats golden files", "[.regen]") {
    TempDir tmp("stats_regen");
    const auto dir = (tmp / "run").string();
    write_synthetic_run(dir, 11, 1.5);
    write_golden("stats_text.txt", run_cli({"stats", dir}).out);
    write_golden("stats_csv.csv", run_cli({"stats", dir, "--format", "csv"}).out);
    write_golden("stats_json.json", run_cli({"stats", dir, "--format", "json"}).out);
}

TEST_CASE("scalar listing: text, csv and json are pinned by golden files") {
    TempDir tmp("stats_golden");
    const auto dir = (tmp / "run").string();
    write_synthetic_run(dir, 11, 1.5);

    const auto text = run_cli({"stats", dir});
    CAPTURE(text.err);
    REQUIRE(text.code == cli::ExitCode::Ok);
    CHECK(text.err.empty());
    CHECK(text.out == golden("stats_text.txt"));

    const auto csv = run_cli({"stats", dir, "--format", "csv"});
    REQUIRE(csv.code == cli::ExitCode::Ok);
    CHECK(csv.out == golden("stats_csv.csv"));

    const auto json = run_cli({"stats", dir, "--format", "json"});
    REQUIRE(json.code == cli::ExitCode::Ok);
    CHECK(json.out == golden("stats_json.json"));
}

TEST_CASE("rows are sorted by owner and name, never by file order") {
    TempDir tmp("stats_sort");
    const auto dir = (tmp / "run").string();
    results::RunMeta meta;
    auto w = results::RunWriter::create(dir, meta);
    REQUIRE(w.has_value());
    // Written in reverse order on purpose.
    REQUIRE(w->write_scalar("z", "z", 1).has_value());
    REQUIRE(w->write_scalar("z", "a", 2).has_value());
    REQUIRE(w->write_scalar("a", "z", 3).has_value());
    REQUIRE(w->write_scalar("a", "a", 4).has_value());
    REQUIRE(w->close().has_value());
    const auto r = run_cli({"stats", dir, "--format", "csv"});
    REQUIRE(r.code == cli::ExitCode::Ok);
    const auto a_a = r.out.find("\na,a,");
    const auto a_z = r.out.find("\na,z,");
    const auto z_a = r.out.find("\nz,a,");
    const auto z_z = r.out.find("\nz,z,");
    CHECK(a_a < a_z);
    CHECK(a_z < z_a);
    CHECK(z_a < z_z);
}

TEST_CASE("--filter selects by owner and name globs") {
    TempDir tmp("stats_filter");
    const auto dir = (tmp / "run").string();
    write_synthetic_run(dir, 11, 1.5);
    const auto all = run_cli({"stats", dir, "--format", "csv"});
    const auto some = run_cli({"stats", dir, "--format", "csv", "--filter", "owner.a:*"});
    const auto one = run_cli({"stats", dir, "--format", "csv", "--filter", "*:alpha"});
    const auto none = run_cli({"stats", dir, "--format", "csv", "--filter", "nothing:*"});
    REQUIRE(all.code == cli::ExitCode::Ok);
    CHECK(std::count(all.out.begin(), all.out.end(), '\n') == 5);   // header + 4 scalars
    CHECK(std::count(some.out.begin(), some.out.end(), '\n') == 3);  // header + alpha + beta
    CHECK(std::count(one.out.begin(), one.out.end(), '\n') == 2);
    CHECK(std::count(none.out.begin(), none.out.end(), '\n') == 1);  // header only
    // The owner shorthand of `run --stats` works here too.
    const auto prefix = run_cli({"stats", dir, "--format", "csv", "--filter", "owner:*"});
    CHECK(std::count(prefix.out.begin(), prefix.out.end(), '\n') == 5);
    // Several --filter options are a union.
    const auto two = run_cli({"stats", dir, "--format", "csv", "--filter", "*:alpha", "--filter", "*:beta"});
    CHECK(std::count(two.out.begin(), two.out.end(), '\n') == 3);
}

TEST_CASE("--meta prints the run metadata") {
    TempDir tmp("stats_meta");
    const auto dir = (tmp / "run").string();
    write_synthetic_run(dir, 11, 1.5);
    const auto r = run_cli({"stats", dir, "--meta", "--format", "csv"});
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.find("run_id,seed,config_hash,schema_version") != std::string::npos);
    CHECK(r.out.find(",4,11,12379813738877118345,1") != std::string::npos);
}

TEST_CASE("--vectors and --samples read the sample series") {
    TempDir tmp("stats_vec");
    const auto dir = (tmp / "run").string();
    write_synthetic_run(dir, 11, 1.5);
    const auto v = run_cli({"stats", dir, "--vectors", "--format", "csv"});
    CAPTURE(v.err);
    REQUIRE(v.code == cli::ExitCode::Ok);
    const auto vrows = parse_csv(v.out);
    REQUIRE(vrows.size() == 2);
    CHECK(vrows[0] == std::vector<std::string>{"owner", "name", "samples", "t_first", "t_last", "min", "max",
                                               "mean", "stddev", "complete"});
    // Samples (0 s, 1), (1 ms, 2), (2 ms, 3.5): mean 13/6, unbiased stddev sqrt(19/12) (the
    // summary's two-pass variance differs from the exact decimal in the last two ulp).
    REQUIRE(vrows[1].size() == 10);
    CHECK(vrows[1][0] == "owner.a");
    CHECK(vrows[1][1] == "series");
    CHECK(vrows[1][2] == "3");
    CHECK(vrows[1][3] == "0");
    CHECK(vrows[1][4] == "0.002");
    CHECK(vrows[1][5] == "1");
    CHECK(vrows[1][6] == "3.5");
    CHECK(std::stod(vrows[1][7]) == Approx(13.0 / 6.0).epsilon(1e-15));
    CHECK(std::stod(vrows[1][8]) == Approx(std::sqrt(19.0 / 12.0)).epsilon(1e-14));
    CHECK(vrows[1][9] == "yes");

    const auto s = run_cli({"stats", dir, "--samples", "owner.a:series", "--format", "csv"});
    REQUIRE(s.code == cli::ExitCode::Ok);
    CHECK(s.out == "time_s,value\n0,1\n0.001,2\n0.002,3.5\n");

    // --verify recomputes the chunk CRCs.
    CHECK(run_cli({"stats", dir, "--vectors", "--verify"}).code == cli::ExitCode::Ok);
    // A vector that does not exist is an error, not an empty table.
    const auto missing = run_cli({"stats", dir, "--samples", "owner.a:nope"});
    CHECK(missing.code == cli::ExitCode::ResultsError);
    CHECK(run_cli({"stats", dir, "--samples", "noColon"}).code == cli::ExitCode::Usage);
}

TEST_CASE("several run directories are listed with a run column, in command-line order") {
    TempDir tmp("stats_many");
    write_synthetic_run(tmp / "r1", 1, 1.0);
    write_synthetic_run(tmp / "r2", 2, 2.0);
    const auto r = run_cli({"stats", (tmp / "r2").string(), (tmp / "r1").string(), "--format", "csv", "--filter",
                            "owner.a:alpha"});
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.starts_with("run,owner,name,kind,value,count,min,max,mean,stddev\n"));
    CHECK(r.out.find("r2") < r.out.find("r1"));
}

TEST_CASE("aggregation over three runs matches the hand computation") {
    TempDir tmp("stats_agg");
    // alpha = 1, 2, 6  ->  mean 3, sample stddev sqrt(7), t_{0.975,2} = 4.302652729911275
    write_synthetic_run(tmp / "r1", 1, 1.0);
    write_synthetic_run(tmp / "r2", 2, 2.0);
    write_synthetic_run(tmp / "r3", 3, 6.0);
    const double mean = 3.0;
    const double stddev = std::sqrt(7.0);
    const double half = 4.302652729911275 * stddev / std::sqrt(3.0);

    const auto r = run_cli({"stats", "--aggregate", "--filter", "owner.a:alpha", "--format", "csv",
                            (tmp / "r1").string(), (tmp / "r2").string(), (tmp / "r3").string()});
    CAPTURE(r.out, r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);
    const auto rows = parse_csv(r.out);
    REQUIRE(rows.size() == 2);
    CHECK(rows[0] == std::vector<std::string>{"owner", "name", "runs", "mean", "stddev", "ci_lo", "ci_hi",
                                              "half_width", "min", "max"});
    const auto& f = rows[1];
    REQUIRE(f.size() == 10);
    CHECK(f[0] == "owner.a");
    CHECK(f[1] == "alpha");
    CHECK(f[2] == "3");
    CHECK(std::stod(f[3]) == Approx(mean).epsilon(1e-15));
    CHECK(std::stod(f[4]) == Approx(stddev).epsilon(1e-15));
    // The half width uses the t quantile computed by netlab_results, which agrees with the
    // tabulated 4.302652729911275 to about ten digits.
    CHECK(std::stod(f[7]) == Approx(half).epsilon(1e-9));
    CHECK(std::stod(f[5]) == Approx(mean - half).epsilon(1e-9));
    CHECK(std::stod(f[6]) == Approx(mean + half).epsilon(1e-9));
    CHECK(std::stod(f[8]) == Approx(1.0));
    CHECK(std::stod(f[9]) == Approx(6.0));

    // The order of the run directories does not change the aggregation.
    const auto reversed = run_cli({"stats", "--aggregate", "--filter", "owner.a:alpha", "--format", "csv",
                                   (tmp / "r3").string(), (tmp / "r1").string(), (tmp / "r2").string()});
    CHECK(reversed.out == r.out);

    // A different confidence level widens the interval.
    const auto wide = run_cli({"stats", "--aggregate", "--filter", "owner.a:alpha", "--level", "0.99", "--format",
                               "csv", (tmp / "r1").string(), (tmp / "r2").string(), (tmp / "r3").string()});
    REQUIRE(wide.code == cli::ExitCode::Ok);
    CHECK(wide.out != r.out);
    CHECK(run_cli({"stats", "--aggregate", "--level", "1.5", (tmp / "r1").string()}).code == cli::ExitCode::Usage);
    CHECK(run_cli({"stats", "--aggregate", "--level", "x", (tmp / "r1").string()}).code == cli::ExitCode::Usage);
}

TEST_CASE("aggregating a single run gives no interval but still the value") {
    TempDir tmp("stats_agg1");
    write_synthetic_run(tmp / "r1", 1, 2.5);
    const auto r = run_cli({"stats", "--aggregate", "--filter", "owner.a:alpha", "--format", "json",
                            (tmp / "r1").string()});
    REQUIRE(r.code == cli::ExitCode::Ok);
    // Numeric columns are JSON numbers; what JSON cannot express (NaN) becomes a string.
    CHECK(r.out.find("\"runs\": 1") != std::string::npos);
    CHECK(r.out.find("\"mean\": 2.5") != std::string::npos);
    CHECK(r.out.find("\"stddev\": \"nan\"") != std::string::npos);
    CHECK(r.out.find("\"half_width\": \"nan\"") != std::string::npos);
}

TEST_CASE("stats usage and error paths") {
    TempDir tmp("stats_err");
    CHECK(run_cli({"stats"}).code == cli::ExitCode::Usage);
    CHECK(run_cli({"stats", (tmp / "nothing").string()}).code == cli::ExitCode::ResultsError);
    CHECK(run_cli({"stats", (tmp / "r").string(), "--format", "xml"}).code == cli::ExitCode::Usage);
    write_synthetic_run(tmp / "r", 1, 1.0);
    CHECK(run_cli({"stats", (tmp / "r").string(), "--meta", "--vectors"}).code == cli::ExitCode::Usage);
    const auto help = run_cli({"stats", "--help"});
    CHECK(help.code == cli::ExitCode::Ok);
    CHECK(help.out.find("usage: netlab stats") != std::string::npos);
}

TEST_CASE("a damaged scalars tail is refused unless --allow-incomplete") {
    TempDir tmp("stats_damaged");
    const auto dir = tmp / "run";
    write_synthetic_run(dir, 1, 1.0);
    // Append a truncated record so the tail cannot be parsed.
    {
        std::ofstream f(dir / "scalars.bin", std::ios::binary | std::ios::app);
        const char junk[] = {'\x7f', '\x00', '\x00'};
        f.write(junk, sizeof junk);
    }
    const auto strict = run_cli({"stats", dir.string()});
    CHECK(strict.code == cli::ExitCode::ResultsError);
    CHECK(strict.err.find("--allow-incomplete") != std::string::npos);
    const auto lax = run_cli({"stats", dir.string(), "--allow-incomplete", "--format", "csv"});
    CHECK(lax.code == cli::ExitCode::Ok);
    CHECK(std::count(lax.out.begin(), lax.out.end(), '\n') == 5);
}

TEST_CASE("the statistics of a real run can be listed and aggregated") {
    TempDir tmp("stats_real");
    const auto model_path = write_model(chain_model(0.01, 1024, 7, 0.5, 1e-4), tmp / "chain.nlm");
    REQUIRE(run_cli({"batch", model_path, "--out", (tmp / "s").string(), "--seeds", "1,2,3"}).code ==
            cli::ExitCode::Ok);
    const auto r = run_cli({"stats", "--aggregate", "--filter", "n1.proc:*", "--format", "text",
                            (tmp / "s" / "seed-1").string(), (tmp / "s" / "seed-2").string(),
                            (tmp / "s" / "seed-3").string()});
    CAPTURE(r.out, r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.find("Traffic Sink.Traffic Received (packets/sec)") != std::string::npos);
    CHECK(r.out.find("Traffic Sink.End-to-End Delay (seconds)") != std::string::npos);
    // Three runs contributed to every row.
    CHECK(r.out.find(" 3 ") != std::string::npos);
}

// --aggregate promises an output that is bit-identical however the runs were spelled on the
// command line. Sorting the path strings did not deliver that: `./r1` and `r1` are one run and
// sort differently, and the Welford accumulation in netlab_results is order-dependent, so the
// mean, stddev and interval differed in their last bits. The key is the resolved path now.
TEST_CASE("--aggregate does not depend on how the run directories are spelled") {
    TempDir tmp("stats_agg_spelling");
    for (int i = 1; i <= 5; ++i) write_synthetic_run(tmp / ("r" + std::to_string(i)),
                                                     static_cast<std::uint64_t>(i), 1.0 + 0.1 * i);
    const auto plain = run_cli({"stats", "--aggregate", "--format", "csv", (tmp / "r1").string(),
                                (tmp / "r2").string(), (tmp / "r3").string(), (tmp / "r4").string(),
                                (tmp / "r5").string()});
    REQUIRE(plain.code == cli::ExitCode::Ok);
    // The same five runs, in another order and with "." and ".." in some of the paths.
    const auto mixed = run_cli({"stats", "--aggregate", "--format", "csv",
                                (tmp / "." / "r4").string(),
                                (tmp / "r5" / ".." / "r5").string(),
                                (tmp / "r1").string(),
                                (tmp / "." / "r3").string(),
                                (tmp / "r2").string()});
    CAPTURE(mixed.err);
    REQUIRE(mixed.code == cli::ExitCode::Ok);
    CHECK(mixed.out == plain.out);
}

// The same run given twice is not two observations: it used to be accepted silently and reported
// as runs=3 with stddev 0 and a zero-width confidence interval, which is the one number a reader
// of an aggregate actually trusts.
TEST_CASE("--aggregate refuses the same run directory twice") {
    TempDir tmp("stats_agg_dup");
    write_synthetic_run(tmp / "r1", 1, 1.0);
    write_synthetic_run(tmp / "r2", 2, 2.0);
    const auto same = run_cli({"stats", "--aggregate", "--format", "csv", (tmp / "r1").string(),
                               (tmp / "r1").string()});
    CAPTURE(same.err);
    CHECK(same.code == cli::ExitCode::Usage);
    CHECK(same.out.empty());
    CHECK(same.err.find("more than once") != std::string::npos);
    // Also when the two spellings differ.
    const auto spelled = run_cli({"stats", "--aggregate", "--format", "csv", (tmp / "r1").string(),
                                  (tmp / "." / "r1").string()});
    CHECK(spelled.code == cli::ExitCode::Usage);
    // Distinct runs are of course still fine.
    CHECK(run_cli({"stats", "--aggregate", "--format", "csv", (tmp / "r1").string(), (tmp / "r2").string()}).code ==
          cli::ExitCode::Ok);
}

// `stats ""` used to read the working directory, because "" / "scalars.bin" is a relative path.
TEST_CASE("an empty run directory argument is a usage error, not the working directory") {
    TempDir tmp("stats_empty_arg");
    write_synthetic_run(tmp / "r1", 1, 1.0);
    for (const auto& args : std::vector<std::vector<std::string>>{
             {"stats", ""},
             {"stats", "", "--format", "csv"},
             {"stats", "--meta", ""},
             {"stats", "--aggregate", (tmp / "r1").string(), ""}}) {
        const auto r = run_cli(args);
        CAPTURE(r.err);
        CHECK(r.code == cli::ExitCode::Usage);
        CHECK(r.out.empty());
    }
}
