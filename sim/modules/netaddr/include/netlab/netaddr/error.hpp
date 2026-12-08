#pragma once
#include <cstddef>
#include <expected>
#include <string_view>

namespace netlab::netaddr {

// Strict text parsers never throw and never accept anything outside the documented grammar.
enum class ParseErrc {
    empty,                // no input
    invalid_character,    // a character that cannot appear at this position
    out_of_range,         // a numeric component is too large
    too_short,            // fewer components than the form requires
    too_long,             // more components / trailing garbage
    bad_separator,        // a separator at an impossible position (e.g. "1..2", ":::")
    bad_prefix_length,    // "/len" missing, non-numeric or larger than the address width
    host_bits_set,        // prefix text has bits set beyond its length
    non_contiguous_mask,  // dotted mask like 255.0.255.0
    unsupported_form,     // syntactically plausible but not accepted (e.g. zone id "%eth0")
};

struct ParseError {
    ParseErrc code;
    std::size_t offset;  // byte offset into the input where the problem was detected
    constexpr bool operator==(const ParseError&) const = default;
};

template <class T>
using Parsed = std::expected<T, ParseError>;

constexpr std::unexpected<ParseError> parse_fail(ParseErrc c, std::size_t offset) {
    return std::unexpected<ParseError>(ParseError{c, offset});
}

constexpr std::string_view to_string(ParseErrc c) {
    switch (c) {
        case ParseErrc::empty: return "empty";
        case ParseErrc::invalid_character: return "invalid character";
        case ParseErrc::out_of_range: return "out of range";
        case ParseErrc::too_short: return "too short";
        case ParseErrc::too_long: return "too long";
        case ParseErrc::bad_separator: return "bad separator";
        case ParseErrc::bad_prefix_length: return "bad prefix length";
        case ParseErrc::host_bits_set: return "host bits set";
        case ParseErrc::non_contiguous_mask: return "non-contiguous mask";
        case ParseErrc::unsupported_form: return "unsupported form";
    }
    return "?";
}

}  // namespace netlab::netaddr
