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
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/mac.hpp"

namespace netlab::netaddr {

// IPv6 address, 16 bytes in network order. Text input follows RFC 4291 section 2.2 (full,
// "::" compressed and embedded-IPv4 forms); text output follows RFC 5952 (lowercase, leading
// zeros dropped, longest zero run compressed, first run on a tie, "::" never for one group,
// IPv4-mapped addresses printed as ::ffff:a.b.c.d).
class Ipv6Address {
public:
    using Bytes = std::array<std::uint8_t, 16>;
    using Groups = std::array<std::uint16_t, 8>;

    constexpr Ipv6Address() = default;
    constexpr explicit Ipv6Address(const Bytes& b) : b_(b) {}
    constexpr Ipv6Address(std::uint64_t hi, std::uint64_t lo) {
        for (std::size_t i = 0; i < 8; ++i) {
            b_[i] = static_cast<std::uint8_t>(hi >> (56 - 8 * i));
            b_[8 + i] = static_cast<std::uint8_t>(lo >> (56 - 8 * i));
        }
    }
    static constexpr Ipv6Address from_groups(const Groups& g) {
        Bytes b{};
        for (std::size_t i = 0; i < 8; ++i) {
            b[2 * i] = static_cast<std::uint8_t>(g[i] >> 8);
            b[2 * i + 1] = static_cast<std::uint8_t>(g[i] & 0xFF);
        }
        return Ipv6Address{b};
    }

    static constexpr Ipv6Address unspecified() { return Ipv6Address{}; }
    static constexpr Ipv6Address loopback() { return Ipv6Address{0, 1}; }
    static constexpr Ipv6Address all_nodes_link_local() { return Ipv6Address{0xff02'0000'0000'0000ULL, 1}; }
    static constexpr Ipv6Address all_routers_link_local() { return Ipv6Address{0xff02'0000'0000'0000ULL, 2}; }
    static constexpr Ipv6Address ipv4_mapped(Ipv4Address a) {
        return Ipv6Address{0, 0x0000'ffff'0000'0000ULL | a.value()};
    }
    // Modified EUI-64 interface identifier (RFC 4291 appendix A): OUI, ff:fe, NIC bits, with
    // the universal/local bit inverted.
    static constexpr std::uint64_t interface_id_from_mac(MacAddress m) {
        const auto& b = m.bytes();
        std::uint64_t id = 0;
        const std::uint8_t first = static_cast<std::uint8_t>(b[0] ^ 0x02);
        const std::uint8_t parts[8] = {first, b[1], b[2], 0xFF, 0xFE, b[3], b[4], b[5]};
        for (auto p : parts) id = (id << 8) | p;
        return id;
    }
    // prefix64 supplies the upper 64 bits, the MAC the interface identifier.
    static constexpr Ipv6Address from_mac(const Ipv6Address& prefix64, MacAddress m) {
        return Ipv6Address{prefix64.hi(), interface_id_from_mac(m)};
    }
    static constexpr Ipv6Address link_local_from_mac(MacAddress m) {
        return from_mac(Ipv6Address{0xfe80'0000'0000'0000ULL, 0}, m);
    }
    // ff02::1:ffXX:XXXX built from the low 24 bits of the unicast address (RFC 4291 2.7.1).
    static constexpr Ipv6Address solicited_node(const Ipv6Address& a) {
        return Ipv6Address{0xff02'0000'0000'0000ULL, 0x0000'0001'ff00'0000ULL | (a.lo() & 0xFFFFFF)};
    }

    constexpr const Bytes& bytes() const { return b_; }
    constexpr std::uint64_t hi() const { return word(0); }
    constexpr std::uint64_t lo() const { return word(8); }
    constexpr std::uint16_t group(unsigned i) const {
        return static_cast<std::uint16_t>((static_cast<unsigned>(b_[2 * i]) << 8) | b_[2 * i + 1]);
    }
    constexpr Groups groups() const {
        Groups g{};
        for (unsigned i = 0; i < 8; ++i) g[i] = group(i);
        return g;
    }

    constexpr bool is_unspecified() const { return hi() == 0 && lo() == 0; }
    constexpr bool is_loopback() const { return hi() == 0 && lo() == 1; }
    constexpr bool is_multicast() const { return b_[0] == 0xFF; }
    constexpr bool is_link_local() const { return b_[0] == 0xFE && (b_[1] & 0xC0) == 0x80; }  // fe80::/10
    constexpr bool is_unique_local() const { return (b_[0] & 0xFE) == 0xFC; }                 // fc00::/7
    constexpr bool is_ipv4_mapped() const { return hi() == 0 && (lo() >> 32) == 0x0000FFFFu; }
    constexpr bool is_documentation() const { return hi() >> 32 == 0x20010db8u; }  // 2001:db8::/32
    constexpr bool is_global_unicast() const {
        return !is_unspecified() && !is_loopback() && !is_multicast() && !is_link_local() && !is_unique_local() &&
               !is_ipv4_mapped();
    }
    // Multicast scope nibble (RFC 4291 2.7): 1 interface-local, 2 link-local, 5 site, 8 org, e global.
    constexpr std::uint8_t multicast_scope() const { return static_cast<std::uint8_t>(b_[1] & 0x0F); }
    constexpr std::optional<Ipv4Address> to_ipv4_mapped() const {
        if (!is_ipv4_mapped()) return std::nullopt;
        return Ipv4Address{static_cast<std::uint32_t>(lo() & 0xFFFFFFFFu)};
    }

    static constexpr Result<Ipv6Address> parse(std::string_view s) {
        std::size_t pos = 0;
        auto r = parse_prefix_of(s, pos);
        if (!r) return r;
        if (pos != s.size()) return fail(Errc::trailing_data, pos);
        return r;
    }
    // Parses from pos and stops at the first character that cannot continue an address.
    static constexpr Result<Ipv6Address> parse_prefix_of(std::string_view s, std::size_t& pos) {
        Groups head{};
        Groups tail{};
        unsigned nhead = 0;
        unsigned ntail = 0;
        bool compressed = false;
        auto append = [&](std::uint16_t g) {
            if (compressed) tail[ntail++] = g;
            else head[nhead++] = g;
        };
        if (pos >= s.size()) return fail(Errc::truncated, pos);
        if (s[pos] == ':') {
            if (pos + 1 >= s.size() || s[pos + 1] != ':') return fail(Errc::invalid_syntax, pos);
            compressed = true;
            pos += 2;
            if (pos >= s.size() || detail::hex_value(s[pos]) < 0) {
                return Ipv6Address{};  // "::" alone (any following char is left to the caller)
            }
        }
        for (;;) {
            const std::size_t gstart = pos;
            unsigned ndig = 0;
            std::uint32_t v = 0;
            while (pos < s.size() && detail::hex_value(s[pos]) >= 0 && ndig < 5) {
                v = v * 16 + static_cast<std::uint32_t>(detail::hex_value(s[pos]));
                ++ndig;
                ++pos;
            }
            if (ndig == 0) return fail(Errc::invalid_syntax, pos);
            if (pos < s.size() && s[pos] == '.') {
                // Embedded dotted-quad: it stands for the last two groups.
                pos = gstart;
                auto v4 = Ipv4Address::parse_prefix_of(s, pos);
                if (!v4) return std::unexpected(v4.error());
                if (nhead + ntail + 2 > 8) return fail(Errc::invalid_syntax, gstart);
                append(static_cast<std::uint16_t>(v4->value() >> 16));
                append(static_cast<std::uint16_t>(v4->value() & 0xFFFF));
                break;
            }
            if (ndig > 4) return fail(Errc::invalid_syntax, gstart + 4);
            if (nhead + ntail >= 8) return fail(Errc::invalid_syntax, gstart);
            append(static_cast<std::uint16_t>(v));
            if (pos >= s.size() || s[pos] != ':') break;
            if (pos + 1 < s.size() && s[pos + 1] == ':') {
                if (compressed) return fail(Errc::invalid_syntax, pos);
                compressed = true;
                pos += 2;
                if (pos >= s.size() || detail::hex_value(s[pos]) < 0) break;
                continue;
            }
            ++pos;
            if (pos >= s.size()) return fail(Errc::truncated, pos);
            if (detail::hex_value(s[pos]) < 0) return fail(Errc::invalid_syntax, pos);
        }
        const unsigned total = nhead + ntail;
        if (!compressed && total != 8) return fail(Errc::truncated, pos);
        if (compressed && total > 7) return fail(Errc::invalid_syntax, pos);
        Groups g{};
        for (unsigned i = 0; i < nhead; ++i) g[i] = head[i];
        for (unsigned i = 0; i < ntail; ++i) g[8 - ntail + i] = tail[i];
        return from_groups(g);
    }

    constexpr SmallString<45> to_chars() const {
        SmallString<45> out;
        if (is_ipv4_mapped()) {
            out.append("::ffff:");
            out.append(Ipv4Address{static_cast<std::uint32_t>(lo() & 0xFFFFFFFFu)}.to_chars().view());
            return out;
        }
        const Groups g = groups();
        int best_start = -1;
        int best_len = 0;
        for (int i = 0; i < 8;) {
            if (g[static_cast<std::size_t>(i)] == 0) {
                int j = i;
                while (j < 8 && g[static_cast<std::size_t>(j)] == 0) ++j;
                if (j - i > best_len) {
                    best_len = j - i;
                    best_start = i;
                }
                i = j;
            } else {
                ++i;
            }
        }
        if (best_len < 2) best_start = -1;
        for (int i = 0; i < 8;) {
            if (i == best_start) {
                out.append("::");
                i += best_len;
                continue;
            }
            if (i > 0 && i != best_start + best_len) out.push(':');
            out.hex(g[static_cast<std::size_t>(i)], 1);
            ++i;
        }
        return out;
    }
    std::string to_string() const { return to_chars().str(); }

    constexpr std::uint64_t stable_hash() const { return StableHash{'6'}.bytes(b_).finish(); }
    constexpr auto operator<=>(const Ipv6Address&) const = default;

private:
    constexpr std::uint64_t word(std::size_t off) const {
        std::uint64_t v = 0;
        for (std::size_t i = 0; i < 8; ++i) v = (v << 8) | b_[off + i];
        return v;
    }
    Bytes b_{};
};

// IPv6 prefix: network address (host bits zero) plus a length in 0..128. Ordered by
// (network, length).
class Ipv6Prefix {
public:
    static constexpr unsigned max_length = 128;

    constexpr Ipv6Prefix() = default;  // ::/0
    constexpr Ipv6Prefix(const Ipv6Address& addr, unsigned len)
        : len_(static_cast<std::uint8_t>(len > 128 ? 128 : len)),
          net_(addr.hi() & mask_hi(len_), addr.lo() & mask_lo(len_)) {}

    static constexpr Result<Ipv6Prefix> make(const Ipv6Address& addr, unsigned len) {
        if (len > 128) return fail(Errc::out_of_range);
        return Ipv6Prefix{addr, len};
    }
    static constexpr Result<Ipv6Prefix> make_exact(const Ipv6Address& addr, unsigned len) {
        auto p = make(addr, len);
        if (p && p->network() != addr) return fail(Errc::invalid_argument);
        return p;
    }
    static constexpr Ipv6Prefix default_route() { return Ipv6Prefix{}; }
    static constexpr Ipv6Prefix host(const Ipv6Address& a) { return Ipv6Prefix{a, 128}; }

    constexpr const Ipv6Address& network() const { return net_; }
    constexpr unsigned length() const { return len_; }
    constexpr Ipv6Address mask() const { return Ipv6Address{mask_hi(len_), mask_lo(len_)}; }
    constexpr Ipv6Address last_address() const {
        return Ipv6Address{net_.hi() | ~mask_hi(len_), net_.lo() | ~mask_lo(len_)};
    }
    constexpr bool is_host() const { return len_ == 128; }
    constexpr bool is_default() const { return len_ == 0; }

    constexpr bool contains(const Ipv6Address& a) const {
        return (a.hi() & mask_hi(len_)) == net_.hi() && (a.lo() & mask_lo(len_)) == net_.lo();
    }
    constexpr bool contains(const Ipv6Prefix& o) const { return o.len_ >= len_ && contains(o.net_); }
    constexpr bool is_more_specific_than(const Ipv6Prefix& o) const { return len_ > o.len_; }

    constexpr std::optional<Ipv6Prefix> parent() const {
        if (len_ == 0) return std::nullopt;
        return Ipv6Prefix{net_, len_ - 1u};
    }
    constexpr std::optional<Ipv6Prefix> sibling() const {
        if (len_ == 0) return std::nullopt;
        const unsigned bit = len_ - 1u;  // index of the last network bit, 0 = MSB
        if (bit < 64) return Ipv6Prefix{Ipv6Address{net_.hi() ^ (std::uint64_t{1} << (63 - bit)), net_.lo()}, len_};
        return Ipv6Prefix{Ipv6Address{net_.hi(), net_.lo() ^ (std::uint64_t{1} << (127 - bit))}, len_};
    }
    // Number of leading bits shared by two addresses (0..128).
    static constexpr unsigned common_prefix_length(const Ipv6Address& a, const Ipv6Address& b) {
        const std::uint64_t xh = a.hi() ^ b.hi();
        if (xh != 0) return static_cast<unsigned>(std::countl_zero(xh));
        const std::uint64_t xl = a.lo() ^ b.lo();
        return 64u + static_cast<unsigned>(std::countl_zero(xl));
    }
    static constexpr Ipv6Prefix supernet(const Ipv6Prefix& a, const Ipv6Prefix& b) {
        unsigned len = common_prefix_length(a.net_, b.net_);
        if (a.len_ < len) len = a.len_;
        if (b.len_ < len) len = b.len_;
        return Ipv6Prefix{a.net_, len};
    }
    static constexpr std::optional<Ipv6Prefix> aggregate(const Ipv6Prefix& a, const Ipv6Prefix& b) {
        if (a.len_ == 0 || a.len_ != b.len_ || a.sibling() != b) return std::nullopt;
        return a.parent();
    }

    // "addr/len"; host bits are cleared (parse_exact rejects them).
    static constexpr Result<Ipv6Prefix> parse(std::string_view s) {
        std::size_t pos = 0;
        auto addr = Ipv6Address::parse_prefix_of(s, pos);
        if (!addr) return std::unexpected(addr.error());
        if (pos >= s.size()) return fail(Errc::truncated, pos);
        if (s[pos] != '/') return fail(Errc::invalid_syntax, pos);
        ++pos;
        auto len = detail::parse_dec(s, pos, 3, 128);
        if (!len) return std::unexpected(len.error());
        if (pos != s.size()) return fail(Errc::trailing_data, pos);
        return Ipv6Prefix{*addr, static_cast<unsigned>(*len)};
    }
    static constexpr Result<Ipv6Prefix> parse_exact(std::string_view s) {
        auto p = parse(s);
        if (!p) return p;
        std::size_t pos = 0;
        auto addr = Ipv6Address::parse_prefix_of(s, pos);
        if (addr && *addr != p->network()) return fail(Errc::invalid_argument, 0);
        return p;
    }

    constexpr SmallString<49> to_chars() const {
        SmallString<49> out;
        out.append(net_.to_chars().view());
        out.push('/');
        out.dec(len_);
        return out;
    }
    std::string to_string() const { return to_chars().str(); }

    constexpr std::uint64_t stable_hash() const {
        return StableHash{'q'}.bytes(net_.bytes()).byte(len_).finish();
    }
    constexpr auto operator<=>(const Ipv6Prefix& o) const {
        if (auto c = net_ <=> o.net_; c != 0) return c;
        return len_ <=> o.len_;
    }
    constexpr bool operator==(const Ipv6Prefix&) const = default;

private:
    static constexpr std::uint64_t mask_hi(unsigned len) {
        if (len == 0) return 0;
        if (len >= 64) return ~std::uint64_t{0};
        return ~std::uint64_t{0} << (64 - len);
    }
    static constexpr std::uint64_t mask_lo(unsigned len) {
        if (len <= 64) return 0;
        return ~std::uint64_t{0} << (128 - len);
    }
    std::uint8_t len_ = 0;
    Ipv6Address net_{};
};

}  // namespace netlab::netaddr

template <>
struct std::formatter<netlab::netaddr::Ipv6Address> {
    constexpr auto parse(std::format_parse_context& ctx) {
        auto it = ctx.begin();
        if (it != ctx.end() && *it != '}') throw std::format_error("Ipv6Address takes no format spec");
        return it;
    }
    template <class Ctx>
    auto format(const netlab::netaddr::Ipv6Address& a, Ctx& ctx) const {
        return std::format_to(ctx.out(), "{}", a.to_chars().view());
    }
};

template <>
struct std::formatter<netlab::netaddr::Ipv6Prefix> {
    constexpr auto parse(std::format_parse_context& ctx) {
        auto it = ctx.begin();
        if (it != ctx.end() && *it != '}') throw std::format_error("Ipv6Prefix takes no format spec");
        return it;
    }
    template <class Ctx>
    auto format(const netlab::netaddr::Ipv6Prefix& p, Ctx& ctx) const {
        return std::format_to(ctx.out(), "{}", p.to_chars().view());
    }
};
