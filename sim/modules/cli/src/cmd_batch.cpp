// `netlab batch`: a seed sweep, sequentially or in parallel child processes.
//
// The layout of the sweep directory is fixed by the seed list alone: <out>/seed-<N> per seed
// plus <out>/sweep.json. Neither the directory contents nor the printed table nor sweep.json
// depend on --jobs or on the order in which runs finish, so a parallel sweep and a sequential
// sweep of the same seeds produce byte-identical output.
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <ostream>
#include <string>
#include <system_error>
#include <vector>

#include "child_wait.hpp"
#include "netlab/cli/commands.hpp"
#include "netlab/cli/json.hpp"
#include "netlab/results/reader.hpp"
#include "sweep.hpp"

namespace netlab::cli {
namespace {

constexpr std::array<OptionSpec, 18> kBatchOptions{{
    {"seeds", ArgType::Value, "A,B,C", "explicit seed list (in this order)"},
    {"seed", ArgType::Value, "N", "not a batch option: use --seeds or --seed-count"},
    {"seed-count", ArgType::Value, "N", "use N consecutive seeds starting at --seed-base"},
    {"seed-base", ArgType::Value, "B", "first seed for --seed-count (default 1)"},
    {"jobs", ArgType::Value, "N", "run N seeds at a time in child processes (default 1)"},
    {"out", ArgType::Value, "DIR", "sweep directory; one subdirectory per seed (required)"},
    {"scenario", ArgType::Value, "NAME", "scenario to run (default: the model's first scenario)"},
    {"duration", ArgType::Value, "T", "simulated duration, e.g. 30, 250ms, 1h"},
    {"partitions", ArgType::Value, "N", "requested partition count (default 1)"},
    {"threads", ArgType::Value, "N", "worker threads per run; never changes results (default 1)"},
    {"stats", ArgType::Value, "SEL", "collect sample series for OWNER:NAME (repeatable, comma separated)"},
    {"trace", ArgType::Flag, "", "record the event trace of every run"},
    {"progress", ArgType::Flag, "", "print simulation-time progress to stderr (tagged with the seed)"},
    {"allow-missing-processes", ArgType::Flag, "", "run modules without a registered process model as inert"},
    {"force", ArgType::Flag, "", "replace a non-empty sweep directory"},
    {"wall-time", ArgType::Flag, "", "also print wall-clock timings (the only non-deterministic output)"},
    {"format", ArgType::Value, "F", "table format: text (default), csv or json"},
    {"help", ArgType::Flag, "", "show this help"},
}};

std::string batch_help() {
    std::string out =
        "usage: netlab batch <model.nlm|model.json> --out DIR (--seeds A,B,C | --seed-count N) [options]\n"
        "\n"
        "Runs one simulation per seed into <out>/seed-<N> and writes the index <out>/sweep.json.\n"
        "The directory layout, the printed table and sweep.json are identical for any --jobs.\n"
        "Aggregate the sweep with: netlab stats --aggregate <out>/seed-*\n"
        "\n"
        "options:\n";
    out += format_options(kBatchOptions);
    out +=
        "\n"
        "exit codes: 0 all runs succeeded, 2 usage, 3 bad model, 4 a run failed, 5 results error.\n";
    return out;
}

// A child process exits with one of the documented codes; anything else (a signal turned into
// an exit code by a wrapper, a code from outside the table) is reported as a plain failure
// instead of being cast into an enumerator that does not exist.
ExitCode child_exit_code(int code) {
    switch (code) {
        case 1: return ExitCode::Failed;
        case 2: return ExitCode::Usage;
        case 3: return ExitCode::BadModel;
        case 4: return ExitCode::RunError;
        case 5: return ExitCode::ResultsError;
        default: return code == 0 ? ExitCode::Ok : ExitCode::Failed;
    }
}

// How a child hands its error message back to the parent. The parent only has the child's exit
// status, but sweep.json records the message, and it must be the same document for any --jobs -
// so the child writes the message next to its run directory and the parent reads and deletes it.
// It never lands inside a run directory, so byte-identity of the runs is untouched.
std::filesystem::path child_error_path(const std::filesystem::path& sweep_dir, std::uint64_t seed) {
    return sweep_dir / (seed_dir_name(seed) + ".error");
}

void write_child_error(const std::filesystem::path& p, const std::string& message) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << message;
    f.flush();
}

// Reads and removes the child's report. Empty when the child never got that far.
std::string take_child_error(const std::filesystem::path& p) {
    std::string text;
    {
        std::ifstream f(p, std::ios::binary);
        if (f) text.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    std::error_code ec;
    std::filesystem::remove(p, ec);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    return text;
}

RunOptions options_for(const SweepOptions& sw, std::uint64_t seed, std::size_t index) {
    RunOptions opt = sw.base;
    opt.seed = seed;
    opt.run_id = static_cast<std::uint64_t>(index);
    opt.out_dir = sw.base.out_dir / seed_dir_name(seed);
    opt.force = true;  // the sweep directory was prepared as a whole
    if (opt.progress) opt.progress_tag = "seed=" + fmt_u64(seed);
    return opt;
}

// Reads back what the child process recorded, so the parent's table has the same columns in
// sequential and in parallel mode.
void fill_from_meta(SeedResult& r, const std::filesystem::path& dir) {
    auto meta = results::read_meta(dir / "meta.bin");
    if (!meta) {
        r.ok = false;
        r.code = ExitCode::ResultsError;
        r.message = "results meta.bin unreadable: " + meta.error().message;
        return;
    }
    r.run_id = meta->run_id;
    r.config_hash = meta->config_hash;
}

std::string sweep_index(const SweepOptions& sw, const model::Model& m, std::span<const SeedResult> runs) {
    JsonWriter j;
    j.begin_object();
    j.member("tool", "netlab");
    j.member("sweep_version", std::uint64_t{1});
    j.member("model", sw.base.model_path);
    j.member("model_name", m.name);
    j.member("scenario", sw.base.scenario);
    // Only when it was given on the command line: otherwise it comes from the scenario of each
    // run, and every run's own manifest.json records the value that was used.
    j.key("duration_ps");
    if (sw.base.duration) {
        j.value(sw.base.duration->ps());
    } else {
        j.null();
    }
    j.member("partitions", static_cast<std::uint64_t>(sw.base.partitions));
    j.member("threads", static_cast<std::uint64_t>(sw.base.threads));
    j.begin_array("runs");
    for (const auto& r : runs) {
        j.begin_object();
        j.member("run_id", r.run_id);
        j.member("seed", r.seed);
        j.member("dir", r.dir);
        j.member("config_hash", fmt_u64(r.config_hash));
        j.member("status", r.ok ? "ok" : "failed");
        if (!r.ok) j.member("error", r.message);
        j.end_object();
    }
    j.end_array();
    j.end_object();
    return j.str();
}

void print_table(const SweepOptions& sw, std::span<const SeedResult> runs, Streams& io) {
    const std::vector<std::string> header{"seed", "run_id", "config_hash", "status", "dir"};
    std::vector<std::vector<std::string>> rows;
    rows.reserve(runs.size());
    for (const auto& r : runs)
        rows.push_back({fmt_u64(r.seed), fmt_u64(r.run_id), fmt_u64(r.config_hash), r.ok ? "ok" : "failed", r.dir});
    switch (sw.format) {
        case OutputFormat::Json: {
            JsonWriter j;
            j.begin_array();
            for (const auto& r : runs) {
                j.begin_object();
                j.member("seed", r.seed);
                j.member("run_id", r.run_id);
                j.member("config_hash", fmt_u64(r.config_hash));
                j.member("status", r.ok ? "ok" : "failed");
                j.member("dir", r.dir);
                if (!r.ok) j.member("error", r.message);
                j.end_object();
            }
            j.end_array();
            io.out << j.str();
            break;
        }
        case OutputFormat::Csv:
            io.out << csv_row(header);
            for (const auto& row : rows) io.out << csv_row(row);
            break;
        case OutputFormat::Text:
            io.out << text_table(header, rows);
            break;
    }
}

}  // namespace

std::string seed_dir_name(std::uint64_t seed) { return "seed-" + fmt_u64(seed); }

ExitCode sweep_exit_code(std::span<const SeedResult> runs) {
    for (const auto& r : runs)
        if (!r.ok) return r.code == ExitCode::Ok ? ExitCode::Failed : r.code;
    return ExitCode::Ok;
}

pid_t wait_any_child(int& status) {
    pid_t pid = 0;
    do {
        pid = ::waitpid(-1, &status, 0);
    } while (pid < 0 && errno == EINTR);
    return pid;
}

ExitCode run_sweep(const model::Model& m, const SweepOptions& opt, const Registry& reg, Streams& io) {
    if (opt.base.out_dir.empty()) {
        io.err << "netlab: a sweep needs --out DIR\n";
        return ExitCode::Usage;
    }
    if (auto r = prepare_results_dir(opt.base.out_dir, opt.base.force, opt.base.model_path, DirKind::Sweep); !r) {
        io.err << "netlab: " << r.error().message << '\n';
        return r.error().code;
    }

    std::vector<SeedResult> runs(opt.seeds.size());
    for (std::size_t i = 0; i < opt.seeds.size(); ++i) {
        runs[i].seed = opt.seeds[i];
        runs[i].run_id = i;
        runs[i].dir = seed_dir_name(opt.seeds[i]);
    }

    if (opt.jobs <= 1) {
        for (std::size_t i = 0; i < opt.seeds.size(); ++i) {
            const RunOptions ro = options_for(opt, opt.seeds[i], i);
            auto out = execute_run(m, ro, reg, io);
            if (!out) {
                runs[i].ok = false;
                runs[i].code = out.error().code;
                runs[i].message = out.error().message;
                io.err << "netlab: seed " << fmt_u64(opt.seeds[i]) << ": " << out.error().message << '\n';
                continue;
            }
            runs[i].ok = true;
            runs[i].run_id = ro.run_id;
            runs[i].config_hash = out->config_hash;
            if (opt.wall_time)
                io.err << "netlab: seed " << fmt_u64(opt.seeds[i]) << " wall_us=" << fmt_u64(out->wall_us) << '\n';
        }
    } else {
        // Parallel: one child process per seed, at most `jobs` at a time. Each child writes its
        // own run directory, so the processes never share state; the parent reads meta.bin back.
        std::map<pid_t, std::size_t> live;
        std::size_t next = 0;
        auto reap_one = [&]() {
            int status = 0;
            const pid_t pid = wait_any_child(status);
            if (pid <= 0 || live.find(pid) == live.end()) {
                // waitpid failed for a reason that is not EINTR, or reaped something that is not
                // one of ours. The parent must not return while a child may still be writing into
                // the sweep directory, so every remaining child is asked to stop and waited for
                // before its run is recorded as failed.
                const std::string why = pid <= 0 ? std::string("lost the child process: ") + std::strerror(errno)
                                                 : "an unexpected child process was reaped";
                for (const auto& [lost_pid, idx] : live) {
                    (void)idx;
                    ::kill(lost_pid, SIGTERM);
                }
                for (const auto& [lost_pid, idx] : live) {
                    int st = 0;
                    pid_t w = 0;
                    do {
                        w = ::waitpid(lost_pid, &st, 0);
                    } while (w < 0 && errno == EINTR);
                    runs[idx].ok = false;
                    runs[idx].code = ExitCode::Failed;
                    runs[idx].message = why;
                }
                live.clear();
                return;
            }
            const auto it = live.find(pid);
            const std::size_t idx = it->second;
            live.erase(it);
            const bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            runs[idx].ok = ok;
            const auto err_path = child_error_path(opt.base.out_dir, runs[idx].seed);
            if (!ok) {
                // The child reported why it failed through the file system: the parent only has
                // the exit status, and sweep.json must say the same thing for any --jobs.
                const std::string reported = take_child_error(err_path);
                runs[idx].message =
                    !reported.empty() ? reported
                    : WIFEXITED(status)
                        ? "child exited with code " + fmt_u64(static_cast<unsigned>(WEXITSTATUS(status)))
                        : "child terminated abnormally";
                runs[idx].code = WIFEXITED(status) ? child_exit_code(WEXITSTATUS(status)) : ExitCode::Failed;
            } else {
                std::error_code rm_ec;
                std::filesystem::remove(err_path, rm_ec);
                fill_from_meta(runs[idx], opt.base.out_dir / runs[idx].dir);
            }
        };
        while (next < opt.seeds.size() || !live.empty()) {
            while (next < opt.seeds.size() && live.size() < opt.jobs) {
                const RunOptions ro = options_for(opt, opt.seeds[next], next);
                io.out.flush();
                io.err.flush();
                const pid_t pid = ::fork();
                if (pid < 0) {
                    runs[next].ok = false;
                    runs[next].code = ExitCode::Failed;
                    runs[next].message = std::string("fork failed: ") + std::strerror(errno);
                    ++next;
                    continue;
                }
                if (pid == 0) {
                    auto out = execute_run(m, ro, reg, io);
                    int code = 0;
                    if (!out) {
                        io.err << "netlab: seed " << fmt_u64(ro.seed.value_or(0)) << ": " << out.error().message
                               << '\n';
                        write_child_error(child_error_path(opt.base.out_dir, ro.seed.value_or(0)),
                                          out.error().message);
                        code = to_int(out.error().code);
                    } else if (opt.wall_time) {
                        io.err << "netlab: seed " << fmt_u64(ro.seed.value_or(0)) << " wall_us="
                               << fmt_u64(out->wall_us) << '\n';
                    }
                    io.err.flush();
                    io.out.flush();
                    ::_exit(code);
                }
                live.emplace(pid, next);
                ++next;
            }
            if (!live.empty()) reap_one();
        }
        // No .error file may survive the sweep: the sweep directory holds results, not scratch.
        for (const auto& r : runs) {
            std::error_code rm_ec;
            std::filesystem::remove(child_error_path(opt.base.out_dir, r.seed), rm_ec);
        }
    }

    ExitCode worst = sweep_exit_code(runs);

    const std::string index = sweep_index(opt, m, runs);
    const auto index_path = opt.base.out_dir / "sweep.json";
    {
        std::ofstream f(index_path, std::ios::binary | std::ios::trunc);
        f << index;
        f.flush();
        if (!f) {
            io.err << "netlab: " << index_path.string() << ": write error\n";
            if (worst == ExitCode::Ok) worst = ExitCode::ResultsError;
        }
    }
    print_table(opt, runs, io);
    return worst;
}

ExitCode cmd_batch(std::span<const std::string_view> argv, const Registry& reg, Streams& io) {
    auto args = parse_args(argv, kBatchOptions);
    if (!args) {
        io.err << "netlab batch: " << args.error().message << "\nTry 'netlab batch --help'.\n";
        return ExitCode::Usage;
    }
    if (args->has("help")) {
        io.out << batch_help();
        return ExitCode::Ok;
    }
    if (args->positionals().size() != 1) {
        io.err << "netlab batch: expected exactly one model file, got " << args->positionals().size()
               << "\nTry 'netlab batch --help'.\n";
        return ExitCode::Usage;
    }

    if (args->value("seed").has_value()) {
        io.err << "netlab batch: --seed is not a batch option; use --seeds or --seed-count\n";
        return ExitCode::Usage;
    }

    SweepOptions sw;
    sw.base.model_path = args->positionals().front();
    if (auto r = fill_run_options(*args, sw.base); !r) {
        io.err << "netlab batch: " << r.error().message << '\n';
        return r.error().code;
    }
    if (auto v = args->value("out")) {
        sw.base.out_dir = *v;
    } else {
        io.err << "netlab batch: --out DIR is required\n";
        return ExitCode::Usage;
    }
    if (auto v = args->value("format"); v && !parse_output_format(*v, sw.format)) {
        io.err << "netlab batch: --format must be text, csv or json\n";
        return ExitCode::Usage;
    }
    sw.wall_time = args->has("wall-time");
    if (auto v = args->value("jobs")) {
        auto n = parse_u32(*v);
        if (!n) {
            io.err << "netlab batch: --jobs: " << n.error().message << '\n';
            return ExitCode::Usage;
        }
        if (*n == 0 || *n > 256) {
            io.err << "netlab batch: --jobs must be between 1 and 256\n";
            return ExitCode::Usage;
        }
        sw.jobs = *n;
    }

    const bool has_list = args->value("seeds").has_value();
    const bool has_count = args->value("seed-count").has_value();
    if (has_list == has_count) {
        io.err << "netlab batch: give exactly one of --seeds and --seed-count\n";
        return ExitCode::Usage;
    }
    if (has_list) {
        auto seeds = parse_seed_list(*args->value("seeds"));
        if (!seeds) {
            io.err << "netlab batch: --seeds: " << seeds.error().message << '\n';
            return ExitCode::Usage;
        }
        sw.seeds = *seeds;
    } else {
        auto count = parse_u32(*args->value("seed-count"));
        if (!count) {
            io.err << "netlab batch: --seed-count: " << count.error().message << '\n';
            return ExitCode::Usage;
        }
        if (*count == 0 || *count > kMaxSweepSeeds) {
            io.err << "netlab batch: --seed-count must be between 1 and " << kMaxSweepSeeds << '\n';
            return ExitCode::Usage;
        }
        std::uint64_t base = 1;
        if (auto v = args->value("seed-base")) {
            auto b = parse_u64(*v);
            if (!b) {
                io.err << "netlab batch: --seed-base: " << b.error().message << '\n';
                return ExitCode::Usage;
            }
            base = *b;
        }
        if (base > 0xFFFFFFFFFFFFFFFFull - *count) {
            io.err << "netlab batch: --seed-base + --seed-count overflows\n";
            return ExitCode::Usage;
        }
        sw.seeds.reserve(*count);
        for (std::uint32_t i = 0; i < *count; ++i) sw.seeds.push_back(base + i);
    }
    auto m = load_model_path(sw.base.model_path);
    if (!m) {
        io.err << "netlab batch: " << m.error().message << '\n';
        return m.error().code;
    }
    return run_sweep(*m, sw, reg, io);
}

}  // namespace netlab::cli
