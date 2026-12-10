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

// Significant digits used for every number a report prints for a human to read.
inline constexpr int kReportPrecision = 6;

std::string format_number(double v, int precision = kReportPrecision);

// The shortest decimal that reads back as exactly this double (std::to_chars' shortest
// round-trip form). Used wherever a number has to be re-readable rather than readable: the JSON
// rendering, and the extra `exact:` line the text and CI renderings emit for a comparison whose
// band `kReportPrecision` cannot resolve. Byte-stable: the shortest round-trip form of a double
// is unique and specified, so it is the same on every platform and compiler.
std::string format_exact(double v);

// True when printing `value` at `kReportPrecision` significant digits cannot resolve `band`: the
// reference and our mean then print as the same string, and `ours - reference` recomputed from
// the report does not reproduce the `difference` the verdict was taken on. Measured on
// eth-switched-lan, whose whole claim is a 1.2171253588e-15 s difference against a 3e-14 s band
// on a 2.4e-4 s quantity: at six digits both columns read 0.0002446, so the recomputed difference
// is 0; at the twelve digits the JSON rendering used, 0.000244599999999 against 0.0002446, it is
// 1e-15, which is 18 % out. Seventeen are needed, so a report prints those four numbers with
// `format_exact` as well and every verdict in it is auditable from the artefact alone.
// eth-coax-bus-csmacd has the same shape (6.92e-16 s against 3e-14 s).
bool band_below_print_resolution(double value, double band);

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
