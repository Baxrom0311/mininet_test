#pragma once
// Validation case `eth-switched-lan` and its model builder, kept together in one translation
// unit: the case definition is the contract and the builder is the only thing that satisfies it,
// and src/cases.cpp / src/runner.cpp each gain exactly one line for it.
//
// See sim/validation/cases/eth-switched-lan.md for the long form of the justification and
// sim/docs/validation.md for how a case becomes a verdict.
#include "netlab/validate/case.hpp"
#include "netlab/validate/runner.hpp"

namespace netlab::validate {

// Stations on full-duplex links into the ports of one learning bridge: the end-to-end frame
// delay through the switch, the carried load per port on both sides of it, and the bridge's own
// forwarded traffic.
ValidationCase eth_switched_lan();

// Builder registered as "eth-switched-lan" in builtin_runners().
Result<RunOutcome> run_eth_switched_lan(const RunRequest& rq);

}  // namespace netlab::validate
