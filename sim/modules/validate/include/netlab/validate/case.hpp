#pragma once
// A validation case is *data*: which of our models to run, with which parameters and seeds, which
// numbers to extract, which reference numbers to compare them with and how close they must be.
// Nothing about a case is hard-coded in the comparison logic.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "netlab/validate/reduction.hpp"
#include "netlab/validate/stats.hpp"

namespace netlab::validate {

// Numeric parameters handed to the model builder (packet rate, link rate, station count, ...).
// Deliberately a sorted map of doubles: a case definition stays printable, hashable and diffable,
// and the builder documents the keys it understands.
using Params = std::map<std::string, double>;

double param_or(const Params& p, const std::string& key, double fallback);
Result<double> param(const Params& p, const std::string& key);

// Where the model comes from.
enum class ModelKind : std::uint8_t {
    Builtin,  // a registered builder constructs (and for some cases emits) the model in code
    Nlm,      // an .nlm file on disk plus a scenario name
};

struct ModelSource {
    ModelKind kind = ModelKind::Builtin;
    std::string builder;   // Builtin: name in the RunnerRegistry
    std::string nlm_path;  // Nlm: path to the .nlm file (relative paths resolve against the repo)
    std::string scenario;  // Nlm: scenario name, empty = the model's first
    Params params;
};

// One number to compare.
struct StatTarget {
    StatKey key;
    std::string title;  // short human label for reports
    std::string unit;
    EquivalenceBand band;
    // Hierarchical statistic pattern for the reference simulator's vector export, so the OPNET
    // side knows which statistic produces this number. Empty while the case has no OPNET side.
    std::string opnet_pattern;
    // True when the runner computes this number itself (RunOutcome::derived) instead of reading it
    // out of the run directory, because it is not a statistic any single module publishes - a
    // quantity spanning two modules, say. Such a number has no single counterpart on the reference
    // side either, so the capture step skips it and `comment` must say how it is built.
    bool derived = false;
    // True when the reference simulator does have this statistic but no capture route we trust can
    // export it. Such a target keeps its analytic reference, is skipped by the capture step, and
    // must say in `comment` what makes it unreachable and what would make it reachable.
    // `opnet_pattern` must be empty: there is nothing to match.
    // NOTE: being registered `OPC_STAT_LOCAL` is NOT a reason. The three coax-MAC statistics that
    // used to carry this flag carried it because `-probe` was believed to abort the run, and it
    // does not: it takes a result-set name and reaches local statistics (measured 2026-12-10,
    // sim/docs/validation.md section 12). No shipped case needs the flag today, so there is
    // deliberately no helper for it in cases.cpp.
    bool opnet_unreachable = false;
    // True when this quantity has NO closed form, so the case ships no analytic number for it and
    // it can only be compared against the reference simulator. The flag exists so that "no
    // analytic value" stays a declared property of the statistic instead of becoming a hole in
    // the reference file that nobody notices: a statistic without it must appear in analytic.ref,
    // and `comment` must say why a flagged one cannot have a number (a count of jittered timer
    // firings, a protocol with no tractable model, ...).
    bool no_closed_form = false;
    std::string comment;
};

enum class CaseState : std::uint8_t {
    Ready,    // can be run today
    Pending,  // defined on purpose for a later wave; `blocked_by` says what is missing
};

std::string_view to_string(CaseState s);

struct ValidationCase {
    std::string id;  // file-system safe: [a-z0-9-]
    std::string title;
    std::string description;
    CaseState state = CaseState::Ready;
    std::string blocked_by;

    ModelSource model;

    std::vector<std::uint64_t> seeds;
    double duration_s = 0;  // simulated time of one run
    double warmup_s = 0;    // discarded transient; the measurement window is [warmup, duration]
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;

    std::vector<StatTarget> stats;
    double level = 0.95;  // confidence level of both tests

    // The reference simulator's side of the case.
    std::string opnet_scenario;  // `net_name` for the batch runner, empty when there is none
    // How the reference run is told to record the statistics at all. Its batch runner collects
    // vectors only for the probes of a probe file, or - if asked - for every global statistic;
    // with neither, a full-length run produces an empty result container and there is nothing to
    // export. So a case with a scenario needs one of the two: the NAME of its probe file, or
    // `opnet_record_gstats = true`.
    // MEASURED 2026-12-10: `-probe` takes a result-set name resolved against the model directory,
    // exactly like `-ov_file` - no directory, no drive letter, no `.pb.m` extension. Given a path
    // the run does not fail, it reports a recoverable error, completes and records nothing. The
    // probe route is also the ONLY route to a statistic the model registers locally, which
    // `-record_gstats TRUE` never reaches. MEASURED 2026-12-10 on our own probe list: such a row
    // is named <subnet>.<node>.<module>.<group>.<statistic> when the probe names a module, and
    // only <network>.<node>.<group>.<statistic> when it names none (which is what the shipped
    // probe files do, and where the shorter reading came from). A pattern written without the
    // module matches nothing.
    std::string opnet_probe;
    bool opnet_record_gstats = false;
    // Simulation attributes the reference run needs on the batch runner's own command line, as
    // (name, value) pairs. They are the reference model's way of configuring something that is
    // not part of the scenario file: `IP Dynamic Routing Protocol` = OSPF, for instance, is what
    // turns OSPF on at all (a router interface's own `Routing Protocol(s)` default is RIP), and
    // it cannot be set in the network model because a simulation attribute does not live there.
    // Each pair becomes one `-"<name>" "<value>"` argument. Names and values are checked by
    // validate() against the characters that would break the quoting on the way through cmd.exe,
    // so a case can never smuggle a second command into the run.
    std::vector<std::pair<std::string, std::string>> opnet_sim_attrs;
    std::string opnet_note;

    Window window() const;
    const StatTarget* find_stat(const std::string& key) const;
    // Structural check: unique ids, a declared band per statistic, at least two seeds, a
    // measurement window of positive length, ...
    Result<void> validate() const;
};

class CaseCatalogue {
public:
    Result<void> add(ValidationCase c);
    const ValidationCase* find(const std::string& id) const;
    const std::vector<ValidationCase>& all() const { return cases_; }  // sorted by id

private:
    std::vector<ValidationCase> cases_;
};

// The cases this project ships with (see sim/docs/validation.md for the table).
CaseCatalogue builtin_cases();

}  // namespace netlab::validate
