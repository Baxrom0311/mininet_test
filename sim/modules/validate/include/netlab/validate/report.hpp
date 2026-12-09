#pragma once
// Reports. Three renderings of the same SuiteResult:
//
//   * text  - for a human reading a terminal or a pull request;
//   * json  - the full result, for archiving and for tools;
//   * ci    - a one-line-per-statistic tab-separated summary plus a final verdict line, so a CI
//             job can gate on it with grep/awk and diff two runs.
//
// All three are byte-stable for a given SuiteResult: no wall-clock time, no paths, no map
// iteration order, and every number printed through the same formatter. That is what makes the
// golden-file tests meaningful and lets a reviewer diff two reports.
#include <string>

#include "netlab/validate/runner.hpp"

namespace netlab::validate {

// Significant digits used for every number in a report (both renderings).
inline constexpr int kReportPrecision = 6;

std::string format_number(double v, int precision = kReportPrecision);

std::string render_text(const SuiteResult& s);
std::string render_json(const SuiteResult& s);
std::string render_ci(const SuiteResult& s);

// What a run must achieve to be allowed to exit 0. Without it, a suite whose reference numbers
// have all disappeared exits 0 with nothing compared at all: every comparison becomes
// `no-reference`, which is not a failure, so the ctest target that is supposed to notice a
// protocol regression cannot fail any more. The gate makes the expected amount of evidence part
// of the contract instead of an accident of the reference tree.
struct SuiteGate {
    // Minimum number of passing comparisons. 0 = do not require any (the default, so a plain
    // `netlab-validate run` keeps reporting rather than gating).
    std::size_t require_pass = 0;
    // Treat a `no-reference` comparison of a *ready* case as a failure (a pending case is
    // expected to have none).
    bool no_reference_is_failure = false;
};

// Exit status for the CLI: 0 all comparisons passed (or nothing to compare) and the gate is met,
// 1 at least one failed or errored or the gate was missed, 2 at least one inconclusive but none
// failed.
int suite_exit_code(const SuiteResult& s, const SuiteGate& gate = {});

// Why the gate was missed, empty when it was met. Rendered by the CLI so a failing CI job says
// what it expected instead of only an exit status.
std::string gate_failure(const SuiteResult& s, const SuiteGate& gate);

}  // namespace netlab::validate
