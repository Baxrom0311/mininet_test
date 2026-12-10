#pragma once
// Pieces every CaseRunner needs, shared so that a runner living in its own translation unit does
// not have to duplicate them: the run directory a runner must leave behind, and the count of
// partitions a placement really occupies.
//
// Internal to the module (src/, not include/): a runner is an implementation detail of the
// harness, and nothing outside netlab_validate builds one.
#include <cstdint>
#include <span>

#include "netlab/kernel/event.hpp"
#include "netlab/results/writer.hpp"
#include "netlab/validate/runner.hpp"

namespace netlab::validate {

// How many partitions a placement really occupies. The requested count is an upper bound only:
// the netmodel partitioner returns k <= partitions groups, and a model whose objects must share a
// partition occupies exactly one. RunOutcome::partitions carries this so a determinism gate
// cannot report coverage it did not run.
std::uint32_t distinct_partitions(std::span<const kernel::PartitionId> assignment);

// Stable 64-bit digest of the run configuration (FNV-1a over a canonical string). std::hash is
// deliberately not used: its value is implementation defined and would land in meta.bin.
std::uint64_t config_hash(const ValidationCase& c, const RunRequest& rq);

// Creates `rq.out_dir` and opens the results run directory the harness will read back.
Result<results::RunWriter> make_writer(const RunRequest& rq);

}  // namespace netlab::validate
