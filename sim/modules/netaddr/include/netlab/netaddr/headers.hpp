#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "netlab/netaddr/error.hpp"
#include "netlab/netaddr/ids.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"
#include "netlab/netaddr/mac.hpp"
#include "netlab/packet/bitio.hpp"

// Bit-exact wire headers. Every struct is plain data; encode() produces the exact bytes a real
// stack would transmit and decode() parses them back (big-endian, via the packet module's
// bit I/O). Decoders validate structure (version nibbles, length fields, option framing) and
// never read past the input; they report Error{code, byte position}.
namespace netlab::netaddr {

using Bytes = std::vector<std::byte>;
using ByteView = std::span<const std::byte>;

// Serialises an address into bytes for checksum/pseudo-header use.
inline std::array<std::byte, 4> to_bytes(Ipv4Address a) {
    const auto b = a.bytes();
    return {std::byte{b[0]}, std::byte{b[1]}, std::byte{b[2]}, std::byte{b[3]}};
}
inline std::array<std::byte, 16> to_bytes(const Ipv6Address& a) {
    std::array<std::byte, 16> out{};
    for (std::size_t i = 0; i < 16; ++i) out[i] = std::byte{a.bytes()[i]};
    return out;
}
Bytes to_byte_vector(std::span<const std::byte> s);

// ---------------------------------------------------------------- Ethernet II / 802.1Q
struct VlanTag {
    std::uint8_t pcp = 0;  // priority code point, 3 bits
    bool dei = false;      // drop eligible indicator (formerly CFI), 1 bit
    VlanId vid{};          // 12 bits
    bool operator==(const VlanTag&) const = default;
};

namespace ethernet {
inline constexpr std::size_t header_size = 14;         // dst, src, type
inline constexpr std::size_t tagged_header_size = 18;  // with one 802.1Q tag
inline constexpr std::size_t fcs_size = 4;
inline constexpr std::size_t min_frame_size = 64;      // dst..fcs, untagged
inline constexpr std::size_t max_payload = 1500;
inline constexpr std::size_t min_payload = 46;
inline constexpr unsigned preamble_sfd_bits = 64;      // 7-byte preamble + SFD
inline constexpr unsigned interframe_gap_bits = 96;
}  // namespace ethernet

struct EthernetHeader {
    MacAddress dst{};
    MacAddress src{};
    std::optional<VlanTag> vlan;  // present => 0x8100 TPID + TCI inserted before ethertype
    std::uint16_t ethertype = 0;

    std::size_t encoded_size() const { return vlan ? ethernet::tagged_header_size : ethernet::header_size; }
    Status encode_into(packet::BitWriter& w) const;
    Result<Bytes> encode() const;
    static Result<EthernetHeader> decode(ByteView data);
    bool operator==(const EthernetHeader&) const = default;
};

// Whole frame without preamble: header + payload (zero padded to the 46/42-byte minimum) + FCS.
// The body is copied into a buffer reserved once (not pushed through the bit writer byte by byte).
Result<Bytes> ethernet_frame(const EthernetHeader& h, ByteView payload, bool pad_to_minimum = true);

// ---------------------------------------------------------------- ARP (Ethernet / IPv4)
namespace arp {
inline constexpr std::uint16_t hardware_ethernet = 1;
inline constexpr std::uint16_t op_request = 1;
inline constexpr std::uint16_t op_reply = 2;
inline constexpr std::size_t packet_size = 28;
}  // namespace arp

struct ArpPacket {
    std::uint16_t hardware_type = arp::hardware_ethernet;
    std::uint16_t protocol_type = ethertype::ipv4;
    // hardware/protocol address lengths are fixed at 6 and 4 by this codec.
    std::uint16_t opcode = arp::op_request;
    MacAddress sender_mac{};
    Ipv4Address sender_ip{};
    MacAddress target_mac{};
    Ipv4Address target_ip{};

    static constexpr std::size_t encoded_size() { return arp::packet_size; }
    Status encode_into(packet::BitWriter& w) const;
    Result<Bytes> encode() const;
    static Result<ArpPacket> decode(ByteView data);
    bool operator==(const ArpPacket&) const = default;
};

// ---------------------------------------------------------------- IPv4
namespace ipv4 {
inline constexpr std::size_t min_header_size = 20;
inline constexpr std::size_t max_header_size = 60;
inline constexpr std::size_t max_options_size = 40;
}  // namespace ipv4

struct Ipv4Header {
    std::uint8_t dscp = 0;  // 6 bits
    std::uint8_t ecn = 0;   // 2 bits
    std::uint16_t total_length = 0;
    std::uint16_t identification = 0;
    bool reserved_flag = false;  // the "evil bit", must be 0
    bool dont_fragment = false;
    bool more_fragments = false;
    std::uint16_t fragment_offset = 0;  // 13 bits, units of 8 bytes
    std::uint8_t ttl = 64;
    std::uint8_t protocol = 0;
    // The checksum as received: decode() fills it, encode() never reads it. Encoding always
    // computes the checksum from the other fields, so decode -> change TTL -> encode yields a
    // valid header; pass an explicit value to encode()/encode_into() to emit a chosen one.
    std::uint16_t header_checksum = 0;
    Ipv4Address src{};
    Ipv4Address dst{};
    // Raw options, at most 40 bytes; encode pads with End-of-Options (0) to a 4-byte multiple.
    Bytes options;

    std::size_t header_length() const { return ipv4::min_header_size + ((options.size() + 3) / 4) * 4; }
    std::uint8_t ihl() const { return static_cast<std::uint8_t>(header_length() / 4); }
    std::uint8_t tos() const { return static_cast<std::uint8_t>((dscp << 2) | ecn); }
    // Checksum of the header as encode() would emit it, computed straight from the fields
    // (no serialisation). Fails with the error encode() would report for an unencodable header.
    Result<std::uint16_t> compute_checksum() const;
    // `checksum` given: written verbatim (traces, deliberately corrupt headers); else computed.
    Status encode_into(packet::BitWriter& w, std::optional<std::uint16_t> checksum = std::nullopt) const;
    Result<Bytes> encode(std::optional<std::uint16_t> checksum = std::nullopt) const;
    // Stores the received checksum in header_checksum; verifies it unless told not to.
    static Result<Ipv4Header> decode(ByteView data, bool verify_checksum = true);
    bool operator==(const Ipv4Header&) const = default;
};

// ---------------------------------------------------------------- IPv6 base header
namespace ipv6 {
inline constexpr std::size_t header_size = 40;
}

struct Ipv6Header {
    std::uint8_t traffic_class = 0;
    std::uint32_t flow_label = 0;  // 20 bits
    std::uint16_t payload_length = 0;
    std::uint8_t next_header = ipproto::no_next_header;
    std::uint8_t hop_limit = 64;
    Ipv6Address src{};
    Ipv6Address dst{};

    static constexpr std::size_t encoded_size() { return ipv6::header_size; }
    Status encode_into(packet::BitWriter& w) const;
    Result<Bytes> encode() const;
    static Result<Ipv6Header> decode(ByteView data);
    bool operator==(const Ipv6Header&) const = default;
};

// ---------------------------------------------------------------- ICMPv4 / ICMPv6
enum class Icmpv4Type : std::uint8_t {
    echo_reply = 0,
    dest_unreachable = 3,
    redirect = 5,
    echo_request = 8,
    router_advertisement = 9,
    router_solicitation = 10,
    time_exceeded = 11,
    parameter_problem = 12,
    timestamp = 13,
    timestamp_reply = 14,
};
enum class Icmpv4Unreachable : std::uint8_t {
    net = 0, host = 1, protocol = 2, port = 3, fragmentation_needed = 4, source_route_failed = 5,
};
enum class Icmpv6Type : std::uint8_t {
    dest_unreachable = 1,
    packet_too_big = 2,
    time_exceeded = 3,
    parameter_problem = 4,
    echo_request = 128,
    echo_reply = 129,
    router_solicitation = 133,
    router_advertisement = 134,
    neighbor_solicitation = 135,
    neighbor_advertisement = 136,
    redirect = 137,
};

// Common 8-byte ICMP header (same layout for v4 and v6); the message body follows.
struct IcmpHeader {
    std::uint8_t type = 0;
    std::uint8_t code = 0;
    // As received (decode fills it). encode_icmpv4/v6 always recompute it over header + body
    // unless given an explicit value; encode_into() writes the 8 header bytes with this field
    // verbatim because the checksum also covers the body it cannot see.
    std::uint16_t checksum = 0;
    std::uint32_t rest = 0;  // identifier<<16 | sequence for echo; MTU for too-big; etc.

    static constexpr std::size_t encoded_size() { return 8; }
    constexpr std::uint16_t identifier() const { return static_cast<std::uint16_t>(rest >> 16); }
    constexpr std::uint16_t sequence() const { return static_cast<std::uint16_t>(rest & 0xFFFF); }
    static constexpr IcmpHeader echo(std::uint8_t type, std::uint16_t id, std::uint16_t seq) {
        return IcmpHeader{type, 0, 0, (static_cast<std::uint32_t>(id) << 16) | seq};
    }
    Status encode_into(packet::BitWriter& w) const;
    static Result<IcmpHeader> decode(ByteView data);
    bool operator==(const IcmpHeader&) const = default;
};

// Full ICMPv4 message: header + body with the checksum over both, computed unless `checksum`
// is given (then written verbatim). h.checksum is ignored, so a decoded request can be turned
// into a reply and re-encoded.
Result<Bytes> encode_icmpv4(const IcmpHeader& h, ByteView body, std::optional<std::uint16_t> checksum = std::nullopt);
bool icmpv4_checksum_valid(ByteView message);
// ICMPv6 includes the IPv6 pseudo header (RFC 8200 8.1) in its checksum.
Result<Bytes> encode_icmpv6(const IcmpHeader& h, ByteView body, const Ipv6Address& src, const Ipv6Address& dst,
                            std::optional<std::uint16_t> checksum = std::nullopt);
bool icmpv6_checksum_valid(ByteView message, const Ipv6Address& src, const Ipv6Address& dst);

// ---------------------------------------------------------------- UDP
struct UdpHeader {
    Port src_port{};
    Port dst_port{};
    std::uint16_t length = 0;    // header + payload
    std::uint16_t checksum = 0;  // 0 = none (IPv4 only); written as given

    static constexpr std::size_t encoded_size() { return 8; }
    Status encode_into(packet::BitWriter& w) const;
    Result<Bytes> encode() const;
    static Result<UdpHeader> decode(ByteView data);
    bool operator==(const UdpHeader&) const = default;
};

// Transport checksum over pseudo header + header + payload (RFC 768/793 for IPv4, RFC 8200 for
// IPv6). To compute: `header` is the transport header with its checksum field zero. To verify a
// received segment: pass the wire bytes (header + payload, checksum included) and expect 0.
// Fails with invalid_argument when header + payload does not fit the pseudo header's length
// field (16 bits for IPv4, 32 for IPv6) instead of silently wrapping.
Result<std::uint16_t> transport_checksum(Ipv4Address src, Ipv4Address dst, std::uint8_t protocol, ByteView header,
                                         ByteView payload);
Result<std::uint16_t> transport_checksum(const Ipv6Address& src, const Ipv6Address& dst, std::uint8_t next_header,
                                         ByteView header, ByteView payload);
// UDP checksum of h over payload; a computed 0 is sent as 0xFFFF (RFC 768).
Result<std::uint16_t> udp_checksum(const UdpHeader& h, ByteView payload, Ipv4Address src, Ipv4Address dst);
Result<std::uint16_t> udp_checksum(const UdpHeader& h, ByteView payload, const Ipv6Address& src,
                                   const Ipv6Address& dst);
// Receiver side, over the wire bytes of header + payload. IPv4: a zero checksum field means
// "none" and is accepted; IPv6: a zero field is invalid (RFC 8200 8.1).
bool udp_checksum_valid(ByteView datagram, Ipv4Address src, Ipv4Address dst);
bool udp_checksum_valid(ByteView datagram, const Ipv6Address& src, const Ipv6Address& dst);

// ---------------------------------------------------------------- TCP
namespace tcp_flags {
// Same bit values as the real header's low byte (and as the OPNET TCP model uses them).
inline constexpr std::uint16_t fin = 0x001, syn = 0x002, rst = 0x004, psh = 0x008, ack = 0x010, urg = 0x020,
                               ece = 0x040, cwr = 0x080, ns = 0x100;
}  // namespace tcp_flags

namespace tcp_option {
inline constexpr std::uint8_t end = 0, nop = 1, mss = 2, window_scale = 3, sack_permitted = 4, sack = 5,
                              timestamps = 8;
}

struct TcpSackBlock {
    std::uint32_t left = 0;
    std::uint32_t right = 0;
    bool operator==(const TcpSackBlock&) const = default;
};
struct TcpTimestamps {
    std::uint32_t value = 0;
    std::uint32_t echo_reply = 0;
    bool operator==(const TcpTimestamps&) const = default;
};
struct TcpRawOption {  // option kinds this codec does not interpret, kept for round trips
    std::uint8_t kind = 0;  // never end/nop or a kind with a typed field above (encode rejects those)
    Bytes data;
    bool operator==(const TcpRawOption&) const = default;
};

// How encode lays the options out. `compact` is the canonical order with no NOPs (MSS,
// SACK-permitted, WS, TS, SACK, others, End-of-Options padding); `word_aligned` is the layout
// common stacks emit, each option padded with leading NOPs to end on a 32-bit boundary (NOP NOP
// SACK-permitted, NOP WS, NOP NOP TS, NOP NOP SACK), which also gives the per-option sizes the
// reference OPNET TCP model accounts (MSS 4, SACK-permitted 4, WS 4, TS 12 bytes; a SYN with all
// four is 24 option bytes instead of 20). Decoding accepts either; it is a policy, not data.
enum class TcpOptionLayout : std::uint8_t { compact, word_aligned };
struct TcpOptions {
    std::optional<std::uint16_t> mss;
    std::optional<std::uint8_t> window_scale;
    bool sack_permitted = false;
    std::optional<TcpTimestamps> timestamps;
    std::vector<TcpSackBlock> sack;
    std::vector<TcpRawOption> other;

    // Bytes needed before padding; encode pads with End-of-Options to a 4-byte multiple.
    std::size_t raw_size(TcpOptionLayout layout = TcpOptionLayout::compact) const;
    std::size_t encoded_size(TcpOptionLayout layout = TcpOptionLayout::compact) const {
        return ((raw_size(layout) + 3) / 4) * 4;
    }
    bool empty() const { return raw_size() == 0; }
    bool operator==(const TcpOptions&) const = default;
};

struct TcpHeader {
    Port src_port{};
    Port dst_port{};
    std::uint32_t seq = 0;
    std::uint32_t ack = 0;
    std::uint8_t reserved = 0;  // 3 bits after the data offset
    std::uint16_t flags = 0;    // 9 bits: NS + CWR ECE URG ACK PSH RST SYN FIN
    std::uint16_t window = 0;
    std::uint16_t checksum = 0;  // written as given; see tcp_checksum()
    std::uint16_t urgent_pointer = 0;
    TcpOptions options;

    static constexpr std::size_t min_size = 20;
    static constexpr std::size_t max_size = 60;
    // Size of the header as encode(layout) emits it. A decoded header re-encodes canonically,
    // so this can differ from the received header length (NOP padding, early End-of-Options,
    // another option order): use decode_segment() for the wire length and payload offset.
    std::size_t encoded_size(TcpOptionLayout layout = TcpOptionLayout::compact) const {
        return min_size + options.encoded_size(layout);
    }
    std::uint8_t data_offset(TcpOptionLayout layout = TcpOptionLayout::compact) const {
        return static_cast<std::uint8_t>(encoded_size(layout) / 4);
    }
    constexpr bool has(std::uint16_t f) const { return (flags & f) == f; }
    Status encode_into(packet::BitWriter& w, TcpOptionLayout layout = TcpOptionLayout::compact) const;
    Result<Bytes> encode(TcpOptionLayout layout = TcpOptionLayout::compact) const;
    // Header only; options are canonicalised (NOP/End padding dropped, typed kinds extracted).
    static Result<TcpHeader> decode(ByteView data);
    struct Segment;
    // Header plus where the payload starts in the input (data offset * 4 as received).
    static Result<Segment> decode_segment(ByteView segment);
    bool operator==(const TcpHeader&) const = default;
};

struct TcpHeader::Segment {
    TcpHeader header;
    std::size_t header_length = 0;  // bytes of header on the wire; payload begins here
    ByteView payload;               // the rest of the input (a view into it)
};

// Sender side: checksum of h (canonically encoded with its checksum field zero) over payload.
// Fails when h cannot be encoded. For a received segment use tcp_checksum_valid on the wire
// bytes: the struct re-encodes canonically, which differs from a non-canonical option layout.
Result<std::uint16_t> tcp_checksum(const TcpHeader& h, ByteView payload, Ipv4Address src, Ipv4Address dst);
Result<std::uint16_t> tcp_checksum(const TcpHeader& h, ByteView payload, const Ipv6Address& src,
                                   const Ipv6Address& dst);
// Receiver side, over the wire bytes of header + payload.
bool tcp_checksum_valid(ByteView segment, Ipv4Address src, Ipv4Address dst);
bool tcp_checksum_valid(ByteView segment, const Ipv6Address& src, const Ipv6Address& dst);

// The option area alone (chosen layout, padded to a 4-byte multiple) and its inverse, which
// accepts any order plus NOP/End padding. Error positions are relative to the option area.
// Encoding rejects `other` entries whose kind is end, nop or one of the typed kinds above
// (they would not decode back into `other`), with invalid_argument.
Result<Bytes> encode_tcp_options(const TcpOptions& o, TcpOptionLayout layout = TcpOptionLayout::compact);
Result<TcpOptions> decode_tcp_options(ByteView area);

}  // namespace netlab::netaddr
