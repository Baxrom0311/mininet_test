#pragma once
// Subcommand dispatch. `main()` is a three-line wrapper around dispatch(), so every command is
// testable in-process with captured streams and without touching the real argv.
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/cli/args.hpp"
#include "netlab/cli/common.hpp"
#include "netlab/cli/registry.hpp"

namespace netlab::cli {

// Tool version, printed by `netlab version`. Bumped by hand with the CLI's own contract.
inline constexpr std::string_view kVersion = "0.1";

// argv WITHOUT the program name. Returns the process exit code.
ExitCode dispatch(std::span<const std::string_view> argv, const Registry& reg, Streams& io);

// Individual commands (argv without the program name and without the subcommand).
ExitCode cmd_run(std::span<const std::string_view> argv, const Registry& reg, Streams& io);
ExitCode cmd_batch(std::span<const std::string_view> argv, const Registry& reg, Streams& io);
ExitCode cmd_stats(std::span<const std::string_view> argv, const Registry& reg, Streams& io);
ExitCode cmd_dump(std::span<const std::string_view> argv, const Registry& reg, Streams& io);
ExitCode cmd_pack(std::span<const std::string_view> argv, const Registry& reg, Streams& io);
ExitCode cmd_verify(std::span<const std::string_view> argv, const Registry& reg, Streams& io);
ExitCode cmd_info(std::span<const std::string_view> argv, const Registry& reg, Streams& io);

// The top-level usage text and the list of subcommands (also used by `netlab help`).
std::string usage_text();
struct SubcommandInfo {
    std::string_view name;
    std::string_view summary;
};
std::span<const SubcommandInfo> subcommands();

}  // namespace netlab::cli
