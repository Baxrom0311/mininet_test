#pragma once
// Error vocabulary of the validation harness.
#include <expected>
#include <string>
#include <utility>

namespace netlab::validate {

enum class Errc {
    InvalidArgument,  // bad case definition / bad CLI argument
    NotFound,         // unknown case, statistic or reference entry
    Io,               // file or directory could not be read/written
    Parse,            // malformed reference or OPNET export file
    Run,              // our simulator reported an error during a run
    Statistic,        // the requested statistic is missing from a run's results
    Unavailable,      // external resource (the OPNET VM) cannot be reached
};

const char* to_string(Errc c);

struct Error {
    Errc code = Errc::InvalidArgument;
    std::string message;
    std::string to_string() const;
};

template <class T>
using Result = std::expected<T, Error>;

inline std::unexpected<Error> fail(Errc c, std::string m) {
    return std::unexpected<Error>(Error{c, std::move(m)});
}

}  // namespace netlab::validate
