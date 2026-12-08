#pragma once
#include <array>
#include <compare>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "netlab/netaddr/detail/parse.hpp"
#include "netlab/netaddr/detail/small_string.hpp"
#include "netlab/netaddr/error.hpp"
#include "netlab/netaddr/hash.hpp"

namespace netlab::netaddr {

// IEEE 802 48-bit MAC address, stored in transmission (big-endian) byte order.
class MacAddress {
public:
    using Bytes = std::array<std::uint8_t, 6>;
    enum class Style : std::uint8_t {
        colon,        // 00:1a:2b:3c:4d:5e (default)
        colon_upper,  // 00:1A:2B:3C:4D:5E
        dash,         // 00-1a-2b-3c-4d-5e
        dash_upper,   // 00-1A-2B-3C-4D-5E
        cisco,        // 001a.2b3c.4d5e
        bare,         // 001a2b3c4d5e
    };

    constexpr MacAddress() = default;
    constexpr explicit MacAddress(const Bytes& b) : b_(b) {}
    constexpr MacAddress(std::uint8_t a0, std::uint8_t a1, std::uint8_t a2, std::uint8_t a3, std::uint8_t a4,
                         std::uint8_t a5)
        : b_{a0, a1, a2, a3, a4, a5} {}

    // Low 48 bits of v, most significant byte first.
    static constexpr MacAddress from_uint64(std::uint64_t v) {
        Bytes b{};
        for (std::size_t i = 6; i-- > 0;) {
            b[i] = static_cast<std::uint8_t>(v & 0xFF);
            v >>= 8;
        }
        return MacAddress{b};
    }
    static constexpr MacAddress broadcast() { return MacAddress{Bytes{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}}; }
    static constexpr MacAddress zero() { return MacAddress{}; }

    constexpr const Bytes& bytes() const { return b_; }
    constexpr std::uint64_t to_uint64() const {
        std::uint64_t v = 0;
        for (auto x : b_) v = (v << 8) | x;
        return v;
    }

    constexpr bool is_zero() const { return to_uint64() == 0; }
    constexpr bool is_broadcast() const { return to_uint64() == 0xFFFFFFFFFFFFULL; }
    // I/G bit (LSB of the first byte). Broadcast is a multicast address.
    constexpr bool is_multicast() const { return (b_[0] & 0x01) != 0; }
    constexpr bool is_unicast() const { return !is_multicast(); }
    // U/L bit (second LSB of the first byte).
    constexpr bool is_locally_administered() const { return (b_[0] & 0x02) != 0; }
    constexpr bool is_universally_administered() const { return !is_locally_administered(); }
    // Upper 24 bits (organisationally unique identifier) and the lower 24 NIC-specific bits.
    constexpr std::uint32_t oui() const {
        return (static_cast<std::uint32_t>(b_[0]) << 16) | (static_cast<std::uint32_t>(b_[1]) << 8) | b_[2];
    }
    constexpr std::uint32_t nic_specific() const {
        return (static_cast<std::uint32_t>(b_[3]) << 16) | (static_cast<std::uint32_t>(b_[4]) << 8) | b_[5];
    }

    // Accepted forms (case-insensitive hex, nothing else): six 2-digit groups separated by ':'
    // or by '-' (one separator kind per address), three 4-digit groups separated by '.', or
    // twelve bare hex digits.
    static constexpr Result<MacAddress> parse(std::string_view s) {
        Bytes b{};
        std::size_t pos = 0;
        if (s.size() == 17 && (s[2] == ':' || s[2] == '-')) {
            const char sep = s[2];
            for (std::size_t i = 0; i < 6; ++i) {
                if (i > 0) {
                    if (s[pos] != sep) return fail(Errc::invalid_syntax, pos);
                    ++pos;
                }
                auto v = detail::parse_hex_exact(s, pos, 2);
                if (!v) return std::unexpected(v.error());
                b[i] = static_cast<std::uint8_t>(*v);
            }
            return MacAddress{b};
        }
        if (s.size() == 14 && s[4] == '.') {
            for (std::size_t i = 0; i < 3; ++i) {
                if (i > 0) {
                    if (s[pos] != '.') return fail(Errc::invalid_syntax, pos);
                    ++pos;
                }
                auto v = detail::parse_hex_exact(s, pos, 4);
                if (!v) return std::unexpected(v.error());
                b[2 * i] = static_cast<std::uint8_t>(*v >> 8);
                b[2 * i + 1] = static_cast<std::uint8_t>(*v & 0xFF);
            }
            return MacAddress{b};
        }
        if (s.size() == 12) {
            for (std::size_t i = 0; i < 6; ++i) {
                auto v = detail::parse_hex_exact(s, pos, 2);
                if (!v) return std::unexpected(v.error());
                b[i] = static_cast<std::uint8_t>(*v);
            }
            return MacAddress{b};
        }
        if (s.size() < 12) return fail(Errc::truncated, s.size());
        if (s.size() > 17) return fail(Errc::trailing_data, 17);
        return fail(Errc::invalid_syntax, 0);
    }

    constexpr SmallString<17> to_chars(Style st = Style::colon) const {
        SmallString<17> out;
        const bool upper = st == Style::colon_upper || st == Style::dash_upper;
        if (st == Style::cisco) {
            for (std::size_t i = 0; i < 3; ++i) {
                if (i > 0) out.push('.');
                out.hex((static_cast<std::uint64_t>(b_[2 * i]) << 8) | b_[2 * i + 1], 4);
            }
            return out;
        }
        for (std::size_t i = 0; i < 6; ++i) {
            if (i > 0 && st != Style::bare) out.push(st == Style::dash || st == Style::dash_upper ? '-' : ':');
            out.hex(b_[i], 2, upper);
        }
        return out;
    }
    std::string to_string(Style st = Style::colon) const { return to_chars(st).str(); }

    constexpr std::uint64_t stable_hash() const { return StableHash{'M'}.bytes(b_).finish(); }
    constexpr auto operator<=>(const MacAddress&) const = default;

private:
    Bytes b_{};
};

}  // namespace netlab::netaddr

// Format spec: "" or "c" colon lowercase (default), "C" colon uppercase, "d"/"D" dash,
// "." Cisco dotted, "b" bare hex.
template <>
struct std::formatter<netlab::netaddr::MacAddress> {
    netlab::netaddr::MacAddress::Style style = netlab::netaddr::MacAddress::Style::colon;

    constexpr auto parse(std::format_parse_context& ctx) {
        using S = netlab::netaddr::MacAddress::Style;
        auto it = ctx.begin();
        if (it != ctx.end() && *it != '}') {
            switch (*it) {
                case 'c': style = S::colon; break;
                case 'C': style = S::colon_upper; break;
                case 'd': style = S::dash; break;
                case 'D': style = S::dash_upper; break;
                case '.': style = S::cisco; break;
                case 'b': style = S::bare; break;
                default: throw std::format_error("bad MacAddress format spec");
            }
            ++it;
        }
        if (it != ctx.end() && *it != '}') throw std::format_error("bad MacAddress format spec");
        return it;
    }
    template <class Ctx>
    auto format(const netlab::netaddr::MacAddress& m, Ctx& ctx) const {
        auto s = m.to_chars(style);
        return std::format_to(ctx.out(), "{}", s.view());
    }
};
