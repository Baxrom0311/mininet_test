// Bit-exact wire codecs built on the packet module's BitWriter/BitReader.
#include <algorithm>
#include <cstring>

#include "netlab/netaddr/arp.hpp"
#include "netlab/netaddr/checksum.hpp"
#include "netlab/netaddr/ethernet.hpp"
#include "netlab/netaddr/icmp.hpp"
#include "netlab/netaddr/ip.hpp"
#include "netlab/netaddr/tcp.hpp"
#include "netlab/netaddr/udp.hpp"

namespace netlab::netaddr {

using packet::BitReader;
using packet::BitWriter;
using packet::fail;

namespace {

CodecResult<Bytes> finish(const auto& h) {
    BitWriter w;
    if (auto s = encode(h, w); !s) return std::unexpected(s.error());
    return w.take();
}

void put_mac(BitWriter& w, const MacAddress& m) { w.put(m.to_uint64(), 48); }
void put_ipv4(BitWriter& w, const Ipv4Address& a) { w.put(a.to_uint32(), 32); }
void put_ipv6(BitWriter& w, const Ipv6Address& a) {
    w.put(a.high64(), 64);
    w.put(a.low64(), 64);
}
void put_bytes(BitWriter& w, ByteSpan b) { w.put_bytes(b); }

// Reader wrapper that remembers the first error so a decoder can read a whole fixed layout and check once.
struct Reader {
    BitReader r;
    std::optional<CodecError> err;
    explicit Reader(ByteSpan d, std::size_t bit) : r(d, bit) {}
    std::uint64_t u(unsigned n) {
        if (err) return 0;
        auto v = r.get(n);
        if (!v) {
            err = v.error();
            return 0;
        }
        return *v;
    }
    std::uint8_t u8() { return static_cast<std::uint8_t>(u(8)); }
    std::uint16_t u16() { return static_cast<std::uint16_t>(u(16)); }
    std::uint32_t u32() { return static_cast<std::uint32_t>(u(32)); }
    MacAddress mac() { return MacAddress::from_uint64(u(48)); }
    Ipv4Address ipv4() { return Ipv4Address{u32()}; }
    Ipv6Address ipv6() {
        auto hi = u(64);
        auto lo = u(64);
        return Ipv6Address::from_u64(hi, lo);
    }
    Bytes bytes(std::size_t n) {
        Bytes out(n);
        for (auto& b : out) b = static_cast<std::byte>(u8());
        return out;
    }
    std::size_t pos() const { return r.bit_pos(); }
    std::size_t remaining() const { return r.remaining(); }
};

std::unexpected<CodecError> bad(std::string m) { return fail(CodecErrc::invalid_format, std::move(m)); }

ByteSpan sub(ByteSpan s, std::size_t off, std::size_t n) { return s.subspan(off, n); }

// Writes a 16-bit value at `off` into a byte vector.
void store_u16(Bytes& b, std::size_t off, std::uint16_t v) {
    b[off] = static_cast<std::byte>(v >> 8);
    b[off + 1] = static_cast<std::byte>(v & 0xff);
}
Bytes concat(Bytes head, ByteSpan tail) {
    head.insert(head.end(), tail.begin(), tail.end());
    return head;
}

}  // namespace

// ------------------------------------------------------------------ Ethernet

CodecStatus encode(const EthernetHeader& h, BitWriter& w) {
    put_mac(w, h.dst);
    put_mac(w, h.src);
    if (h.tag) {
        w.put(ethertype::vlan, 16);
        w.put(h.tag->tci(), 16);
    }
    w.put(h.ethertype, 16);
    return {};
}
CodecResult<Bytes> encode(const EthernetHeader& h) { return finish(h); }

template <>
CodecResult<Decoded<EthernetHeader>> decode<EthernetHeader>(ByteSpan data, std::size_t bit_offset) {
    Reader r(data, bit_offset);
    EthernetHeader h;
    h.dst = r.mac();
    h.src = r.mac();
    std::uint16_t type = r.u16();
    if (type == ethertype::vlan) {
        h.tag = VlanTag::from_tci(r.u16());
        type = r.u16();
    }
    h.ethertype = type;
    if (r.err) return std::unexpected(*r.err);
    return Decoded<EthernetHeader>{std::move(h), r.pos()};
}

Bytes append_fcs(Bytes frame) {
    auto crc = crc32_ieee(frame);
    for (auto b : fcs_bytes(crc)) frame.push_back(static_cast<std::byte>(b));
    return frame;
}
bool verify_fcs(ByteSpan frame_with_fcs) {
    if (frame_with_fcs.size() < 4) return false;
    return crc32_ieee(frame_with_fcs) == crc32_residue;
}

// ------------------------------------------------------------------ ARP

CodecStatus encode(const ArpPacket& h, BitWriter& w) {
    if (h.hardware_length != 6 || h.protocol_length != 4)
        return fail(CodecErrc::not_serializable, "arp: only 6-byte hardware / 4-byte protocol addresses are encodable");
    w.put(h.hardware_type, 16);
    w.put(h.protocol_type, 16);
    w.put(h.hardware_length, 8);
    w.put(h.protocol_length, 8);
    w.put(static_cast<std::uint16_t>(h.operation), 16);
    put_mac(w, h.sender_mac);
    put_ipv4(w, h.sender_ip);
    put_mac(w, h.target_mac);
    put_ipv4(w, h.target_ip);
    return {};
}
CodecResult<Bytes> encode(const ArpPacket& h) { return finish(h); }

template <>
CodecResult<Decoded<ArpPacket>> decode<ArpPacket>(ByteSpan data, std::size_t bit_offset) {
    Reader r(data, bit_offset);
    ArpPacket h;
    h.hardware_type = r.u16();
    h.protocol_type = r.u16();
    h.hardware_length = r.u8();
    h.protocol_length = r.u8();
    if (r.err) return std::unexpected(*r.err);
    if (h.hardware_length != 6 || h.protocol_length != 4)
        return fail(CodecErrc::not_serializable, "arp: unsupported address lengths");
    h.operation = static_cast<ArpPacket::Op>(r.u16());
    h.sender_mac = r.mac();
    h.sender_ip = r.ipv4();
    h.target_mac = r.mac();
    h.target_ip = r.ipv4();
    if (r.err) return std::unexpected(*r.err);
    return Decoded<ArpPacket>{h, r.pos()};
}

// ------------------------------------------------------------------ IPv4

std::uint16_t ipv4_header_checksum(ByteSpan header) {
    // A buffer too short to hold the checksum field (bytes 10..11) has nothing to blank out.
    if (header.size() < 12) return internet_checksum(header);
    InternetChecksum c;
    c.add(sub(header, 0, 10));
    c.add_u16(0);  // checksum field
    c.add(header.subspan(12));
    return c.finish();
}

CodecStatus encode(const Ipv4Header& h, BitWriter& w) {
    if (h.options.size() > Ipv4Header::max_options)
        return fail(CodecErrc::not_serializable, "ipv4: options longer than 40 bytes");
    // Build into a scratch writer so the checksum can be computed over the finished header.
    BitWriter s;
    auto ihl = static_cast<std::uint64_t>(h.size() / 4);
    s.put(4, 4);
    s.put(ihl, 4);
    s.put(h.dscp & 0x3f, 6);
    s.put(h.ecn & 0x3, 2);
    s.put(h.total_length, 16);
    s.put(h.identification, 16);
    s.put(h.flags(), 3);
    s.put(h.fragment_offset & 0x1fff, 13);
    s.put(h.ttl, 8);
    s.put(h.protocol, 8);
    s.put(0, 16);  // checksum placeholder
    put_ipv4(s, h.src);
    put_ipv4(s, h.dst);
    put_bytes(s, h.options);
    for (std::size_t pad = h.options.size(); pad % 4 != 0; ++pad) s.put(0, 8);
    Bytes bytes = s.take();
    std::uint16_t ck = ipv4_header_checksum(bytes);
    bytes[10] = static_cast<std::byte>(ck >> 8);
    bytes[11] = static_cast<std::byte>(ck & 0xff);
    put_bytes(w, bytes);
    return {};
}
CodecResult<Bytes> encode(const Ipv4Header& h) { return finish(h); }

CodecResult<Bytes> encode_ipv4(Ipv4Header h, ByteSpan payload) {
    if (h.size() + payload.size() > 0xffff) return fail(CodecErrc::out_of_range, "ipv4: datagram longer than 65535 bytes");
    h.total_length = static_cast<std::uint16_t>(h.size() + payload.size());
    auto head = encode(h);
    if (!head) return head;
    return concat(std::move(*head), payload);
}

template <>
CodecResult<Decoded<Ipv4Header>> decode<Ipv4Header>(ByteSpan data, std::size_t bit_offset) {
    Reader r(data, bit_offset);
    Ipv4Header h;
    std::uint8_t version = static_cast<std::uint8_t>(r.u(4));
    h.ihl = static_cast<std::uint8_t>(r.u(4));
    h.dscp = static_cast<std::uint8_t>(r.u(6));
    h.ecn = static_cast<std::uint8_t>(r.u(2));
    h.total_length = r.u16();
    h.identification = r.u16();
    std::uint8_t flags = static_cast<std::uint8_t>(r.u(3));
    h.reserved_flag = (flags & 4) != 0;
    h.dont_fragment = (flags & 2) != 0;
    h.more_fragments = (flags & 1) != 0;
    h.fragment_offset = static_cast<std::uint16_t>(r.u(13));
    h.ttl = r.u8();
    h.protocol = r.u8();
    h.header_checksum = r.u16();
    h.src = r.ipv4();
    h.dst = r.ipv4();
    if (r.err) return std::unexpected(*r.err);
    if (version != 4) return bad("ipv4: version is not 4");
    if (h.ihl < 5) return bad("ipv4: ihl < 5");
    std::size_t hdr_bytes = static_cast<std::size_t>(h.ihl) * 4;
    if (h.total_length < hdr_bytes) return bad("ipv4: total length shorter than header");
    h.options = r.bytes(hdr_bytes - 20);
    if (r.err) return std::unexpected(*r.err);
    // Verify over the raw header bytes as they sit in the buffer, at any bit offset.
    Reader raw(data, bit_offset);
    Bytes raw_header = raw.bytes(hdr_bytes);
    h.checksum_ok = !raw.err && internet_checksum(raw_header) == 0;
    return Decoded<Ipv4Header>{std::move(h), r.pos()};
}

// ------------------------------------------------------------------ IPv6

CodecStatus encode(const Ipv6Header& h, BitWriter& w) {
    w.put(6, 4);
    w.put(h.traffic_class, 8);
    w.put(h.flow_label & 0xfffff, 20);
    w.put(h.payload_length, 16);
    w.put(h.next_header, 8);
    w.put(h.hop_limit, 8);
    put_ipv6(w, h.src);
    put_ipv6(w, h.dst);
    return {};
}
CodecResult<Bytes> encode(const Ipv6Header& h) { return finish(h); }

template <>
CodecResult<Decoded<Ipv6Header>> decode<Ipv6Header>(ByteSpan data, std::size_t bit_offset) {
    Reader r(data, bit_offset);
    Ipv6Header h;
    auto version = r.u(4);
    h.traffic_class = r.u8();
    h.flow_label = static_cast<std::uint32_t>(r.u(20));
    h.payload_length = r.u16();
    h.next_header = r.u8();
    h.hop_limit = r.u8();
    h.src = r.ipv6();
    h.dst = r.ipv6();
    if (r.err) return std::unexpected(*r.err);
    if (version != 6) return bad("ipv6: version is not 6");
    return Decoded<Ipv6Header>{h, r.pos()};
}

std::uint16_t transport_checksum(const Ipv4Address& src, const Ipv4Address& dst, std::uint8_t protocol, ByteSpan segment) {
    InternetChecksum c;
    c.add_u32(src.to_uint32());
    c.add_u32(dst.to_uint32());
    c.add_u8(0);
    c.add_u8(protocol);
    c.add_u16(static_cast<std::uint16_t>(segment.size()));
    c.add(segment);
    return c.finish();
}
std::uint16_t transport_checksum(const Ipv6Address& src, const Ipv6Address& dst, std::uint8_t next_header, ByteSpan segment) {
    InternetChecksum c;
    c.add_bytes(src.bytes());
    c.add_bytes(dst.bytes());
    c.add_u32(static_cast<std::uint32_t>(segment.size()));  // upper-layer packet length
    c.add_u8(0).add_u8(0).add_u8(0);
    c.add_u8(next_header);
    c.add(segment);
    return c.finish();
}

// ------------------------------------------------------------------ ICMP

CodecStatus encode(const IcmpHeader& h, BitWriter& w) {
    w.put(h.type, 8);
    w.put(h.code, 8);
    w.put(h.checksum, 16);
    w.put(h.rest, 32);
    return {};
}
CodecResult<Bytes> encode(const IcmpHeader& h) { return finish(h); }

template <>
CodecResult<Decoded<IcmpHeader>> decode<IcmpHeader>(ByteSpan data, std::size_t bit_offset) {
    Reader r(data, bit_offset);
    IcmpHeader h;
    h.type = r.u8();
    h.code = r.u8();
    h.checksum = r.u16();
    h.rest = r.u32();
    if (r.err) return std::unexpected(*r.err);
    return Decoded<IcmpHeader>{h, r.pos()};
}

CodecResult<Bytes> encode_icmpv4(IcmpHeader h, ByteSpan body) {
    h.checksum = 0;
    auto bytes = encode(h);
    if (!bytes) return bytes;
    Bytes msg = concat(std::move(*bytes), body);
    store_u16(msg, 2, internet_checksum(msg));
    return msg;
}
bool verify_icmpv4(ByteSpan message) { return message.size() >= IcmpHeader::size && internet_checksum(message) == 0; }

CodecResult<Bytes> encode_icmpv6(IcmpHeader h, ByteSpan body, const Ipv6Address& src, const Ipv6Address& dst) {
    h.checksum = 0;
    auto bytes = encode(h);
    if (!bytes) return bytes;
    Bytes msg = concat(std::move(*bytes), body);
    store_u16(msg, 2, transport_checksum(src, dst, ipproto::icmpv6, msg));
    return msg;
}
bool verify_icmpv6(ByteSpan message, const Ipv6Address& src, const Ipv6Address& dst) {
    return message.size() >= IcmpHeader::size && transport_checksum(src, dst, ipproto::icmpv6, message) == 0;
}

// ------------------------------------------------------------------ UDP

CodecStatus encode(const UdpHeader& h, BitWriter& w) {
    w.put(h.src_port.value(), 16);
    w.put(h.dst_port.value(), 16);
    w.put(h.length, 16);
    w.put(h.checksum, 16);
    return {};
}
CodecResult<Bytes> encode(const UdpHeader& h) { return finish(h); }

template <>
CodecResult<Decoded<UdpHeader>> decode<UdpHeader>(ByteSpan data, std::size_t bit_offset) {
    Reader r(data, bit_offset);
    UdpHeader h;
    h.src_port = Port{r.u16()};
    h.dst_port = Port{r.u16()};
    h.length = r.u16();
    h.checksum = r.u16();
    if (r.err) return std::unexpected(*r.err);
    if (h.length < UdpHeader::size) return bad("udp: length < 8");
    return Decoded<UdpHeader>{h, r.pos()};
}

namespace {
template <class Addr>
CodecResult<Bytes> encode_udp_impl(UdpHeader h, ByteSpan payload, const Addr& src, const Addr& dst) {
    if (payload.size() + UdpHeader::size > 0xffff) return fail(CodecErrc::out_of_range, "udp: payload too long");
    h.length = static_cast<std::uint16_t>(payload.size() + UdpHeader::size);
    h.checksum = 0;
    auto head = encode(h);
    if (!head) return head;
    Bytes dgram = concat(std::move(*head), payload);
    std::uint16_t ck = transport_checksum(src, dst, ipproto::udp, dgram);
    store_u16(dgram, 6, ck == 0 ? 0xffff : ck);
    return dgram;
}
}  // namespace

CodecResult<Bytes> encode_udp(UdpHeader h, ByteSpan payload, const Ipv4Address& src, const Ipv4Address& dst) {
    return encode_udp_impl(h, payload, src, dst);
}
CodecResult<Bytes> encode_udp(UdpHeader h, ByteSpan payload, const Ipv6Address& src, const Ipv6Address& dst) {
    return encode_udp_impl(h, payload, src, dst);
}
bool verify_udp(ByteSpan datagram, const Ipv4Address& src, const Ipv4Address& dst) {
    if (datagram.size() < UdpHeader::size) return false;
    if (datagram[6] == std::byte{0} && datagram[7] == std::byte{0}) return true;  // checksum absent
    return transport_checksum(src, dst, ipproto::udp, datagram) == 0;
}
bool verify_udp(ByteSpan datagram, const Ipv6Address& src, const Ipv6Address& dst) {
    if (datagram.size() < UdpHeader::size) return false;
    if (datagram[6] == std::byte{0} && datagram[7] == std::byte{0}) return false;  // mandatory over IPv6
    return transport_checksum(src, dst, ipproto::udp, datagram) == 0;
}

// ------------------------------------------------------------------ TCP

std::size_t option_size(const TcpOption& o) {
    return std::visit(
        [](const auto& v) -> std::size_t {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, TcpOptionMss>) return 4;
            else if constexpr (std::is_same_v<T, TcpOptionWindowScale>) return 3;
            else if constexpr (std::is_same_v<T, TcpOptionSackPermitted>) return 2;
            else if constexpr (std::is_same_v<T, TcpOptionSack>) return 2 + 8 * v.blocks.size();
            else if constexpr (std::is_same_v<T, TcpOptionTimestamps>) return 10;
            else if constexpr (std::is_same_v<T, TcpOptionNop>) return 1;
            else return 2 + v.data.size();
        },
        o);
}

std::size_t TcpHeader::options_size() const {
    std::size_t n = 0;
    for (const auto& o : options) n += option_size(o);
    return n;
}
const TcpOptionMss* TcpHeader::mss() const {
    for (const auto& o : options)
        if (auto* p = std::get_if<TcpOptionMss>(&o)) return p;
    return nullptr;
}
const TcpOptionWindowScale* TcpHeader::window_scale() const {
    for (const auto& o : options)
        if (auto* p = std::get_if<TcpOptionWindowScale>(&o)) return p;
    return nullptr;
}
bool TcpHeader::sack_permitted() const {
    for (const auto& o : options)
        if (std::holds_alternative<TcpOptionSackPermitted>(o)) return true;
    return false;
}
const TcpOptionSack* TcpHeader::sack() const {
    for (const auto& o : options)
        if (auto* p = std::get_if<TcpOptionSack>(&o)) return p;
    return nullptr;
}
const TcpOptionTimestamps* TcpHeader::timestamps() const {
    for (const auto& o : options)
        if (auto* p = std::get_if<TcpOptionTimestamps>(&o)) return p;
    return nullptr;
}

namespace {
CodecStatus put_option(BitWriter& w, const TcpOption& o) {
    return std::visit(
        [&](const auto& v) -> CodecStatus {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, TcpOptionMss>) {
                w.put(tcpopt::mss, 8);
                w.put(4, 8);
                w.put(v.mss, 16);
            } else if constexpr (std::is_same_v<T, TcpOptionWindowScale>) {
                w.put(tcpopt::window_scale, 8);
                w.put(3, 8);
                w.put(v.shift, 8);
            } else if constexpr (std::is_same_v<T, TcpOptionSackPermitted>) {
                w.put(tcpopt::sack_permitted, 8);
                w.put(2, 8);
            } else if constexpr (std::is_same_v<T, TcpOptionSack>) {
                if (v.blocks.empty() || v.blocks.size() > 4)
                    return fail(CodecErrc::not_serializable, "tcp: SACK option needs 1..4 blocks");
                w.put(tcpopt::sack, 8);
                w.put(2 + 8 * v.blocks.size(), 8);
                for (const auto& b : v.blocks) {
                    w.put(b.left, 32);
                    w.put(b.right, 32);
                }
            } else if constexpr (std::is_same_v<T, TcpOptionTimestamps>) {
                w.put(tcpopt::timestamps, 8);
                w.put(10, 8);
                w.put(v.value, 32);
                w.put(v.echo_reply, 32);
            } else if constexpr (std::is_same_v<T, TcpOptionNop>) {
                w.put(tcpopt::nop, 8);
            } else {
                if (v.kind == tcpopt::end_of_list || v.kind == tcpopt::nop || v.data.size() + 2 > 255)
                    return fail(CodecErrc::not_serializable, "tcp: bad unknown option");
                w.put(v.kind, 8);
                w.put(v.data.size() + 2, 8);
                w.put_bytes(v.data);
            }
            return {};
        },
        o);
}
}  // namespace

CodecStatus encode(const TcpHeader& h, BitWriter& w) {
    std::size_t opt = h.options_size();
    if (opt > TcpHeader::max_size - TcpHeader::min_size) return fail(CodecErrc::not_serializable, "tcp: options exceed 40 bytes");
    w.put(h.src_port.value(), 16);
    w.put(h.dst_port.value(), 16);
    w.put(h.seq, 32);
    w.put(h.ack, 32);
    w.put(h.size() / 4, 4);
    w.put(h.reserved & 7, 3);
    w.put(h.flags.to_bits(), 9);
    w.put(h.window, 16);
    w.put(h.checksum, 16);
    w.put(h.urgent_pointer, 16);
    for (const auto& o : h.options)
        if (auto s = put_option(w, o); !s) return s;
    for (std::size_t pad = opt; pad % 4 != 0; ++pad) w.put(0, 8);
    return {};
}
CodecResult<Bytes> encode(const TcpHeader& h) { return finish(h); }

template <>
CodecResult<Decoded<TcpHeader>> decode<TcpHeader>(ByteSpan data, std::size_t bit_offset) {
    Reader r(data, bit_offset);
    TcpHeader h;
    h.src_port = Port{r.u16()};
    h.dst_port = Port{r.u16()};
    h.seq = r.u32();
    h.ack = r.u32();
    h.data_offset = static_cast<std::uint8_t>(r.u(4));
    h.reserved = static_cast<std::uint8_t>(r.u(3));
    h.flags = TcpFlags::from_bits(static_cast<std::uint16_t>(r.u(9)));
    h.window = r.u16();
    h.checksum = r.u16();
    h.urgent_pointer = r.u16();
    if (r.err) return std::unexpected(*r.err);
    if (h.data_offset < 5) return bad("tcp: data offset < 5");
    std::size_t opt_len = (static_cast<std::size_t>(h.data_offset) - 5) * 4;
    Bytes opts = r.bytes(opt_len);
    if (r.err) return std::unexpected(*r.err);
    auto parsed = decode_tcp_options(opts);
    if (!parsed) return std::unexpected(parsed.error());
    h.options = std::move(*parsed);
    return Decoded<TcpHeader>{std::move(h), r.pos()};
}

CodecResult<Bytes> encode_tcp_options(const std::vector<TcpOption>& options) {
    BitWriter w;
    for (const auto& o : options)
        if (auto s = put_option(w, o); !s) return std::unexpected(s.error());
    return w.take();
}

CodecResult<std::vector<TcpOption>> decode_tcp_options(ByteSpan opts) {
    std::vector<TcpOption> out;
    std::size_t i = 0;
    while (i < opts.size()) {
        auto kind = static_cast<std::uint8_t>(opts[i]);
        if (kind == tcpopt::end_of_list) {
            // Everything after End of Option List must be zero padding.
            for (std::size_t k = i + 1; k < opts.size(); ++k)
                if (opts[k] != std::byte{0}) return bad("tcp: non-zero bytes after End of Option List");
            break;
        }
        if (kind == tcpopt::nop) {
            out.emplace_back(TcpOptionNop{});
            ++i;
            continue;
        }
        if (i + 1 >= opts.size()) return bad("tcp: option kind without length");
        auto len = static_cast<std::size_t>(opts[i + 1]);
        if (len < 2 || i + len > opts.size()) return bad("tcp: option length out of range");
        auto body = [&](std::size_t off, unsigned nbits) {
            BitReader br(opts, (i + 2 + off) * 8);
            return *br.get(nbits);
        };
        switch (kind) {
            case tcpopt::mss:
                if (len != 4) return bad("tcp: MSS option length != 4");
                out.emplace_back(TcpOptionMss{static_cast<std::uint16_t>(body(0, 16))});
                break;
            case tcpopt::window_scale:
                if (len != 3) return bad("tcp: window scale option length != 3");
                out.emplace_back(TcpOptionWindowScale{static_cast<std::uint8_t>(body(0, 8))});
                break;
            case tcpopt::sack_permitted:
                if (len != 2) return bad("tcp: SACK-permitted option length != 2");
                out.emplace_back(TcpOptionSackPermitted{});
                break;
            case tcpopt::sack: {
                if (len < 10 || (len - 2) % 8 != 0 || len > 34) return bad("tcp: SACK option length invalid");
                TcpOptionSack s;
                for (std::size_t k = 0; k < (len - 2) / 8; ++k)
                    s.blocks.push_back(TcpSackBlock{static_cast<std::uint32_t>(body(8 * k, 32)),
                                                    static_cast<std::uint32_t>(body(8 * k + 4, 32))});
                out.emplace_back(std::move(s));
                break;
            }
            case tcpopt::timestamps:
                if (len != 10) return bad("tcp: timestamps option length != 10");
                out.emplace_back(TcpOptionTimestamps{static_cast<std::uint32_t>(body(0, 32)),
                                                     static_cast<std::uint32_t>(body(4, 32))});
                break;
            default: {
                TcpOptionUnknown u;
                u.kind = kind;
                u.data.assign(opts.begin() + static_cast<std::ptrdiff_t>(i + 2), opts.begin() + static_cast<std::ptrdiff_t>(i + len));
                out.emplace_back(std::move(u));
                break;
            }
        }
        i += len;
    }
    return out;
}

namespace {
template <class Addr>
CodecResult<Bytes> encode_tcp_impl(const TcpHeader& h, ByteSpan payload, const Addr& src, const Addr& dst) {
    // The pseudo-header carries the segment length in 16 bits (IPv4); longer segments would be
    // checksummed over a silently truncated length.
    if (h.size() + payload.size() > 0xffff) return fail(CodecErrc::out_of_range, "tcp: segment longer than 65535 bytes");
    TcpHeader z = h;
    z.checksum = 0;
    auto head = encode(z);
    if (!head) return head;
    Bytes seg = concat(std::move(*head), payload);
    store_u16(seg, 16, transport_checksum(src, dst, ipproto::tcp, seg));
    return seg;
}
}  // namespace

CodecResult<Bytes> encode_tcp(const TcpHeader& h, ByteSpan payload, const Ipv4Address& src, const Ipv4Address& dst) {
    return encode_tcp_impl(h, payload, src, dst);
}
CodecResult<Bytes> encode_tcp(const TcpHeader& h, ByteSpan payload, const Ipv6Address& src, const Ipv6Address& dst) {
    return encode_tcp_impl(h, payload, src, dst);
}
bool verify_tcp(ByteSpan segment, const Ipv4Address& src, const Ipv4Address& dst) {
    return segment.size() >= TcpHeader::min_size && transport_checksum(src, dst, ipproto::tcp, segment) == 0;
}
bool verify_tcp(ByteSpan segment, const Ipv6Address& src, const Ipv6Address& dst) {
    return segment.size() >= TcpHeader::min_size && transport_checksum(src, dst, ipproto::tcp, segment) == 0;
}

}  // namespace netlab::netaddr
