#pragma once
// The `tcp-transfer` validation case and the runner that builds its model.
//
// Kept in its own translation unit on purpose: the model is a small network of its own process
// models (an application on the TCP API, an IP relay and the serialising bottleneck link), which
// is more code than a case definition, and `cases.cpp` is edited by several people at once.
// `builtin_cases()` carries exactly one line for this case and `builtin_runners()` exactly one
// line for its runner.
//
// What the case compares and why each parameter has the value it has:
// sim/validation/cases/tcp-transfer.md.
#include "netlab/validate/case.hpp"
#include "netlab/validate/runner.hpp"

namespace netlab::validate {

ValidationCase tcp_transfer();
void register_tcp_transfer_runner(RunnerRegistry& r);

}  // namespace netlab::validate
