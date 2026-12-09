#pragma once
// Shared vocabulary of the CLI: exit codes, the command error type and the output streams a
// command writes to (injected so every command is testable in-process).
#include <expected>
#include <iosfwd>
#include <string>
#include <utility>

namespace netlab::cli {

// Exit codes. Documented in sim/docs/cli.md; every command uses the same table.
enum class ExitCode : int {
    Ok = 0,            // success
    Failed = 1,        // run or i/o failure (the work was attempted and did not finish)
    Usage = 2,         // bad command line (unknown option, missing/invalid value)
    BadModel = 3,      // model file missing, unreadable, malformed or semantically invalid
    RunError = 4,      // the simulation itself reported an error
    ResultsError = 5,  // results could not be written or read
};

inline int to_int(ExitCode c) { return static_cast<int>(c); }

struct CommandError {
    ExitCode code = ExitCode::Failed;
    std::string message;
};

template <class T>
using Result = std::expected<T, CommandError>;

inline std::unexpected<CommandError> fail(ExitCode c, std::string m) {
    return std::unexpected<CommandError>(CommandError{c, std::move(m)});
}

// Where a command writes. `out` carries the command's result (what a pipe consumes), `err`
// carries diagnostics and progress only. Nothing on `err` is ever part of the result.
struct Streams {
    std::ostream& out;
    std::ostream& err;
};

}  // namespace netlab::cli
