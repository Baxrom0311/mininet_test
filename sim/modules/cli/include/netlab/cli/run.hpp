#pragma once
// The simulation driver: load a model, instantiate it, run it, write a results run directory.
// `netlab run` and `netlab batch` are thin wrappers around execute_run().
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "netlab/cli/args.hpp"
#include "netlab/cli/common.hpp"
#include "netlab/cli/registry.hpp"
#include "netlab/core/time.hpp"
#include "netlab/model/model.hpp"

namespace netlab::cli {

struct RunOptions {
    std::string model_path;  // recorded in the manifest exactly as given on the command line
    std::string scenario;    // empty: the model's first scenario
    std::optional<std::uint64_t> seed;    // overrides the scenario seed
    std::optional<SimTime> duration;      // overrides the scenario duration
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;
    std::vector<StatPattern> stats;       // extra vector (sample series) selections
    bool trace = false;
    bool progress = false;
    std::string progress_tag;             // prefixed to every progress line (sweeps: "seed=N")
    bool allow_missing_processes = false;
    bool force = false;                   // overwrite a non-empty output directory
    std::filesystem::path out_dir;        // "" : no results are written
    std::uint64_t run_id = 0;             // recorded in meta.bin; index of the run in a sweep
};

struct RunOutcome {
    std::string scenario;
    std::uint64_t seed = 0;
    SimTime duration;
    std::uint64_t config_hash = 0;
    std::size_t nodes = 0, links = 0, statistics = 0;
    std::uint64_t events = 0, windows = 0;
    std::uint32_t partitions = 0;  // partitions the assignment really used
    std::uint32_t threads = 0;     // worker threads the kernel really created: min(request, partitions)
    std::uint32_t threads_requested = 0;  // --threads as given
    std::filesystem::path dir;
    std::uint64_t wall_us = 0;  // wall-clock of the run phase; never written to the run directory
};

// Which results directory a path is meant to become: one run, or a sweep of per-seed runs. It
// decides which file names --force is allowed to delete (see prepare_results_dir).
enum class DirKind { Run, Sweep };

// Creates `dir` as an empty directory. A non-empty directory is refused unless `force`, and even
// then only when it really is a results directory of that kind: it must contain nothing but the
// files netlab writes itself (`meta.bin`, `scalars.bin`, `manifest.json`, `trace.txt`, `vectors/`
// for a run; `sweep.json` and `seed-<N>` for a sweep), at least one of them must be present, and
// it must not be the working directory, an ancestor of it, or a directory holding the model file.
// Anything else is refused with ExitCode::ResultsError instead of being removed, so --force can
// never delete a user's files. `model_path` is the model as given on the command line ("" if
// none).
Result<void> prepare_results_dir(const std::filesystem::path& dir, bool force, const std::string& model_path,
                                 DirKind kind);

// Loads a model from a path: ".json" is read through the JSON codec (same codec as nlmdump),
// anything else as a binary .nlm. Both are fully validated.
Result<model::Model> load_model_path(const std::string& path);
bool has_json_extension(const std::string& path);

// 64-bit FNV-1a of the canonical .nlm bytes of `m`, mixed with everything that can change a
// result: scenario, seed, duration and the statistic selections. The partition and thread count
// are excluded on purpose - they cannot affect results, so two runs that differ only in them
// carry the same hash and the same meta.bin. Deterministic across platforms; recorded as
// RunMeta::config_hash and in the manifest.
Result<std::uint64_t> config_hash(const model::Model& m, const RunOptions& opt, std::string_view scenario,
                                  std::uint64_t seed, SimTime duration);

// Runs one simulation. Progress lines go to `io.err` only.
Result<RunOutcome> execute_run(const model::Model& m, const RunOptions& opt, const Registry& reg, Streams& io);

// The manifest written next to the results (deterministic, no wall-clock, no host data).
std::string run_manifest(const RunOptions& opt, const RunOutcome& out, const model::Model& m);

}  // namespace netlab::cli
