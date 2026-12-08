#pragma once
#include <array>
#include <bit>
#include <compare>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "netlab/netaddr/error.hpp"
#include "netlab/netaddr/hash.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/mac.hpp"

namespace netlab::netaddr {

class Ipv6Address {
public:
    using Bytes = std::array<std::uint8_t, 16>;
    using Hextets = std::array<std::uint16_t, 8>;
    static constexpr unsigned bits = 128;

    constexpr Ipv6Address() = default;
    constexpr explicit Ipv6Address(const Bytes& b) : b_(b) {}
    static constexpr Ipv6Address from_hextets(const Hextets& h) {
        Bytes b{};
        for (std::size_t i = 0; i < 8; ++i) {
            b[2 * i] = static_cast<std::uint8_t>(h[i] >> 8);
            b[2 * i + 1] = static_cast<std::uint8_t>(h[i]);
        }
        return Ipv6Address{b};
    }
    static constexpr Ipv6Address from_u64(std::uint64_t hi, std::uint64_t lo) {
        Bytes b{};
        for (std::size_t i = 0; i < 8; ++i) {
            b[i] = static_cast<std::uint8_t>(hi >> (56 - 8 * i));
            b[8 + i] = static_cast<std::uint8_t>(lo >> (56 - 8 * i));
        }
        return Ipv6Address{b};
    }

    constexpr const Bytes& bytes() const { return b_; }
    constexpr Hextets hextets() const {
        Hextets h{};
        for (std::size_t i = 0; i < 8; ++i)
            h[i] = static_cast<std::uint16_t>((static_cast<unsigned>(b_[2 * i]) << 8) | b_[2 * i + 1]);
        return h;
    }
    constexpr std::uint64_t high64() const { return u64_at(0); }
    constexpr std::uint64_t low64() const { return u64_at(8); }

    // RFC 4291 2.2 text forms: eight 1-4 digit hex groups; one "::" standing for one or more zero
    // groups; optional trailing dotted-quad IPv4 in place of the last two groups. Rejects zone ids,
    // brackets, whitespace and groups of more than four digits.
    static Parsed<Ipv6Address> parse(std::string_view s);
    // RFC 5952 canonical form: lower case, no leading zeros, the longest run of two or more zero
    // groups (first on ties) collapsed to "::"; IPv4-mapped addresses in mixed notation.
    std::string to_string() const;
    // Eight four-digit groups, no compression (for logs / fixed-width tables).
    std::string to_full_string() const;

    // --- well known addresses ---
    static constexpr Ipv6Address unspecified() { return Ipv6Address{}; }
    static constexpr Ipv6Address loopback() { return from_u64(0, 1); }
    static constexpr Ipv6Address all_ones() { return from_u64(~0ULL, ~0ULL); }
    static constexpr Ipv6Address all_nodes_link_local() { return from_u64(0xff02ULL << 48, 1); }    // ff02::1
    static constexpr Ipv6Address all_routers_link_local() { return from_u64(0xff02ULL << 48, 2); }  // ff02::2
    static constexpr Ipv6Address all_routers_site_local() { return from_u64(0xff05ULL << 48, 2); }  // ff05::2

    // --- classification ---
    constexpr bool is_unspecified() const { return high64() == 0 && low64() == 0; }
    constexpr bool is_loopback() const { return high64() == 0 && low64() == 1; }
    constexpr bool is_multicast() const { return b_[0] == 0xff; }
    constexpr bool is_link_local() const { return b_[0] == 0xfe && (b_[1] & 0xc0) == 0x80; }   // fe80::/10
    constexpr bool is_site_local() const { return b_[0] == 0xfe && (b_[1] & 0xc0) == 0xc0; }   // fec0::/10 (deprecated)
    constexpr bool is_unique_local() const { return (b_[0] & 0xfe) == 0xfc; }                   // fc00::/7
    constexpr bool is_global_unicast() const { return (b_[0] & 0xe0) == 0x20; }                 // 2000::/3
    constexpr bool is_ipv4_mapped() const { return high64() == 0 && (low64() >> 32) == 0x0000ffffULL; }  // ::ffff:0:0/96
    // ::/96 excluding :: and ::1 (deprecated "IPv4-compatible" form).
    constexpr bool is_ipv4_compatible() const {
        return high64() == 0 && (low64() >> 32) == 0 && low64() > 1;
    }
    constexpr bool is_6to4() const { return b_[0] == 0x20 && b_[1] == 0x02; }  // 2002::/16
    constexpr bool is_solicited_node_multicast() const {
        return high64() == (0xff02ULL << 48) && (low64() >> 24) == 0x1ffULL;  // ff02::1:ff00:0/104
    }
    // Multicast scope nibble (RFC 4291 2.7): 1 interface-local, 2 link-local, 5 site, 8 org, e global.
    constexpr std::optional<std::uint8_t> multicast_scope() const {
        return is_multicast() ? std::optional<std::uint8_t>{static_cast<std::uint8_t>(b_[1] & 0x0f)} : std::nullopt;
    }

    // --- conversions ---
    static constexpr Ipv6Address ipv4_mapped(const Ipv4Address& a) { return from_u64(0, 0x0000ffff00000000ULL | a.to_uint32()); }
    static constexpr Ipv6Address ipv4_compatible(const Ipv4Address& a) { return from_u64(0, a.to_uint32()); }
    // The IPv4 address embedded in an IPv4-mapped, IPv4-compatible or 6to4 address.
    constexpr std::optional<Ipv4Address> embedded_ipv4() const {
        if (is_ipv4_mapped() || is_ipv4_compatible()) return Ipv4Address{static_cast<std::uint32_t>(low64())};
        if (is_6to4()) return Ipv4Address{static_cast<std::uint32_t>(high64() >> 16)};
        return std::nullopt;
    }
    // Modified EUI-64 interface identifier (RFC 4291 app. A): OUI | ff:fe | NIC, U/L bit inverted.
    static constexpr std::uint64_t modified_eui64(const MacAddress& m) {
        const auto& b = m.bytes();
        std::uint64_t id = 0;
        id |= static_cast<std::uint64_t>(b[0] ^ 0x02) << 56;
        id |= static_cast<std::uint64_t>(b[1]) << 48;
        id |= static_cast<std::uint64_t>(b[2]) << 40;
        id |= 0xfffeULL << 24;
        id |= static_cast<std::uint64_t>(b[3]) << 16;
        id |= static_cast<std::uint64_t>(b[4]) << 8;
        id |= static_cast<std::uint64_t>(b[5]);
        return id;
    }
    // fe80::<modified EUI-64>.
    static constexpr Ipv6Address link_local_from_mac(const MacAddress& m) { return from_u64(0xfe80ULL << 48, modified_eui64(m)); }
    // Replace the low 64 bits (interface id) of a /64 prefix with the modified EUI-64 of `m`.
    static constexpr Ipv6Address from_prefix64_and_mac(const Ipv6Address& prefix64, const MacAddress& m) {
        return from_u64(prefix64.high64(), modified_eui64(m));
    }
    // ff02::1:ffXX:XXXX built from the low 24 bits of this address (RFC 4291 2.7.1).
    constexpr Ipv6Address solicited_node_multicast() const {
        return from_u64(0xff02ULL << 48, 0x01ff000000ULL | (low64() & 0xffffffULL));
    }
    // 33:33:xx:xx:xx:xx mapping of an IPv6 multicast address (RFC 2464 7).
    constexpr MacAddress multicast_mac() const { return MacAddress{0x33, 0x33, b_[12], b_[13], b_[14], b_[15]}; }

    // --- bit level helpers used by Prefix<> and LpmTable<> ---
    constexpr bool bit(unsigned i) const { return ((b_[i / 8] >> (7 - i % 8)) & 1u) != 0; }
    static constexpr Ipv6Address from_mask_length(unsigned len) {
        if (len >= 128) return all_ones();
        if (len == 0) return Ipv6Address{};
        std::uint64_t hi = len >= 64 ? ~0ULL : ~(~0ULL >> len);
        std::uint64_t lo = len <= 64 ? 0ULL : ~(~0ULL >> (len - 64));
        return from_u64(hi, lo);
    }
    constexpr Ipv6Address masked(unsigned len) const {
        auto m = from_mask_length(len);
        return from_u64(high64() & m.high64(), low64() & m.low64());
    }
    constexpr bool matches(const Ipv6Address& network, unsigned len) const {
        auto m = from_mask_length(len);
        return ((high64() ^ network.high64()) & m.high64()) == 0 && ((low64() ^ network.low64()) & m.low64()) == 0;
    }
    static constexpr unsigned common_prefix_length(const Ipv6Address& a, const Ipv6Address& b) {
        std::uint64_t hx = a.high64() ^ b.high64();
        if (hx != 0) return static_cast<unsigned>(std::countl_zero(hx));
        return 64u + static_cast<unsigned>(std::countl_zero(a.low64() ^ b.low64()));
    }
    constexpr std::optional<unsigned> mask_length() const {
        unsigned ones = static_cast<unsigned>(std::countl_one(high64()));
        if (ones == 64) ones += static_cast<unsigned>(std::countl_one(low64()));
        return from_mask_length(ones) == *this ? std::optional<unsigned>{ones} : std::nullopt;
    }
    constexpr Ipv6Address operator&(const Ipv6Address& o) const { return from_u64(high64() & o.high64(), low64() & o.low64()); }
    constexpr Ipv6Address operator|(const Ipv6Address& o) const { return from_u64(high64() | o.high64(), low64() | o.low64()); }
    constexpr Ipv6Address operator~() const { return from_u64(~high64(), ~low64()); }
    constexpr Ipv6Address next() const {
        std::uint64_t lo = low64() + 1;
        return from_u64(lo == 0 ? high64() + 1 : high64(), lo);
    }
    constexpr Ipv6Address prev() const {
        std::uint64_t lo = low64() - 1;
        return from_u64(lo == ~0ULL ? high64() - 1 : high64(), lo);
    }

    friend constexpr auto operator<=>(const Ipv6Address&, const Ipv6Address&) = default;
    friend constexpr std::uint64_t hash_value(const Ipv6Address& a) {
        return StableHasher{0x495036ULL}.add_bytes(a.b_).finish();  // tag 'IP6'
    }

private:
    constexpr std::uint64_t u64_at(std::size_t off) const {
        std::uint64_t v = 0;
        for (std::size_t i = 0; i < 8; ++i) v = (v << 8) | b_[off + i];
        return v;
    }
    Bytes b_{};
};

}  // namespace netlab::netaddr

// Spec: "" canonical (RFC 5952), "f" full eight-group form.
template <>
struct std::formatter<netlab::netaddr::Ipv6Address> {
    bool full = false;
    constexpr auto parse(std::format_parse_context& ctx) {
        auto it = ctx.begin();
        while (it != ctx.end() && *it != '}') {
            if (*it == 'f') full = true;
            else throw std::format_error("bad Ipv6Address format spec");
            ++it;
        }
        return it;
    }
    template <class Ctx>
    auto format(const netlab::netaddr::Ipv6Address& a, Ctx& ctx) const {
        return std::format_to(ctx.out(), "{}", full ? a.to_full_string() : a.to_string());
    }
};
