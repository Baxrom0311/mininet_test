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

// Exit status for the CLI: 0 all comparisons passed (or nothing to compare), 1 at least one
// failed, 2 at least one inconclusive but none failed.
int suite_exit_code(const SuiteResult& s);

}  // namespace netlab::validate
