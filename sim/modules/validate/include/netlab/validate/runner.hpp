#pragma once
// Running our own simulator over a case's seed list and turning each run into numbers.
//
// A runner's whole contract is: given a case, a seed and a thread/partition configuration, build
// and run the model and leave a results run directory behind (meta.bin + scalars.bin + vectors/,
// the format of the results module). The harness then reads the statistics named by the case out
// of that directory and reduces them over the measurement window. Nothing else about how the run
// happened is observable here, which is what keeps the harness independent of the front end: the
// built-in runners construct the model in code or load an .nlm, and a future command-line front
// end only has to produce the same run directory for the same (model, seed, config).
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "netlab/validate/case.hpp"
#include "netlab/validate/reference.hpp"
#include "netlab/validate/stats.hpp"

namespace netlab::validate {

struct RunRequest {
    const ValidationCase* kase = nullptr;
    std::uint64_t seed = 0;
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;
    std::filesystem::path out_dir;  // the runner creates this run directory
};

struct RunOutcome {
    std::uint64_t seed = 0;
    std::filesystem::path dir;
    std::uint64_t events = 0;
    // Optional: a runner may expose a derived quantity that is not a statistic of the model (for
    // instance the offered load actually put on a shared medium, which an analytic reference needs
    // as an input). Keyed by StatKey::to_string(); taken in preference to the run directory.
    std::map<std::string, double> derived;
};

using CaseRunner = std::function<Result<RunOutcome>(const RunRequest&)>;

class RunnerRegistry {
public:
    void add(std::string name, CaseRunner r);
    const CaseRunner* find(const std::string& name) const;
    std::vector<std::string> names() const;

private:
    std::map<std::string, CaseRunner> runners_;
};

// The runners the built-in cases use.
RunnerRegistry builtin_runners();

struct RunOptions {
    std::filesystem::path work_dir;        // run directories live here; empty = a temporary directory
    std::filesystem::path reference_root;  // the checked-in reference tree (sim/validation/reference)
    bool keep_runs = false;                // keep the run directories after the comparison
};

struct CaseResult {
    std::string case_id, title, description;
    CaseState state = CaseState::Ready;
    std::string blocked_by;
    std::vector<std::uint64_t> seeds;
    double duration_s = 0, warmup_s = 0;
    std::uint32_t partitions = 1, threads = 1;
    double level = 0.95;
    std::vector<Comparison> comparisons;
    Verdict verdict = Verdict::NoReference;  // the worst verdict of the comparisons
    std::vector<std::string> warnings;
    std::string note;
};

struct SuiteResult {
    std::vector<CaseResult> cases;
    Verdict verdict = Verdict::NoReference;
    std::size_t passed = 0, failed = 0, inconclusive = 0, no_reference = 0, errored = 0;
};

// Extracts one number per statistic from a finished run: one entry per case statistic, each either
// the number or the reason it could not be measured. The outer Result covers a failure of the run
// as a whole (an unreadable run directory, a runner that substituted a number for a statistic the
// case does not mark `derived`). Per-statistic failures are reported per statistic so that one
// unmeasurable number costs that comparison and not the whole report.
Result<std::map<std::string, Result<double>>> measure_run_each(const ValidationCase& c, const RunOutcome& o);

// All-or-nothing wrapper around measure_run_each(), for callers that cannot do anything useful
// with a partial measurement (the determinism check compares complete sets).
Result<std::map<std::string, double>> measure_run(const ValidationCase& c, const RunOutcome& o);

// Runs every seed, aggregates and compares. A Pending case is not run: its comparisons are
// reported as NoReference with the reason, so a report always lists the whole catalogue.
Result<CaseResult> run_case(const ValidationCase& c, const RunnerRegistry& runners, const RunOptions& opt);

SuiteResult summarize_suite(std::vector<CaseResult> cases);

// Determinism check: the same case run with different partition and thread counts must produce
// bit-identical numbers. Returns the offending (statistic, config) on the first difference.
struct DeterminismConfig {
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;
};
Result<void> check_determinism(const ValidationCase& c, const RunnerRegistry& runners, const RunOptions& opt,
                               const std::vector<DeterminismConfig>& configs);

}  // namespace netlab::validate
