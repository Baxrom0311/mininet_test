// netlab-validate: the command-line front end of the comparison harness.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>
#include <map>
#include <string>
#include <vector>

#include <unistd.h>

#include "netlab/results/reader.hpp"
#include "netlab/validate/opnet_export.hpp"
#include "netlab/validate/opnet_rtable.hpp"
#include "netlab/validate/report.hpp"
#include "netlab/validate/runner.hpp"
#include "netlab/validate/vm.hpp"

#ifndef NETLAB_VALIDATE_REFERENCE_DIR
#define NETLAB_VALIDATE_REFERENCE_DIR ""
#endif

namespace {

namespace fs = std::filesystem;
using namespace netlab::validate;

int usage() {
    std::fputs(
        "netlab-validate - compare our simulator against reference numbers\n"
        "\n"
        "  list                            the case catalogue\n"
        "  show <case>                     one case's definition\n"
        "  runners                         the registered model builders\n"
        "  run [case...]                   run cases (default: every ready case) and report\n"
        "  determinism <case>              the same case over several partition/thread counts\n"
        "  probe-vm                        is the reference simulator's VM reachable?\n"
        "  capture-reference <case>        run the reference scenario in the VM and store its numbers\n"
        "  parse-export --case <id> --out <file> <staging file>...\n"
        "                                  turn staging files into a reference file\n"
        "  parse-export --map '<pattern>=<owner>|<name>|<reduction>' --window <a>:<b> --out <file> <file>...\n"
        "                                  the same, for staging files that have no case yet\n"
        "  parse-rtables --case <id> --out <file> [--merge] <staging file>...\n"
        "                                  turn OT routing-table exports into reference samples\n"
        "  inspect-export <staging file>...  what a staging file holds (statistics, counts, window)\n"
        "  inspect-rtable <staging file>...  what an OT routing-table export holds, per object\n"
        "  run-stats <case> [--seed <n>]   run one seed and list every statistic it recorded,\n"
        "                                  including the values its runner derived\n"
        "\n"
        "options for run:\n"
        "  --reference-root <dir>   checked-in reference numbers (default: the build-time path)\n"
        "  --work-dir <dir>         where run directories are created (default: a temporary dir)\n"
        "  --keep-runs              do not delete the run directories\n"
        "  --text <file>            also write the text report to a file\n"
        "  --json <file>            write the JSON report\n"
        "  --ci <file>              write the machine-readable CI summary\n"
        "  --require-pass <n>       exit 1 unless at least n comparisons pass (CI gate: catches a\n"
        "                           reference tree that has gone missing, which on its own only\n"
        "                           turns every comparison into 'no-reference')\n"
        "  --no-reference-is-failure  exit 1 when a ready case has a comparison without a reference\n"
        "\n"
        "options for determinism: --work-dir <dir>, --reference-root <dir>\n"
        "options for parse-rtables: --merge adds to the reference file instead of replacing it\n"
        "options for capture-reference: --reference-root <dir>\n"
        "Every option also takes the --name=value form; an unknown option is a usage error.\n"
        "\n"
        "exit status: 0 all compared statistics pass, 1 a failure or an error, 2 only inconclusive,\n"
        "            3 the reference VM is unavailable, 64 a usage error\n",
        stderr);
    return 64;
}

int die(const Error& e) {
    std::fprintf(stderr, "netlab-validate: %s\n", e.to_string().c_str());
    return e.code == Errc::Unavailable ? 3 : 1;
}

fs::path default_reference_root() {
    if (const char* v = std::getenv("NETLAB_VALIDATE_REFERENCE"); v && *v) return fs::path(v);
    return fs::path(NETLAB_VALIDATE_REFERENCE_DIR);
}

bool write_file(const fs::path& p, const std::string& text) {
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

// One option scanner for every subcommand. `--name value` and `--name=value`, flags without a
// value, everything else that starts with "--" is a usage error - silently ignoring a misspelled
// --reference-root once made `capture-reference` overwrite the checked-in reference tree while
// reporting success.
class Options {
public:
    void value(const char* name, std::string* dst) { values_[name] = dst; }
    // An option that may be given several times, each occurrence appending.
    void repeated(const char* name, std::vector<std::string>* dst) { repeated_[name] = dst; }
    void flag(const char* name, bool* dst) { flags_[name] = dst; }
    const std::vector<std::string>& positional() const { return positional_; }

    bool parse(const std::vector<std::string>& args) {
        for (std::size_t i = 0; i < args.size(); ++i) {
            const std::string& a = args[i];
            if (!a.starts_with("--")) {
                positional_.push_back(a);
                continue;
            }
            std::string name = a, inline_value;
            bool has_inline = false;
            if (const std::size_t eq = a.find('='); eq != std::string::npos) {
                name = a.substr(0, eq);
                inline_value = a.substr(eq + 1);
                has_inline = true;
            }
            if (const auto it = values_.find(name); it != values_.end()) {
                if (has_inline) {
                    *it->second = inline_value;
                } else if (i + 1 >= args.size()) {
                    std::fprintf(stderr, "netlab-validate: %s needs a value\n", name.c_str());
                    return false;
                } else {
                    *it->second = args[++i];
                }
                continue;
            }
            if (const auto it = repeated_.find(name); it != repeated_.end()) {
                if (has_inline) {
                    it->second->push_back(inline_value);
                } else if (i + 1 >= args.size()) {
                    std::fprintf(stderr, "netlab-validate: %s needs a value\n", name.c_str());
                    return false;
                } else {
                    it->second->push_back(args[++i]);
                }
                continue;
            }
            if (const auto it = flags_.find(name); it != flags_.end()) {
                if (has_inline) {
                    std::fprintf(stderr, "netlab-validate: %s takes no value\n", name.c_str());
                    return false;
                }
                *it->second = true;
                continue;
            }
            std::fprintf(stderr, "netlab-validate: unknown option '%s'\n", name.c_str());
            return false;
        }
        return true;
    }

private:
    std::map<std::string, std::string*> values_;
    std::map<std::string, bool*> flags_;
    std::map<std::string, std::vector<std::string>*> repeated_;
    std::vector<std::string> positional_;
};

int cmd_list(const CaseCatalogue& cat) {
    const fs::path root = default_reference_root();
    std::printf("%-28s %-8s %-6s %-9s %s\n", "case", "state", "stats", "reference", "title");
    for (const auto& c : cat.all()) {
        std::string refs;
        auto b = load_reference_bundle(root, c.id);
        if (!b) {
            refs = "broken";
        } else {
            if (b->opnet) refs += "opnet";
            if (b->analytic) refs += refs.empty() ? "analytic" : "+analytic";
            if (refs.empty()) refs = "-";
        }
        std::printf("%-28s %-8s %-6zu %-9s %s\n", c.id.c_str(), std::string(to_string(c.state)).c_str(),
                    c.stats.size(), refs.c_str(), c.title.c_str());
    }
    return 0;
}

int cmd_show(const CaseCatalogue& cat, const std::string& id) {
    const ValidationCase* c = cat.find(id);
    if (!c) {
        std::fprintf(stderr, "netlab-validate: no case '%s'\n", id.c_str());
        return 64;
    }
    std::printf("case        %s\n", c->id.c_str());
    std::printf("title       %s\n", c->title.c_str());
    const std::string blocked = c->state == CaseState::Pending ? " (" + c->blocked_by + ")" : std::string{};
    std::printf("state       %s%s\n", std::string(to_string(c->state)).c_str(), blocked.c_str());
    std::printf("description %s\n", c->description.c_str());
    std::printf("model       %s %s\n", c->model.kind == ModelKind::Nlm ? "nlm" : "builtin",
                (c->model.kind == ModelKind::Nlm ? c->model.nlm_path : c->model.builder).c_str());
    for (const auto& [k, v] : c->model.params) std::printf("  param     %s = %s\n", k.c_str(), format_number(v, 17).c_str());
    std::printf("seeds       %zu", c->seeds.size());
    for (std::uint64_t s : c->seeds) std::printf(" %llu", static_cast<unsigned long long>(s));
    std::printf("\n");
    std::printf("window      %s .. %s s\n", format_number(c->warmup_s).c_str(), format_number(c->duration_s).c_str());
    std::printf("run config  partitions %u threads %u level %s\n", c->partitions, c->threads,
                format_number(c->level).c_str());
    for (const auto& t : c->stats) {
        std::printf("statistic   %s\n", t.key.to_string().c_str());
        std::printf("  title     %s (%s)\n", t.title.c_str(), t.unit.c_str());
        std::printf("  band      absolute %s relative %s\n", format_number(t.band.absolute).c_str(),
                    format_number(t.band.relative).c_str());
        if (!t.opnet_pattern.empty()) std::printf("  reference %s\n", t.opnet_pattern.c_str());
        if (!t.comment.empty()) std::printf("  note      %s\n", t.comment.c_str());
    }
    if (!c->opnet_scenario.empty()) std::printf("opnet       scenario %s\n", c->opnet_scenario.c_str());
    if (!c->opnet_note.empty()) std::printf("opnet note  %s\n", c->opnet_note.c_str());
    return 0;
}

int cmd_run(const CaseCatalogue& cat, const std::vector<std::string>& args) {
    RunOptions opt;
    opt.reference_root = default_reference_root();
    SuiteGate gate;
    std::string reference_root, work, text_out, json_out, ci_out, require_pass;
    Options o;
    o.value("--reference-root", &reference_root);
    o.value("--work-dir", &work);
    o.value("--text", &text_out);
    o.value("--json", &json_out);
    o.value("--ci", &ci_out);
    o.value("--require-pass", &require_pass);
    o.flag("--keep-runs", &opt.keep_runs);
    o.flag("--no-reference-is-failure", &gate.no_reference_is_failure);
    if (!o.parse(args)) return 64;
    if (!reference_root.empty()) opt.reference_root = reference_root;
    if (!work.empty()) opt.work_dir = work;
    if (!require_pass.empty()) {
        char* end = nullptr;
        const long n = std::strtol(require_pass.c_str(), &end, 10);
        if (end == nullptr || *end != '\0' || n < 0) {
            std::fprintf(stderr, "netlab-validate: --require-pass needs a non-negative number, got '%s'\n",
                         require_pass.c_str());
            return 64;
        }
        gate.require_pass = static_cast<std::size_t>(n);
    }
    const std::vector<std::string>& ids = o.positional();
    std::vector<const ValidationCase*> selected;
    if (ids.empty()) {
        for (const auto& c : cat.all()) selected.push_back(&c);
    } else {
        for (const auto& id : ids) {
            const ValidationCase* c = cat.find(id);
            if (!c) {
                std::fprintf(stderr, "netlab-validate: no case '%s'\n", id.c_str());
                return 64;
            }
            selected.push_back(c);
        }
    }
    const RunnerRegistry runners = builtin_runners();
    std::vector<CaseResult> results;
    for (const ValidationCase* c : selected) {
        auto r = run_case(*c, runners, opt);
        if (!r) return die(r.error());
        results.push_back(std::move(*r));
    }
    const SuiteResult suite = summarize_suite(std::move(results));
    const std::string text = render_text(suite);
    std::fwrite(text.data(), 1, text.size(), stdout);
    for (const auto& [p, body] : {std::pair<fs::path, std::string>{fs::path(text_out), text},
                                   std::pair<fs::path, std::string>{fs::path(json_out), render_json(suite)},
                                   std::pair<fs::path, std::string>{fs::path(ci_out), render_ci(suite)}}) {
        if (p.empty()) continue;
        if (!write_file(p, body)) {
            std::fprintf(stderr, "netlab-validate: cannot write %s\n", p.string().c_str());
            return 1;
        }
    }
    if (const std::string why = gate_failure(suite, gate); !why.empty())
        std::fprintf(stderr, "netlab-validate: the run did not meet its gate: %s\n", why.c_str());
    return suite_exit_code(suite, gate);
}

int cmd_determinism(const CaseCatalogue& cat, const std::vector<std::string>& args) {
    RunOptions opt;
    opt.reference_root = default_reference_root();
    std::string work, reference_root;
    Options o;
    o.value("--work-dir", &work);
    o.value("--reference-root", &reference_root);
    if (!o.parse(args)) return 64;
    if (o.positional().size() != 1) {
        if (o.positional().empty()) return usage();
        std::fprintf(stderr, "netlab-validate: determinism takes exactly one case, not %zu\n", o.positional().size());
        return 64;
    }
    const ValidationCase* c = cat.find(o.positional()[0]);
    if (!c) {
        std::fprintf(stderr, "netlab-validate: no case '%s'\n", o.positional()[0].c_str());
        return 64;
    }
    if (!work.empty()) opt.work_dir = work;
    if (!reference_root.empty()) opt.reference_root = reference_root;
    const std::vector<DeterminismConfig> configs{{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 4}, {4, 8}};
    auto r = check_determinism(*c, builtin_runners(), opt, configs);
    if (!r) {
        std::fprintf(stderr, "netlab-validate: %s is NOT deterministic: %s\n", c->id.c_str(), r.error().message.c_str());
        return 1;
    }
    // The coverage printed here is what the runs reported, not what the list above asked for: a
    // model that cannot be cut (a shared medium and its taps) runs single-partition however many
    // partitions are requested, and claiming otherwise was a real defect of this gate.
    std::printf("%s: identical numbers over %s\n", c->id.c_str(), r->summary().c_str());
    return 0;
}

int cmd_probe() {
    const VmStatus s = probe_vm();
    std::printf("winrun   %s\n", s.winrun.string().c_str());
    std::printf("share    %s\n", s.share.string().c_str());
    std::printf("scripts  %s\n", s.tools.string().c_str());
    std::printf("status   %s\n", s.available ? "available" : "unavailable");
    std::printf("detail   %s\n", s.detail.c_str());
    if (!s.remedy.empty()) std::printf("remedy   %s\n", s.remedy.c_str());
    return s.available ? 0 : 3;
}

int cmd_capture(const CaseCatalogue& cat, const std::vector<std::string>& args) {
    fs::path root = default_reference_root();
    std::string reference_root;
    Options o;
    o.value("--reference-root", &reference_root);
    if (!o.parse(args)) return 64;
    if (o.positional().size() != 1) {
        if (o.positional().empty()) return usage();
        std::fprintf(stderr, "netlab-validate: capture-reference takes exactly one case, not %zu\n",
                     o.positional().size());
        return 64;
    }
    const ValidationCase* c = cat.find(o.positional()[0]);
    if (!c) {
        std::fprintf(stderr, "netlab-validate: no case '%s'\n", o.positional()[0].c_str());
        return 64;
    }
    if (!reference_root.empty()) root = reference_root;
    auto f = capture_reference(*c, root);
    if (!f) return die(f.error());
    std::printf("wrote %s\n", f->string().c_str());
    return 0;
}

// What our own side recorded, for one seed of one case. Writing a case means naming statistics
// that exist on both sides; this prints the ones that exist on ours.
int cmd_run_stats(const CaseCatalogue& cat, const std::vector<std::string>& args) {
    std::string seed_arg, work_arg;
    Options o;
    o.value("--seed", &seed_arg);
    o.value("--work-dir", &work_arg);
    if (!o.parse(args)) return 64;
    if (o.positional().size() != 1) return usage();
    const ValidationCase* c = cat.find(o.positional()[0]);
    if (!c) {
        std::fprintf(stderr, "netlab-validate: no case '%s'\n", o.positional()[0].c_str());
        return 64;
    }
    if (c->seeds.empty()) {
        std::fprintf(stderr, "netlab-validate: case '%s' has no seeds\n", c->id.c_str());
        return 1;
    }
    const std::uint64_t seed = seed_arg.empty() ? c->seeds.front() : std::strtoull(seed_arg.c_str(), nullptr, 10);
    const RunnerRegistry runners = builtin_runners();
    const CaseRunner* runner = runners.find(c->model.builder);
    if (!runner) {
        std::fprintf(stderr, "netlab-validate: no runner '%s'\n", c->model.builder.c_str());
        return 1;
    }
    std::error_code ec;
    const fs::path work = work_arg.empty()
                              ? fs::temp_directory_path(ec) / ("netlab-run-stats-" + std::to_string(::getpid()))
                              : fs::path(work_arg);
    fs::create_directories(work, ec);
    RunRequest rq;
    rq.kase = c;
    rq.seed = seed;
    rq.partitions = c->partitions;
    rq.threads = c->threads;
    rq.out_dir = work / ("seed-" + std::to_string(seed));
    auto outcome = (*runner)(rq);
    if (!outcome) return die(outcome.error());
    auto reader = netlab::results::RunReader::open(outcome->dir);
    if (!reader) {
        std::fprintf(stderr, "netlab-validate: cannot open %s\n", outcome->dir.string().c_str());
        return 1;
    }
    std::printf("case %s  seed %llu  %llu events  window [%.9g, %.9g) s\n", c->id.c_str(),
                static_cast<unsigned long long>(seed), static_cast<unsigned long long>(outcome->events),
                c->warmup_s, c->duration_s);
    const Window w = c->window();
    for (const auto& v : reader->vectors()) {
        auto vec = reader->open_vector(v.owner, v.name);
        std::vector<Sample> samples;
        if (vec)
            vec->for_each([&](std::int64_t t_ps, double value) {
                samples.push_back(Sample{netlab::SimTime::from_ps(t_ps), value});
            });
        // ROWS, not samples: an object-attached statistic's series opens with one row at the run's
        // start carrying no value, and that row is not a sample - `reduce` drops it, as the
        // reference's parser drops its `Undefined` (netlab/results/series_bounds.hpp). The
        // reductions printed below are over the samples; this count is over the file.
        std::printf("  %-28s %-46s %6zu rows   ", v.owner.c_str(), v.name.c_str(), samples.size());
        if (!samples.empty())
            std::printf("  t [%.12g, %.12g] s", samples.front().time.seconds(), samples.back().time.seconds());
        std::printf("\n");
        // `time-average` and `max` are here because cases compare them: the point-to-point case's
        // link utilization is a held level and its worst end-to-end delay is the reduction its
        // mean cannot see, and neither could be reproduced from this command before.
        for (const Reduction r : {Reduction::Mean, Reduction::SumPerTime, Reduction::TimeAverage, Reduction::Sum,
                                  Reduction::Count, Reduction::Max}) {
            auto red = reduce(r, samples, w);
            if (red) std::printf("      %-14s %.17g\n", std::string(to_string(r)).c_str(), *red);
        }
    }
    // The run's DERIVED values - the numbers the runner computed itself because no statistic of
    // any module publishes them (a route's metric, the instant a table last changed). They are
    // not in the results directory, so the loop above cannot see them, and a runner may publish
    // one the case does not compare: `rip-convergence` publishes the poisoned snapshot's install
    // time for inspection precisely because the case must NOT compare it (issue R-V2 in
    // sim/docs/rip.md). Printing them here is what makes that evidence reproducible with the
    // shipped tools instead of with a private driver.
    if (!outcome->derived.empty()) {
        std::printf("  derived values the runner published (%zu)\n", outcome->derived.size());
        for (const auto& [key, value] : outcome->derived) {
            const StatTarget* t = c->find_stat(key);
            std::printf("      %-72s %.17g%s\n", key.c_str(), value,
                        t == nullptr ? "   [not compared by this case]" : "");
        }
    }
    std::error_code rm;
    if (work_arg.empty()) fs::remove_all(work, rm);
    return 0;
}

// What a staging file holds, before any case exists for it. This is the step that makes the next
// case cheap: it prints the hierarchical names the export actually carries, so a case's
// `opnet_pattern` can be written against observed names instead of guessed ones.
int cmd_inspect_export(const std::vector<std::string>& args) {
    Options o;
    if (!o.parse(args)) return 64;
    if (o.positional().empty()) return usage();
    int status = 0;
    for (const auto& f : o.positional()) {
        auto d = load_export(f);
        if (!d) {
            status = die(d.error());
            continue;
        }
        std::printf("%s\n", f.c_str());
        std::printf("  tool %s  mode %s  format %s\n", d->header.tool.c_str(),
                    std::string(to_string(d->header.mode)).c_str(), d->header.format.c_str());
        std::printf("  net_name %s  seed %s  selection %s\n", d->header.net_name.c_str(),
                    d->header.has_seed ? std::to_string(d->header.seed).c_str() : "(none)",
                    d->header.selection.empty() ? "(none)" : d->header.selection.c_str());
        if (d->header.has_window)
            std::printf("  export clipped to [%.9g, %.9g] s\n", d->header.window_start, d->header.window_end);
        for (const auto& s : d->series) {
            std::printf("  series  %-60s  %zu samples", s.hierarchical.c_str(), s.samples.size());
            if (!s.samples.empty())
                std::printf("  t [%.12g, %.12g] s", s.samples.front().time.seconds(), s.samples.back().time.seconds());
            // A bucketed (probe-collected) vector looks nothing like an event-driven one, and the
            // difference changes what a reduction of it means, so it is shown rather than hidden.
            if (s.undefined) std::printf("  + %zu undefined bucket(s)", s.undefined);
            if (s.end_time) std::printf("  vector end at %.12g s", s.end_time->seconds());
            std::printf("\n");
        }
        for (const auto& r : d->rows) {
            std::printf("  summary %-60s  # %s", r.hierarchical.c_str(),
                        r.count ? std::to_string(static_cast<long long>(*r.count)).c_str() : "-");
            if (r.t_min && r.t_max) std::printf("  t [%.12g, %.12g] s", *r.t_min, *r.t_max);
            if (r.mean) std::printf("  mean %.12g", *r.mean);
            if (r.stddev) std::printf("  sd %.12g", *r.stddev);
            std::printf("\n");
        }
        for (const auto& s : d->scalars) std::printf("  scalar  %-60s  %.12g\n", s.name.c_str(), s.value);
    }
    return status;
}

// '<pattern>=<owner>|<name>|<reduction>'
Result<StatMapping> parse_mapping(const std::string& spec) {
    const std::size_t eq = spec.find('=');
    if (eq == std::string::npos || eq == 0 || eq + 1 >= spec.size())
        return fail(Errc::InvalidArgument, "--map needs '<pattern>=<owner>|<name>|<reduction>', got '" + spec + "'");
    auto key = stat_key_from_string(spec.substr(eq + 1));
    if (!key) return std::unexpected(key.error());
    return StatMapping{spec.substr(0, eq), *key};
}

int cmd_parse_export(const std::vector<std::string>& args) {
    std::string case_id, out_arg, window_arg;
    std::vector<std::string> map_specs;
    std::vector<fs::path> files;
    const CaseCatalogue cat = builtin_cases();
    Options o;
    o.value("--case", &case_id);
    o.value("--out", &out_arg);
    o.value("--window", &window_arg);
    o.repeated("--map", &map_specs);
    if (!o.parse(args)) return 64;
    fs::path out = out_arg;
    for (const auto& f : o.positional()) files.emplace_back(f);
    if (files.empty()) return usage();
    if (case_id.empty() == map_specs.empty()) {
        std::fprintf(stderr, "netlab-validate: parse-export needs either --case or one or more --map\n");
        return 64;
    }
    std::vector<StatMapping> mappings;
    const ValidationCase* c = nullptr;
    Window window{};
    std::string out_case = case_id;
    if (!case_id.empty()) {
        c = cat.find(case_id);
        if (!c) {
            std::fprintf(stderr, "netlab-validate: no case '%s'\n", case_id.c_str());
            return 64;
        }
        if (!window_arg.empty()) {
            std::fprintf(stderr, "netlab-validate: --window belongs to --map; a case carries its own window\n");
            return 64;
        }
        for (const auto& t : c->stats) {
            if (t.opnet_pattern.empty()) continue;
            mappings.push_back(StatMapping{t.opnet_pattern, t.key});
        }
        if (mappings.empty()) {
            std::fprintf(stderr, "netlab-validate: case '%s' declares no reference-side statistic patterns\n",
                         case_id.c_str());
            return 1;
        }
        window = c->window();
    } else {
        double a = 0, b = 0;
        const std::size_t colon = window_arg.find(':');
        if (colon == std::string::npos ||
            std::sscanf(window_arg.c_str(), "%lf:%lf", &a, &b) != 2 || !(b > a)) {
            std::fprintf(stderr, "netlab-validate: --map needs --window <start>:<end> in seconds, with end > start\n");
            return 64;
        }
        window = Window{netlab::SimTime::from_seconds(a), netlab::SimTime::from_seconds(b)};
        for (const auto& spec : map_specs) {
            auto m = parse_mapping(spec);
            if (!m) return die(m.error());
            mappings.push_back(*m);
        }
        out_case = "(no case)";
        if (out.empty()) {
            std::fprintf(stderr, "netlab-validate: --map needs --out, there is no case directory to write into\n");
            return 64;
        }
    }
    std::vector<ExportDocument> docs;
    std::size_t without_duration = 0;
    for (const auto& f : files) {
        auto d = load_export(f);
        if (!d) return die(d.error());
        if (c != nullptr) {
            // The run length is part of the case, and a staging file is the only place it is
            // recorded: a capture made at the wrong -duration reduces and compares like a good
            // one. See check_export_run_duration.
            if (auto r = check_export_run_duration(d->header, c->duration_s); !r)
                return die(Error{r.error().code, f.string() + ": " + r.error().message});
            if (!d->header.has_duration) ++without_duration;
        }
        docs.push_back(std::move(*d));
    }
    if (without_duration > 0)
        std::fprintf(stderr,
                     "netlab-validate: warning: %zu of %zu staging files declare no '#@duration', so the run length "
                     "they were produced at cannot be checked against the case's %g s\n",
                     without_duration, files.size(), c->duration_s);
    auto ref = build_reference(out_case, docs, mappings, window);
    if (!ref) return die(ref.error());
    // Both capture-time warnings, loud: each one changes what the capture may be said to
    // establish and nothing in the numbers shows it. They stay in the reference file's own
    // provenance as well, but the capture is the moment someone can still do something about it.
    for (const auto& [k, v] : ref->meta)
        if (k == "lattice-warning" || k == "seed-order-warning")
            std::fprintf(stderr, "netlab-validate: warning: %s\n", v.c_str());
    // `run_case` refuses to compare against a captured reference whose run length is not the
    // case's, and warns when the file does not say what that length was. `capture-reference`
    // writes those lines because it knows the case; so does this command whenever `--case` names
    // one, and until 2026-12-10 it did not - a reference re-derived from staging text was
    // therefore permanently less checkable than the same numbers captured directly, which is
    // backwards, because re-deriving offline after a parser fix is the cheap path.
    // `add_case_provenance` is the one definition of what that provenance is (the statistic
    // selection, the run length and the simulation attributes the scenario needed), shared with
    // `capture-reference` so the two routes cannot drift apart.
    if (c != nullptr) {
        ref->meta.emplace_back("captured-by", "netlab-validate parse-export");
        ref->meta.emplace_back("derived-by", "netlab-validate parse-export --case " + case_id);
        add_case_provenance(*ref, *c);
    }
    if (out.empty()) out = reference_file(default_reference_root(), case_id, ReferenceKind::Opnet);
    if (auto r = save_reference(*ref, out); !r) return die(r.error());
    std::printf("wrote %s (%zu statistics, %zu runs)\n", out.string().c_str(), ref->entries.size(), docs.size());
    return 0;
}

int cmd_parse_rtables(const std::vector<std::string>& args) {
    std::string case_id, out_arg;
    bool merge = false;
    const CaseCatalogue cat = builtin_cases();
    Options o;
    o.value("--case", &case_id);
    o.value("--out", &out_arg);
    o.flag("--merge", &merge);
    if (!o.parse(args)) return 64;
    std::vector<fs::path> files;
    for (const auto& f : o.positional()) files.emplace_back(f);
    if (files.empty() || case_id.empty()) return usage();
    const ValidationCase* c = cat.find(case_id);
    if (!c) {
        std::fprintf(stderr, "netlab-validate: no case '%s'\n", case_id.c_str());
        return 64;
    }
    fs::path out = out_arg.empty() ? reference_file(default_reference_root(), case_id, ReferenceKind::Opnet)
                                   : fs::path(out_arg);

    // --merge keeps everything the vector-statistic capture already wrote into the same file, so
    // that one opnet.ref can carry both channels: the probe-collected statistics and the routing
    // tables the OT report gives. Without it the file is replaced, which is what a fresh capture
    // wants.
    ReferenceSet ref;
    if (merge) {
        auto loaded = load_reference(out);
        if (!loaded) return die(loaded.error());
        ref = std::move(*loaded);
        if (ref.case_id != case_id) {
            std::fprintf(stderr, "netlab-validate: %s holds case '%s', not '%s'\n", out.string().c_str(),
                         ref.case_id.c_str(), case_id.c_str());
            return 64;
        }
    } else {
        ref.case_id = case_id;
        ref.kind = ReferenceKind::Opnet;
    }

    const RtableMapping mapping;
    const RtableTimeMapping time_mapping;
    // A case may declare install-time statistics for one snapshot only, so a file that matches
    // none of them is not an error - but a case that declares them and matches none in ANY file
    // is: that is a renamed snapshot tag or a capture of the wrong runs, and adding nothing
    // silently would read as success.
    const bool wants_times = std::any_of(c->stats.begin(), c->stats.end(), [&](const StatTarget& t) {
        return t.derived && t.key.name.starts_with(time_mapping.name + " (");
    });
    std::size_t time_samples = 0;
    std::size_t added = 0;
    std::vector<std::string> snapshots, seeds;
    for (const auto& f : files) {
        auto r = load_rtable_export(f);
        if (!r) return die(r.error());
        auto n = add_rtable_samples(*c, *r, mapping, ref);
        if (!n) return die(n.error());
        added += *n;
        auto tn = add_rtable_time_samples(*c, *r, time_mapping, ref);
        if (!tn) return die(tn.error());
        added += *tn;
        time_samples += *tn;
        if (std::find(snapshots.begin(), snapshots.end(), r->header.snapshot) == snapshots.end())
            snapshots.push_back(r->header.snapshot);
        seeds.push_back(std::to_string(r->header.seed));
        ref.meta.emplace_back("rtable-command " + r->header.snapshot + " seed " +
                                  std::to_string(r->header.seed),
                              r->header.command.empty() ? std::string("(not recorded)") : r->header.command);
    }
    if (wants_times && time_samples == 0) {
        std::fprintf(stderr,
                     "netlab-validate: case '%s' declares '%s (...)' statistics but not one of the %zu "
                     "exports holds a snapshot they name\n",
                     case_id.c_str(), time_mapping.name.c_str(), files.size());
        return 1;
    }
    std::string snaps;
    for (const auto& sn : snapshots) snaps += (snaps.empty() ? "" : ", ") + sn;
    std::string seedlist;
    for (const auto& sd : seeds) seedlist += (seedlist.empty() ? "" : " ") + sd;
    ref.meta.emplace_back("rtable-channel",
                          "The routing-table numbers in this file do NOT come from a probe. Every `ip` "
                          "module of the reference run exports its forwarding table into the run's OT "
                          "report file when the simulation attribute \"IP Routing Table Export/Import\" "
                          "is 1; op_res_to_xml converts that file to XML and netlab-validate "
                          "parse-rtables reads the DestAddr and RouteMetric cells out of it. A prefix "
                          "with no row becomes -1. The install-time numbers, where the case asks for "
                          "them, are the LATEST InsertTime over that node's RIP-owned rows - the "
                          "instant its table last changed. Snapshots in this file: " + snaps +
                              ". Seeds: " + seedlist + ".");
    if (auto r = save_reference(ref, out); !r) return die(r.error());
    std::printf("wrote %s (%zu statistics, %zu samples added from %zu exports)\n", out.string().c_str(),
                ref.entries.size(), added, files.size());
    return 0;
}

int cmd_inspect_rtable(const std::vector<std::string>& args) {
    Options o;
    if (!o.parse(args)) return 64;
    if (o.positional().empty()) return usage();
    for (const auto& f : o.positional()) {
        auto r = load_rtable_export(f);
        if (!r) return die(r.error());
        std::printf("%s\n  case %s  snapshot %s  seed %s  duration %s\n", f.c_str(),
                    r->header.case_id.empty() ? "(none)" : r->header.case_id.c_str(),
                    r->header.snapshot.empty() ? "(none)" : r->header.snapshot.c_str(),
                    r->header.has_seed ? std::to_string(r->header.seed).c_str() : "(none)",
                    r->header.has_duration ? std::to_string(r->header.duration).c_str() : "(none)");
        for (const auto& t : r->tables) {
            std::printf("  %-28s %-12s %-44s %zu rows\n", t.node.c_str(), t.category.c_str(), t.name.c_str(),
                        t.rows.size());
            for (const auto& row : t.rows) {
                std::string line;
                for (const auto& [k, v] : row.cells) line += (line.empty() ? "" : "  ") + k + "=" + v;
                std::printf("      %s\n", line.c_str());
            }
        }
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + (argc > 0 ? 1 : 0), argv + argc);
    if (args.empty()) return usage();
    const CaseCatalogue cat = builtin_cases();
    const std::string& cmd = args[0];
    const std::vector<std::string> rest(args.begin() + 1, args.end());
    if (cmd == "list") return cmd_list(cat);
    if (cmd == "show") return rest.empty() ? usage() : cmd_show(cat, rest[0]);
    if (cmd == "runners") {
        for (const auto& n : builtin_runners().names()) std::printf("%s\n", n.c_str());
        return 0;
    }
    if (cmd == "run") return cmd_run(cat, rest);
    if (cmd == "determinism") return cmd_determinism(cat, rest);
    if (cmd == "probe-vm") return cmd_probe();
    if (cmd == "capture-reference") return cmd_capture(cat, rest);
    if (cmd == "parse-export") return cmd_parse_export(rest);
    if (cmd == "parse-rtables") return cmd_parse_rtables(rest);
    if (cmd == "inspect-rtable") return cmd_inspect_rtable(rest);
    if (cmd == "inspect-export") return cmd_inspect_export(rest);
    if (cmd == "run-stats") return rest.empty() ? usage() : cmd_run_stats(cat, rest);
    if (cmd == "-h" || cmd == "--help" || cmd == "help") {
        usage();
        return 0;
    }
    std::fprintf(stderr, "netlab-validate: unknown command '%s'\n", cmd.c_str());
    return usage();
}
