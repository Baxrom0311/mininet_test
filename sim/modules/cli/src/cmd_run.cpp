// `netlab run`: one model, one (or, with --seeds, several) simulation runs.
#include <array>
#include <ostream>
#include <string>
#include <vector>

#include "netlab/cli/commands.hpp"
#include "netlab/cli/format.hpp"
#include "netlab/cli/json.hpp"
#include "netlab/cli/run.hpp"
#include "sweep.hpp"

namespace netlab::cli {

namespace {

constexpr std::array<OptionSpec, 15> kRunOptions{{
    {"scenario", ArgType::Value, "NAME", "scenario to run (default: the model's first scenario)"},
    {"seed", ArgType::Value, "N", "random seed (default: the scenario's seed)"},
    {"seeds", ArgType::Value, "A,B,C", "run once per seed into <out>/seed-<N> (implies a sweep)"},
    {"duration", ArgType::Value, "T", "simulated duration, e.g. 30, 250ms, 1h (default: the scenario's)"},
    {"partitions", ArgType::Value, "N", "requested partition count (default 1)"},
    {"threads", ArgType::Value, "N", "worker threads; never changes results (default 1)"},
    {"out", ArgType::Value, "DIR", "results run directory (omit to run without writing results)"},
    {"stats", ArgType::Value, "SEL", "collect sample series for OWNER:NAME (repeatable, comma separated)"},
    {"trace", ArgType::Flag, "", "record the event trace into <out>/trace.txt"},
    {"progress", ArgType::Flag, "", "print simulation-time progress to stderr"},
    {"allow-missing-processes", ArgType::Flag, "", "run modules without a registered process model as inert"},
    {"force", ArgType::Flag, "", "replace a non-empty output directory"},
    {"wall-time", ArgType::Flag, "", "also print wall-clock timings (the only non-deterministic output)"},
    {"format", ArgType::Value, "F", "summary format: text (default), csv or json"},
    {"help", ArgType::Flag, "", "show this help"},
}};

std::string run_help() {
    std::string out =
        "usage: netlab run <model.nlm|model.json> [options]\n"
        "\n"
        "Loads a model, instantiates the network, runs the simulation and writes a results run\n"
        "directory. Two runs of the same model with the same seed, duration and statistic\n"
        "selection produce byte-identical run directories for any --partitions and --threads.\n"
        "\n"
        "options:\n";
    out += format_options(kRunOptions);
    out +=
        "\n"
        "exit codes: 0 ok, 2 usage, 3 bad model, 4 run error, 5 results error.\n";
    return out;
}

void print_summary(const RunOutcome& o, const RunOptions& opt, bool wall, OutputFormat format, Streams& io) {
    if (format == OutputFormat::Json) {
        JsonWriter j;
        j.begin_object();
        j.member("model", opt.model_path);
        j.member("scenario", o.scenario);
        j.member("seed", o.seed);
        j.member("duration_ps", o.duration.ps());
        j.member("duration_s", o.duration.seconds());
        j.member("partitions", static_cast<std::uint64_t>(o.partitions));
        j.member("threads", static_cast<std::uint64_t>(o.threads));
        j.member("threads_requested", static_cast<std::uint64_t>(o.threads_requested));
        j.member("nodes", static_cast<std::uint64_t>(o.nodes));
        j.member("links", static_cast<std::uint64_t>(o.links));
        j.member("statistics", static_cast<std::uint64_t>(o.statistics));
        j.member("events", o.events);
        j.member("windows", o.windows);
        j.member("config_hash", fmt_u64(o.config_hash));
        j.member("results", o.dir.empty() ? std::string() : o.dir.string());
        if (wall) j.member("wall_us", o.wall_us);
        j.end_object();
        io.out << j.str();
        return;
    }
    const std::vector<std::pair<std::string, std::string>> rows{
        {"model", opt.model_path},
        {"scenario", o.scenario},
        {"seed", fmt_u64(o.seed)},
        {"duration", fmt_seconds(o.duration) + "s"},
        {"partitions", fmt_u64(o.partitions)},
        {"threads", fmt_u64(o.threads)},
        {"threads_requested", fmt_u64(o.threads_requested)},
        {"nodes", fmt_u64(o.nodes)},
        {"links", fmt_u64(o.links)},
        {"statistics", fmt_u64(o.statistics)},
        {"events", fmt_u64(o.events)},
        {"windows", fmt_u64(o.windows)},
        {"config_hash", fmt_u64(o.config_hash)},
        {"results", o.dir.empty() ? std::string("(none)") : o.dir.string()},
    };
    if (format == OutputFormat::Csv) {
        io.out << "key,value\n";
        for (const auto& [k, v] : rows) io.out << csv_field(k) << ',' << csv_field(v) << '\n';
        if (wall) io.out << "wall_us," << fmt_u64(o.wall_us) << '\n';
        return;
    }
    for (const auto& [k, v] : rows) io.out << k << ": " << v << '\n';
    if (wall) io.out << "wall_us: " << fmt_u64(o.wall_us) << '\n';
}

}  // namespace

// Shared by run and batch: fills the parts of RunOptions both understand.
Result<void> fill_run_options(const ParsedArgs& args, RunOptions& opt) {
    if (auto v = args.value("scenario")) opt.scenario = *v;
    if (auto v = args.value("seed")) {
        auto n = parse_u64(*v);
        if (!n) return fail(ExitCode::Usage, "--seed: " + n.error().message);
        opt.seed = *n;
    }
    if (auto v = args.value("duration")) {
        auto d = parse_duration(*v);
        if (!d) return fail(ExitCode::Usage, "--duration: " + d.error().message);
        opt.duration = *d;
    }
    if (auto v = args.value("partitions")) {
        auto n = parse_u32(*v);
        if (!n) return fail(ExitCode::Usage, "--partitions: " + n.error().message);
        if (*n == 0 || *n > 4096) return fail(ExitCode::Usage, "--partitions must be between 1 and 4096");
        opt.partitions = *n;
    }
    if (auto v = args.value("threads")) {
        auto n = parse_u32(*v);
        if (!n) return fail(ExitCode::Usage, "--threads: " + n.error().message);
        if (*n == 0 || *n > 1024) return fail(ExitCode::Usage, "--threads must be between 1 and 1024");
        opt.threads = *n;
    }
    for (const auto& sel : args.values("stats")) {
        std::size_t pos = 0;
        while (pos <= sel.size()) {
            const auto comma = sel.find(',', pos);
            const auto item = sel.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
            // An empty item (--stats '', a stray comma, an unset shell variable) used to be
            // dropped without a word, although a selection that matches nothing is deliberately
            // warned about. Nothing is silently ignored, so this is a usage error - as it already
            // is in a seed list.
            if (item.empty())
                return fail(ExitCode::Usage, "--stats: empty selection in '" + sel + "' (use '*:*' for everything)");
            opt.stats.push_back(StatPattern::parse(item));
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
    }
    opt.trace = args.has("trace");
    opt.progress = args.has("progress");
    opt.allow_missing_processes = args.has("allow-missing-processes");
    opt.force = args.has("force");
    return {};
}

ExitCode cmd_run(std::span<const std::string_view> argv, const Registry& reg, Streams& io) {
    auto args = parse_args(argv, kRunOptions);
    if (!args) {
        io.err << "netlab run: " << args.error().message << "\nTry 'netlab run --help'.\n";
        return ExitCode::Usage;
    }
    if (args->has("help")) {
        io.out << run_help();
        return ExitCode::Ok;
    }
    if (args->positionals().size() != 1) {
        io.err << "netlab run: expected exactly one model file, got " << args->positionals().size()
               << "\nTry 'netlab run --help'.\n";
        return ExitCode::Usage;
    }

    OutputFormat format = OutputFormat::Text;
    if (auto v = args->value("format"); v && !parse_output_format(*v, format)) {
        io.err << "netlab run: --format must be text, csv or json\n";
        return ExitCode::Usage;
    }

    RunOptions opt;
    opt.model_path = args->positionals().front();
    if (auto r = fill_run_options(*args, opt); !r) {
        io.err << "netlab run: " << r.error().message << '\n';
        return r.error().code;
    }
    if (auto v = args->value("out")) opt.out_dir = *v;
    // --seeds turns this into a sweep, which sets the seed per run, so a --seed given as well
    // would be discarded - silently, where `netlab batch` refuses the same combination. Checked
    // before the model is read, like every other usage error.
    if (args->value("seeds").has_value() && args->value("seed").has_value()) {
        io.err << "netlab run: --seed cannot be combined with --seeds; the sweep sets the seed per run\n";
        return ExitCode::Usage;
    }

    auto m = load_model_path(opt.model_path);
    if (!m) {
        io.err << "netlab run: " << m.error().message << '\n';
        return m.error().code;
    }

    if (auto seeds_text = args->value("seeds")) {
        auto seeds = parse_seed_list(*seeds_text);
        if (!seeds) {
            io.err << "netlab run: --seeds: " << seeds.error().message << '\n';
            return ExitCode::Usage;
        }
        if (opt.out_dir.empty()) {
            io.err << "netlab run: --seeds needs --out DIR (one subdirectory per seed)\n";
            return ExitCode::Usage;
        }
        SweepOptions sw;
        sw.base = opt;
        sw.seeds = *seeds;
        sw.wall_time = args->has("wall-time");
        sw.format = format;
        return run_sweep(*m, sw, reg, io);
    }

    auto out = execute_run(*m, opt, reg, io);
    if (!out) {
        io.err << "netlab run: " << out.error().message << '\n';
        return out.error().code;
    }
    print_summary(*out, opt, args->has("wall-time"), format, io);
    return ExitCode::Ok;
}

}  // namespace netlab::cli
