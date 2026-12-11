#include "netlab/ui/run/series.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <span>
#include <utility>

namespace netlab::ui::run {

validate::Window whole_of(const std::vector<validate::Sample>& samples) {
    validate::Window w;
    if (samples.empty()) return w;
    // Scanned rather than taken from the two ends: `reduce` assumes the series is sorted by time
    // (every writer in this project appends in time order), but a file can come from an older
    // build or a bad disk, and a window that did not cover every sample in the vector would
    // silently drop rows the table is showing. The scan is one pass over at most
    // `kMaxSeriesSamples`.
    SimTime lo = samples.front().time, hi = samples.front().time;
    for (const validate::Sample& s : samples) {
        lo = std::min(lo, s.time);
        hi = std::max(hi, s.time);
    }
    w.start = lo;
    // One picosecond past the last instant, because the window is half-open at the top. At the
    // very top of the picosecond range there is no such instant: the window then ends ON the
    // last sample, which is therefore not counted. That is a sample at 106 days of simulated
    // time, which no run in this project has reached, and it is a missing row rather than
    // undefined behaviour.
    w.end = hi.ps() == SimTime::max().ps() ? hi : hi + SimTime::from_ps(1);
    return w;
}

bool window_is_representable(const validate::Window& w) {
    const std::int64_t lo = w.start.ps();
    const std::int64_t hi = w.end.ps();
    if (hi < lo) return false;  // `reduce` refuses this one itself, and says so
    // The difference WITHOUT computing `hi - lo` in int64: unsigned arithmetic is modular and
    // therefore defined, and for hi >= lo the modular difference is the exact one.
    const std::uint64_t diff = static_cast<std::uint64_t>(hi) - static_cast<std::uint64_t>(lo);
    return diff <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
}

SeriesSummary summarize(const std::vector<validate::Sample>& samples, const validate::Window& w) {
    SeriesSummary out;
    if (!window_is_representable(w)) {
        // Asked before `reduce` rather than after, because `reduce` computes the window's length
        // for every reduction and that subtraction is the undefined behaviour (see series.hpp).
        out.problem =
            "the first and last instants of this series are further apart than a picosecond "
            "count can measure, so no window covers it: the file is damaged";
        return out;
    }
    // Count and Sum are defined over a window with nothing in it (0 and 0), so they are not
    // guarded by `known`; mean, min and max are not, and `reduce` returns the reason.
    if (const auto n = validate::reduce(validate::Reduction::Count, samples, w)) {
        out.count = static_cast<std::uint64_t>(*n);
        out.counted = true;
    } else {
        out.problem = n.error().message;
        return out;
    }
    if (const auto s = validate::reduce(validate::Reduction::Sum, samples, w)) {
        out.sum = *s;
    } else {
        out.problem = s.error().message;
        return out;
    }
    const auto mean = validate::reduce(validate::Reduction::Mean, samples, w);
    const auto lo = validate::reduce(validate::Reduction::Min, samples, w);
    const auto hi = validate::reduce(validate::Reduction::Max, samples, w);
    if (!mean || !lo || !hi) {
        out.problem = !mean ? mean.error().message : (!lo ? lo.error().message : hi.error().message);
        return out;
    }
    out.mean = *mean;
    out.min = *lo;
    out.max = *hi;
    out.known = true;
    return out;
}

std::expected<Series, std::string> load_series(const results::RunReader& reader,
                                               const std::string& owner, const std::string& name,
                                               std::uint64_t limit) {
    auto vec = reader.open_vector(owner, name);
    if (!vec) {
        return std::unexpected("could not open the statistic '" + owner + "' / '" + name +
                               "': " + vec.error().message);
    }
    Series out;
    out.owner = vec->owner();
    out.name = vec->name();
    out.total = vec->size();
    out.complete = vec->complete();
    out.problem = vec->problem();
    const std::uint64_t take = std::min(out.total, limit);
    out.truncated = out.total > take;
    out.samples.reserve(static_cast<std::size_t>(take));
    // Chunk by chunk rather than through `for_each`, which has no way to stop: the point of the
    // limit is not to walk a series of a billion samples to the end before dropping all but the
    // first two million of it.
    for (std::size_t c = 0; c < vec->chunk_count() && out.samples.size() < take; ++c) {
        const std::span<const std::int64_t> times = vec->chunk_times_ps(c);
        const std::span<const double> values = vec->chunk_values(c);
        const std::size_t room = static_cast<std::size_t>(take) - out.samples.size();
        const std::size_t n = std::min({times.size(), values.size(), room});
        for (std::size_t i = 0; i < n; ++i) {
            out.samples.push_back(validate::Sample{SimTime::from_ps(times[i]), values[i]});
        }
    }
    return out;
}

}  // namespace netlab::ui::run
