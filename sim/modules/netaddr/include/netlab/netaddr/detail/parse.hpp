#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "netlab/netaddr/error.hpp"

namespace netlab::netaddr::detail {

constexpr bool is_digit(char c) { return c >= '0' && c <= '9'; }

// -1 when c is not a hexadecimal digit.
constexpr int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Strict unsigned decimal: 1..max_digits digits, no sign, no whitespace, and no leading zero
// unless the number is exactly "0" (so "01" is rejected: it would be ambiguous with octal).
// On success pos points just past the last digit.
constexpr Result<std::uint64_t> parse_dec(std::string_view s, std::size_t& pos, unsigned max_digits,
                                          std::uint64_t max_value) {
    const std::size_t start = pos;
    if (pos >= s.size() || !is_digit(s[pos])) return fail(Errc::invalid_syntax, pos);
    if (s[pos] == '0' && pos + 1 < s.size() && is_digit(s[pos + 1])) return fail(Errc::invalid_syntax, pos);
    std::uint64_t v = 0;
    while (pos < s.size() && is_digit(s[pos])) {
        if (pos - start >= max_digits) return fail(Errc::out_of_range, pos);
        v = v * 10 + static_cast<std::uint64_t>(s[pos] - '0');
        ++pos;
    }
    if (v > max_value) return fail(Errc::out_of_range, start);
    return v;
}

// Exactly `digits` hexadecimal digits at pos.
constexpr Result<std::uint64_t> parse_hex_exact(std::string_view s, std::size_t& pos, unsigned digits) {
    std::uint64_t v = 0;
    for (unsigned i = 0; i < digits; ++i) {
        if (pos >= s.size()) return fail(Errc::truncated, pos);
        const int d = hex_value(s[pos]);
        if (d < 0) return fail(Errc::invalid_syntax, pos);
        v = (v << 4) | static_cast<std::uint64_t>(d);
        ++pos;
    }
    return v;
}

}  // namespace netlab::netaddr::detail
