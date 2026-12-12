// The facility behind the E-V8 family: what a statistic's series writes at the very start and the
// very end of a run. The rule it implements is MEASURED on the reference install and written up in
// sim/docs/validation.md section 22; this file pins the mechanism, not the rule's application.
#include <cmath>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include <unistd.h>

#include <catch2/catch_test_macros.hpp>

#include "netlab/results/reader.hpp"
#include "netlab/results/series_bounds.hpp"
#include "netlab/results/writer.hpp"

using namespace netlab;
using namespace netlab::results;

namespace {

// The smallest thing `write_series` can drive: it only needs `record(SimTime, double)`.
struct Recorder {
    std::vector<std::pair<SimTime, double>> rows;
    void record(SimTime t, double v) { rows.emplace_back(t, v); }
};

SimTime sec(double s) { return SimTime::from_seconds(s); }

}  // namespace

TEST_CASE("an object-attached statistic with no value opens with one no-value row", "[series_bounds]") {
    Recorder r;
    write_series(r, SeriesBounds::attached_undefined(), SimTime{}, sec(10.0), [&] {
        r.record(sec(1.0), 5.0);
        r.record(sec(2.0), 6.0);
    });
    REQUIRE(r.rows.size() == 3);
    CHECK(r.rows[0].first == SimTime{});
    CHECK(is_no_value(r.rows[0].second));
    CHECK(r.rows[1] == std::pair{sec(1.0), 5.0});
    CHECK(r.rows[2] == std::pair{sec(2.0), 6.0});
}

TEST_CASE("an object-attached statistic that is defined at the start opens with its value", "[series_bounds]") {
    Recorder r;
    write_series(r, SeriesBounds::attached_value(0.0), SimTime{}, sec(10.0), [&] { r.record(sec(1.0), 100.0); });
    REQUIRE(r.rows.size() == 2);
    CHECK(r.rows[0] == std::pair{SimTime{}, 0.0});
    CHECK(r.rows[1] == std::pair{sec(1.0), 100.0});
}

TEST_CASE("a global statistic opens with nothing", "[series_bounds]") {
    Recorder r;
    write_series(r, SeriesBounds::global(), SimTime{}, sec(10.0), [&] { r.record(sec(1.0), 7.0); });
    REQUIRE(r.rows.size() == 1);
    CHECK(r.rows[0] == std::pair{sec(1.0), 7.0});
    CHECK_FALSE(SeriesBounds::global().writes_anything());
}

TEST_CASE("the opening row is written whether or not the writer ever writes", "[series_bounds]") {
    // MEASURED: three reference vectors of statistics no model in their scenario ever wrote are
    // each exactly the opening row plus the converter's terminator. We have no terminator, so ours
    // is exactly one row.
    Recorder r;
    write_series(r, SeriesBounds::attached_undefined(), SimTime{}, sec(10.0), [] {});
    REQUIRE(r.rows.size() == 1);
    CHECK(r.rows[0].first == SimTime{});
    CHECK(is_no_value(r.rows[0].second));
}

TEST_CASE("the closing row is off by default and lands on the run end when asked for", "[series_bounds]") {
    // Nothing in this tree switches `closing` on: the measurement settles no end-of-run row for any
    // statistic (the one model that writes at that instant - the non-coax Ethernet MAC's two rate
    // groups - does it from its own model code, per rate group rather than per module). The
    // mechanism is tested so that the next thing measured there has a tested place to go.
    CHECK_FALSE(SeriesBounds::attached_undefined().closing);
    CHECK_FALSE(SeriesBounds::attached_value(0.0).closing);
    SeriesBounds b;
    b.closing = true;
    b.closing_value = 0.0;
    Recorder r;
    write_series(r, b, SimTime{}, sec(10.0), [&] { r.record(sec(1.0), 3.0); });
    REQUIRE(r.rows.size() == 2);
    CHECK(r.rows[0] == std::pair{sec(1.0), 3.0});
    CHECK(r.rows[1] == std::pair{sec(10.0), 0.0});
}

TEST_CASE("a no-value row is a quiet NaN and is recognised as such", "[series_bounds]") {
    CHECK(is_no_value(kNoValue));
    CHECK_FALSE(is_no_value(0.0));
    CHECK_FALSE(is_no_value(-0.0));
    // An infinity is a value, wrong but present: it must not be mistaken for "no value", because a
    // reduction has to be able to report it rather than silently drop it.
    CHECK_FALSE(is_no_value(std::numeric_limits<double>::infinity()));
}

// The reader's own summary of a vector that carries bound rows. A no-value row is not a sample:
// folding it into the accumulator would make min, max, mean and the deviation of the WHOLE vector
// NaN, and since a registered-but-never-written statistic is now exactly one such row, that would
// be the common case rather than an edge one.
TEST_CASE("VectorSummary counts no-value rows apart and does not reduce them", "[series_bounds]") {
    const auto dir = std::filesystem::temp_directory_path() / ("netlab_results_bounds_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    {
        auto w = RunWriter::create(dir, RunMeta{.run_id = 1, .seed = 1});
        REQUIRE(w);
        auto opened = w->open_vector("o", "never written");
        REQUIRE(opened);
        write_series(**opened, SeriesBounds::attached_undefined(), SimTime{}, sec(10.0), [] {});
        auto mixed = w->open_vector("o", "written");
        REQUIRE(mixed);
        write_series(**mixed, SeriesBounds::attached_undefined(), SimTime{}, sec(10.0), [&] {
            (*mixed)->record(sec(1.0), 2.0);
            (*mixed)->record(sec(2.0), 4.0);
        });
        REQUIRE(w->close());
    }
    auto run = RunReader::open(dir);
    REQUIRE(run);

    auto a = run->open_vector("o", "never written");
    REQUIRE(a);
    const auto sa = a->summary();
    CHECK(sa.count == 1);  // one ROW
    CHECK(sa.no_value == 1);
    CHECK(sa.v_min == 0.0);  // and not a NaN
    CHECK(sa.v_max == 0.0);
    CHECK(sa.mean == 0.0);
    CHECK_FALSE(std::isnan(sa.stddev));

    auto b = run->open_vector("o", "written");
    REQUIRE(b);
    const auto sb = b->summary();
    CHECK(sb.count == 3);
    CHECK(sb.no_value == 1);
    CHECK(sb.v_min == 2.0);
    CHECK(sb.v_max == 4.0);
    CHECK(sb.mean == 3.0);
    std::filesystem::remove_all(dir);
}
