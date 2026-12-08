#pragma once
// Statistic accumulators: sample statistics, time-average of a step function,
// histogram/PDF/CDF, and time-bucketed collection modes.
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/results/common.hpp"

namespace netlab::results {

// count / sum / min / max / mean / variance over discrete samples (Welford, numerically stable).
class SampleStat {
public:
    void add(double x) noexcept;
    void merge(const SampleStat& o) noexcept;  // parallel (Chan) combination

    std::uint64_t count() const noexcept { return n_; }
    double sum() const noexcept { return sum_; }
    double min() const noexcept { return n_ ? min_ : nan(); }
    double max() const noexcept { return n_ ? max_ : nan(); }
    double mean() const noexcept { return n_ ? mean_ : nan(); }
    double sum_sq_dev() const noexcept { return m2_; }
    // Unbiased sample variance (n-1); NaN for n < 2.
    double variance() const noexcept;
    double stddev() const noexcept;

    // Rebuild from stored summary fields (used by the reader).
    static SampleStat from_summary(std::uint64_t n, double sum, double mn, double mx, double mean, double m2) noexcept;

private:
    static constexpr double nan() noexcept { return std::numeric_limits<double>::quiet_NaN(); }
    std::uint64_t n_ = 0;
    double sum_ = 0, min_ = 0, max_ = 0, mean_ = 0, m2_ = 0;
};

// Time-weighted average of a piecewise-constant signal. Time arguments must be non-decreasing.
class TimeAverage {
public:
    TimeAverage() = default;
    TimeAverage(SimTime start, double initial) noexcept { start_at(start, initial); }
    void start_at(SimTime start, double initial) noexcept;
    // The signal takes value `v` from time `t` on.
    void update(SimTime t, double v) noexcept;
    // Integral of the signal over [start, t_end] in value*seconds.
    double integral(SimTime t_end) const noexcept;
    // integral / (t_end - start); NaN if the interval is empty.
    double average(SimTime t_end) const noexcept;
    double current() const noexcept { return cur_; }
    double min() const noexcept { return min_; }
    double max() const noexcept { return max_; }
    SimTime start() const noexcept { return start_; }

private:
    SimTime start_{}, last_{};
    double cur_ = 0, acc_ps_ = 0, min_ = 0, max_ = 0;  // acc_ps_ = integral in value*picoseconds
    bool started_ = false;
};

// Histogram with fixed bin edges. Bin i covers [edge[i], edge[i+1]); values below edge[0] go to
// underflow, values >= edge.back() to overflow.
class Histogram {
public:
    static Histogram uniform(double lo, double hi, std::size_t bins);
    static Histogram with_edges(std::vector<double> edges);  // strictly increasing, >= 2 entries

    // Rebuild from stored parts (used by the reader); counts.size() must be edges.size()-1.
    static Histogram from_parts(std::vector<double> edges, std::vector<std::uint64_t> counts,
                                std::uint64_t underflow, std::uint64_t overflow);

    void add(double x, std::uint64_t weight = 1) noexcept;

    std::size_t bins() const noexcept { return counts_.size(); }
    const std::vector<double>& edges() const noexcept { return edges_; }
    std::uint64_t count(std::size_t bin) const { return counts_[bin]; }
    std::uint64_t underflow() const noexcept { return under_; }
    std::uint64_t overflow() const noexcept { return over_; }
    std::uint64_t total() const noexcept { return total_; }

    // Probability density estimate in bin: count / (total * width). 0 if total == 0.
    double pdf(std::size_t bin) const;
    // Empirical CDF at the upper edge of `bin`: (underflow + counts[0..bin]) / total.
    double cdf(std::size_t bin) const;
    // Approximate quantile (linear interpolation inside the bin); NaN if empty or out of range.
    double quantile(double p) const;

private:
    std::vector<double> edges_;
    std::vector<std::uint64_t> counts_;
    std::uint64_t under_ = 0, over_ = 0, total_ = 0;
};

enum class BucketMode { max, min, sum, count, sample_mean, time_average, sum_per_time };

// Time-bucketed collection (the "bucket" capture mode of a statistic): one output value per
// `width` of simulation time, emitted to `sink(bucket_end_time, value)` when the bucket closes.
// Empty buckets emit 0 for sum/count/sum_per_time, the held value for time_average, and nothing
// for max/min/sample_mean. The final partial bucket is never emitted.
class BucketCollector {
public:
    using Sink = std::function<void(SimTime, double)>;
    BucketCollector(SimTime start, SimTime width, BucketMode mode, Sink sink);

    // Observation `v` at time `t` (non-decreasing). For time_average the signal takes value v from t on.
    void add(SimTime t, double v);
    // Close all full buckets ending at or before `t`.
    void advance(SimTime t);

private:
    void close_bucket();
    SimTime width_, bucket_start_, last_t_{};
    BucketMode mode_;
    Sink sink_;
    std::uint64_t n_ = 0;
    double acc_ = 0, cur_ = 0;  // acc_ : sum / max / min / integral (value*ps); cur_ = held value (0 before first add)
};

}  // namespace netlab::results
