#pragma once
// Validation case `aloha-bus-collisions` and its model builder, kept together in one translation
// unit: the case definition is the contract and the builder is the only thing that satisfies it,
// and src/cases.cpp / src/runner.cpp each gain exactly one line for it.
//
// See sim/validation/cases/aloha-bus-collisions.md for the reference scenario, the seed list, how
// each band was sized, and the three-way comparison this case exists to make.
#include "netlab/validate/case.hpp"
#include "netlab/validate/runner.hpp"

namespace netlab::validate {

// Transmit-only stations offering Poisson traffic to a shared bus, at three offered loads, with
// one receive-only monitor per bus: the collision loss and the useful throughput of unslotted
// ALOHA, measured where closed form, reference simulator and netlab can all be put side by side.
ValidationCase aloha_bus_collisions();

// Builder registered as "aloha-bus" in builtin_runners().
Result<RunOutcome> run_aloha_bus(const RunRequest& rq);

}  // namespace netlab::validate
