// netlab-validate: the command-line front end of the comparison harness.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <vector>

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
        "\n"
        "options for run:\n"
        "  --reference-root <dir>   checked-in reference numbers (default: the build-time path)\n"
        "  --work-dir <dir>         where run directories are created (default: a temporary dir)\n"
        "  --keep-runs              do not delete the run directories\n"
        "  --text <file>            also write the text report to a file\n"
        "  --json <file>            write the JSON report\n"
        "  --ci <file>              write the machine-readable CI summary\n"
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
    std::vector<std::string> ids;
    fs::path text_out, json_out, ci_out;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        const auto value = [&](const char* what) -> std::string {
            if (i + 1 >= args.size()) {
                std::fprintf(stderr, "netlab-validate: %s needs a value\n", what);
                std::exit(64);
            }
            return args[++i];
        };
        if (a == "--reference-root") {
            opt.reference_root = value("--reference-root");
        } else if (a == "--work-dir") {
            opt.work_dir = value("--work-dir");
        } else if (a == "--keep-runs") {
            opt.keep_runs = true;
        } else if (a == "--text") {
            text_out = value("--text");
        } else if (a == "--json") {
            json_out = value("--json");
        } else if (a == "--ci") {
            ci_out = value("--ci");
        } else if (a.starts_with("--")) {
            std::fprintf(stderr, "netlab-validate: unknown option '%s'\n", a.c_str());
            return 64;
        } else {
            ids.push_back(a);
        }
    }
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
    for (const auto& [p, body] : {std::pair<fs::path, std::string>{text_out, text},
                                   std::pair<fs::path, std::string>{json_out, render_json(suite)},
                                   std::pair<fs::path, std::string>{ci_out, render_ci(suite)}}) {
        if (p.empty()) continue;
        if (!write_file(p, body)) {
            std::fprintf(stderr, "netlab-validate: cannot write %s\n", p.string().c_str());
            return 1;
        }
    }
    return suite_exit_code(suite);
}

int cmd_determinism(const CaseCatalogue& cat, const std::vector<std::string>& args) {
    if (args.empty()) return usage();
    const ValidationCase* c = cat.find(args[0]);
    if (!c) {
        std::fprintf(stderr, "netlab-validate: no case '%s'\n", args[0].c_str());
        return 64;
    }
    RunOptions opt;
    opt.reference_root = default_reference_root();
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--work-dir" && i + 1 < args.size()) opt.work_dir = args[++i];
    }
    const std::vector<DeterminismConfig> configs{{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 4}, {4, 4}, {4, 8}};
    if (auto r = check_determinism(*c, builtin_runners(), opt, configs); !r) {
        std::fprintf(stderr, "netlab-validate: %s is NOT deterministic: %s\n", c->id.c_str(), r.error().message.c_str());
        return 1;
    }
    std::printf("%s: identical numbers for 1/2/4 partitions and 1/2/4/8 threads (%zu configurations)\n",
                c->id.c_str(), configs.size());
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
    if (args.empty()) return usage();
    const ValidationCase* c = cat.find(args[0]);
    if (!c) {
        std::fprintf(stderr, "netlab-validate: no case '%s'\n", args[0].c_str());
        return 64;
    }
    fs::path root = default_reference_root();
    for (std::size_t i = 1; i < args.size(); ++i)
        if (args[i] == "--reference-root" && i + 1 < args.size()) root = args[++i];
    auto f = capture_reference(*c, root);
    if (!f) return die(f.error());
    std::printf("wrote %s\n", f->string().c_str());
    return 0;
}

int cmd_parse_export(const std::vector<std::string>& args) {
    std::string case_id;
    fs::path out;
    std::vector<fs::path> files;
    const CaseCatalogue cat = builtin_cases();
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--case" && i + 1 < args.size())
            case_id = args[++i];
        else if (args[i] == "--out" && i + 1 < args.size())
            out = args[++i];
        else if (args[i].starts_with("--")) {
            std::fprintf(stderr, "netlab-validate: unknown option '%s'\n", args[i].c_str());
            return 64;
        } else
            files.emplace_back(args[i]);
    }
    if (case_id.empty() || files.empty()) return usage();
    const ValidationCase* c = cat.find(case_id);
    if (!c) {
        std::fprintf(stderr, "netlab-validate: no case '%s'\n", case_id.c_str());
        return 64;
    }
    std::vector<StatMapping> mappings;
    for (const auto& t : c->stats) {
        if (t.opnet_pattern.empty()) continue;
        mappings.push_back(StatMapping{t.opnet_pattern, t.key});
    }
    if (mappings.empty()) {
        std::fprintf(stderr, "netlab-validate: case '%s' declares no reference-side statistic patterns\n",
                     case_id.c_str());
        return 1;
    }
    std::vector<ExportDocument> docs;
    for (const auto& f : files) {
        auto d = load_export(f);
        if (!d) return die(d.error());
        docs.push_back(std::move(*d));
    }
    auto ref = build_reference(case_id, docs, mappings, c->window());
    if (!ref) return die(ref.error());
    if (out.empty()) out = reference_file(default_reference_root(), case_id, ReferenceKind::Opnet);
    if (auto r = save_reference(*ref, out); !r) return die(r.error());
    std::printf("wrote %s (%zu statistics, %zu runs)\n", out.string().c_str(), ref->entries.size(), docs.size());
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
    if (cmd == "-h" || cmd == "--help" || cmd == "help") {
        usage();
        return 0;
    }
    std::fprintf(stderr, "netlab-validate: unknown command '%s'\n", cmd.c_str());
    return usage();
}
