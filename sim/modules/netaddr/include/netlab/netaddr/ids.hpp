#pragma once
#include <compare>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

#include "netlab/netaddr/error.hpp"
#include "netlab/netaddr/hash.hpp"
#include "netlab/netaddr/ipv4.hpp"

namespace netlab::netaddr {

// Transport port number (TCP/UDP/SCTP), 16 bits.
class Port {
public:
    static constexpr unsigned bits = 16;
    constexpr Port() = default;
    constexpr explicit Port(std::uint16_t v) : v_(v) {}
    constexpr std::uint16_t value() const { return v_; }
    // Decimal 0..65535, no leading zeros, no sign.
    static Parsed<Port> parse(std::string_view s);
    std::string to_string() const;

    constexpr bool is_well_known() const { return v_ < 1024; }                   // IANA system ports
    constexpr bool is_registered() const { return v_ >= 1024 && v_ < 49152; }   // IANA user ports
    constexpr bool is_dynamic() const { return v_ >= 49152; }                    // IANA dynamic/private
    constexpr bool is_zero() const { return v_ == 0; }

    friend constexpr auto operator<=>(const Port&, const Port&) = default;
    friend constexpr std::uint64_t hash_value(const Port& p) { return StableHasher{0x504f5254ULL}.add_u16(p.v_).finish(); }

private:
    std::uint16_t v_ = 0;
};

namespace ports {
inline constexpr Port ftp_data{20}, ftp{21}, ssh{22}, telnet{23}, smtp{25}, dns{53}, bootps{67}, bootpc{68}, tftp{69},
    http{80}, pop3{110}, ntp{123}, snmp{161}, snmp_trap{162}, bgp{179}, https{443}, rip{520}, ripng{521}, ldp{646},
    sip{5060}, rtp_default{5004};
}

// IEEE 802.1Q VLAN identifier (12 bits). 0 = priority tag only / no VLAN, 4095 reserved, 1..4094 usable.
class VlanId {
public:
    static constexpr unsigned bits = 12;
    static constexpr std::uint16_t null_vid = 0;
    static constexpr std::uint16_t min_vid = 1;
    static constexpr std::uint16_t max_vid = 4094;
    static constexpr std::uint16_t reserved_vid = 4095;
    static constexpr std::uint16_t default_vid = 1;

    constexpr VlanId() = default;
    // Low 12 bits of v.
    constexpr explicit VlanId(std::uint16_t v) : v_(static_cast<std::uint16_t>(v & 0x0fff)) {}
    constexpr std::uint16_t value() const { return v_; }
    static Parsed<VlanId> parse(std::string_view s);  // decimal 0..4095
    std::string to_string() const;

    constexpr bool is_null() const { return v_ == null_vid; }
    constexpr bool is_reserved() const { return v_ == reserved_vid; }
    constexpr bool is_usable() const { return v_ >= min_vid && v_ <= max_vid; }

    friend constexpr auto operator<=>(const VlanId&, const VlanId&) = default;
    friend constexpr std::uint64_t hash_value(const VlanId& v) { return StableHasher{0x564c414eULL}.add_u16(v.v_).finish(); }

private:
    std::uint16_t v_ = 0;
};

// Autonomous System Number, 32 bits (RFC 6793). 2-byte ASNs are the subset below 65536.
class Asn {
public:
    static constexpr unsigned bits = 32;
    static constexpr std::uint32_t as_trans = 23456;  // RFC 6793 placeholder for 4-byte ASNs on 2-byte sessions

    constexpr Asn() = default;
    constexpr explicit Asn(std::uint32_t v) : v_(v) {}
    constexpr std::uint32_t value() const { return v_; }
    // "asplain" decimal (RFC 5396) or "asdot" "<hi>.<lo>" with hi,lo in 0..65535. No leading zeros.
    static Parsed<Asn> parse(std::string_view s);
    std::string to_string() const;      // asplain
    std::string to_asdot_string() const;  // asdot+ ("<hi>.<lo>" for every value)

    constexpr bool is_2byte() const { return v_ <= 0xffff; }
    constexpr bool is_4byte_only() const { return v_ > 0xffff; }
    constexpr bool is_reserved() const { return v_ == 0 || v_ == 65535 || v_ == 0xffffffffu; }
    constexpr bool is_private() const {  // RFC 6996
        return (v_ >= 64512 && v_ <= 65534) || (v_ >= 4200000000u && v_ <= 4294967294u);
    }
    constexpr bool is_documentation() const { return (v_ >= 64496 && v_ <= 64511) || (v_ >= 65536 && v_ <= 65551); }  // RFC 5398
    constexpr std::uint16_t high() const { return static_cast<std::uint16_t>(v_ >> 16); }
    constexpr std::uint16_t low() const { return static_cast<std::uint16_t>(v_); }

    friend constexpr auto operator<=>(const Asn&, const Asn&) = default;
    friend constexpr std::uint64_t hash_value(const Asn& a) { return StableHasher{0x41534eULL}.add_u32(a.v_).finish(); }

private:
    std::uint32_t v_ = 0;
};

// 32-bit router identifier written in dotted-quad form (OSPF/BGP). 0 means "not assigned".
class RouterId {
public:
    static constexpr unsigned bits = 32;
    constexpr RouterId() = default;
    constexpr explicit RouterId(std::uint32_t v) : v_(v) {}
    constexpr explicit RouterId(const Ipv4Address& a) : v_(a.to_uint32()) {}
    constexpr std::uint32_t value() const { return v_; }
    constexpr Ipv4Address as_ipv4() const { return Ipv4Address{v_}; }
    constexpr bool is_unassigned() const { return v_ == 0; }
    static Parsed<RouterId> parse(std::string_view s);  // dotted quad, same grammar as Ipv4Address
    std::string to_string() const;

    friend constexpr auto operator<=>(const RouterId&, const RouterId&) = default;
    friend constexpr std::uint64_t hash_value(const RouterId& r) { return StableHasher{0x524944ULL}.add_u32(r.v_).finish(); }

private:
    std::uint32_t v_ = 0;
};

}  // namespace netlab::netaddr

template <>
struct std::formatter<netlab::netaddr::Port> : std::formatter<std::string_view> {
    template <class Ctx>
    auto format(const netlab::netaddr::Port& p, Ctx& ctx) const {
        return std::formatter<std::string_view>::format(p.to_string(), ctx);
    }
};
template <>
struct std::formatter<netlab::netaddr::VlanId> : std::formatter<std::string_view> {
    template <class Ctx>
    auto format(const netlab::netaddr::VlanId& v, Ctx& ctx) const {
        return std::formatter<std::string_view>::format(v.to_string(), ctx);
    }
};
// Spec: "" asplain, "d" asdot+.
template <>
struct std::formatter<netlab::netaddr::Asn> {
    bool asdot = false;
    constexpr auto parse(std::format_parse_context& ctx) {
        auto it = ctx.begin();
        while (it != ctx.end() && *it != '}') {
            if (*it == 'd') asdot = true;
            else throw std::format_error("bad Asn format spec");
            ++it;
        }
        return it;
    }
    template <class Ctx>
    auto format(const netlab::netaddr::Asn& a, Ctx& ctx) const {
        return std::format_to(ctx.out(), "{}", asdot ? a.to_asdot_string() : a.to_string());
    }
};
template <>
struct std::formatter<netlab::netaddr::RouterId> : std::formatter<std::string_view> {
    template <class Ctx>
    auto format(const netlab::netaddr::RouterId& r, Ctx& ctx) const {
        return std::formatter<std::string_view>::format(r.to_string(), ctx);
    }
};
