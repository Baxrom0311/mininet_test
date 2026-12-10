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

#include "netlab/results/writer.hpp"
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
    // What the run really used, which is NOT always what RunRequest asked for: a model whose
    // objects must share a partition (a shared medium and its taps, a hub and its clients) runs on
    // one partition however many were requested, and the netmodel partitioner itself returns
    // k <= partitions groups. A determinism gate that labelled its configurations with the
    // *requested* counts would claim partition coverage it never exercised, so every runner
    // reports the effective numbers here and check_determinism() labels and de-duplicates by them.
    //
    // Precisely: `partitions` is the number of partitions the model's objects OCCUPY. A runner that
    // configures the engine with the requested count (run_mm1 does) may leave further partitions
    // empty, and the engine really does run them - that path is exercised, it is just not coverage
    // of the model being cut, so it is not claimed as such. The direction of the error is therefore
    // always conservative: the gate can under-state what it ran, never over-state it.
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;
    // Optional: a runner may expose a derived quantity that is not a statistic of the model (for
    // instance the offered load actually put on a shared medium, which an analytic reference needs
    // as an input). Keyed by StatKey::to_string(); taken in preference to the run directory.
    std::map<std::string, double> derived;
};

using CaseRunner = std::function<Result<RunOutcome>(const RunRequest&)>;

// Creates the results run directory a runner must leave behind (meta.bin + scalars.bin +
// vectors/), with the run id, the seed and the stable hash of the run configuration in its
// meta. Exposed so that a case living in its own translation unit does not have to duplicate
// that hash - two runners that hashed differently would write run directories a reader cannot
// tell apart.
Result<results::RunWriter> make_run_writer(const RunRequest& rq);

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

// Creates a run's results directory and its writer (run id, seed and a canonical hash of the
// run configuration). Every built-in runner goes through this, including the ones that live in
// their own case file rather than in src/runner.cpp, so that "the same run" has one definition.
Result<results::RunWriter> make_run_writer(const RunRequest& rq);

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

// What a determinism check actually exercised, as opposed to what it was asked for. The requested
// partition count is an upper bound (a shared medium and its taps must share a partition, and the
// partitioner may return fewer groups than asked), so two requested configurations can be the
// same run twice. The report names the EFFECTIVE configurations, in the order they were first
// reached, and says how many requested configurations collapsed onto one of them - so a gate can
// print the coverage it ran and nothing more.
struct DeterminismReport {
    std::vector<std::string> configurations;  // "<p>p/<t>t", effective and de-duplicated
    std::size_t requested = 0;
    std::size_t duplicates = 0;  // requested configurations that repeated an effective one
    std::uint32_t max_partitions = 1;
    std::uint32_t max_threads = 1;
    std::string summary() const;  // one line, e.g. "4 configurations (1p/1t, 1p/2t, ...)"
};

Result<DeterminismReport> check_determinism(const ValidationCase& c, const RunnerRegistry& runners,
                                            const RunOptions& opt, const std::vector<DeterminismConfig>& configs);

}  // namespace netlab::validate
