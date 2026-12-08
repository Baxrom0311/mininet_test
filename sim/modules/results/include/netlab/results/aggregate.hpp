#pragma once
// Multi-run aggregation: per-scalar mean / stddev / confidence interval across N runs (seeds).
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "netlab/results/ci.hpp"
#include "netlab/results/common.hpp"

namespace netlab::results {

struct AggregateRow {
    std::string owner, name;
    std::size_t runs = 0;  // number of runs that contain this scalar
    double min = 0, max = 0;
    ConfidenceInterval ci;  // ci.mean / ci.stddev / ci.half_width
};

struct AggregateOptions {
    double level = 0.95;
    // If false (default) a run whose scalars.bin has a damaged tail makes the aggregation fail,
    // so partial runs never silently bias a statistical comparison.
    bool allow_incomplete = false;
};

// Per-run value of a scalar: f64/i64 value, or the mean of a summary record. Histograms are skipped.
// If a scalar is written more than once in a run, the last write counts.
// Rows are sorted by (owner, name).
Result<std::vector<AggregateRow>> aggregate_scalars(std::span<const std::filesystem::path> run_dirs,
                                                    AggregateOptions opt = {});

}  // namespace netlab::results
