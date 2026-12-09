// `netlab dump`, `netlab pack`, `netlab verify`: the model-file side of the tool.
//
// dump/pack are the nlmdump/nlmpack behaviour, built on the same netlab_model_json codec rather
// than reimplemented, so the three programs cannot drift apart.
#include <array>
#include <fstream>
#include <iterator>
#include <ostream>
#include <string>
#include <vector>

#include "json_codec.hpp"
#include "netlab/cli/commands.hpp"
#include "netlab/cli/format.hpp"
#include "netlab/cli/json.hpp"
#include "netlab/cli/run.hpp"
#include "netlab/model/io.hpp"

namespace netlab::cli {
namespace {

constexpr std::array<OptionSpec, 3> kDumpOptions{{
    {"out", ArgType::Value, "FILE", "write to FILE instead of standard output"},
    {"indent", ArgType::Value, "N", "JSON indentation (default 2, 0 = one line)"},
    {"help", ArgType::Flag, "", "show this help"},
}};

constexpr std::array<OptionSpec, 2> kPackOptions{{
    {"out", ArgType::Value, "FILE", "output .nlm file (required)"},
    {"help", ArgType::Flag, "", "show this help"},
}};

constexpr std::array<OptionSpec, 3> kVerifyOptions{{
    {"strict", ArgType::Flag, "", "treat warnings as problems too"},
    {"format", ArgType::Value, "F", "output format: text (default), csv or json"},
    {"help", ArgType::Flag, "", "show this help"},
}};

Result<void> write_out(const std::string& path, const std::string& text, Streams& io) {
    if (path.empty()) {
        io.out << text;
        return {};
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return fail(ExitCode::Failed, path + ": cannot open for writing");
    f << text;
    f.flush();
    if (!f) return fail(ExitCode::Failed, path + ": write error");
    return {};
}

struct Problem {
    std::string severity;  // "error" | "warning"
    std::string path;
    std::string message;
};

std::vector<Problem> registry_problems(const model::Model& m, const Registry& reg) {
    std::vector<Problem> out;
    for (std::size_t i = 0; i < m.node_models.size(); ++i) {
        const auto& nm = m.node_models[i];
        for (std::size_t k = 0; k < nm.modules.size(); ++k) {
            const auto& mod = nm.modules[k];
            const std::string path =
                "node_models[" + fmt_u64(i) + "].modules[" + fmt_u64(k) + "]";
            if (mod.process_model.empty()) {
                if (mod.kind == model::ModuleKind::Processor)
                    out.push_back({"error", path + ".process_model", "processor module without a process model"});
                continue;
            }
            const ProcessModelInfo* info = reg.find_process_model(mod.process_model);
            if (!info) {
                out.push_back({"error", path + ".process_model",
                               "process model '" + mod.process_model +
                                   "' is not registered in this build (netlab info lists what is)"});
            } else if (!info->factory) {
                out.push_back({"error", path + ".process_model",
                               "process model '" + mod.process_model + "' is registered without a factory"});
            }
        }
    }
    // A loaded model always has a positive duration in every scenario (the .nlm validator
    // enforces it), so the only duration a run can be missing is the one of a model that has no
    // scenario at all.
    if (m.scenarios.empty())
        out.push_back({"warning", "scenarios", "the model has no scenario: 'netlab run' needs --duration"});
    for (std::size_t i = 0; i < m.nodes.size(); ++i) {
        const auto& node = m.nodes[i];
        bool has_model = false;
        for (const auto& nm : m.node_models) has_model = has_model || nm.name == node.node_model;
        if (!has_model)
            out.push_back({"error", "nodes[" + fmt_u64(i) + "].node_model",
                           "unknown node model '" + node.node_model + "'"});
    }
    return out;
}

}  // namespace

ExitCode cmd_dump(std::span<const std::string_view> argv, const Registry&, Streams& io) {
    auto args = parse_args(argv, kDumpOptions);
    if (!args) {
        io.err << "netlab dump: " << args.error().message << "\nTry 'netlab dump --help'.\n";
        return ExitCode::Usage;
    }
    if (args->has("help")) {
        io.out << "usage: netlab dump <model.nlm> [--out FILE] [--indent N]\n\n"
                  "Prints a model as deterministic JSON (the nlmdump codec: a dump/pack round trip\n"
                  "reproduces the canonical .nlm bytes exactly).\n\noptions:\n"
               << format_options(kDumpOptions) << "\nexit codes: 0 ok, 1 write error, 2 usage, 3 bad model.\n";
        return ExitCode::Ok;
    }
    if (args->positionals().size() != 1) {
        io.err << "netlab dump: expected exactly one model file\nTry 'netlab dump --help'.\n";
        return ExitCode::Usage;
    }
    int indent = 2;
    if (auto v = args->value("indent")) {
        auto n = parse_u32(*v);
        if (!n || *n > 8) {
            io.err << "netlab dump: --indent must be between 0 and 8\n";
            return ExitCode::Usage;
        }
        indent = static_cast<int>(*n);
    }
    auto m = load_model_path(std::string(args->positionals().front()));
    if (!m) {
        io.err << "netlab dump: " << m.error().message << '\n';
        return m.error().code;
    }
    const std::string text = model::json::to_json(*m, indent) + "\n";
    if (auto r = write_out(args->value("out").value_or(std::string()), text, io); !r) {
        io.err << "netlab dump: " << r.error().message << '\n';
        return r.error().code;
    }
    return ExitCode::Ok;
}

ExitCode cmd_pack(std::span<const std::string_view> argv, const Registry&, Streams& io) {
    auto args = parse_args(argv, kPackOptions);
    if (!args) {
        io.err << "netlab pack: " << args.error().message << "\nTry 'netlab pack --help'.\n";
        return ExitCode::Usage;
    }
    if (args->has("help")) {
        io.out << "usage: netlab pack <model.json> --out <model.nlm>\n\n"
                  "Validates a JSON model and writes the canonical binary .nlm (the nlmpack codec).\n\noptions:\n"
               << format_options(kPackOptions) << "\nexit codes: 0 ok, 2 usage, 3 bad model.\n";
        return ExitCode::Ok;
    }
    if (args->positionals().size() != 1) {
        io.err << "netlab pack: expected exactly one JSON model file\nTry 'netlab pack --help'.\n";
        return ExitCode::Usage;
    }
    const auto out = args->value("out");
    if (!out || out->empty()) {
        io.err << "netlab pack: --out FILE is required\n";
        return ExitCode::Usage;
    }
    const std::string in(args->positionals().front());
    std::ifstream f(in, std::ios::binary);
    if (!f) {
        io.err << "netlab pack: " << in << ": cannot read file\n";
        return ExitCode::BadModel;
    }
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto m = model::json::from_json(text);
    if (!m) {
        io.err << "netlab pack: " << in << ": " << m.error().to_string() << '\n';
        return ExitCode::BadModel;
    }
    if (auto w = model::write_file(*m, *out); !w) {
        io.err << "netlab pack: " << w.error().to_string() << '\n';
        return w.error().code == model::ErrorCode::Io ? ExitCode::Failed : ExitCode::BadModel;
    }
    return ExitCode::Ok;
}

ExitCode cmd_verify(std::span<const std::string_view> argv, const Registry& reg, Streams& io) {
    auto args = parse_args(argv, kVerifyOptions);
    if (!args) {
        io.err << "netlab verify: " << args.error().message << "\nTry 'netlab verify --help'.\n";
        return ExitCode::Usage;
    }
    if (args->has("help")) {
        io.out << "usage: netlab verify <model.nlm|model.json> [--strict] [--format F]\n\n"
                  "Validates a model file and reports every problem with the path of the offending\n"
                  "field. Besides the format's own validation it checks that every process model the\n"
                  "model names is registered in this build and can be instantiated.\n\noptions:\n"
               << format_options(kVerifyOptions)
               << "\nexit codes: 0 no problems (warnings only), 2 usage, 3 the model is unusable.\n";
        return ExitCode::Ok;
    }
    if (args->positionals().size() != 1) {
        io.err << "netlab verify: expected exactly one model file\nTry 'netlab verify --help'.\n";
        return ExitCode::Usage;
    }
    OutputFormat format = OutputFormat::Text;
    if (auto v = args->value("format"); v && !parse_output_format(*v, format)) {
        io.err << "netlab verify: --format must be text, csv or json\n";
        return ExitCode::Usage;
    }
    const std::string path(args->positionals().front());
    auto m = load_model_path(path);
    if (!m) {
        // The loader/validator message already carries the field path.
        if (format == OutputFormat::Json) {
            JsonWriter j;
            j.begin_object();
            j.member("model", path);
            j.member("valid", false);
            j.begin_array("problems");
            j.begin_object();
            j.member("severity", "error");
            j.member("path", "");
            j.member("message", m.error().message);
            j.end_object();
            j.end_array();
            j.end_object();
            io.out << j.str();
        } else {
            io.out << "error: " << m.error().message << '\n';
        }
        // An unusable path is a usage error; an unusable *model* is a model error.
        return m.error().code == ExitCode::Usage ? ExitCode::Usage : ExitCode::BadModel;
    }

    const auto problems = registry_problems(*m, reg);
    std::size_t errors = 0, warnings = 0;
    for (const auto& p : problems) (p.severity == "error" ? errors : warnings)++;
    const bool bad = errors > 0 || (args->has("strict") && warnings > 0);

    if (format == OutputFormat::Json) {
        JsonWriter j;
        j.begin_object();
        j.member("model", path);
        j.member("name", m->name);
        j.member("valid", !bad);
        j.member("nodes", static_cast<std::uint64_t>(m->nodes.size()));
        j.member("links", static_cast<std::uint64_t>(m->links.size()));
        j.member("scenarios", static_cast<std::uint64_t>(m->scenarios.size()));
        j.member("errors", static_cast<std::uint64_t>(errors));
        j.member("warnings", static_cast<std::uint64_t>(warnings));
        j.begin_array("problems");
        for (const auto& p : problems) {
            j.begin_object();
            j.member("severity", p.severity);
            j.member("path", p.path);
            j.member("message", p.message);
            j.end_object();
        }
        j.end_array();
        j.end_object();
        io.out << j.str();
    } else if (format == OutputFormat::Csv) {
        const std::vector<std::string> header{"severity", "path", "message"};
        io.out << csv_row(header);
        for (const auto& p : problems) io.out << csv_row(std::vector<std::string>{p.severity, p.path, p.message});
    } else {
        for (const auto& p : problems) io.out << p.severity << ": " << p.path << ": " << p.message << '\n';
        io.out << (bad ? "invalid" : "ok") << ": " << path << " (" << fmt_u64(m->nodes.size()) << " nodes, "
               << fmt_u64(m->links.size()) << " links, " << fmt_u64(m->scenarios.size()) << " scenarios, "
               << fmt_u64(errors) << " errors, " << fmt_u64(warnings) << " warnings)\n";
    }
    return bad ? ExitCode::BadModel : ExitCode::Ok;
}

}  // namespace netlab::cli
