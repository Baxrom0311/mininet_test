#pragma once
// The reference simulator's side of a case.
//
// The real reference simulator runs in a Windows virtual machine on the build host. It is driven
// from Linux through a one-line helper (`winrun`) that drops a batch file into a shared folder, a
// poller inside the VM executes it and the output comes back as a text file. Everything we need -
// run a scenario for a seed, convert its result container to text - is a batch command, so the
// whole OPNET side is a handful of shell scripts under sim/tools/opnet/ that this module invokes
// and whose output it parses.
//
// The VM is shared, slow and frequently unavailable (the in-VM poller has to be running). So the
// contract here is: *never hang, never guess*. probe() checks every prerequisite separately and
// says exactly which one is missing and what to do about it, and nothing else in the harness
// depends on the VM: a case with no captured reference numbers is compared against its analytic
// ground truth and the report says so.
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "netlab/validate/case.hpp"
#include "netlab/validate/error.hpp"
#include "netlab/validate/opnet_export.hpp"

namespace netlab::validate {

struct VmOptions {
    // Defaults come from the environment, then from the build-time locations:
    //   NETLAB_WINRUN      the winrun helper        (default $HOME/bin/winrun)
    //   NETLAB_WIN_SHARE   the shared folder        (default $HOME/windows_share)
    //   NETLAB_OPNET_TOOLS the scripts directory    (default sim/tools/opnet)
    std::filesystem::path winrun;
    std::filesystem::path share;
    std::filesystem::path tools;
    int probe_timeout_s = 20;
    int run_timeout_s = 1800;
};

VmOptions default_vm_options();

struct VmStatus {
    bool available = false;
    std::string detail;   // why not, or what answered
    std::string remedy;   // what a human should do about it
    std::filesystem::path winrun, share, tools;
};

// Cheap, bounded check of the whole chain: scripts present, helper present and executable, share
// present and writable, and - last - the in-VM poller actually answering a trivial command.
VmStatus probe_vm(const VmOptions& opt = default_vm_options());

struct FetchRequest {
    std::string scenario;  // the reference simulator's `net_name`
    std::vector<std::uint64_t> seeds;
    double duration_s = 0;
    double warmup_s = 0;                // start of the measurement window; a summary or scalar
                                        // export is clipped to [warmup_s, duration_s]
    std::vector<std::string> patterns;  // hierarchical statistic patterns to export
    ExportMode mode = ExportMode::VectorData;
    // Exactly one of the two: the probe file (.pb.m) the run should collect, as the VM sees it, or
    // "record every global statistic". Without one the run records no vectors at all.
    std::string probe_file;
    bool record_gstats = false;
    // Simulation attributes for the batch runner's own command line, as (name, value) pairs; see
    // ValidationCase::opnet_sim_attrs. Checked here as well as in the case, because this struct
    // is also built by hand in the tests.
    std::vector<std::pair<std::string, std::string>> sim_attrs;
    std::filesystem::path staging_dir;  // where the staging files are written
};

// Runs the scenario once per seed in the VM and exports the chosen statistics, leaving one staging
// file per seed in `staging_dir`. Returns their paths in seed order. Errc::Unavailable (with the
// probe's remedy text) when the VM cannot be reached - this is the normal case on a machine where
// the VM is not running, and callers are expected to fall back to the analytic reference.
Result<std::vector<std::filesystem::path>> fetch_opnet_exports(const FetchRequest& req, const VmOptions& opt = default_vm_options());

// Adds the provenance lines a captured reference carries that come from the CASE rather than from
// the converter's own output: how the run was told to record statistics at all, the case's run
// length - which `run_case` refuses to compare against once it has changed, so that a window or
// duration edit after a capture is a named error and not a quiet mismatch - and the simulation
// attributes the scenario needs, because a scenario whose behaviour depends on one is not
// reproducible from the model files alone.
//
// There are two routes to an `opnet.ref` and they must add the same lines: `capture_reference`
// below, and `netlab-validate parse-export --case <id>`, which re-derives the same numbers offline
// from staged converter output (a staging file can be re-parsed after a parser fix without
// touching the VM, and a capture assembled by a batch script outside the repository comes in this
// way). Before this was shared, the offline route dropped all three, so every reference derived
// that way carried "the captured reference carries no 'meta case-duration' line" and lost the
// guard for the rest of its life.
void add_case_provenance(ReferenceSet& ref, const ValidationCase& c);

// Convenience: fetch, parse, map onto the case's statistics and write the reference file under
// `reference_root`. The mappings come from the case's `opnet_pattern` fields.
Result<std::filesystem::path> capture_reference(const ValidationCase& c, const std::filesystem::path& reference_root,
                                                const VmOptions& opt = default_vm_options());

// How the case tells the batch runner to record statistics at all, as a captured reference file's
// `meta statistic-selection` line states it. One definition, used by `capture_reference` and by
// the offline `parse-export` route, so a reference derived from staging files carries the same
// provenance as one captured in one go.
std::string opnet_statistic_selection(const ValidationCase& c);

// Exposed for tests: runs `argv` (no shell), captures stdout+stderr, enforces `timeout_s`.
struct CommandResult {
    int exit_code = -1;
    bool timed_out = false;
    // Empty when the command ended of its own accord. Otherwise why it was cut short - a timeout,
    // an error on the pipe, or more output than the cap allows - so a caller can tell "the
    // converter flooded us" from "the VM never answered". The child is killed in every such case,
    // so this call never waits for a process that may not exit.
    std::string abnormal;
    std::string output;
};
Result<CommandResult> run_command(const std::vector<std::string>& argv, int timeout_s);

}  // namespace netlab::validate
