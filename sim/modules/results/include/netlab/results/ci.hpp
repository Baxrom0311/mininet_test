#pragma once
// Confidence intervals based on Student's t distribution.
#include <cstddef>
#include <span>

#include "netlab/results/common.hpp"
#include "netlab/results/stats.hpp"

namespace netlab::results {

// CDF and quantile of Student's t with `df` degrees of freedom (df > 0, may be fractional).
double student_t_cdf(double t, double df);
double student_t_quantile(double p, double df);  // p in (0,1)

struct ConfidenceInterval {
    std::size_t n = 0;
    double level = 0.95;
    double mean = 0;
    double stddev = 0;      // sample standard deviation
    double half_width = 0;  // t_{(1+level)/2, n-1} * s / sqrt(n); NaN for n < 2
    double lo = 0, hi = 0;
};

ConfidenceInterval confidence_interval(const SampleStat& s, double level = 0.95);
ConfidenceInterval confidence_interval(std::span<const double> samples, double level = 0.95);

// Batch-means CI for a (possibly autocorrelated) series: split into `batches` equal consecutive
// batches (a trailing remainder is dropped), treat the batch means as i.i.d. samples.
Result<ConfidenceInterval> batch_means_ci(std::span<const double> series, std::size_t batches,
                                          double level = 0.95);

}  // namespace netlab::results
