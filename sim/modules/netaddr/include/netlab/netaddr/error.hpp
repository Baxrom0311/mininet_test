#pragma once
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>

namespace netlab::netaddr {

// Error vocabulary shared by every parser and codec in this module. The error carries a
// position (character index for text, byte index for wire data) instead of a message so that
// it stays usable in constant expressions and never allocates.
enum class Errc : std::uint8_t {
    invalid_syntax,    // text does not follow the grammar of the type
    out_of_range,      // a number is well formed but too large for its field
    trailing_data,     // the value was complete but more characters followed
    truncated,         // input ended before the value/header was complete
    bad_version,       // version nibble is not the one the codec handles
    bad_length,        // a length field contradicts the available bytes
    bad_checksum,      // checksum verification failed
    unsupported,       // well formed but outside what this codec models
    invalid_argument,  // a caller-supplied field cannot be encoded
};

struct Error {
    Errc code{};
    std::uint32_t pos = 0;
    constexpr bool operator==(const Error&) const = default;
};

template <class T>
using Result = std::expected<T, Error>;
using Status = std::expected<void, Error>;

constexpr std::unexpected<Error> fail(Errc c, std::size_t pos = 0) {
    return std::unexpected<Error>(Error{c, static_cast<std::uint32_t>(pos)});
}

constexpr std::string_view to_string(Errc c) {
    switch (c) {
        case Errc::invalid_syntax: return "invalid syntax";
        case Errc::out_of_range: return "out of range";
        case Errc::trailing_data: return "trailing data";
        case Errc::truncated: return "truncated";
        case Errc::bad_version: return "bad version";
        case Errc::bad_length: return "bad length";
        case Errc::bad_checksum: return "bad checksum";
        case Errc::unsupported: return "unsupported";
        case Errc::invalid_argument: return "invalid argument";
    }
    return "unknown";
}

}  // namespace netlab::netaddr
