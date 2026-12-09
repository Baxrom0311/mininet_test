#pragma once
// Seed sweeps: the shared implementation of `netlab run --seeds` and `netlab batch`.
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "netlab/cli/common.hpp"
#include "netlab/cli/format.hpp"
#include "netlab/cli/registry.hpp"
#include "netlab/cli/run.hpp"

namespace netlab::cli {

struct SweepOptions {
    RunOptions base;                   // out_dir is the *parent* of the per-seed directories
    std::vector<std::uint64_t> seeds;  // in command-line order; run_id = index in this list
    std::uint32_t jobs = 1;            // > 1: that many child processes at a time
    bool wall_time = false;
    OutputFormat format = OutputFormat::Text;
};

// Per-seed directory name inside the sweep directory. Fixed by the seed alone, so the layout of
// a sweep never depends on the order the runs finish in.
std::string seed_dir_name(std::uint64_t seed);

// Fills the options `run` and `batch` share (scenario, seed, duration, partitions, threads,
// stats, trace, progress, allow-missing-processes, force) from a parsed command line.
Result<void> fill_run_options(const ParsedArgs& args, RunOptions& opt);

// Runs every seed and writes <out>/sweep.json (the index: seeds in order with their directories).
// Returns Ok only when every run succeeded.
ExitCode run_sweep(const model::Model& m, const SweepOptions& opt, const Registry& reg, Streams& io);

}  // namespace netlab::cli
