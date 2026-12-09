// `netlab info`: what this build can simulate - the registered node, process and link models,
// the statistics those process models declare, and the distributions the rng module accepts.
#include <array>
#include <ostream>
#include <string>
#include <vector>

#include "netlab/cli/commands.hpp"
#include "netlab/cli/format.hpp"
#include "netlab/cli/json.hpp"

namespace netlab::cli {
namespace {

constexpr std::array<OptionSpec, 4> kInfoOptions{{
    {"what", ArgType::Value, "KIND", "one of: all (default), processes, nodes, links, statistics, distributions"},
    {"fsm", ArgType::Value, "MODEL", "print the FSM table of one process model as JSON"},
    {"format", ArgType::Value, "F", "output format: text (default), csv or json"},
    {"help", ArgType::Flag, "", "show this help"},
}};

std::string info_help() {
    std::string out =
        "usage: netlab info [--what KIND] [--fsm MODEL] [--format F]\n"
        "\n"
        "Lists the models this build of netlab can instantiate. Protocol modules add themselves\n"
        "through the plugin registry (see sim/docs/cli.md), so the listing grows with the build\n"
        "without any change to the CLI. Everything is sorted by name.\n"
        "\n"
        "options:\n";
    out += format_options(kInfoOptions);
    out += "\nexit codes: 0 ok, 2 usage, 3 unknown process model for --fsm.\n";
    return out;
}

void emit(OutputFormat format, std::string_view section, std::span<const std::string> header,
          std::span<const std::vector<std::string>> rows, Streams& io, bool with_heading) {
    switch (format) {
        case OutputFormat::Text:
            if (with_heading) io.out << section << ":\n";
            io.out << text_table(header, rows);
            if (with_heading) io.out << '\n';
            break;
        case OutputFormat::Csv:
            for (const auto& r : rows) {
                std::vector<std::string> row{std::string(section)};
                row.insert(row.end(), r.begin(), r.end());
                io.out << csv_row(row);
            }
            break;
        case OutputFormat::Json:
            break;  // handled by the caller
    }
}

std::vector<std::string> csv_header(std::string_view first, std::span<const std::string> header) {
    std::vector<std::string> out{std::string(first)};
    out.insert(out.end(), header.begin(), header.end());
    return out;
}

struct Section {
    std::string name;
    std::vector<std::string> header;
    std::vector<std::vector<std::string>> rows;
};

std::vector<Section> collect(const Registry& reg, const std::string& what) {
    std::vector<Section> out;
    const bool all = what == "all";
    if (all || what == "processes") {
        Section s{"process_models", {"name", "provider", "runnable", "attributes", "statistics", "description"}, {}};
        for (const auto* p : reg.process_models())
            s.rows.push_back({p->name, p->provider, p->factory ? "yes" : "no",
                              fmt_u64(p->attributes.size()), fmt_u64(p->statistics.size()), p->description});
        out.push_back(std::move(s));
    }
    if (all || what == "nodes") {
        Section s{"node_models", {"name", "provider", "description"}, {}};
        for (const auto* p : reg.node_models()) s.rows.push_back({p->name, p->provider, p->description});
        out.push_back(std::move(s));
    }
    if (all || what == "links") {
        Section s{"link_models", {"name", "provider", "description"}, {}};
        for (const auto* p : reg.link_models()) s.rows.push_back({p->name, p->provider, p->description});
        out.push_back(std::move(s));
    }
    if (all || what == "statistics") {
        Section s{"statistics", {"process_model", "name", "units", "description"}, {}};
        for (const auto& e : reg.statistics())
            s.rows.push_back({e.process_model, e.stat.name, e.stat.units, e.stat.description});
        out.push_back(std::move(s));
    }
    if (all || what == "distributions") {
        Section s{"distributions", {"name", "signature", "description", "opnet"}, {}};
        for (const auto* p : reg.distributions())
            s.rows.push_back({p->name, p->signature, p->description, p->opnet_note});
        out.push_back(std::move(s));
    }
    return out;
}

void emit_json(const Registry& reg, const std::vector<Section>& sections, Streams& io) {
    JsonWriter j;
    j.begin_object();
    for (const auto& s : sections) {
        j.begin_array(s.name);
        for (const auto& r : s.rows) {
            j.begin_object();
            for (std::size_t c = 0; c < s.header.size(); ++c)
                j.member(s.header[c], c < r.size() ? r[c] : std::string());
            j.end_object();
        }
        j.end_array();
    }
    j.begin_array("problems");
    for (const auto& p : reg.problems()) j.value(p);
    j.end_array();
    j.end_object();
    io.out << j.str();
}

}  // namespace

ExitCode cmd_info(std::span<const std::string_view> argv, const Registry& reg, Streams& io) {
    auto args = parse_args(argv, kInfoOptions);
    if (!args) {
        io.err << "netlab info: " << args.error().message << "\nTry 'netlab info --help'.\n";
        return ExitCode::Usage;
    }
    if (args->has("help")) {
        io.out << info_help();
        return ExitCode::Ok;
    }
    if (!args->positionals().empty()) {
        io.err << "netlab info: unexpected argument '" << args->positionals().front() << "'\n";
        return ExitCode::Usage;
    }
    OutputFormat format = OutputFormat::Text;
    if (auto v = args->value("format"); v && !parse_output_format(*v, format)) {
        io.err << "netlab info: --format must be text, csv or json\n";
        return ExitCode::Usage;
    }

    if (auto model_name = args->value("fsm")) {
        const ProcessModelInfo* info = reg.find_process_model(*model_name);
        if (!info) {
            io.err << "netlab info: no process model '" << *model_name << "' in this build\n";
            return ExitCode::BadModel;
        }
        if (!info->fsm_json) {
            io.err << "netlab info: process model '" << *model_name << "' has no FSM table\n";
            return ExitCode::BadModel;
        }
        io.out << info->fsm_json();
        if (!io.out.good()) return ExitCode::Failed;
        io.out << '\n';
        return ExitCode::Ok;
    }

    const std::string what = args->value("what").value_or(std::string("all"));
    static constexpr std::string_view kKinds[] = {"all", "processes", "nodes", "links", "statistics", "distributions"};
    bool known = false;
    for (const auto k : kKinds) known = known || k == what;
    if (!known) {
        io.err << "netlab info: --what must be one of all, processes, nodes, links, statistics, distributions\n";
        return ExitCode::Usage;
    }

    const auto sections = collect(reg, what);
    if (format == OutputFormat::Json) {
        emit_json(reg, sections, io);
        return ExitCode::Ok;
    }
    if (format == OutputFormat::Csv) {
        // One flat table; the first column names the section the row belongs to.
        for (const auto& s : sections) {
            io.out << csv_row(csv_header("section", s.header));
            emit(format, s.name, s.header, s.rows, io, false);
        }
        for (const auto& p : reg.problems()) io.out << csv_row(std::vector<std::string>{"problem", p});
        return ExitCode::Ok;
    }
    const bool headings = sections.size() > 1;
    for (const auto& s : sections) emit(format, s.name, s.header, s.rows, io, headings);
    for (const auto& p : reg.problems()) io.out << "problem: " << p << '\n';
    return ExitCode::Ok;
}

}  // namespace netlab::cli
