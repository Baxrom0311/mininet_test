#pragma once
#include <compare>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "netlab/netaddr/detail/parse.hpp"
#include "netlab/netaddr/detail/small_string.hpp"
#include "netlab/netaddr/error.hpp"
#include "netlab/netaddr/hash.hpp"
#include "netlab/netaddr/ipv4.hpp"

namespace netlab::netaddr {

// Well-known EtherType values (IEEE RA registry).
namespace ethertype {
inline constexpr std::uint16_t ipv4 = 0x0800;
inline constexpr std::uint16_t arp = 0x0806;
inline constexpr std::uint16_t vlan = 0x8100;  // 802.1Q TPID
inline constexpr std::uint16_t ipv6 = 0x86DD;
inline constexpr std::uint16_t mpls_unicast = 0x8847;
inline constexpr std::uint16_t qinq = 0x88A8;  // 802.1ad S-TAG TPID
inline constexpr std::uint16_t lldp = 0x88CC;
}  // namespace ethertype

// IANA protocol numbers (IPv4 Protocol / IPv6 Next Header).
namespace ipproto {
inline constexpr std::uint8_t hopopt = 0;
inline constexpr std::uint8_t icmp = 1;
inline constexpr std::uint8_t igmp = 2;
inline constexpr std::uint8_t ipv4 = 4;
inline constexpr std::uint8_t tcp = 6;
inline constexpr std::uint8_t udp = 17;
inline constexpr std::uint8_t ipv6 = 41;
inline constexpr std::uint8_t gre = 47;
inline constexpr std::uint8_t esp = 50;
inline constexpr std::uint8_t ah = 51;
inline constexpr std::uint8_t icmpv6 = 58;
inline constexpr std::uint8_t no_next_header = 59;
inline constexpr std::uint8_t eigrp = 88;
inline constexpr std::uint8_t ospf = 89;
inline constexpr std::uint8_t pim = 103;
inline constexpr std::uint8_t vrrp = 112;
inline constexpr std::uint8_t sctp = 132;
}  // namespace ipproto

// Transport port number.
class Port {
public:
    constexpr Port() = default;
    constexpr explicit Port(std::uint16_t v) : v_(v) {}
    constexpr std::uint16_t value() const { return v_; }
    constexpr bool is_well_known() const { return v_ < 1024; }     // IANA system ports
    constexpr bool is_registered() const { return v_ >= 1024 && v_ < 49152; }
    constexpr bool is_dynamic() const { return v_ >= 49152; }      // ephemeral range
    static constexpr Result<Port> parse(std::string_view s) {
        std::size_t pos = 0;
        auto v = detail::parse_dec(s, pos, 5, 65535);
        if (!v) return std::unexpected(v.error());
        if (pos != s.size()) return fail(Errc::trailing_data, pos);
        return Port{static_cast<std::uint16_t>(*v)};
    }
    constexpr SmallString<5> to_chars() const {
        SmallString<5> out;
        out.dec(v_);
        return out;
    }
    std::string to_string() const { return to_chars().str(); }
    constexpr std::uint64_t stable_hash() const { return StableHash{'P'}.u16(v_).finish(); }
    constexpr auto operator<=>(const Port&) const = default;

private:
    std::uint16_t v_ = 0;
};

namespace ports {
inline constexpr Port ftp_data{20}, ftp{21}, ssh{22}, telnet{23}, smtp{25}, dns{53}, dhcp_server{67},
    dhcp_client{68}, tftp{69}, http{80}, pop3{110}, ntp{123}, snmp{161}, bgp{179}, https{443}, rip{520},
    ripng{521}, rtp_default{5004};
}  // namespace ports

// IEEE 802.1Q VLAN identifier (12 bits). 0 = priority tag only (no VLAN), 1..4094 usable,
// 4095 reserved. (The OPNET constants allow 1..4095; we keep 4095 reserved per the standard.)
class VlanId {
public:
    static constexpr std::uint16_t null_id = 0;
    static constexpr std::uint16_t min_id = 1;
    static constexpr std::uint16_t max_id = 4094;
    static constexpr std::uint16_t reserved_id = 4095;
    static constexpr std::uint16_t default_id = 1;

    constexpr VlanId() = default;
    // Values above 4095 are truncated to 12 bits; use make() to reject them.
    constexpr explicit VlanId(std::uint16_t v) : v_(static_cast<std::uint16_t>(v & 0x0FFF)) {}
    static constexpr Result<VlanId> make(std::uint32_t v) {
        if (v > reserved_id) return fail(Errc::out_of_range);
        return VlanId{static_cast<std::uint16_t>(v)};
    }
    constexpr std::uint16_t value() const { return v_; }
    constexpr bool is_null() const { return v_ == null_id; }
    constexpr bool is_reserved() const { return v_ == reserved_id; }
    constexpr bool is_usable() const { return v_ >= min_id && v_ <= max_id; }
    static constexpr Result<VlanId> parse(std::string_view s) {
        std::size_t pos = 0;
        auto v = detail::parse_dec(s, pos, 4, reserved_id);
        if (!v) return std::unexpected(v.error());
        if (pos != s.size()) return fail(Errc::trailing_data, pos);
        return VlanId{static_cast<std::uint16_t>(*v)};
    }
    constexpr SmallString<4> to_chars() const {
        SmallString<4> out;
        out.dec(v_);
        return out;
    }
    std::string to_string() const { return to_chars().str(); }
    constexpr std::uint64_t stable_hash() const { return StableHash{'V'}.u16(v_).finish(); }
    constexpr auto operator<=>(const VlanId&) const = default;

private:
    std::uint16_t v_ = 0;
};

// Autonomous system number, 2- or 4-byte (RFC 4893/6793). Text forms per RFC 5396:
// "asplain" (plain decimal, canonical) and "asdot" (X.Y for values above 65535; parse also
// accepts asdot+ X.Y for any value).
class Asn {
public:
    constexpr Asn() = default;
    constexpr explicit Asn(std::uint32_t v) : v_(v) {}
    static constexpr Asn as_trans() { return Asn{23456}; }  // placeholder in 2-byte-only sessions

    constexpr std::uint32_t value() const { return v_; }
    constexpr bool is_two_byte() const { return v_ <= 0xFFFF; }
    constexpr bool is_four_byte_only() const { return v_ > 0xFFFF; }
    constexpr bool is_private() const {  // RFC 6996
        return (v_ >= 64512 && v_ <= 65534) || (v_ >= 4200000000u && v_ <= 4294967294u);
    }
    constexpr bool is_reserved() const { return v_ == 0 || v_ == 65535 || v_ == 4294967295u; }
    constexpr bool is_documentation() const {  // RFC 5398
        return (v_ >= 64496 && v_ <= 64511) || (v_ >= 65536 && v_ <= 65551);
    }
    constexpr std::uint16_t high() const { return static_cast<std::uint16_t>(v_ >> 16); }
    constexpr std::uint16_t low() const { return static_cast<std::uint16_t>(v_ & 0xFFFF); }

    static constexpr Result<Asn> parse(std::string_view s) {
        std::size_t pos = 0;
        auto a = detail::parse_dec(s, pos, 10, 4294967295u);
        if (!a) return std::unexpected(a.error());
        if (pos == s.size()) return Asn{static_cast<std::uint32_t>(*a)};
        if (s[pos] != '.') return fail(Errc::trailing_data, pos);
        if (*a > 65535) return fail(Errc::out_of_range, 0);
        ++pos;
        auto b = detail::parse_dec(s, pos, 5, 65535);
        if (!b) return std::unexpected(b.error());
        if (pos != s.size()) return fail(Errc::trailing_data, pos);
        return Asn{static_cast<std::uint32_t>((*a << 16) | *b)};
    }
    constexpr SmallString<10> to_chars() const {  // asplain
        SmallString<10> out;
        out.dec(v_);
        return out;
    }
    constexpr SmallString<11> to_chars_asdot() const {  // asdot: plain when <= 65535, else X.Y
        SmallString<11> out;
        if (is_two_byte()) {
            out.dec(v_);
        } else {
            out.dec(high());
            out.push('.');
            out.dec(low());
        }
        return out;
    }
    std::string to_string() const { return to_chars().str(); }

    constexpr std::uint64_t stable_hash() const { return StableHash{'A'}.u32(v_).finish(); }
    constexpr auto operator<=>(const Asn&) const = default;

private:
    std::uint32_t v_ = 0;
};

// 32-bit router identifier written in dotted-quad form (OSPF/BGP). 0 means not assigned.
class RouterId {
public:
    constexpr RouterId() = default;
    constexpr explicit RouterId(std::uint32_t v) : v_(v) {}
    constexpr explicit RouterId(Ipv4Address a) : v_(a.value()) {}
    constexpr std::uint32_t value() const { return v_; }
    constexpr Ipv4Address as_ipv4() const { return Ipv4Address{v_}; }
    constexpr bool is_unset() const { return v_ == 0; }
    static constexpr Result<RouterId> parse(std::string_view s) {
        auto a = Ipv4Address::parse(s);
        if (!a) return std::unexpected(a.error());
        return RouterId{*a};
    }
    constexpr SmallString<15> to_chars() const { return Ipv4Address{v_}.to_chars(); }
    std::string to_string() const { return to_chars().str(); }
    constexpr std::uint64_t stable_hash() const { return StableHash{'R'}.u32(v_).finish(); }
    constexpr auto operator<=>(const RouterId&) const = default;

private:
    std::uint32_t v_ = 0;
};

}  // namespace netlab::netaddr

namespace netlab::netaddr::detail {
template <class T>
struct PlainFormatter {
    constexpr auto parse(std::format_parse_context& ctx) {
        auto it = ctx.begin();
        if (it != ctx.end() && *it != '}') throw std::format_error("type takes no format spec");
        return it;
    }
    template <class Ctx>
    auto format(const T& v, Ctx& ctx) const {
        return std::format_to(ctx.out(), "{}", v.to_chars().view());
    }
};
}  // namespace netlab::netaddr::detail

template <>
struct std::formatter<netlab::netaddr::Port> : netlab::netaddr::detail::PlainFormatter<netlab::netaddr::Port> {};
template <>
struct std::formatter<netlab::netaddr::VlanId> : netlab::netaddr::detail::PlainFormatter<netlab::netaddr::VlanId> {};
template <>
struct std::formatter<netlab::netaddr::RouterId>
    : netlab::netaddr::detail::PlainFormatter<netlab::netaddr::RouterId> {};

// Asn: "" asplain (default), "d" asdot.
template <>
struct std::formatter<netlab::netaddr::Asn> {
    bool asdot = false;
    constexpr auto parse(std::format_parse_context& ctx) {
        auto it = ctx.begin();
        if (it != ctx.end() && *it == 'd') {
            asdot = true;
            ++it;
        }
        if (it != ctx.end() && *it != '}') throw std::format_error("bad Asn format spec");
        return it;
    }
    template <class Ctx>
    auto format(const netlab::netaddr::Asn& a, Ctx& ctx) const {
        if (asdot) return std::format_to(ctx.out(), "{}", a.to_chars_asdot().view());
        return std::format_to(ctx.out(), "{}", a.to_chars().view());
    }
};
