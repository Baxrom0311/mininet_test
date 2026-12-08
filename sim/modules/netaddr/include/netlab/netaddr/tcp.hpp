#pragma once
#include <cstdint>
#include <variant>
#include <vector>

#include "netlab/netaddr/codec.hpp"
#include "netlab/netaddr/ids.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"

namespace netlab::netaddr {

// RFC 9293 control bits (plus the historic NS bit of RFC 3540 in bit 8).
struct TcpFlags {
    bool fin = false, syn = false, rst = false, psh = false, ack = false, urg = false, ece = false, cwr = false, ns = false;

    constexpr std::uint16_t to_bits() const {  // 9 bits: NS CWR ECE URG ACK PSH RST SYN FIN
        return static_cast<std::uint16_t>((ns ? 0x100 : 0) | (cwr ? 0x80 : 0) | (ece ? 0x40 : 0) | (urg ? 0x20 : 0) |
                                          (ack ? 0x10 : 0) | (psh ? 0x08 : 0) | (rst ? 0x04 : 0) | (syn ? 0x02 : 0) |
                                          (fin ? 0x01 : 0));
    }
    static constexpr TcpFlags from_bits(std::uint16_t b) {
        TcpFlags f;
        f.fin = b & 0x01;
        f.syn = b & 0x02;
        f.rst = b & 0x04;
        f.psh = b & 0x08;
        f.ack = b & 0x10;
        f.urg = b & 0x20;
        f.ece = b & 0x40;
        f.cwr = b & 0x80;
        f.ns = b & 0x100;
        return f;
    }
    constexpr bool operator==(const TcpFlags&) const = default;
};

namespace tcpopt {
inline constexpr std::uint8_t end_of_list = 0, nop = 1, mss = 2, window_scale = 3, sack_permitted = 4, sack = 5,
                              timestamps = 8;
}

struct TcpOptionMss { std::uint16_t mss = 536; constexpr bool operator==(const TcpOptionMss&) const = default; };
struct TcpOptionWindowScale { std::uint8_t shift = 0; constexpr bool operator==(const TcpOptionWindowScale&) const = default; };
struct TcpOptionSackPermitted { constexpr bool operator==(const TcpOptionSackPermitted&) const = default; };
struct TcpSackBlock { std::uint32_t left = 0, right = 0; constexpr bool operator==(const TcpSackBlock&) const = default; };
struct TcpOptionSack { std::vector<TcpSackBlock> blocks; bool operator==(const TcpOptionSack&) const = default; };  // 1..4 blocks
struct TcpOptionTimestamps { std::uint32_t value = 0, echo_reply = 0; constexpr bool operator==(const TcpOptionTimestamps&) const = default; };
struct TcpOptionNop { constexpr bool operator==(const TcpOptionNop&) const = default; };
// Any kind we do not interpret, kept verbatim (data excludes kind and length bytes).
struct TcpOptionUnknown { std::uint8_t kind = 0; Bytes data; bool operator==(const TcpOptionUnknown&) const = default; };

using TcpOption = std::variant<TcpOptionMss, TcpOptionWindowScale, TcpOptionSackPermitted, TcpOptionSack, TcpOptionTimestamps,
                               TcpOptionNop, TcpOptionUnknown>;

// Encoded length in bytes of one option.
std::size_t option_size(const TcpOption& o);
// The option area on its own (no padding). Same validation rules as the header codec.
CodecResult<Bytes> encode_tcp_options(const std::vector<TcpOption>& options);
CodecResult<std::vector<TcpOption>> decode_tcp_options(ByteSpan option_area);

// RFC 9293 header. `data_offset` and `checksum` are derived on encode: options are emitted in the
// given order and the area is padded to a 4-byte boundary with End-of-Option-List (zero) bytes.
struct TcpHeader {
    static constexpr std::size_t min_size = 20;
    static constexpr std::size_t max_size = 60;

    Port src_port{};
    Port dst_port{};
    std::uint32_t seq = 0;
    std::uint32_t ack = 0;
    std::uint8_t reserved = 0;  // 3 bits after data offset (must be 0)
    TcpFlags flags{};
    std::uint16_t window = 0;
    std::uint16_t urgent_pointer = 0;
    std::vector<TcpOption> options;

    // Decode-only diagnostics.
    std::uint8_t data_offset = 5;  // in 32-bit words
    std::uint16_t checksum = 0;

    std::size_t options_size() const;
    std::size_t size() const { return min_size + ((options_size() + 3) / 4) * 4; }

    // Convenience accessors for the common options (first occurrence).
    const TcpOptionMss* mss() const;
    const TcpOptionWindowScale* window_scale() const;
    bool sack_permitted() const;
    const TcpOptionSack* sack() const;
    const TcpOptionTimestamps* timestamps() const;

    bool operator==(const TcpHeader& o) const {
        return src_port == o.src_port && dst_port == o.dst_port && seq == o.seq && ack == o.ack && reserved == o.reserved &&
               flags == o.flags && window == o.window && urgent_pointer == o.urgent_pointer && options == o.options;
    }
};

// Options area > 40 bytes, or a SACK option with 0 or > 4 blocks -> not_serializable.
CodecStatus encode(const TcpHeader& h, packet::BitWriter& w);
CodecResult<Bytes> encode(const TcpHeader& h);
// Rejects data_offset < 5 or beyond the available bytes, and malformed options (length byte < 2,
// running past the option area, wrong length for a known kind) with invalid_format.
template <>
CodecResult<Decoded<TcpHeader>> decode<TcpHeader>(ByteSpan data, std::size_t bit_offset);

// Header + payload with the checksum computed over the pseudo-header. Header + payload longer than
// 65535 bytes -> out_of_range (the pseudo-header length is 16 bits).
CodecResult<Bytes> encode_tcp(const TcpHeader& h, ByteSpan payload, const Ipv4Address& src, const Ipv4Address& dst);
CodecResult<Bytes> encode_tcp(const TcpHeader& h, ByteSpan payload, const Ipv6Address& src, const Ipv6Address& dst);
bool verify_tcp(ByteSpan segment, const Ipv4Address& src, const Ipv4Address& dst);
bool verify_tcp(ByteSpan segment, const Ipv6Address& src, const Ipv6Address& dst);

}  // namespace netlab::netaddr
