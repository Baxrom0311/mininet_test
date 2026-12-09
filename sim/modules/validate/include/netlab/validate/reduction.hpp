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
    double length_s() const { return (end - start).seconds(); }
};

// Reduces `samples` (sorted by time, which every series our results writer produces is) over
// `w`. Errc::Statistic when the window holds nothing the reduction can use (so a missing or
// empty statistic can never silently become 0).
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
