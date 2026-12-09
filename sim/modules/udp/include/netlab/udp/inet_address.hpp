#pragma once
// Address type of the transport interface: an IPv4 or IPv6 address, or "invalid".
//
// The reference transport layer passes addresses to and from IP as a tagged union that can hold
// either family, plus an invalid value; applications above TPAL never see it, they use symbolic
// TPAL address strings. We model it as a value type (never a pointer), and ICI fields carry its
// canonical text form, so nothing in a result depends on an address ever being a pointer.
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"

namespace netlab::udp {

enum class AddrFamily : std::uint8_t { Invalid = 0, V4 = 4, V6 = 6 };

class InetAddress {
public:
    constexpr InetAddress() = default;
    constexpr explicit InetAddress(netaddr::Ipv4Address a) : family_(AddrFamily::V4), v4_(a) {}
    explicit InetAddress(const netaddr::Ipv6Address& a) : family_(AddrFamily::V6), v6_(a) {}

    static constexpr InetAddress invalid() { return {}; }
    // 255.255.255.255, the destination of a TPAL "broadcast" open.
    static constexpr InetAddress broadcast_v4() { return InetAddress{netaddr::Ipv4Address::broadcast()}; }

    constexpr AddrFamily family() const { return family_; }
    constexpr bool valid() const { return family_ != AddrFamily::Invalid; }
    constexpr bool is_v4() const { return family_ == AddrFamily::V4; }
    constexpr bool is_v6() const { return family_ == AddrFamily::V6; }
    constexpr netaddr::Ipv4Address v4() const { return v4_; }
    const netaddr::Ipv6Address& v6() const { return v6_; }

    constexpr bool is_multicast() const {
        return family_ == AddrFamily::V4 ? v4_.is_multicast() : (family_ == AddrFamily::V6 && v6_.is_multicast());
    }
    constexpr bool is_limited_broadcast() const { return family_ == AddrFamily::V4 && v4_.is_limited_broadcast(); }

    // Canonical text: dotted quad, IPv6 text form, or "" for the invalid address.
    std::string to_string() const;
    // Parses either family; "" yields the invalid address. nullopt on a malformed string.
    static std::optional<InetAddress> parse(std::string_view s);

    // The int32 an `udp_command_v3` / `ip_encap_*_v4` ICI field holds: the IPv4 address as a
    // signed 32-bit value, or -16843010 (254.254.254.254) for anything that is not IPv4.
    std::int32_t to_ipv4_int() const;
    static InetAddress from_ipv4_int(std::int32_t v);

    constexpr bool operator==(const InetAddress& o) const {
        if (family_ != o.family_) return false;
        switch (family_) {
            case AddrFamily::V4: return v4_ == o.v4_;
            case AddrFamily::V6: return v6_ == o.v6_;
            case AddrFamily::Invalid: return true;
        }
        return false;
    }

private:
    AddrFamily family_ = AddrFamily::Invalid;
    netaddr::Ipv4Address v4_{};
    netaddr::Ipv6Address v6_{};
};

// True when `s` is the text form of an IPv4 (or IPv6) multicast group, which is how an
// application names a multicast destination in place of a TPAL host name.
bool name_is_ip_mcast_addr(std::string_view s);

}  // namespace netlab::udp
