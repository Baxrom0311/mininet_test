// Reading one statistic out of a run directory, and reducing it to the five numbers the
// interface puts on screen.
//
// There is no Qt in this header or in the file that implements it, and that is deliberate even
// though both sit under `sim/ui/app`: the numbers a results viewer shows are exactly the numbers
// a validation report shows, and the test that says so should not need a widget.
//
// THE ONE RULE OF THIS FILE: every number comes out of `netlab::validate::reduce`, the function
// `netlab-validate` reduces a captured series with. A viewer that computed its own mean would be
// a second implementation of a mean, and the first time it disagreed with a validation report by
// one part in 10^15 somebody would have to find out which of the two was right. So `count`,
// `mean`, `min`, `max` and `sum` here are `Reduction::Count`, `Mean`, `Min`, `Max` and `Sum`
// over a window, and nothing in this library adds numbers up by itself.
#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/results/reader.hpp"
#include "netlab/validate/reduction.hpp"

namespace netlab::ui::run {

// THE ROW LIMIT, and it is one number rather than two because the table is virtual: a
// `QTableView` over a `QAbstractTableModel` asks for the rows it is showing and no others, so
// the limit on what is on screen is the limit on what is in memory.
//
// A sample is 16 bytes here (an int64 picosecond instant and a double), so two million of them
// is 32 MB of `std::vector`, which is what a desktop tool may take for one statistic a user
// asked to look at. The file itself is mapped, not read, so the limit is not about the file: it
// is about the copy `validate::reduce` needs, which takes a `std::vector<Sample>` because that
// is what the validation harness hands it.
//
// Past the limit the viewer shows the FIRST `kMaxSeriesSamples` samples and says so, in the
// statistic's own row and above the table - `Series::truncated` is what it reads. It is a prefix
// and not a decimation on purpose: a prefix is a series in its own right, so every number shown
// is a number `netlab-validate` would report for the window the viewer names, and the window it
// names is the prefix's. A decimated series would make the mean of a thinned-out sample set look
// like the mean of the statistic, which is the kind of number that ends up in a report.
inline constexpr std::uint64_t kMaxSeriesSamples = 2'000'000;

// One statistic's sample series, as much of it as the limit allows.
struct Series {
    std::string owner, name;
    std::vector<validate::Sample> samples;  // at most kMaxSeriesSamples entries
    std::uint64_t total = 0;                // how many the file holds
    bool truncated = false;                 // total > samples.size()
    // The results reader's own verdict on the file's tail: false when a torn or truncated tail
    // was dropped while indexing. The viewer shows the series anyway - the samples before the
    // tear are real - and says that it is incomplete, because a run killed mid-write is exactly
    // the run a user most wants to look at.
    bool complete = true;
    std::string problem;  // why `complete` is false
};

// The five numbers, each one a `validate::reduce` call.
struct SeriesSummary {
    // Did `Count` and `Sum` answer at all? They are defined over a window with nothing in it, so
    // for every series a run wrote this is true - but a window `reduce` refuses, or one no
    // picosecond count can express (`window_is_representable`), leaves even these two unknown,
    // and a `count` of 0 printed beside a table with rows in it would be the viewer's own
    // invention rather than the file's.
    bool counted = false;
    std::uint64_t count = 0;  // Reduction::Count, which is defined even for an empty window
    double sum = 0;           // Reduction::Sum, likewise
    // Mean, min and max are undefined over a window with no sample in it, and `reduce` says so
    // rather than returning zero. `known` is false then, and `problem` carries its sentence.
    bool known = false;
    double mean = 0, min = 0, max = 0;
    std::string problem;
};

// The window the viewer summarises over: all of `samples`.
//
// `validate::Window` is HALF-OPEN at the top (a sample at exactly `end` belongs to the next
// window), so summarising a whole series means ending one picosecond past its last sample -
// otherwise the last sample would be missing from every count and sum the interface prints,
// which is a difference of exactly one row between what a user counts on screen and what the
// numbers say. The window is printed to the user for that reason.
//
// An empty series gives the empty window [0, 0).
validate::Window whole_of(const std::vector<validate::Sample>& samples);

// Can `w` be measured at all? `validate::Window::length_s()` is `(end - start).seconds()`, an
// int64 picosecond subtraction, and `reduce` computes it for EVERY reduction. A results file
// whose first and last instants are more than `INT64_MAX` picoseconds apart - 106 days of
// simulated time, so only a damaged or hand-made file - therefore has no window that covers it,
// and handing one to `reduce` is signed overflow rather than a large number. Measured: UBSan
// reports it inside `SimTime::operator-` on exactly that file. The viewer promises to show a
// damaged run, so it asks this first and says so instead.
bool window_is_representable(const validate::Window& w);

// `count`, `mean`, `min`, `max` and `sum` of `samples` over `w`, each through `validate::reduce`.
SeriesSummary summarize(const std::vector<validate::Sample>& samples, const validate::Window& w);

// Reads one statistic's series out of an open run directory, stopping at `limit` samples. The
// error is a sentence for the user.
std::expected<Series, std::string> load_series(const results::RunReader& reader,
                                               const std::string& owner, const std::string& name,
                                               std::uint64_t limit = kMaxSeriesSamples);

}  // namespace netlab::ui::run
