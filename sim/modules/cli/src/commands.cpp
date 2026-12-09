// Subcommand dispatch and the top-level help.
#include "netlab/cli/commands.hpp"

#include <array>
#include <ostream>
#include <string>

#include "netlab/cli/args.hpp"
#include "netlab/cli/format.hpp"

namespace netlab::cli {
namespace {

constexpr std::array<SubcommandInfo, 7> kSubcommands{{
    {"run", "run one simulation and write a results run directory"},
    {"batch", "run a seed sweep, sequentially or in parallel processes"},
    {"stats", "print or aggregate the statistics of run directories"},
    {"dump", "print a model file as JSON"},
    {"pack", "build a binary .nlm from a JSON model"},
    {"verify", "validate a model and report problems with their paths"},
    {"info", "list the models, statistics and distributions of this build"},
}};

}  // namespace

std::span<const SubcommandInfo> subcommands() { return kSubcommands; }

std::string usage_text() {
    std::string out =
        "usage: netlab <command> [options]\n"
        "\n"
        "commands:\n";
    std::size_t width = 0;
    for (const auto& s : kSubcommands) width = std::max(width, s.name.size());
    for (const auto& s : kSubcommands) {
        out += "  ";
        out += s.name;
        out.append(width - s.name.size() + 2, ' ');
        out += s.summary;
        out += '\n';
    }
    out +=
        "\n"
        "Run 'netlab <command> --help' for the options of one command.\n"
        "\n"
        "exit codes: 0 success, 1 failure, 2 usage error, 3 bad model, 4 run error,\n"
        "            5 results error. Progress and diagnostics go to standard error;\n"
        "            standard output carries only the result of the command.\n";
    return out;
}

ExitCode dispatch(std::span<const std::string_view> argv, const Registry& reg, Streams& io) {
    if (argv.empty()) {
        io.err << usage_text();
        return ExitCode::Usage;
    }
    const std::string_view cmd = argv.front();
    const auto rest = argv.subspan(1);
    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
        io.out << usage_text();
        return ExitCode::Ok;
    }
    if (cmd == "--version" || cmd == "version") {
        io.out << "netlab " << kVersion << '\n';
        return ExitCode::Ok;
    }
    if (cmd == "run") return cmd_run(rest, reg, io);
    if (cmd == "batch") return cmd_batch(rest, reg, io);
    if (cmd == "stats") return cmd_stats(rest, reg, io);
    if (cmd == "dump") return cmd_dump(rest, reg, io);
    if (cmd == "pack") return cmd_pack(rest, reg, io);
    if (cmd == "verify") return cmd_verify(rest, reg, io);
    if (cmd == "info") return cmd_info(rest, reg, io);
    io.err << "netlab: unknown command '" << cmd << "'\n" << usage_text();
    return ExitCode::Usage;
}

}  // namespace netlab::cli
