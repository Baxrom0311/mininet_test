// Reading a statistic out of a run directory, and the five numbers the viewer shows for it.
//
// These tests are about one claim: THE NUMBER IN THE INTERFACE IS THE NUMBER IN A VALIDATION
// REPORT. They check it three ways - against arithmetic done by hand, against
// `results::VectorReader::summary()` (an independent implementation inside the results module),
// and against `validate::reduce` called directly, which is what the harness itself calls.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "netlab/results/reader.hpp"
#include "netlab/ui/run/series.hpp"
#include "netlab/validate/reduction.hpp"
#include "run_fixture.hpp"

using namespace netlab;
using netlab::ui::run::load_series;
using netlab::ui::run::Series;
using netlab::ui::run::summarize;
using netlab::ui::run::whole_of;
using netlab::ui::run::test::TempDir;
using netlab::ui::run::test::write_series_run;

namespace {

std::vector<std::pair<std::int64_t, double>> five_samples() {
    // Deliberately not sorted-looking values: the sum, the mean, the min and the max are all
    // different numbers, and the last sample is the largest - so a half-open window that stopped
    // at the last instant would change every one of them.
    return {{0, 2.0}, {1'000'000, -1.5}, {2'000'000, 0.25}, {3'000'000, 4.0}, {4'000'000, 7.25}};
}

}  // namespace

TEST_CASE("the five numbers are the reductions, over a window that holds the last sample") {
    const TempDir dir("series");
    const auto samples = five_samples();
    write_series_run(dir.path() / "run", "n1.proc", "throughput", samples);

    auto reader = results::RunReader::open(dir.path() / "run");
    REQUIRE(reader.has_value());
    const auto loaded = load_series(*reader, "n1.proc", "throughput");
    REQUIRE(loaded.has_value());
    CHECK(loaded->total == 5);
    CHECK(loaded->samples.size() == 5);
    CHECK_FALSE(loaded->truncated);
    CHECK(loaded->complete);

    const validate::Window w = whole_of(loaded->samples);
    // One picosecond past the last instant, which is the whole point: at exactly 4 ms the window
    // would be half-open ON the last sample and the count would be 4.
    CHECK(w.start.ps() == 0);
    CHECK(w.end.ps() == 4'000'001);

    const auto s = summarize(loaded->samples, w);
    REQUIRE(s.known);
    CHECK(s.count == 5);
    CHECK(s.sum == Catch::Approx(12.0));
    CHECK(s.mean == Catch::Approx(2.4));
    CHECK(s.min == Catch::Approx(-1.5));
    CHECK(s.max == Catch::Approx(7.25));

    SECTION("and each one is bit-identical to the reduction the harness calls") {
        const auto count = validate::reduce(validate::Reduction::Count, loaded->samples, w);
        const auto sum = validate::reduce(validate::Reduction::Sum, loaded->samples, w);
        const auto mean = validate::reduce(validate::Reduction::Mean, loaded->samples, w);
        const auto lo = validate::reduce(validate::Reduction::Min, loaded->samples, w);
        const auto hi = validate::reduce(validate::Reduction::Max, loaded->samples, w);
        REQUIRE(count.has_value());
        REQUIRE(sum.has_value());
        REQUIRE(mean.has_value());
        REQUIRE(lo.has_value());
        REQUIRE(hi.has_value());
        CHECK(static_cast<double>(s.count) == *count);
        CHECK(s.sum == *sum);
        CHECK(s.mean == *mean);
        CHECK(s.min == *lo);
        CHECK(s.max == *hi);
    }

    SECTION("and the results module's own summary agrees, which is a second implementation") {
        auto vec = reader->open_vector("n1.proc", "throughput");
        REQUIRE(vec.has_value());
        const results::VectorSummary native = vec->summary();
        CHECK(native.count == s.count);
        // min and max are exact in both: they are a value out of the series, not arithmetic.
        CHECK(native.v_min == s.min);
        CHECK(native.v_max == s.max);
        // The mean is not: the reader accumulates it with Welford and the reduction divides a
        // sum, so they agree to within rounding rather than bit for bit. That difference is why
        // the viewer shows the REDUCTION - a validation report's number comes from the same
        // function - and the tolerance here is what says the two are the same quantity.
        CHECK(native.mean == Catch::Approx(s.mean).epsilon(1e-12));
    }
}

TEST_CASE("an empty series has a count and a sum and no mean") {
    const TempDir dir("empty");
    write_series_run(dir.path() / "run", "n1.proc", "throughput", {});
    auto reader = results::RunReader::open(dir.path() / "run");
    REQUIRE(reader.has_value());
    const auto loaded = load_series(*reader, "n1.proc", "throughput");
    REQUIRE(loaded.has_value());
    CHECK(loaded->samples.empty());
    const auto s = summarize(loaded->samples, whole_of(loaded->samples));
    CHECK(s.count == 0);
    CHECK(s.sum == 0.0);
    // Not zero, and not NaN pretending to be a number: `reduce` says why a mean is undefined
    // over a window with nothing in it, and that sentence is what the viewer shows.
    CHECK_FALSE(s.known);
    CHECK(s.problem.find("no sample inside the measurement window") != std::string::npos);
}

TEST_CASE("a statistic the run does not have is a sentence, not a crash") {
    const TempDir dir("missing");
    write_series_run(dir.path() / "run", "n1.proc", "throughput", five_samples());
    auto reader = results::RunReader::open(dir.path() / "run");
    REQUIRE(reader.has_value());
    const auto loaded = load_series(*reader, "n1.proc", "delay");
    REQUIRE_FALSE(loaded.has_value());
    CHECK(loaded.error().find("delay") != std::string::npos);
}

TEST_CASE("the row limit cuts the series to a prefix and says what it cut") {
    const TempDir dir("limit");
    std::vector<std::pair<std::int64_t, double>> samples;
    samples.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        samples.emplace_back(static_cast<std::int64_t>(i) * 1000, static_cast<double>(i));
    }
    write_series_run(dir.path() / "run", "n1.proc", "throughput", samples);
    auto reader = results::RunReader::open(dir.path() / "run");
    REQUIRE(reader.has_value());

    const auto loaded = load_series(*reader, "n1.proc", "throughput", 100);
    REQUIRE(loaded.has_value());
    CHECK(loaded->total == 1000);
    CHECK(loaded->samples.size() == 100);
    CHECK(loaded->truncated);
    // It is a PREFIX, not a thinned-out series: the samples are the first hundred, in order, so
    // every number the viewer prints is a number the harness would print for that window. The
    // mean of 0..99 is 49.5; the mean of all thousand would be 499.5.
    CHECK(loaded->samples.front().value == 0.0);
    CHECK(loaded->samples.back().value == 99.0);
    const auto s = summarize(loaded->samples, whole_of(loaded->samples));
    CHECK(s.count == 100);
    CHECK(s.mean == Catch::Approx(49.5));
    CHECK(s.max == Catch::Approx(99.0));

    SECTION("the limit is not reached when the series fits under it") {
        const auto whole = load_series(*reader, "n1.proc", "throughput", 1000);
        REQUIRE(whole.has_value());
        CHECK_FALSE(whole->truncated);
        CHECK(whole->samples.size() == 1000);
        CHECK(summarize(whole->samples, whole_of(whole->samples)).mean == Catch::Approx(499.5));
    }
}

TEST_CASE("a row carrying no value is loaded but is not a sample, and an infinity is") {
    const TempDir dir("nan");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    write_series_run(dir.path() / "run", "n1.proc", "throughput",
                     {{0, 1.0}, {1000, nan}, {2000, 3.0}});
    auto reader = results::RunReader::open(dir.path() / "run");
    REQUIRE(reader.has_value());
    const auto loaded = load_series(*reader, "n1.proc", "throughput");
    REQUIRE(loaded.has_value());
    // Every ROW is loaded - the viewer shows the file, it does not edit it - but a NaN is "the
    // statistic has no value at this instant" (the reference's `Undefined`, and what an
    // object-attached series opens with: netlab/results/series_bounds.hpp), so it is not a sample.
    CHECK(loaded->samples.size() == 3);
    const auto s = summarize(loaded->samples, whole_of(loaded->samples));
    // Exactly what `netlab-validate` would report for the same series, because it is the same
    // `reduce`: two samples, and a sum and a mean neither of which a no-value row poisons.
    CHECK(s.count == 2);
    CHECK(s.sum == Catch::Approx(4.0));
    CHECK(s.mean == Catch::Approx(2.0));

    // And the results module's own summary says the same thing in its own words: three rows, one of
    // which carries no value, so two samples - the second implementation agreeing with `reduce`.
    auto vec = reader->open_vector("n1.proc", "throughput");
    REQUIRE(vec.has_value());
    const results::VectorSummary native = vec->summary();
    CHECK(native.count == 3);
    CHECK(native.no_value == 1);
    CHECK(native.count - native.no_value == s.count);
    CHECK(native.mean == Catch::Approx(s.mean).epsilon(1e-12));

    const double inf = std::numeric_limits<double>::infinity();
    write_series_run(dir.path() / "inf", "n1.proc", "throughput", {{0, 1.0}, {1000, inf}, {2000, 3.0}});
    auto r2 = results::RunReader::open(dir.path() / "inf");
    REQUIRE(r2.has_value());
    const auto bad = load_series(*r2, "n1.proc", "throughput");
    REQUIRE(bad.has_value());
    const auto s2 = summarize(bad->samples, whole_of(bad->samples));
    // An infinity is a value, a wrong one: it stays a sample and poisons the sum, which is how a
    // user gets told about it rather than having it quietly dropped.
    CHECK(s2.count == 3);
    CHECK(std::isinf(s2.sum));
}

// The measurement the task asks for: what it costs to open a file with a long series. Tagged, so
// that an ordinary run of the suite does not pay for it; the assertions are about the LIMIT
// holding, which is cheap, and the timings are printed.
TEST_CASE("a long series costs what the limit says it costs", "[scale]") {
    const TempDir dir("long");
    constexpr std::uint64_t kTotal = 2'500'000;
    std::vector<std::pair<std::int64_t, double>> samples;
    samples.reserve(kTotal);
    for (std::uint64_t i = 0; i < kTotal; ++i) {
        samples.emplace_back(static_cast<std::int64_t>(i) * 1000,
                             static_cast<double>(i % 977) * 0.5);
    }
    const auto write_start = std::chrono::steady_clock::now();
    write_series_run(dir.path() / "run", "n1.proc", "throughput", samples);
    const auto written = std::chrono::steady_clock::now();

    auto reader = results::RunReader::open(dir.path() / "run");
    REQUIRE(reader.has_value());
    const auto opened = std::chrono::steady_clock::now();
    const auto loaded = load_series(*reader, "n1.proc", "throughput");
    REQUIRE(loaded.has_value());
    const auto read = std::chrono::steady_clock::now();
    const auto s = summarize(loaded->samples, whole_of(loaded->samples));
    const auto reduced = std::chrono::steady_clock::now();

    CHECK(loaded->total == kTotal);
    CHECK(loaded->truncated);
    CHECK(loaded->samples.size() == netlab::ui::run::kMaxSeriesSamples);
    CHECK(s.count == netlab::ui::run::kMaxSeriesSamples);

    const auto ms = [](auto a, auto b) {
        return static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(b - a).count()) / 1000.0;
    };
    std::printf(
        "[scale] %llu samples: write %.1f ms, RunReader::open (index, mmap) %.1f ms, "
        "read %llu into memory %.1f ms, five reductions %.1f ms\n",
        static_cast<unsigned long long>(kTotal), ms(write_start, written), ms(written, opened),
        static_cast<unsigned long long>(loaded->samples.size()), ms(opened, read), ms(read, reduced));
}
