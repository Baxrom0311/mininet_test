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

Result<void> write_text_file(const std::filesystem::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return fail(ExitCode::ResultsError, p.string() + ": cannot open for writing");
    f << text;
    f.flush();
    if (!f) return fail(ExitCode::ResultsError, p.string() + ": write error");
    return {};
}

// --- replacing a results directory (--force) ---------------------------------------------------
//
// --force means "replace a netlab run or sweep directory", never "remove whatever was typed".
// The checks below are what makes that true: the directory must hold nothing but files netlab
// itself writes, it must hold at least one of them that identifies it as such, and it must not
// be the working directory, an ancestor of it, or a directory that holds the model file. Without
// them `--out .`, `--out ..` or `--out <the model's own directory>` would hand remove_all() a
// tree full of the user's files.

bool all_digits(std::string_view s) {
    return !s.empty() && s.find_first_not_of("0123456789") == std::string_view::npos;
}

// `seed-<N>` (a per-seed run directory) or `seed-<N>.error` (a child's error report, which the
// parent deletes as it reaps the child; one can survive a killed sweep).
bool is_sweep_entry(const std::string& name) {
    if (name == "sweep.json") return true;
    if (!name.starts_with("seed-")) return false;
    std::string_view rest = std::string_view(name).substr(5);
    if (rest.ends_with(".error")) rest = rest.substr(0, rest.size() - 6);
    return all_digits(rest);
}

bool is_run_entry(const std::string& name) {
    return name == "meta.bin" || name == "scalars.bin" || name == "manifest.json" ||
           name == "trace.txt" || name == "vectors";
}

// True when `prefix` is `p` itself or one of its ancestors (both already canonical).
bool path_covers(const std::filesystem::path& prefix, const std::filesystem::path& p) {
    auto pi = p.begin();
    const auto pe = p.end();
    for (auto qi = prefix.begin(), qe = prefix.end(); qi != qe; ++qi, ++pi) {
        if (qi->empty()) continue;  // a trailing separator contributes an empty component
        if (pi == pe || *pi != *qi) return false;
    }
    return true;
}

std::unexpected<CommandError> refuse_replace(const std::filesystem::path& dir, const std::string& why) {
    return fail(ExitCode::ResultsError,
                dir.string() + ": refusing to replace this directory with --force (" + why +
                    "); --force replaces a netlab run or sweep directory, nothing else");
}

// Everything --force is allowed to delete, checked before a single file is removed.
Result<void> check_replaceable(const std::filesystem::path& dir, const std::string& model_path, DirKind kind) {
    std::error_code ec;
    const auto canonical = std::filesystem::weakly_canonical(dir, ec);
    if (ec) return fail(ExitCode::ResultsError, dir.string() + ": " + ec.message());
    const auto cwd = std::filesystem::current_path(ec);
    if (!ec && path_covers(canonical, cwd))
        return refuse_replace(dir, "it is the working directory or an ancestor of it");
    if (!model_path.empty()) {
        const auto model = std::filesystem::weakly_canonical(model_path, ec);
        if (!ec && path_covers(canonical, model)) return refuse_replace(dir, "it holds the model file");
    }
    bool anchored = false;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (kind == DirKind::Sweep ? !is_sweep_entry(name) : !is_run_entry(name))
            return refuse_replace(dir, "it holds '" + name + "', which does not belong to a " +
                                           (kind == DirKind::Sweep ? "sweep" : "run") + " directory");
        // One entry must identify the directory as a results directory rather than a directory
        // that happens to contain a file with one of those names.
        if (kind == DirKind::Sweep) {
            if (name == "sweep.json" || !name.ends_with(".error")) anchored = true;
        } else if (name == "meta.bin" || name == "scalars.bin" || name == "manifest.json") {
            anchored = true;
        }
    }
    if (ec) return fail(ExitCode::ResultsError, dir.string() + ": " + ec.message());
    if (!anchored)
        return refuse_replace(dir, kind == DirKind::Sweep ? "it holds no sweep index and no run of a sweep"
                                                         : "it holds no results of a previous run");
    return {};
}

// Writes the event trace as it is merged, instead of building the whole document first.
// `merged_trace()` copies every record into one vector, sorts it, and the text was then
// accumulated in one std::string: about ten times the file size in peak RSS, so a 1 GB trace
// needed ~10 GB of RAM. The per-node traces are each already ordered by (time, seq), so a k-way
// merge keyed on (time, node) - node ids ascending, which is the tie-break merged_trace() sorts
// by - produces exactly the same total order with O(nodes) extra memory.
Result<void> write_trace_file(const netmodel::Network& net, const std::filesystem::path& p) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return fail(ExitCode::ResultsError, p.string() + ": cannot open for writing");

    const std::size_t nodes = net.node_count();
    std::vector<const std::vector<netmodel::TraceRecord>*> traces(nodes, nullptr);
    std::vector<std::string> names(nodes);
    std::vector<std::size_t> at(nodes, 0);
    struct Head {
        SimTime time;
        std::size_t node;
    };
    // A max-heap on the reversed key, so top() is the smallest (time, node).
    const auto later = [](const Head& a, const Head& b) {
        return a.time != b.time ? a.time > b.time : a.node > b.node;
    };
    std::vector<Head> heap;
    heap.reserve(nodes);
    for (std::size_t n = 0; n < nodes; ++n) {
        traces[n] = &net.trace(static_cast<netmodel::NodeIndex>(n));
        names[n] = net.node_name(static_cast<netmodel::NodeIndex>(n));
        if (!traces[n]->empty()) heap.push_back(Head{traces[n]->front().time, n});
    }
    std::make_heap(heap.begin(), heap.end(), later);

    std::string buf = "# time_ps\tnode\tseq\tevent\tpacket\n";
    buf.reserve(96 * 1024);
    const auto flush_buf = [&]() {
        f.write(buf.data(), static_cast<std::streamsize>(buf.size()));
        buf.clear();
    };
    while (!heap.empty()) {
        std::pop_heap(heap.begin(), heap.end(), later);
        const std::size_t n = heap.back().node;
        heap.pop_back();
        const netmodel::TraceRecord& r = (*traces[n])[at[n]++];
        buf += fmt_i64(r.time.ps());
        buf += '\t';
        buf += r.node == netmodel::kNone ? std::string("-") : names[n];
        buf += '\t';
        buf += fmt_u64(r.seq);
        buf += '\t';
        buf += r.what;
        buf += '\t';
        buf += fmt_u64(r.packet);
        buf += '\n';
        if (buf.size() >= 64 * 1024) flush_buf();
        if (at[n] < traces[n]->size()) {
            heap.push_back(Head{(*traces[n])[at[n]].time, n});
            std::push_heap(heap.begin(), heap.end(), later);
        }
    }
    flush_buf();
    f.flush();
    if (!f) return fail(ExitCode::ResultsError, p.string() + ": write error");
    return {};
}

}  // namespace

Result<void> prepare_results_dir(const std::filesystem::path& dir, bool force, const std::string& model_path,
                                 DirKind kind) {
    const char* what = kind == DirKind::Sweep ? "sweep" : "output";
    std::error_code ec;
    if (std::filesystem::exists(dir, ec)) {
        if (!std::filesystem::is_directory(dir, ec))
            return fail(ExitCode::ResultsError, dir.string() + ": exists and is not a directory");
        const bool empty = std::filesystem::is_empty(dir, ec);
        if (ec) return fail(ExitCode::ResultsError, dir.string() + ": " + ec.message());
        if (!empty) {
            if (!force)
                return fail(ExitCode::ResultsError, dir.string() + ": " + what +
                                                        " directory is not empty (use --force to replace it)");
            if (auto r = check_replaceable(dir, model_path, kind); !r) return std::unexpected(r.error());
            std::filesystem::remove_all(dir, ec);
            if (ec) return fail(ExitCode::ResultsError, dir.string() + ": " + ec.message());
        }
    }
    std::filesystem::create_directories(dir, ec);
    if (ec) return fail(ExitCode::ResultsError, dir.string() + ": " + ec.message());
    return {};
}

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
    j.member("threads_requested", static_cast<std::uint64_t>(out.threads_requested));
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
        if (auto r = prepare_results_dir(opt.out_dir, opt.force, opt.model_path, DirKind::Run); !r)
            return std::unexpected(r.error());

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
    // One line, one insertion, one write(2): the children of a parallel sweep share this file
    // descriptor, and std::cerr has unitbuf set, so inserting the pieces separately let their
    // fragments interleave mid-token - even inside the seed tag that is there to tell them apart.
    auto report = [&](SimTime t) {
        const double pct = total_s > 0 ? 100.0 * t.seconds() / total_s : 100.0;
        std::string line = "netlab: ";
        if (!opt.progress_tag.empty()) {
            line += opt.progress_tag;
            line += ' ';
        }
        line += "t=";
        line += fmt_seconds(t);
        line += "s ";
        line += fmt_fixed(std::min(pct, 100.0), 1);
        line += "% events=";
        line += fmt_u64(sim.events_executed());
        line += '\n';
        io.err << line;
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
    // The kernel never puts two threads on one partition, so a request of 8 threads for 1
    // partition is one thread. Reporting the request would make the summary, manifest.json and
    // the determinism matrix's own assertion say something that did not happen.
    out.threads = sim.effective_threads();
    out.threads_requested = opt.threads;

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
            if (auto r = write_trace_file(net, opt.out_dir / "trace.txt"); !r) return std::unexpected(r.error());
    }
    return out;
}

}  // namespace netlab::cli
