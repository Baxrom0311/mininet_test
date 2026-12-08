#pragma once
#include <cstdint>

#include "netlab/netaddr/codec.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"

namespace netlab::netaddr {

// ICMPv4 (RFC 792) and ICMPv6 (RFC 4443) share one 8-byte fixed header layout:
// type(8) code(8) checksum(16) rest(32). The meaning of `rest` depends on the type; helpers below
// cover the common ones. The message body (for echo: the data; for errors: the quoted datagram)
// follows and is left to the caller, but is needed for the checksum.
struct IcmpHeader {
    static constexpr std::size_t size = 8;
    std::uint8_t type = 0;
    std::uint8_t code = 0;
    std::uint16_t checksum = 0;  // decode: received value; encode: ignored (see encode_with_checksum)
    std::uint32_t rest = 0;

    // Echo request/reply layout of `rest`.
    constexpr std::uint16_t identifier() const { return static_cast<std::uint16_t>(rest >> 16); }
    constexpr std::uint16_t sequence() const { return static_cast<std::uint16_t>(rest); }
    constexpr void set_echo(std::uint16_t id, std::uint16_t seq) { rest = (static_cast<std::uint32_t>(id) << 16) | seq; }
    // Parameter problem (v4): pointer in the top byte. Packet too big (v6): MTU in all 32 bits.
    constexpr std::uint8_t pointer() const { return static_cast<std::uint8_t>(rest >> 24); }
    constexpr std::uint32_t mtu() const { return rest; }
    constexpr bool operator==(const IcmpHeader&) const = default;
};

namespace icmpv4 {
inline constexpr std::uint8_t echo_reply = 0, destination_unreachable = 3, source_quench = 4, redirect = 5, echo_request = 8,
                              router_advertisement = 9, router_solicitation = 10, time_exceeded = 11, parameter_problem = 12,
                              timestamp = 13, timestamp_reply = 14;
// Destination unreachable codes.
inline constexpr std::uint8_t net_unreachable = 0, host_unreachable = 1, protocol_unreachable = 2, port_unreachable = 3,
                              fragmentation_needed = 4, source_route_failed = 5;
// Time exceeded codes.
inline constexpr std::uint8_t ttl_exceeded = 0, reassembly_timeout = 1;
constexpr bool is_error(std::uint8_t type) {
    return type == destination_unreachable || type == source_quench || type == redirect || type == time_exceeded ||
           type == parameter_problem;
}
}  // namespace icmpv4

namespace icmpv6 {
inline constexpr std::uint8_t destination_unreachable = 1, packet_too_big = 2, time_exceeded = 3, parameter_problem = 4,
                              echo_request = 128, echo_reply = 129, mld_query = 130, mld_report = 131, mld_done = 132,
                              router_solicitation = 133, router_advertisement = 134, neighbor_solicitation = 135,
                              neighbor_advertisement = 136, redirect = 137;
// Destination unreachable codes.
inline constexpr std::uint8_t no_route = 0, admin_prohibited = 1, beyond_scope = 2, address_unreachable = 3,
                              port_unreachable = 4;
constexpr bool is_error(std::uint8_t type) { return type < 128; }
constexpr bool is_informational(std::uint8_t type) { return type >= 128; }
}  // namespace icmpv6

// Raw header, checksum field written as given.
CodecStatus encode(const IcmpHeader& h, packet::BitWriter& w);
CodecResult<Bytes> encode(const IcmpHeader& h);
template <>
CodecResult<Decoded<IcmpHeader>> decode<IcmpHeader>(ByteSpan data, std::size_t bit_offset);

// ICMPv4: header + body with the checksum computed over both (no pseudo-header).
CodecResult<Bytes> encode_icmpv4(IcmpHeader h, ByteSpan body);
bool verify_icmpv4(ByteSpan message);  // header + body as received
// ICMPv6: checksum includes the IPv6 pseudo-header (next header 58).
CodecResult<Bytes> encode_icmpv6(IcmpHeader h, ByteSpan body, const Ipv6Address& src, const Ipv6Address& dst);
bool verify_icmpv6(ByteSpan message, const Ipv6Address& src, const Ipv6Address& dst);

}  // namespace netlab::netaddr
