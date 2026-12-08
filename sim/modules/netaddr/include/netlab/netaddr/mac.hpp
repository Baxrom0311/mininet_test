#pragma once
#include <array>
#include <compare>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "netlab/netaddr/error.hpp"
#include "netlab/netaddr/hash.hpp"

namespace netlab::netaddr {

// IEEE 802 48-bit MAC address (EUI-48). Stored as six bytes in transmission order.
class MacAddress {
public:
    using Bytes = std::array<std::uint8_t, 6>;
    static constexpr unsigned bits = 48;

    constexpr MacAddress() = default;
    constexpr explicit MacAddress(const Bytes& b) : b_(b) {}
    constexpr MacAddress(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d, std::uint8_t e, std::uint8_t f)
        : b_{a, b, c, d, e, f} {}

    // Low 48 bits of v, most significant byte first.
    static constexpr MacAddress from_uint64(std::uint64_t v) {
        return MacAddress{static_cast<std::uint8_t>(v >> 40), static_cast<std::uint8_t>(v >> 32),
                          static_cast<std::uint8_t>(v >> 24), static_cast<std::uint8_t>(v >> 16),
                          static_cast<std::uint8_t>(v >> 8),  static_cast<std::uint8_t>(v)};
    }
    constexpr std::uint64_t to_uint64() const {
        std::uint64_t v = 0;
        for (auto b : b_) v = (v << 8) | b;
        return v;
    }
    constexpr const Bytes& bytes() const { return b_; }

    static constexpr MacAddress broadcast() { return MacAddress{0xff, 0xff, 0xff, 0xff, 0xff, 0xff}; }
    static constexpr MacAddress zero() { return MacAddress{}; }

    // Accepted forms (strict, exactly one of): "aa:bb:cc:dd:ee:ff", "aa-bb-cc-dd-ee-ff",
    // "aabb.ccdd.eeff" (Cisco), "aabbccddeeff" (bare). Hex digits in either case; every group must
    // have its full width (two or four digits); no surrounding whitespace.
    static Parsed<MacAddress> parse(std::string_view s);

    // sep ':' or '-' gives six two-digit groups; '.' gives three four-digit groups; '\0' gives no separator.
    std::string to_string(char sep = ':', bool upper = false) const;

    constexpr bool is_broadcast() const { return *this == broadcast(); }
    constexpr bool is_zero() const { return *this == zero(); }
    // I/G bit (LSB of the first byte). Broadcast counts as multicast.
    constexpr bool is_multicast() const { return (b_[0] & 0x01) != 0; }
    constexpr bool is_unicast() const { return !is_multicast(); }
    // U/L bit (second-lowest bit of the first byte).
    constexpr bool is_locally_administered() const { return (b_[0] & 0x02) != 0; }
    constexpr bool is_universally_administered() const { return !is_locally_administered(); }
    // Organisationally Unique Identifier: first three bytes as a 24-bit number.
    constexpr std::uint32_t oui() const {
        return (static_cast<std::uint32_t>(b_[0]) << 16) | (static_cast<std::uint32_t>(b_[1]) << 8) | b_[2];
    }
    // Low 24 bits (NIC specific part).
    constexpr std::uint32_t nic() const {
        return (static_cast<std::uint32_t>(b_[3]) << 16) | (static_cast<std::uint32_t>(b_[4]) << 8) | b_[5];
    }
    // 01:00:5e:xx:xx:xx (IPv4 multicast) and 33:33:xx:xx:xx:xx (IPv6 multicast) group ranges.
    constexpr bool is_ipv4_multicast_group() const { return b_[0] == 0x01 && b_[1] == 0x00 && b_[2] == 0x5e && (b_[3] & 0x80) == 0; }
    constexpr bool is_ipv6_multicast_group() const { return b_[0] == 0x33 && b_[1] == 0x33; }

    friend constexpr auto operator<=>(const MacAddress&, const MacAddress&) = default;

    friend constexpr std::uint64_t hash_value(const MacAddress& m) {
        return StableHasher{0x4d4143ULL}.add_bytes(m.b_).finish();  // tag 'MAC'
    }

private:
    Bytes b_{};
};

}  // namespace netlab::netaddr

// Format spec: optional separator character (':' default, '-', '.', or 'b' for bare) and optional 'X' for upper case.
template <>
struct std::formatter<netlab::netaddr::MacAddress> {
    char sep = ':';
    bool upper = false;
    constexpr auto parse(std::format_parse_context& ctx) {
        auto it = ctx.begin();
        while (it != ctx.end() && *it != '}') {
            if (*it == ':' || *it == '-' || *it == '.') sep = *it;
            else if (*it == 'b') sep = '\0';
            else if (*it == 'X') upper = true;
            else throw std::format_error("bad MacAddress format spec");
            ++it;
        }
        return it;
    }
    template <class Ctx>
    auto format(const netlab::netaddr::MacAddress& m, Ctx& ctx) const {
        return std::format_to(ctx.out(), "{}", m.to_string(sep, upper));
    }
};
