#pragma once
// Bridge between the simulator's `arp_v2` packet (OPNET field names, integer MAC addresses with
// negative sentinels) and netaddr's bit-exact RFC 826 codec. Needed wherever a frame has to be
// serialised or compared with a capture; the model itself only ever touches the named fields.
#include <cstdint>
#include <optional>

#include "netlab/arp/constants.hpp"
#include "netlab/arp/formats.hpp"
#include "netlab/netaddr/headers.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/mac.hpp"
#include "netlab/packet/packet.hpp"

namespace netlab::arp {

// Largest and smallest integer a 48-bit signed packet field can carry.
inline constexpr std::int64_t kMacFieldMax = (std::int64_t{1} << 47) - 1;
inline constexpr std::int64_t kMacFieldMin = -(std::int64_t{1} << 47);

inline bool mac_field_fits(std::int64_t v) { return v >= kMacFieldMin && v <= kMacFieldMax; }

// Model integer -> 48-bit address. The low 48 bits of the two's-complement value are taken, so
// the broadcast sentinel -1 becomes ff:ff:ff:ff:ff:ff, which is the address it stands for.
inline netaddr::MacAddress mac_to_netaddr(std::int64_t v) {
    return netaddr::MacAddress::from_uint64(static_cast<std::uint64_t>(v) & 0xFFFFFFFFFFFFull);
}

// 48-bit address -> model integer. ff:ff:ff:ff:ff:ff maps back to -1; every other address keeps
// its unsigned value when it fits in the signed field, and is sign-extended otherwise, so the
// mapping is a bijection on the whole 48-bit space.
inline std::int64_t mac_from_netaddr(netaddr::MacAddress m) {
    const std::uint64_t u = m.to_uint64() & 0xFFFFFFFFFFFFull;
    if (u >= (std::uint64_t{1} << 47)) return static_cast<std::int64_t>(u) - (std::int64_t{1} << 48);
    return static_cast<std::int64_t>(u);
}

inline netaddr::Ipv4Address ip_to_netaddr(std::uint32_t v) { return netaddr::Ipv4Address{v}; }
inline std::uint32_t ip_from_netaddr(netaddr::Ipv4Address a) { return a.value(); }

// Reads every named field of an `arp_v2` packet into the wire struct. Returns nullopt when the
// packet has a different format or a field is missing.
std::optional<netaddr::ArpPacket> to_wire(const packet::Packet& pk);

// Writes a wire struct into an `arp_v2` packet (every named field).
bool from_wire(packet::Packet& pk, const netaddr::ArpPacket& w);

}  // namespace netlab::arp
