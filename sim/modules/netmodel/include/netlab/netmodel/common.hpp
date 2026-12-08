#pragma once
// Shared vocabulary of the netmodel module: error type, dense indices.
#include <cstdint>
#include <expected>
#include <string>

namespace netlab::netmodel {

enum class Errc {
    InvalidArgument,
    UnknownName,
    Duplicate,
    Topology,  // inconsistent graph (missing channel, endpoint of wrong kind, ...)
    Kernel,    // kernel refused (partition / lookahead violation)
    Model,     // .nlm content cannot be instantiated
    Results,   // results writer failure
};

struct Error {
    Errc code = Errc::InvalidArgument;
    std::string message;
};

template <class T>
using Result = std::expected<T, Error>;

inline std::unexpected<Error> fail(Errc c, std::string m) { return std::unexpected<Error>(Error{c, std::move(m)}); }

using NodeIndex = std::uint32_t;
using ModuleIndex = std::uint32_t;
using LinkIndex = std::uint32_t;
inline constexpr std::uint32_t kNone = 0xFFFFFFFFu;

}  // namespace netlab::netmodel
