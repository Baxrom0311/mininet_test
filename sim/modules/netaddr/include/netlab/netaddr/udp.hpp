#pragma once
#include <cstdint>

#include "netlab/netaddr/codec.hpp"
#include "netlab/netaddr/ids.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"

namespace netlab::netaddr {

// RFC 768, 8 bytes.
struct UdpHeader {
    static constexpr std::size_t size = 8;
    Port src_port{};
    Port dst_port{};
    std::uint16_t length = 8;    // header + payload
    std::uint16_t checksum = 0;  // 0 = none (IPv4 only); encode_with_checksum fills it in

    constexpr std::size_t payload_length() const { return length >= size ? length - size : 0; }
    constexpr bool operator==(const UdpHeader&) const = default;
};

CodecStatus encode(const UdpHeader& h, packet::BitWriter& w);
CodecResult<Bytes> encode(const UdpHeader& h);
// Rejects length < 8 (invalid_format).
template <>
CodecResult<Decoded<UdpHeader>> decode<UdpHeader>(ByteSpan data, std::size_t bit_offset);

// Header + payload with length and checksum filled in. A computed checksum of 0 is sent as 0xFFFF
// (RFC 768). payload.size() + 8 must fit in 16 bits.
CodecResult<Bytes> encode_udp(UdpHeader h, ByteSpan payload, const Ipv4Address& src, const Ipv4Address& dst);
CodecResult<Bytes> encode_udp(UdpHeader h, ByteSpan payload, const Ipv6Address& src, const Ipv6Address& dst);
// `datagram` = header + payload as received. Over IPv4 a zero checksum means "absent" and passes.
bool verify_udp(ByteSpan datagram, const Ipv4Address& src, const Ipv4Address& dst);
bool verify_udp(ByteSpan datagram, const Ipv6Address& src, const Ipv6Address& dst);

}  // namespace netlab::netaddr
