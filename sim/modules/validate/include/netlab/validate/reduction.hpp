#pragma once
// A validation case compares *numbers*, not sample series: every statistic of interest is boiled
// down to one number per run by a named reduction over a measurement window. The reductions are
// the ones the reference simulator's analysis tool can produce for the same window, so our number
// and the reference number mean the same thing (see sim/docs/validation.md).
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/validate/error.hpp"

namespace netlab::validate {

enum class Reduction : std::uint8_t {
    Mean = 0,      // arithmetic mean of the sample values in the window ("sample mean")
    TimeAverage,   // time-weighted average of the piecewise-constant signal over the window
    SumPerTime,    // sum of the sample values divided by the window length ("sum/time")
    CountPerTime,  // number of samples divided by the window length
    Sum,
    Count,
    Last,  // value of the last sample at or before the end of the window
    Min,
    Max,
};

std::string_view to_string(Reduction r);
Result<Reduction> reduction_from_string(std::string_view s);

// One point of a statistic's sample series.
struct Sample {
    SimTime time;
    double value = 0;
};

// Measurement window [start, end). `start` discards the transient (warm-up); reductions that
// divide by time divide by (end - start). The window is half-open at the top: a sample at exactly
// `end` belongs to the next window, so a series aligned to the window edge is not counted once too
// often (`last` and `time-average` are about the signal's level at the closing instant and do look
// at a sample sitting exactly on `end`).
struct Window {
    SimTime start;
    SimTime end;
    // Tolerance for a series whose sample INSTANTS are not exact. A sample whose time lies within
    // `edge_tolerance` of `start` or of `end` is reduced as if it sat exactly on that edge; the
    // window stays half-open, so such a sample is counted at `start` and not counted at `end`.
    //
    // Zero - the default - takes both edges literally, which is what our own results require: a
    // netlab sample time is an exact int64 picosecond count, so a sample near an edge really is
    // near it. It is set only when importing a REFERENCE series, because those sample instants
    // reach us as decimal renderings of the reference simulator's own double-precision clock and
    // carry its drift: measured over a 100 s run of the coax scenario, the printed instants of a
    // periodic 10 ms source run from 4.2 ps early to 14.2 ps late, and 25.6 % of them are printed
    // more than half a picosecond early - far enough that rounding to the picosecond grid does not
    // put them back. Without the tolerance a window edge that coincides with a write instant keeps
    // or drops a whole sample depending on the sign of that drift. See sim/docs/validation.md
    // section 6, "The window edge".
    SimTime edge_tolerance{};
    double length_s() const { return (end - start).seconds(); }
};

// Reduces `samples` (sorted by time, which every series our results writer produces is) over
// `w`. Errc::Statistic when the window holds nothing the reduction can use (so a missing or
// empty statistic can never silently become 0).
//
// A row that carries NO VALUE (a NaN, `results::is_no_value`) is not a sample and takes part in no
// reduction: that is how the reference's `Undefined` row is read on its side (`parse_export` counts
// them separately) and how the opening row of an object-attached statistic with no value at the
// run's start is read on ours (results/series_bounds.hpp). Both sides are therefore reduced by the
// same arithmetic over the same set of rows. An infinity is a value - a wrong one - and is reduced,
// so that it reaches `summarize`, which refuses a non-finite per-seed number by name.
Result<double> reduce(Reduction r, const std::vector<Sample>& samples, const Window& w);

// Identifies one number: the statistic (results owner + name, exactly as the run directory
// stores it) and the reduction applied to it.
struct StatKey {
    std::string owner;
    std::string name;
    Reduction reduction = Reduction::Mean;

    // Canonical single-token form used in reference files and reports: "owner|name|reduction".
    std::string to_string() const;
    bool operator==(const StatKey&) const = default;
    bool operator<(const StatKey& o) const;
};

Result<StatKey> stat_key_from_string(std::string_view s);

}  // namespace netlab::validate
