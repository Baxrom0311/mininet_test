#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>

#include "netlab/results/aggregate.hpp"
#include "netlab/results/writer.hpp"
#include "testutil.hpp"

using namespace netlab::results;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {
fs::path make_run(const TempDir& td, int seed, double thr, bool with_extra = false) {
    auto dir = td / ("run" + std::to_string(seed));
    auto w = RunWriter::create(dir, RunMeta{.run_id = static_cast<std::uint64_t>(seed), .seed = static_cast<std::uint64_t>(seed)});
    (void)w->write_scalar("net", "throughput", thr);
    (void)w->write_int("net", "drops", seed);
    SampleStat st;
    st.add(thr - 1);
    st.add(thr + 1);
    (void)w->write_stat("net", "delay", st);  // per-run value = mean = thr
    if (with_extra) (void)w->write_scalar("net", "only_some", 100.0);
    (void)w->close();
    return dir;
}
}  // namespace

TEST_CASE("aggregation across runs: mean / stddev / CI") {
    TempDir td;
    std::vector<fs::path> dirs;
    const double thr[] = {10, 12, 11, 13, 9};
    for (int i = 0; i < 5; ++i) dirs.push_back(make_run(td, i, thr[i], i < 2));

    auto rows = aggregate_scalars(dirs);
    REQUIRE(rows.has_value());
    REQUIRE(rows->size() == 4);
    // sorted by (owner, name): delay, drops, only_some, throughput
    REQUIRE((*rows)[0].name == "delay");
    REQUIRE((*rows)[1].name == "drops");
    REQUIRE((*rows)[2].name == "only_some");
    REQUIRE((*rows)[3].name == "throughput");

    const auto& t = (*rows)[3];
    REQUIRE(t.runs == 5);
    REQUIRE(t.ci.mean == Approx(11.0));
    REQUIRE(t.ci.stddev == Approx(std::sqrt(2.5)));
    REQUIRE(t.ci.half_width == Approx(2.7764451 * std::sqrt(2.5) / std::sqrt(5.0)).epsilon(1e-6));
    REQUIRE(t.min == 9.0);
    REQUIRE(t.max == 13.0);
    REQUIRE((*rows)[0].ci.mean == Approx(11.0));  // summary -> mean
    REQUIRE((*rows)[1].ci.mean == Approx(2.0));   // int scalar 0..4
    REQUIRE((*rows)[2].runs == 2);

    auto narrow = aggregate_scalars(dirs, AggregateOptions{.level = 0.80});
    REQUIRE((*narrow)[3].ci.half_width < t.ci.half_width);
}

TEST_CASE("aggregation edge cases") {
    TempDir td;
    REQUIRE(!aggregate_scalars({}).has_value());

    std::vector<fs::path> one{make_run(td, 0, 5.0)};
    auto rows = aggregate_scalars(one);
    REQUIRE(rows.has_value());
    REQUIRE((*rows)[2].ci.mean == 5.0);
    REQUIRE(std::isnan((*rows)[2].ci.half_width));

    std::vector<fs::path> bad{td / "nope"};
    REQUIRE(!aggregate_scalars(bad).has_value());
}

TEST_CASE("aggregation refuses damaged runs unless allowed") {
    TempDir td;
    std::vector<fs::path> dirs{make_run(td, 0, 1.0), make_run(td, 1, 2.0), make_run(td, 2, 3.0)};
    auto sp = dirs[2] / "scalars.bin";
    fs::resize_file(sp, fs::file_size(sp) - 2);
    auto strict = aggregate_scalars(dirs);
    REQUIRE(!strict.has_value());
    REQUIRE(strict.error().code == Errc::truncated);
    auto lenient = aggregate_scalars(dirs, AggregateOptions{.allow_incomplete = true});
    REQUIRE(lenient.has_value());
}

TEST_CASE("duplicate writes within a run: last wins") {
    TempDir td;
    auto dir = td / "r";
    auto w = RunWriter::create(dir, RunMeta{});
    (void)w->write_scalar("a", "b", 1.0);
    (void)w->write_scalar("a", "b", 9.0);
    (void)w->close();
    std::vector<fs::path> d{dir};
    auto rows = aggregate_scalars(d);
    REQUIRE((*rows)[0].runs == 1);
    REQUIRE((*rows)[0].ci.mean == 9.0);
}
