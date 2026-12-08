#pragma once
#include <cstdint>

#include "netlab/netaddr/codec.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"

namespace netlab::netaddr {

// IANA protocol numbers shared by the IPv4 protocol field and the IPv6 next-header field.
namespace ipproto {
inline constexpr std::uint8_t hopopt = 0, icmp = 1, igmp = 2, ipv4 = 4, tcp = 6, udp = 17, ipv6 = 41, routing = 43,
                              fragment = 44, gre = 47, esp = 50, ah = 51, icmpv6 = 58, none = 59, dstopts = 60, eigrp = 88,
                              ospf = 89, pim = 103, sctp = 132;
}

// RFC 791 header. `ihl` and `header_checksum` are derived on encode (options are padded to a
// 4-byte boundary with zero bytes = End of Option List). On decode they hold the received values
// and `checksum_ok` says whether the received checksum verifies.
struct Ipv4Header {
    static constexpr std::uint8_t version = 4;
    static constexpr std::size_t min_size = 20;
    static constexpr std::size_t max_options = 40;

    std::uint8_t dscp = 0;          // 6 bits
    std::uint8_t ecn = 0;           // 2 bits
    std::uint16_t total_length = 0;  // header + payload, bytes
    std::uint16_t identification = 0;
    bool reserved_flag = false;     // the "evil bit" (RFC 3514 joke; must be 0)
    bool dont_fragment = false;
    bool more_fragments = false;
    std::uint16_t fragment_offset = 0;  // 13 bits, in 8-byte units
    std::uint8_t ttl = 64;
    std::uint8_t protocol = 0;
    Ipv4Address src{};
    Ipv4Address dst{};
    Bytes options;  // 0..40 bytes, raw

    // Decode-only diagnostics (ignored by encode).
    std::uint8_t ihl = 5;
    std::uint16_t header_checksum = 0;
    bool checksum_ok = true;

    // Header length in bytes after padding the options.
    constexpr std::size_t size() const { return min_size + ((options.size() + 3) / 4) * 4; }
    constexpr std::uint8_t tos() const { return static_cast<std::uint8_t>((dscp << 2) | (ecn & 3)); }
    constexpr std::uint8_t flags() const {
        return static_cast<std::uint8_t>((reserved_flag ? 4 : 0) | (dont_fragment ? 2 : 0) | (more_fragments ? 1 : 0));
    }
    constexpr bool is_fragment() const { return more_fragments || fragment_offset != 0; }
    constexpr std::size_t payload_length() const { return total_length >= size() ? total_length - size() : 0; }
    bool operator==(const Ipv4Header& o) const {
        return dscp == o.dscp && ecn == o.ecn && total_length == o.total_length && identification == o.identification &&
               reserved_flag == o.reserved_flag && dont_fragment == o.dont_fragment && more_fragments == o.more_fragments &&
               fragment_offset == o.fragment_offset && ttl == o.ttl && protocol == o.protocol && src == o.src && dst == o.dst &&
               options == o.options;
    }
};

// Options > 40 bytes -> not_serializable. `total_length` is written as given (a value below the
// header size produces bytes that decode<Ipv4Header> rejects); use encode_ipv4 to derive it.
CodecStatus encode(const Ipv4Header& h, packet::BitWriter& w);
CodecResult<Bytes> encode(const Ipv4Header& h);
// Header + payload with total_length derived (header size + payload). > 65535 bytes -> out_of_range.
CodecResult<Bytes> encode_ipv4(Ipv4Header h, ByteSpan payload);
// Rejects version != 4, ihl < 5, ihl*4 > available bytes, total_length < ihl*4 (invalid_format).
// A wrong checksum is NOT an error (checksum_ok = false) so corrupted datagrams can be counted.
template <>
CodecResult<Decoded<Ipv4Header>> decode<Ipv4Header>(ByteSpan data, std::size_t bit_offset);
// Checksum of an already encoded header (bytes [0, ihl*4)), with its checksum field treated as zero.
// A buffer shorter than 12 bytes has no checksum field and is summed as is (never reads out of bounds).
std::uint16_t ipv4_header_checksum(ByteSpan header);

// RFC 8200 base header, 40 bytes. Extension headers are the next layer's business.
struct Ipv6Header {
    static constexpr std::uint8_t version = 6;
    static constexpr std::size_t size = 40;

    std::uint8_t traffic_class = 0;
    std::uint32_t flow_label = 0;      // 20 bits
    std::uint16_t payload_length = 0;  // bytes after this header (extension headers included)
    std::uint8_t next_header = 0;
    std::uint8_t hop_limit = 64;
    Ipv6Address src{};
    Ipv6Address dst{};

    constexpr std::uint8_t dscp() const { return static_cast<std::uint8_t>(traffic_class >> 2); }
    constexpr std::uint8_t ecn() const { return static_cast<std::uint8_t>(traffic_class & 3); }
    constexpr bool operator==(const Ipv6Header&) const = default;
};

CodecStatus encode(const Ipv6Header& h, packet::BitWriter& w);
CodecResult<Bytes> encode(const Ipv6Header& h);
template <>
CodecResult<Decoded<Ipv6Header>> decode<Ipv6Header>(ByteSpan data, std::size_t bit_offset);

// Pseudo-header checksums for the transport layer (RFC 768/793 for v4, RFC 8200 8.1 for v6).
// `segment` is the complete transport header + payload with its checksum field set to zero.
std::uint16_t transport_checksum(const Ipv4Address& src, const Ipv4Address& dst, std::uint8_t protocol, ByteSpan segment);
std::uint16_t transport_checksum(const Ipv6Address& src, const Ipv6Address& dst, std::uint8_t next_header, ByteSpan segment);

}  // namespace netlab::netaddr
