#include "netlab/udp/inet_address.hpp"

#include "netlab/udp/constants.hpp"

namespace netlab::udp {

std::string InetAddress::to_string() const {
    switch (family_) {
        case AddrFamily::V4: return v4_.to_string();
        case AddrFamily::V6: return v6_.to_string();
        case AddrFamily::Invalid: break;
    }
    return {};
}

std::optional<InetAddress> InetAddress::parse(std::string_view s) {
    if (s.empty()) return InetAddress::invalid();
    if (auto v4 = netaddr::Ipv4Address::parse(s)) return InetAddress{*v4};
    if (auto v6 = netaddr::Ipv6Address::parse(s)) return InetAddress{*v6};
    return std::nullopt;
}

std::int32_t InetAddress::to_ipv4_int() const {
    if (family_ != AddrFamily::V4) return kIpv4AddrInvalid;
    return static_cast<std::int32_t>(v4_.value());
}

InetAddress InetAddress::from_ipv4_int(std::int32_t v) {
    if (v == kIpv4AddrInvalid) return InetAddress::invalid();
    return InetAddress{netaddr::Ipv4Address{static_cast<std::uint32_t>(v)}};
}

bool name_is_ip_mcast_addr(std::string_view s) {
    auto a = InetAddress::parse(s);
    return a && a->valid() && a->is_multicast();
}

}  // namespace netlab::udp
