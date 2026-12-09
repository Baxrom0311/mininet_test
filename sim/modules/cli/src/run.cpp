// execute_run(): the one place where a model becomes a running simulation and a results run
// directory. `netlab run` and `netlab batch` differ only in how often they call it.
#include "netlab/cli/run.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <ostream>
#include <system_error>

#include "netlab/cli/format.hpp"
#include "netlab/cli/json.hpp"
#include "netlab/kernel/simulation.hpp"
#include "netlab/netmodel/instantiate.hpp"
#include "netlab/netmodel/partition.hpp"

namespace netlab::cli {
namespace {

const model::Scenario* pick_scenario(const model::Model& m, const std::string& name) {
    if (name.empty()) return m.scenarios.empty() ? nullptr : &m.scenarios.front();
    for (const auto& s : m.scenarios)
        if (s.name == name) return &s;
    return nullptr;
}

std::string scenario_names(const model::Model& m) {
    std::string out;
    for (const auto& s : m.scenarios) {
        if (!out.empty()) out += ", ";
        out += s.name;
    }
    return out.empty() ? std::string("(none)") : out;
}

ExitCode map_netmodel(netmodel::Errc c) {
    switch (c) {
        case netmodel::Errc::Model: return ExitCode::BadModel;
        case netmodel::Errc::UnknownName: return ExitCode::BadModel;
        case netmodel::Errc::Results: return ExitCode::ResultsError;
        case netmodel::Errc::InvalidArgument:
        case netmodel::Errc::Duplicate:
        case netmodel::Errc::Topology:
        case netmodel::Errc::Kernel: return ExitCode::RunError;
    }
    return ExitCode::Failed;
}

// Creates `dir` as an empty directory. A non-empty directory is refused unless `force`, in
// which case it is removed first: a run directory must be a complete, self-consistent set of
// files, so that two runs of the same configuration produce byte-identical directories by
// construction rather than by ignoring leftovers.
Result<void> prepare_out_dir(const std::filesystem::path& dir, bool force) {
    std::error_code ec;
    if (std::filesystem::exists(dir, ec)) {
        if (!std::filesystem::is_directory(dir, ec))
            return fail(ExitCode::ResultsError, dir.string() + ": exists and is not a directory");
        const bool empty = std::filesystem::is_empty(dir, ec);
        if (ec) return fail(ExitCode::ResultsError, dir.string() + ": " + ec.message());
        if (!empty) {
            if (!force)
                return fail(ExitCode::ResultsError,
                            dir.string() + ": output directory is not empty (use --force to replace it)");
            std::filesystem::remove_all(dir, ec);
            if (ec) return fail(ExitCode::ResultsError, dir.string() + ": " + ec.message());
        }
    }
    std::filesystem::create_directories(dir, ec);
    if (ec) return fail(ExitCode::ResultsError, dir.string() + ": " + ec.message());
    return {};
}

Result<void> write_text_file(const std::filesystem::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return fail(ExitCode::ResultsError, p.string() + ": cannot open for writing");
    f << text;
    f.flush();
    if (!f) return fail(ExitCode::ResultsError, p.string() + ": write error");
    return {};
}

std::string trace_text(const netmodel::Network& net) {
    std::string out = "# time_ps\tnode\tseq\tevent\tpacket\n";
    for (const auto& r : net.merged_trace()) {
        out += fmt_i64(r.time.ps());
        out += '\t';
        out += r.node == netmodel::kNone ? std::string("-") : net.node_name(r.node);
        out += '\t';
        out += fmt_u64(r.seq);
        out += '\t';
        out += r.what;
        out += '\t';
        out += fmt_u64(r.packet);
        out += '\n';
    }
    return out;
}

}  // namespace

std::string run_manifest(const RunOptions& opt, const RunOutcome& out, const model::Model& m) {
    JsonWriter j;
    j.begin_object();
    j.member("tool", "netlab");
    j.member("manifest_version", std::uint64_t{1});
    j.begin_object("model");
    j.member("path", opt.model_path);
    j.member("name", m.name);
    j.member("format_major", static_cast<std::uint64_t>(m.format_major));
    j.member("format_minor", static_cast<std::uint64_t>(m.format_minor));
    j.member("nodes", static_cast<std::uint64_t>(m.nodes.size()));
    j.member("links", static_cast<std::uint64_t>(m.links.size()));
    j.end_object();
    j.begin_object("run");
    j.member("run_id", opt.run_id);
    j.member("scenario", out.scenario);
    j.member("seed", out.seed);
    j.member("duration_ps", out.duration.ps());
    j.member("duration_s", out.duration.seconds());
    j.member("partitions", static_cast<std::uint64_t>(out.partitions));
    j.member("threads", static_cast<std::uint64_t>(out.threads));
    j.member("config_hash", fmt_u64(out.config_hash));
    j.member("events", out.events);
    // Deliberately NOT recorded: the number of parallel windows. It is a diagnostic of how the
    // run was cut into windows (--progress steps the kernel, which cuts more windows) and never
    // a property of the results, so keeping it out of the manifest is what makes the run
    // directory byte-identical for the same configuration whatever the driver did around it.
    j.member("instantiated_nodes", static_cast<std::uint64_t>(out.nodes));
    j.member("instantiated_links", static_cast<std::uint64_t>(out.links));
    j.member("statistics", static_cast<std::uint64_t>(out.statistics));
    j.member("trace", opt.trace);
    j.member("allow_missing_processes", opt.allow_missing_processes);
    j.begin_array("statistic_selections");
    for (const auto& s : opt.stats) j.value(s.to_string());
    j.end_array();
    j.end_object();
    j.end_object();
    return j.str();
}

Result<RunOutcome> execute_run(const model::Model& m, const RunOptions& opt, const Registry& reg, Streams& io) {
    const model::Scenario* sc = pick_scenario(m, opt.scenario);
    if (!opt.scenario.empty() && sc == nullptr)
        return fail(ExitCode::Usage,
                    "no scenario '" + opt.scenario + "' in the model (scenarios: " + scenario_names(m) + ")");
    if (opt.partitions == 0) return fail(ExitCode::Usage, "--partitions must be at least 1");
    if (opt.threads == 0) return fail(ExitCode::Usage, "--threads must be at least 1");

    RunOutcome out;
    out.scenario = sc ? sc->name : std::string();
    out.seed = opt.seed.value_or(sc ? sc->seed : 0ull);
    out.duration = opt.duration.value_or(sc ? sc->duration : SimTime{});
    if (out.duration.ps() <= 0)
        return fail(ExitCode::Usage,
                    "no simulation duration: give --duration or a scenario with a duration (scenarios: " +
                        scenario_names(m) + ")");

    auto hash = config_hash(m, opt, out.scenario, out.seed, out.duration);
    if (!hash) return std::unexpected(hash.error());
    out.config_hash = *hash;

    // Before the run, not after it: a long simulation must not be thrown away because the output
    // directory turns out to be unusable once it is finished.
    if (!opt.out_dir.empty())
        if (auto r = prepare_out_dir(opt.out_dir, opt.force); !r) return std::unexpected(r.error());

    const netmodel::ProcessRegistry processes = reg.netmodel_registry(opt.allow_missing_processes);
    netmodel::InstantiateOptions iopt;
    iopt.scenario = opt.scenario;
    iopt.allow_missing_processes = opt.allow_missing_processes;
    iopt.seed = out.seed;
    auto inst = netmodel::instantiate(m, processes, iopt);
    if (!inst) return fail(map_netmodel(inst.error().code), "instantiate: " + inst.error().message);
    netmodel::Network& net = *inst->network;

    if (opt.trace) net.enable_trace(true);

    const auto assignment = netmodel::partition_network(net, opt.partitions);
    std::uint32_t used = 1;
    for (const auto p : assignment) used = std::max(used, static_cast<std::uint32_t>(p) + 1u);

    kernel::Config kcfg;
    kcfg.partitions = used;
    kcfg.threads = opt.threads;
    kernel::Simulation sim(kcfg);
    if (auto r = net.attach(sim, assignment); !r)
        return fail(map_netmodel(r.error().code), "attach: " + r.error().message);

    // --stats is applied here, after attach() has registered every statistic, because the CLI
    // matches the selections itself: the same glob syntax as `netlab stats --filter`, rather
    // than netmodel's exact/`*`/owner-prefix rule, so one spelling works everywhere. A selection
    // that matches nothing is almost always a typo, so it is reported instead of silently
    // collecting no series.
    for (const auto& sel : opt.stats) {
        std::size_t matched = 0;
        for (const auto& st : net.stats().all())
            if (stat_matches(sel, st->owner(), st->name())) {
                st->enable_vector(true);
                ++matched;
            }
        if (matched == 0) io.err << "netlab: warning: --stats '" << sel.to_string() << "' matches no statistic\n";
    }

    SimTime interval{};
    if (opt.progress) interval = SimTime::from_ps(std::max<std::int64_t>(1, out.duration.ps() / 100));
    const double total_s = out.duration.seconds();
    auto report = [&](SimTime t) {
        const double pct = total_s > 0 ? 100.0 * t.seconds() / total_s : 100.0;
        io.err << "netlab: ";
        if (!opt.progress_tag.empty()) io.err << opt.progress_tag << ' ';
        io.err << "t=" << fmt_seconds(t) << "s " << fmt_fixed(std::min(pct, 100.0), 1)
               << "% events=" << fmt_u64(sim.events_executed()) << "\n";
        io.err.flush();
    };

    const auto t0 = std::chrono::steady_clock::now();
    auto ran = opt.progress ? net.run(sim, out.duration, interval, report) : net.run(sim, out.duration);
    const auto t1 = std::chrono::steady_clock::now();
    out.wall_us = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
    if (!ran) return fail(map_netmodel(ran.error().code), "run: " + ran.error().message);

    out.nodes = net.node_count();
    out.links = net.link_count();
    out.statistics = net.stats().size();
    out.events = sim.events_executed();
    out.windows = sim.windows_executed();
    out.partitions = used;
    out.threads = sim.threads();

    if (!opt.out_dir.empty()) {
        results::RunMeta meta;
        meta.run_id = opt.run_id;
        meta.seed = out.seed;
        meta.config_hash = out.config_hash;
        auto w = results::RunWriter::create(opt.out_dir, meta);
        if (!w) return fail(ExitCode::ResultsError, "results: " + w.error().message);
        if (auto r = net.write_results(*w); !r)
            return fail(ExitCode::ResultsError, "results: " + r.error().message);
        if (auto r = w->close(); !r) return fail(ExitCode::ResultsError, "results: " + r.error().message);
        out.dir = opt.out_dir;
        if (auto r = write_text_file(opt.out_dir / "manifest.json", run_manifest(opt, out, m)); !r)
            return std::unexpected(r.error());
        if (opt.trace)
            if (auto r = write_text_file(opt.out_dir / "trace.txt", trace_text(net)); !r)
                return std::unexpected(r.error());
    }
    return out;
}

}  // namespace netlab::cli
