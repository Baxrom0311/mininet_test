#include "netlab/results/stats.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace netlab::results {

// ---- SampleStat -----------------------------------------------------------------------------

void SampleStat::add(double x) noexcept {
    if (n_ == 0) {
        min_ = max_ = x;
    } else {
        min_ = std::min(min_, x);
        max_ = std::max(max_, x);
    }
    ++n_;
    sum_ += x;
    double d = x - mean_;
    mean_ += d / static_cast<double>(n_);
    m2_ += d * (x - mean_);
}

void SampleStat::merge(const SampleStat& o) noexcept {
    if (o.n_ == 0) return;
    if (n_ == 0) {
        *this = o;
        return;
    }
    double na = static_cast<double>(n_), nb = static_cast<double>(o.n_), nt = na + nb;
    double d = o.mean_ - mean_;
    m2_ += o.m2_ + d * d * na * nb / nt;
    mean_ += d * nb / nt;
    sum_ += o.sum_;
    min_ = std::min(min_, o.min_);
    max_ = std::max(max_, o.max_);
    n_ += o.n_;
}

double SampleStat::variance() const noexcept {
    return n_ < 2 ? nan() : m2_ / static_cast<double>(n_ - 1);
}
double SampleStat::stddev() const noexcept { return std::sqrt(variance()); }

SampleStat SampleStat::from_summary(std::uint64_t n, double sum, double mn, double mx, double mean,
                                    double m2) noexcept {
    SampleStat s;
    s.n_ = n;
    s.sum_ = sum;
    s.min_ = mn;
    s.max_ = mx;
    s.mean_ = mean;
    s.m2_ = m2;
    return s;
}

// ---- TimeAverage ----------------------------------------------------------------------------

void TimeAverage::start_at(SimTime start, double initial) noexcept {
    start_ = last_ = start;
    cur_ = min_ = max_ = initial;
    acc_ps_ = 0;
    started_ = true;
}

void TimeAverage::update(SimTime t, double v) noexcept {
    if (!started_) {
        start_at(t, v);
        return;
    }
    acc_ps_ += cur_ * static_cast<double>((t - last_).ps());
    last_ = t;
    cur_ = v;
    min_ = std::min(min_, v);
    max_ = std::max(max_, v);
}

double TimeAverage::integral(SimTime t_end) const noexcept {
    if (!started_) return 0.0;
    return (acc_ps_ + cur_ * static_cast<double>((t_end - last_).ps())) * 1e-12;
}

double TimeAverage::average(SimTime t_end) const noexcept {
    if (!started_ || t_end <= start_) return std::numeric_limits<double>::quiet_NaN();
    return (acc_ps_ + cur_ * static_cast<double>((t_end - last_).ps())) / static_cast<double>((t_end - start_).ps());
}

// ---- Histogram ------------------------------------------------------------------------------

Histogram Histogram::uniform(double lo, double hi, std::size_t bins) {
    Histogram h;
    if (bins == 0 || !(hi > lo)) bins = 1, hi = lo + 1.0;
    h.edges_.resize(bins + 1);
    for (std::size_t i = 0; i <= bins; ++i)
        h.edges_[i] = lo + (hi - lo) * static_cast<double>(i) / static_cast<double>(bins);
    h.edges_[bins] = hi;
    h.counts_.assign(bins, 0);
    return h;
}

Histogram Histogram::with_edges(std::vector<double> edges) {
    Histogram h;
    if (edges.size() < 2) edges = {0.0, 1.0};
    h.edges_ = std::move(edges);
    h.counts_.assign(h.edges_.size() - 1, 0);
    return h;
}

Histogram Histogram::from_parts(std::vector<double> edges, std::vector<std::uint64_t> counts,
                                std::uint64_t underflow, std::uint64_t overflow) {
    Histogram h = with_edges(std::move(edges));
    if (counts.size() == h.counts_.size()) h.counts_ = std::move(counts);
    h.under_ = underflow;
    h.over_ = overflow;
    h.total_ = underflow + overflow;
    for (auto c : h.counts_) h.total_ += c;
    return h;
}

void Histogram::add(double x, std::uint64_t weight) noexcept {
    if (std::isnan(x)) return;
    total_ += weight;
    if (x < edges_.front()) {
        under_ += weight;
    } else if (x >= edges_.back()) {
        over_ += weight;
    } else {
        auto it = std::upper_bound(edges_.begin(), edges_.end(), x);
        counts_[static_cast<std::size_t>(it - edges_.begin()) - 1] += weight;
    }
}

double Histogram::pdf(std::size_t bin) const {
    if (total_ == 0) return 0.0;
    return static_cast<double>(counts_[bin]) / (static_cast<double>(total_) * (edges_[bin + 1] - edges_[bin]));
}

double Histogram::cdf(std::size_t bin) const {
    if (total_ == 0) return 0.0;
    std::uint64_t c = under_;
    for (std::size_t i = 0; i <= bin; ++i) c += counts_[i];
    return static_cast<double>(c) / static_cast<double>(total_);
}

double Histogram::quantile(double p) const {
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    if (total_ == 0 || p < 0.0 || p > 1.0) return nan;
    double target = p * static_cast<double>(total_);
    double c = static_cast<double>(under_);
    if (target <= c) return edges_.front();
    for (std::size_t i = 0; i < counts_.size(); ++i) {
        double next = c + static_cast<double>(counts_[i]);
        if (target <= next && counts_[i] > 0) {
            double frac = (target - c) / static_cast<double>(counts_[i]);
            return edges_[i] + frac * (edges_[i + 1] - edges_[i]);
        }
        c = next;
    }
    return edges_.back();
}

// ---- BucketCollector ------------------------------------------------------------------------

BucketCollector::BucketCollector(SimTime start, SimTime width, BucketMode mode, Sink sink)
    : width_(width), bucket_start_(start), last_t_(start), mode_(mode), sink_(std::move(sink)) {}

void BucketCollector::close_bucket() {
    SimTime end = bucket_start_ + width_;
    double wps = static_cast<double>(width_.ps());
    switch (mode_) {
        case BucketMode::max:
        case BucketMode::min:
            if (n_) sink_(end, acc_);
            break;
        case BucketMode::sum: sink_(end, acc_); break;
        case BucketMode::count: sink_(end, static_cast<double>(n_)); break;
        case BucketMode::sample_mean:
            if (n_) sink_(end, acc_ / static_cast<double>(n_));
            break;
        case BucketMode::time_average: sink_(end, acc_ / wps); break;
        case BucketMode::sum_per_time: sink_(end, acc_ / (wps * 1e-12)); break;
    }
    bucket_start_ = end;
    last_t_ = end;
    n_ = 0;
    acc_ = 0;
}

void BucketCollector::advance(SimTime t) {
    if (width_.ps() <= 0) return;
    while (t >= bucket_start_ + width_) {
        if (mode_ == BucketMode::time_average)
            acc_ += cur_ * static_cast<double>((bucket_start_ + width_ - last_t_).ps());
        close_bucket();
    }
}

void BucketCollector::add(SimTime t, double v) {
    advance(t);
    switch (mode_) {
        case BucketMode::max: acc_ = n_ ? std::max(acc_, v) : v; break;
        case BucketMode::min: acc_ = n_ ? std::min(acc_, v) : v; break;
        case BucketMode::sum:
        case BucketMode::sample_mean:
        case BucketMode::sum_per_time: acc_ += v; break;
        case BucketMode::count: break;
        case BucketMode::time_average:
            acc_ += cur_ * static_cast<double>((t - last_t_).ps());
            last_t_ = t;
            cur_ = v;
            break;
    }
    ++n_;
}

}  // namespace netlab::results
