#include "netlab/validate/vm.hpp"

#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <system_error>
#include <vector>

namespace netlab::validate {
namespace {

namespace fs = std::filesystem;

// Hard cap on how much output one command may produce before it is cut off and killed.
constexpr std::size_t kOutputLimit = 8u * 1024u * 1024u;

fs::path env_path(const char* name) {
    const char* v = std::getenv(name);
    return (v && *v) ? fs::path(v) : fs::path{};
}

fs::path home_dir() {
    const char* v = std::getenv("HOME");
    return (v && *v) ? fs::path(v) : fs::path{"/"};
}

#ifndef NETLAB_VALIDATE_TOOLS_DIR
#define NETLAB_VALIDATE_TOOLS_DIR ""
#endif

}  // namespace

VmOptions default_vm_options() {
    VmOptions o;
    o.winrun = env_path("NETLAB_WINRUN");
    if (o.winrun.empty()) o.winrun = home_dir() / "bin" / "winrun";
    o.share = env_path("NETLAB_WIN_SHARE");
    if (o.share.empty()) o.share = home_dir() / "windows_share";
    o.tools = env_path("NETLAB_OPNET_TOOLS");
    if (o.tools.empty()) o.tools = fs::path(NETLAB_VALIDATE_TOOLS_DIR);
    return o;
}

Result<CommandResult> run_command(const std::vector<std::string>& argv, int timeout_s) {
    if (argv.empty()) return fail(Errc::InvalidArgument, "run_command needs a program to run");
    if (timeout_s <= 0) return fail(Errc::InvalidArgument, "run_command needs a positive timeout");

    // The argv array is built *before* fork(). Between fork() and exec, only the forking thread
    // exists in the child, so if any other thread held the allocator's lock at the moment of the
    // fork the child would block in malloc for ever and never reach execvp - POSIX makes malloc
    // neither async-signal-safe nor usable between fork and exec in a threaded process. This
    // harness links a kernel that runs worker threads in the same process, so the precondition is
    // real and not theoretical; the parent would sit in poll() until its timeout and then SIGKILL
    // a child that never exec'd, reporting "the VM did not answer" for a local bug. The strings
    // belong to `argv`, which outlives the fork, so nothing is copied.
    std::vector<char*> args;
    args.reserve(argv.size() + 1);
    for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);

    int fds[2];
    if (::pipe(fds) != 0) return fail(Errc::Io, std::string("pipe() failed: ") + std::strerror(errno));

    const ::pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        return fail(Errc::Io, std::string("fork() failed: ") + std::strerror(errno));
    }
    if (pid == 0) {
        // Child: stdout and stderr into the pipe, then exec. Only async-signal-safe calls here,
        // and no allocation (see above) - the argv array was built by the parent.
        ::dup2(fds[1], STDOUT_FILENO);
        ::dup2(fds[1], STDERR_FILENO);
        ::close(fds[0]);
        ::close(fds[1]);
        ::execvp(args[0], args.data());
        ::_exit(127);
    }

    ::close(fds[1]);
    CommandResult res;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_s);
    char buf[4096];
    // Only an end-of-file says that every writer let go of the pipe, which is the one case where
    // the child is known to be on its way out. Every other way of leaving this loop - a timeout, a
    // poll or read error, the output cap - leaves a child that may run for ever, and the waitpid
    // below has no deadline. So the child is killed on all of them; "never hang, never guess".
    bool saw_eof = false;
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            res.timed_out = true;
            break;
        }
        ::pollfd p{fds[0], POLLIN, 0};
        const int n = ::poll(&p, 1, static_cast<int>(left.count()));
        if (n < 0) {
            if (errno == EINTR) continue;
            res.abnormal = std::string("poll() on the child's output failed: ") + std::strerror(errno);
            break;
        }
        if (n == 0) {
            res.timed_out = true;
            break;
        }
        const ::ssize_t got = ::read(fds[0], buf, sizeof buf);
        if (got < 0) {
            if (errno == EINTR) continue;
            res.abnormal = std::string("reading the child's output failed: ") + std::strerror(errno);
            break;
        }
        if (got == 0) {  // EOF: every writer closed its end
            saw_eof = true;
            break;
        }
        res.output.append(buf, static_cast<std::size_t>(got));
        if (res.output.size() > kOutputLimit) {
            res.output.resize(kOutputLimit);
            res.output += "\n[output truncated]\n";
            res.abnormal = "the command produced more than " + std::to_string(kOutputLimit / (1024u * 1024u)) +
                           " MiB of output";
            break;
        }
    }
    ::close(fds[0]);
    if (!saw_eof) ::kill(pid, SIGKILL);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    res.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (res.timed_out && res.abnormal.empty())
        res.abnormal = "the command did not finish within " + std::to_string(timeout_s) + " s";
    return res;
}

VmStatus probe_vm(const VmOptions& opt) {
    VmStatus s;
    s.winrun = opt.winrun;
    s.share = opt.share;
    s.tools = opt.tools;
    std::error_code ec;

    if (opt.tools.empty() || !fs::is_directory(opt.tools, ec)) {
        s.detail = "the OPNET helper scripts are not where they are expected (" + opt.tools.string() + ")";
        s.remedy = "set NETLAB_OPNET_TOOLS to the sim/tools/opnet directory of this checkout";
        return s;
    }
    for (const char* script : {"probe_vm.sh", "fetch_reference.sh"}) {
        if (!fs::is_regular_file(opt.tools / script, ec)) {
            s.detail = std::string("the helper script ") + script + " is missing from " + opt.tools.string();
            s.remedy = "restore sim/tools/opnet from the repository";
            return s;
        }
    }
    if (!fs::is_regular_file(opt.winrun, ec)) {
        s.detail = "the winrun helper was not found at " + opt.winrun.string();
        s.remedy = "install it (it is a 5-line shell script around the VM's shared folder) or set NETLAB_WINRUN";
        return s;
    }
    if (::access(opt.winrun.c_str(), X_OK) != 0) {
        s.detail = opt.winrun.string() + " is not executable";
        s.remedy = "chmod +x " + opt.winrun.string();
        return s;
    }
    if (!fs::is_directory(opt.share / "agent" / "in", ec) || !fs::is_directory(opt.share / "agent" / "out", ec)) {
        s.detail = "the VM's shared folder has no agent/in and agent/out directories under " + opt.share.string();
        s.remedy = "start the VM container and its shared folder, or set NETLAB_WIN_SHARE";
        return s;
    }
    // Last and slowest: does anything inside the VM actually answer?
    auto r = run_command({(opt.tools / "probe_vm.sh").string(), std::to_string(opt.probe_timeout_s)},
                         opt.probe_timeout_s + 10);
    if (!r) {
        s.detail = "could not start " + (opt.tools / "probe_vm.sh").string() + ": " + r.error().message;
        s.remedy = "check the script's permissions";
        return s;
    }
    if (r->timed_out || r->exit_code != 0) {
        s.detail = "the VM did not answer within " + std::to_string(opt.probe_timeout_s) + " s" +
                   (r->output.empty() ? std::string{} : (": " + r->output));
        s.remedy =
            "the in-VM poller is not running: open the VM console and start agent\\poller.bat, then retry. "
            "Until then every case is compared against its analytic reference instead.";
        return s;
    }
    s.available = true;
    s.detail = "the VM answered the probe";
    return s;
}

Result<std::vector<fs::path>> fetch_opnet_exports(const FetchRequest& req, const VmOptions& opt) {
    if (req.scenario.empty())
        return fail(Errc::InvalidArgument, "no reference scenario name: this case has no OPNET side yet");
    if (req.seeds.empty()) return fail(Errc::InvalidArgument, "no seeds to run");
    if (req.patterns.empty()) return fail(Errc::InvalidArgument, "no statistic patterns to export");
    if (req.staging_dir.empty()) return fail(Errc::InvalidArgument, "no staging directory");
    if (req.probe_file.empty() && !req.record_gstats)
        return fail(Errc::InvalidArgument,
                    "no statistic selection: the reference run has to be given a probe file or asked to record every "
                    "global statistic, otherwise it records no vectors and there is nothing to export");
    if (!req.probe_file.empty() && req.record_gstats)
        return fail(Errc::InvalidArgument, "a probe file and record-every-global-statistic are mutually exclusive");
    for (const auto& [name, value] : req.sim_attrs) {
        if (name.empty())
            return fail(Errc::InvalidArgument, "a simulation attribute with no name");
        // The pair travels to the script as one `name=value` item of a ';'-separated list and
        // the script turns it into -"<name>" "<value>" itself, so neither half may carry a quote
        // of its own (the separators and the rest of the cmd.exe metacharacters are refused where
        // the list is built, below) and the value may not be empty - an empty value would make
        // the runner read the next flag as the value and shift the whole command line by one.
        if (name.find('"') != std::string::npos || value.find('"') != std::string::npos)
            return fail(Errc::InvalidArgument,
                        "simulation attribute '" + name + "' or its value contains a double quote");
        if (value.empty())
            return fail(Errc::InvalidArgument, "simulation attribute '" + name + "' has no value");
    }
    for (const auto& p : req.patterns)
        if (p.find(',') != std::string::npos)
            return fail(Errc::InvalidArgument,
                        "statistic pattern '" + p + "' contains a comma, which separates the items of the converter's "
                        "pattern list");

    const VmStatus st = probe_vm(opt);
    if (!st.available) return fail(Errc::Unavailable, st.detail + " - " + st.remedy);

    std::error_code ec;
    fs::create_directories(req.staging_dir, ec);
    if (ec) return fail(Errc::Io, "cannot create " + req.staging_dir.string() + ": " + ec.message());

    std::string patterns;
    for (const auto& p : req.patterns) {
        if (!patterns.empty()) patterns += ';';
        patterns += p;
    }
    const std::string selection = req.probe_file.empty() ? std::string("gstats") : ("probe=" + req.probe_file);
    // The simulation attributes, as one 'name=value;name=value' argument. The separators and the
    // characters that would break the quoting inside the VM are refused here as well as in
    // ValidationCase::validate(), because a FetchRequest can also be built by hand.
    std::string sim_attrs;
    for (const auto& [name, value] : req.sim_attrs) {
        if (name.empty()) return fail(Errc::InvalidArgument, "a simulation attribute with an empty name");
        if (name.find_first_of("\"\\&|<>^%;=\r\n\t") != std::string::npos ||
            value.find_first_of("\"\\&|<>^%;=\r\n\t") != std::string::npos)
            return fail(Errc::InvalidArgument, "simulation attribute '" + name +
                                                   "' contains a character that cannot survive the batch runner's "
                                                   "command line");
        if (!sim_attrs.empty()) sim_attrs += ';';
        sim_attrs += name + "=" + value;
    }
    char window[80];
    std::snprintf(window, sizeof window, "%.17g:%.17g", req.warmup_s, req.duration_s);
    std::vector<fs::path> out;
    for (std::uint64_t seed : req.seeds) {
        const fs::path file = req.staging_dir / ("seed-" + std::to_string(seed) + ".txt");
        const std::vector<std::string> argv{(opt.tools / "fetch_reference.sh").string(),
                                            req.scenario,
                                            std::to_string(seed),
                                            std::to_string(req.duration_s),
                                            std::string(to_string(req.mode)),
                                            patterns,
                                            file.string(),
                                            std::to_string(opt.run_timeout_s),
                                            selection,
                                            window,
                                            sim_attrs};
        auto r = run_command(argv, opt.run_timeout_s + 60);
        if (!r) return std::unexpected(r.error());
        if (r->timed_out)
            return fail(Errc::Unavailable, "the reference run for seed " + std::to_string(seed) + " timed out after " +
                                               std::to_string(opt.run_timeout_s) + " s");
        if (r->exit_code != 0)
            return fail(Errc::Unavailable, "the reference run for seed " + std::to_string(seed) +
                                               " failed (exit " + std::to_string(r->exit_code) + "): " + r->output);
        if (!fs::is_regular_file(file, ec))
            return fail(Errc::Io, "the reference run for seed " + std::to_string(seed) + " produced no staging file");
        out.push_back(file);
    }
    return out;
}

std::string opnet_statistic_selection(const ValidationCase& c) {
    return c.opnet_probe.empty() ? std::string("record_gstats TRUE") : ("probe " + c.opnet_probe);
}

// The case-dependent provenance both capture routes write: what was asked of the reference run,
// how long it ran, and the simulation attributes without which the scenario is a different one.
// One definition, called by `capture-reference` below and by `parse-export` in main.cpp, so an
// offline re-derivation of a reference file carries exactly what a direct capture does.
void add_case_provenance(ReferenceSet& ref, const ValidationCase& c) {
    ref.meta.emplace_back("statistic-selection", opnet_statistic_selection(c));
    ref.meta.emplace_back("case-duration", std::to_string(c.duration_s) + " s");
    if (!c.opnet_sim_attrs.empty()) {
        std::string attrs;
        for (const auto& [name, value] : c.opnet_sim_attrs) {
            if (!attrs.empty()) attrs += ", ";
            attrs += name + " = " + value;
        }
        // Part of the provenance: a scenario whose behaviour depends on a simulation attribute is
        // not reproducible from the model files alone.
        ref.meta.emplace_back("simulation-attributes", attrs);
    }
}

Result<fs::path> capture_reference(const ValidationCase& c, const fs::path& reference_root, const VmOptions& opt) {
    if (auto r = c.validate(); !r) return std::unexpected(r.error());
    if (c.opnet_scenario.empty())
        return fail(Errc::InvalidArgument, "case '" + c.id +
                                               "' has no reference scenario name yet (see its opnet_note); build the "
                                               "scenario in the reference simulator first");
    std::vector<StatMapping> mappings;
    for (const auto& t : c.stats) {
        // A derived number is built by our runner out of several statistics and has no single
        // counterpart to export; it keeps its analytic reference.
        if (t.derived) continue;
        // The reference simulator does not register this one at all, so there is nothing to
        // capture; the case says why and keeps its analytic reference. See
        // StatTarget::opnet_unreachable.
        if (t.opnet_unreachable) continue;
        if (t.opnet_pattern.empty())
            return fail(Errc::InvalidArgument,
                        "case '" + c.id + "': statistic '" + t.key.to_string() + "' has no reference-side pattern");
        mappings.push_back(StatMapping{t.opnet_pattern, t.key});
    }
    if (mappings.empty())
        return fail(Errc::InvalidArgument,
                    "case '" + c.id + "': every statistic is harness-derived, there is nothing to capture");
    if (c.opnet_probe.empty() && !c.opnet_record_gstats)
        return fail(Errc::InvalidArgument,
                    "case '" + c.id + "': the reference scenario names no probe file (opnet_probe) and does not ask "
                    "for every global statistic (opnet_record_gstats). Its batch runner records vectors only for the "
                    "probes of a probe file or for all global statistics, so the run would produce an empty result "
                    "container - see sim/docs/validation.md section 5");
    FetchRequest req;
    req.scenario = c.opnet_scenario;
    req.seeds = c.seeds;
    req.duration_s = c.duration_s;
    req.warmup_s = c.warmup_s;
    req.probe_file = c.opnet_probe;
    req.record_gstats = c.opnet_record_gstats;
    req.sim_attrs = c.opnet_sim_attrs;
    req.mode = ExportMode::VectorData;
    req.staging_dir = reference_root / c.id / "staging";
    for (const auto& m : mappings) req.patterns.push_back(m.opnet_pattern);
    auto files = fetch_opnet_exports(req, opt);
    if (!files) return std::unexpected(files.error());

    std::vector<ExportDocument> docs;
    for (const auto& f : *files) {
        auto d = load_export(f);
        if (!d) return std::unexpected(d.error());
        // The staging file this very function just wrote says what `-duration` the run was given;
        // checking it here catches a drift between the runner's command line and the case.
        if (auto r = check_export_run_duration(d->header, c.duration_s); !r)
            return fail(r.error().code, f.string() + ": " + r.error().message);
        docs.push_back(std::move(*d));
    }
    auto ref = build_reference(c.id, docs, mappings, c.window());
    if (!ref) return std::unexpected(ref.error());
    ref->meta.emplace_back("captured-by", "netlab-validate capture-reference");
    add_case_provenance(*ref, c);
    const fs::path file = reference_file(reference_root, c.id, ReferenceKind::Opnet);
    if (auto r = save_reference(*ref, file); !r) return std::unexpected(r.error());
    return file;
}

}  // namespace netlab::validate
