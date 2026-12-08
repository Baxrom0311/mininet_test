#pragma once
#include <array>
#include <bit>
#include <compare>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "netlab/netaddr/detail/parse.hpp"
#include "netlab/netaddr/detail/small_string.hpp"
#include "netlab/netaddr/error.hpp"
#include "netlab/netaddr/hash.hpp"

namespace netlab::netaddr {

// Classful address class (RFC 791). Only used for classful default masks, as the OPNET IP
// models do when an interface mask is left automatic.
enum class Ipv4Class : std::uint8_t { a, b, c, d, e };

// IPv4 address held as a host-order 32-bit integer (1.2.3.4 == 0x01020304).
class Ipv4Address {
public:
    constexpr Ipv4Address() = default;
    constexpr explicit Ipv4Address(std::uint32_t v) : v_(v) {}
    constexpr Ipv4Address(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d)
        : v_((static_cast<std::uint32_t>(a) << 24) | (static_cast<std::uint32_t>(b) << 16) |
             (static_cast<std::uint32_t>(c) << 8) | d) {}

    static constexpr Ipv4Address unspecified() { return Ipv4Address{0}; }
    static constexpr Ipv4Address broadcast() { return Ipv4Address{0xFFFFFFFFu}; }
    static constexpr Ipv4Address loopback() { return Ipv4Address{127, 0, 0, 1}; }
    static constexpr Ipv4Address from_bytes(const std::array<std::uint8_t, 4>& b) {
        return Ipv4Address{b[0], b[1], b[2], b[3]};
    }

    constexpr std::uint32_t value() const { return v_; }
    constexpr std::array<std::uint8_t, 4> bytes() const {
        return {static_cast<std::uint8_t>(v_ >> 24), static_cast<std::uint8_t>(v_ >> 16),
                static_cast<std::uint8_t>(v_ >> 8), static_cast<std::uint8_t>(v_)};
    }
    constexpr std::uint8_t octet(unsigned i) const { return static_cast<std::uint8_t>(v_ >> (24 - 8 * i)); }

    constexpr bool is_unspecified() const { return v_ == 0; }
    constexpr bool is_loopback() const { return (v_ >> 24) == 127; }
    constexpr bool is_multicast() const { return (v_ >> 28) == 0xE; }  // 224.0.0.0/4
    constexpr bool is_limited_broadcast() const { return v_ == 0xFFFFFFFFu; }
    constexpr bool is_link_local() const { return (v_ >> 16) == 0xA9FE; }  // 169.254/16
    constexpr bool is_private() const {  // RFC 1918
        return (v_ >> 24) == 10 || (v_ >> 20) == 0xAC1 || (v_ >> 16) == 0xC0A8;
    }
    constexpr bool is_documentation() const {  // RFC 5737
        return (v_ >> 8) == 0xC00002 || (v_ >> 8) == 0xC63364 || (v_ >> 8) == 0xCB0071;
    }
    constexpr Ipv4Class address_class() const {
        if ((v_ >> 31) == 0) return Ipv4Class::a;
        if ((v_ >> 30) == 0b10) return Ipv4Class::b;
        if ((v_ >> 29) == 0b110) return Ipv4Class::c;
        if ((v_ >> 28) == 0b1110) return Ipv4Class::d;
        return Ipv4Class::e;
    }
    // Classful default mask length; 32 for classes D/E (no network part).
    constexpr unsigned classful_prefix_length() const {
        switch (address_class()) {
            case Ipv4Class::a: return 8;
            case Ipv4Class::b: return 16;
            case Ipv4Class::c: return 24;
            default: return 32;
        }
    }

    // Strict dotted decimal: exactly four groups of 1..3 digits in 0..255, no leading zeros,
    // no whitespace, nothing else.
    static constexpr Result<Ipv4Address> parse(std::string_view s) {
        std::size_t pos = 0;
        auto r = parse_prefix_of(s, pos);
        if (!r) return r;
        if (pos != s.size()) return fail(Errc::trailing_data, pos);
        return r;
    }
    // Parses an address starting at pos and stops at the first non-address character.
    static constexpr Result<Ipv4Address> parse_prefix_of(std::string_view s, std::size_t& pos) {
        std::uint32_t v = 0;
        for (unsigned i = 0; i < 4; ++i) {
            if (i > 0) {
                if (pos >= s.size()) return fail(Errc::truncated, pos);
                if (s[pos] != '.') return fail(Errc::invalid_syntax, pos);
                ++pos;
            }
            auto d = detail::parse_dec(s, pos, 3, 255);
            if (!d) return std::unexpected(d.error());
            v = (v << 8) | static_cast<std::uint32_t>(*d);
        }
        return Ipv4Address{v};
    }

    constexpr SmallString<15> to_chars() const {
        SmallString<15> out;
        for (unsigned i = 0; i < 4; ++i) {
            if (i > 0) out.push('.');
            out.dec(octet(i));
        }
        return out;
    }
    std::string to_string() const { return to_chars().str(); }

    constexpr std::uint64_t stable_hash() const { return StableHash{'4'}.u32(v_).finish(); }
    constexpr auto operator<=>(const Ipv4Address&) const = default;

private:
    std::uint32_t v_ = 0;
};

// CIDR prefix: a network address with all host bits zero plus a length in 0..32.
// Ordered by (network, length), so a prefix sorts before every longer prefix it contains.
class Ipv4Prefix {
public:
    static constexpr unsigned max_length = 32;

    constexpr Ipv4Prefix() = default;  // 0.0.0.0/0
    // Host bits of `addr` are cleared; a length above 32 is clamped to 32. Use make() to reject.
    constexpr Ipv4Prefix(Ipv4Address addr, unsigned len)
        : len_(static_cast<std::uint8_t>(len > 32 ? 32 : len)), net_(addr.value() & mask_bits(len_)) {}

    static constexpr Result<Ipv4Prefix> make(Ipv4Address addr, unsigned len) {
        if (len > 32) return fail(Errc::out_of_range);
        return Ipv4Prefix{addr, len};
    }
    // Rejects host bits set in `addr`.
    static constexpr Result<Ipv4Prefix> make_exact(Ipv4Address addr, unsigned len) {
        auto p = make(addr, len);
        if (p && p->network() != addr) return fail(Errc::invalid_argument);
        return p;
    }
    // Dotted mask form; the mask must be contiguous (1-bits then 0-bits).
    static constexpr Result<Ipv4Prefix> from_mask(Ipv4Address addr, Ipv4Address mask) {
        auto len = mask_length(mask);
        if (!len) return fail(Errc::invalid_argument);
        return Ipv4Prefix{addr, *len};
    }
    static constexpr std::optional<unsigned> mask_length(Ipv4Address mask) {
        const std::uint32_t m = mask.value();
        const std::uint32_t inv = ~m;
        if ((inv & (inv + 1)) != 0) return std::nullopt;
        return static_cast<unsigned>(std::popcount(m));
    }
    static constexpr Ipv4Prefix default_route() { return Ipv4Prefix{}; }
    static constexpr Ipv4Prefix host(Ipv4Address a) { return Ipv4Prefix{a, 32}; }

    constexpr Ipv4Address network() const { return Ipv4Address{net_}; }
    constexpr unsigned length() const { return len_; }
    constexpr Ipv4Address mask() const { return Ipv4Address{mask_bits(len_)}; }
    constexpr Ipv4Address wildcard() const { return Ipv4Address{~mask_bits(len_)}; }
    constexpr Ipv4Address broadcast() const { return Ipv4Address{net_ | ~mask_bits(len_)}; }
    constexpr bool is_host() const { return len_ == 32; }
    constexpr bool is_default() const { return len_ == 0; }
    // Number of addresses covered (2^(32-len)).
    constexpr std::uint64_t address_count() const { return std::uint64_t{1} << (32 - len_); }
    // First/last usable host; for /31 and /32 both ends are usable (RFC 3021).
    constexpr Ipv4Address first_host() const { return len_ >= 31 ? network() : Ipv4Address{net_ + 1}; }
    constexpr Ipv4Address last_host() const {
        return len_ >= 31 ? broadcast() : Ipv4Address{(net_ | ~mask_bits(len_)) - 1};
    }

    constexpr bool contains(Ipv4Address a) const { return (a.value() & mask_bits(len_)) == net_; }
    constexpr bool contains(const Ipv4Prefix& o) const { return o.len_ >= len_ && contains(o.network()); }
    constexpr bool is_more_specific_than(const Ipv4Prefix& o) const { return len_ > o.len_; }

    constexpr std::optional<Ipv4Prefix> parent() const {
        if (len_ == 0) return std::nullopt;
        return Ipv4Prefix{network(), len_ - 1u};
    }
    constexpr std::optional<Ipv4Prefix> sibling() const {
        if (len_ == 0) return std::nullopt;
        return Ipv4Prefix{Ipv4Address{net_ ^ (1u << (32 - len_))}, len_};
    }
    // Smallest prefix that contains both.
    static constexpr Ipv4Prefix supernet(const Ipv4Prefix& a, const Ipv4Prefix& b) {
        const std::uint32_t x = a.net_ ^ b.net_;
        const unsigned common = x == 0 ? 32 : static_cast<unsigned>(std::countl_zero(x));
        const unsigned len = common < a.len_ ? common : a.len_;
        return Ipv4Prefix{a.network(), len < b.len_ ? len : b.len_};
    }
    // CIDR aggregation: two adjacent prefixes of equal length merge into their parent.
    static constexpr std::optional<Ipv4Prefix> aggregate(const Ipv4Prefix& a, const Ipv4Prefix& b) {
        if (a.len_ == 0 || a.len_ != b.len_ || a.sibling() != b) return std::nullopt;
        return a.parent();
    }

    // "a.b.c.d/len" or "a.b.c.d/m.m.m.m". Host bits are cleared (10.1.2.3/24 -> 10.1.2.0/24);
    // parse_exact rejects them.
    static constexpr Result<Ipv4Prefix> parse(std::string_view s) {
        std::size_t pos = 0;
        auto addr = Ipv4Address::parse_prefix_of(s, pos);
        if (!addr) return std::unexpected(addr.error());
        if (pos >= s.size()) return fail(Errc::truncated, pos);
        if (s[pos] != '/') return fail(Errc::invalid_syntax, pos);
        ++pos;
        const std::size_t len_start = pos;
        if (s.find('.', pos) != std::string_view::npos) {
            auto m = Ipv4Address::parse_prefix_of(s, pos);
            if (!m) return std::unexpected(m.error());
            if (pos != s.size()) return fail(Errc::trailing_data, pos);
            auto p = from_mask(*addr, *m);
            if (!p) return fail(Errc::invalid_syntax, len_start);
            return p;
        }
        auto len = detail::parse_dec(s, pos, 2, 32);
        if (!len) return std::unexpected(len.error());
        if (pos != s.size()) return fail(Errc::trailing_data, pos);
        return Ipv4Prefix{*addr, static_cast<unsigned>(*len)};
    }
    static constexpr Result<Ipv4Prefix> parse_exact(std::string_view s) {
        auto p = parse(s);
        if (!p) return p;
        std::size_t pos = 0;
        auto addr = Ipv4Address::parse_prefix_of(s, pos);
        if (addr && *addr != p->network()) return fail(Errc::invalid_argument, 0);
        return p;
    }

    constexpr SmallString<18> to_chars() const {
        SmallString<18> out;
        out.append(network().to_chars().view());
        out.push('/');
        out.dec(len_);
        return out;
    }
    std::string to_string() const { return to_chars().str(); }

    constexpr std::uint64_t stable_hash() const { return StableHash{'p'}.u32(net_).byte(len_).finish(); }
    constexpr auto operator<=>(const Ipv4Prefix& o) const {
        if (auto c = net_ <=> o.net_; c != 0) return c;
        return len_ <=> o.len_;
    }
    constexpr bool operator==(const Ipv4Prefix&) const = default;

private:
    static constexpr std::uint32_t mask_bits(unsigned len) {
        return len == 0 ? 0u : (0xFFFFFFFFu << (32 - len));
    }
    std::uint8_t len_ = 0;
    std::uint32_t net_ = 0;
};

}  // namespace netlab::netaddr

template <>
struct std::formatter<netlab::netaddr::Ipv4Address> {
    constexpr auto parse(std::format_parse_context& ctx) {
        auto it = ctx.begin();
        if (it != ctx.end() && *it != '}') throw std::format_error("Ipv4Address takes no format spec");
        return it;
    }
    template <class Ctx>
    auto format(const netlab::netaddr::Ipv4Address& a, Ctx& ctx) const {
        return std::format_to(ctx.out(), "{}", a.to_chars().view());
    }
};

template <>
struct std::formatter<netlab::netaddr::Ipv4Prefix> {
    constexpr auto parse(std::format_parse_context& ctx) {
        auto it = ctx.begin();
        if (it != ctx.end() && *it != '}') throw std::format_error("Ipv4Prefix takes no format spec");
        return it;
    }
    template <class Ctx>
    auto format(const netlab::netaddr::Ipv4Prefix& p, Ctx& ctx) const {
        return std::format_to(ctx.out(), "{}", p.to_chars().view());
    }
};
