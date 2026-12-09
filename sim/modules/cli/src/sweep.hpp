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

// The outcome of one seed of a sweep. The vector of these is in seed order (entry i belongs to
// SweepOptions::seeds[i]), whatever order the runs were executed or finished in.
struct SeedResult {
    std::uint64_t seed = 0;
    std::uint64_t run_id = 0;
    std::string dir;  // relative to the sweep directory
    std::uint64_t config_hash = 0;
    bool ok = false;
    ExitCode code = ExitCode::Ok;  // only meaningful when !ok
    std::string message;
};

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

// The exit code of a sweep: Ok when every run succeeded, otherwise the code of the first failing
// run in *seed* order. It is derived from the recorded per-seed results and never accumulated
// while the runs are reaped, because with --jobs > 1 the runs finish in the order the scheduler
// happens to produce - which would make the exit code of a failing sweep irreproducible.
ExitCode sweep_exit_code(std::span<const SeedResult> runs);

// Runs every seed and writes <out>/sweep.json (the index: seeds in order with their directories).
// Returns Ok only when every run succeeded.
ExitCode run_sweep(const model::Model& m, const SweepOptions& opt, const Registry& reg, Streams& io);

}  // namespace netlab::cli
