#include "netlab/netaddr/headers.hpp"

#include <algorithm>

#include "netlab/netaddr/checksum.hpp"

namespace netlab::netaddr {

namespace {

// Reads n bits; callers check the input length first, so a failure cannot happen and a
// defensive zero is returned instead of dereferencing an error.
std::uint64_t rd(packet::BitReader& r, unsigned n) { return r.get(n).value_or(0); }

template <std::size_t N>
std::array<std::uint8_t, N> rd_bytes(packet::BitReader& r) {
    std::array<std::uint8_t, N> out{};
    for (auto& b : out) b = static_cast<std::uint8_t>(rd(r, 8));
    return out;
}

void put_mac(packet::BitWriter& w, const MacAddress& m) {
    for (auto b : m.bytes()) w.put(b, 8);
}
void put_bytes(packet::BitWriter& w, ByteView b) { w.put_bytes(b); }

std::span<const std::byte> as_view(const Bytes& b) { return std::span<const std::byte>{b}; }

}  // namespace

Bytes to_byte_vector(std::span<const std::byte> s) { return Bytes(s.begin(), s.end()); }

// ---------------------------------------------------------------- Ethernet
Status EthernetHeader::encode_into(packet::BitWriter& w) const {
    if (vlan && vlan->pcp > 7) return fail(Errc::invalid_argument, 14);
    put_mac(w, dst);
    put_mac(w, src);
    if (vlan) {
        w.put(ethertype::vlan, 16);
        w.put(vlan->pcp, 3);
        w.put(vlan->dei ? 1u : 0u, 1);
        w.put(vlan->vid.value(), 12);
    }
    w.put(ethertype, 16);
    return {};
}
Result<Bytes> EthernetHeader::encode() const {
    packet::BitWriter w;
    if (auto s = encode_into(w); !s) return std::unexpected(s.error());
    return w.take();
}
Result<EthernetHeader> EthernetHeader::decode(ByteView data) {
    if (data.size() < ethernet::header_size) return fail(Errc::truncated, data.size());
    packet::BitReader r{data};
    EthernetHeader h;
    h.dst = MacAddress{rd_bytes<6>(r)};
    h.src = MacAddress{rd_bytes<6>(r)};
    auto type = static_cast<std::uint16_t>(rd(r, 16));
    if (type == ethertype::vlan) {
        if (data.size() < ethernet::tagged_header_size) return fail(Errc::truncated, data.size());
        VlanTag t;
        t.pcp = static_cast<std::uint8_t>(rd(r, 3));
        t.dei = rd(r, 1) != 0;
        t.vid = VlanId{static_cast<std::uint16_t>(rd(r, 12))};
        h.vlan = t;
        type = static_cast<std::uint16_t>(rd(r, 16));
    }
    h.ethertype = type;
    return h;
}

Result<Bytes> ethernet_frame(const EthernetHeader& h, ByteView payload, bool pad_to_minimum) {
    if (payload.size() > ethernet::max_payload) return fail(Errc::invalid_argument, payload.size());
    packet::BitWriter w;
    if (auto s = h.encode_into(w); !s) return std::unexpected(s.error());
    put_bytes(w, payload);
    if (pad_to_minimum) {
        const std::size_t have = h.encoded_size() + payload.size();
        const std::size_t need = ethernet::min_frame_size - ethernet::fcs_size;
        for (std::size_t i = have; i < need; ++i) w.put(0, 8);
    }
    Bytes frame = w.take();
    const auto fcs = ethernet_fcs(as_view(frame));
    frame.insert(frame.end(), fcs.begin(), fcs.end());
    return frame;
}

// ---------------------------------------------------------------- ARP
Status ArpPacket::encode_into(packet::BitWriter& w) const {
    w.put(hardware_type, 16);
    w.put(protocol_type, 16);
    w.put(6, 8);
    w.put(4, 8);
    w.put(opcode, 16);
    put_mac(w, sender_mac);
    w.put(sender_ip.value(), 32);
    put_mac(w, target_mac);
    w.put(target_ip.value(), 32);
    return {};
}
Result<Bytes> ArpPacket::encode() const {
    packet::BitWriter w;
    if (auto s = encode_into(w); !s) return std::unexpected(s.error());
    return w.take();
}
Result<ArpPacket> ArpPacket::decode(ByteView data) {
    if (data.size() < arp::packet_size) return fail(Errc::truncated, data.size());
    packet::BitReader r{data};
    ArpPacket p;
    p.hardware_type = static_cast<std::uint16_t>(rd(r, 16));
    p.protocol_type = static_cast<std::uint16_t>(rd(r, 16));
    const auto hlen = rd(r, 8);
    const auto plen = rd(r, 8);
    if (hlen != 6 || plen != 4) return fail(Errc::unsupported, 4);
    p.opcode = static_cast<std::uint16_t>(rd(r, 16));
    p.sender_mac = MacAddress{rd_bytes<6>(r)};
    p.sender_ip = Ipv4Address{static_cast<std::uint32_t>(rd(r, 32))};
    p.target_mac = MacAddress{rd_bytes<6>(r)};
    p.target_ip = Ipv4Address{static_cast<std::uint32_t>(rd(r, 32))};
    return p;
}

// ---------------------------------------------------------------- IPv4
namespace {
Status ipv4_encode_raw(const Ipv4Header& h, packet::BitWriter& w, std::uint16_t checksum) {
    if (h.options.size() > ipv4::max_options_size) return fail(Errc::invalid_argument, 20);
    if (h.dscp > 63 || h.ecn > 3 || h.fragment_offset > 0x1FFF) return fail(Errc::invalid_argument, 1);
    if (h.total_length != 0 && h.total_length < h.header_length()) return fail(Errc::invalid_argument, 2);
    w.put(4, 4);
    w.put(h.ihl(), 4);
    w.put(h.dscp, 6);
    w.put(h.ecn, 2);
    w.put(h.total_length, 16);
    w.put(h.identification, 16);
    w.put(h.reserved_flag ? 1u : 0u, 1);
    w.put(h.dont_fragment ? 1u : 0u, 1);
    w.put(h.more_fragments ? 1u : 0u, 1);
    w.put(h.fragment_offset, 13);
    w.put(h.ttl, 8);
    w.put(h.protocol, 8);
    w.put(checksum, 16);
    w.put(h.src.value(), 32);
    w.put(h.dst.value(), 32);
    put_bytes(w, as_view(h.options));
    for (std::size_t i = h.options.size(); i % 4 != 0; ++i) w.put(0, 8);  // End of Option List
    return {};
}
}  // namespace

std::uint16_t Ipv4Header::compute_checksum() const {
    packet::BitWriter w;
    if (!ipv4_encode_raw(*this, w, 0)) return 0;
    const Bytes b = w.take();
    return internet_checksum(as_view(b));
}
Status Ipv4Header::encode_into(packet::BitWriter& w) const {
    const std::uint16_t sum = header_checksum != 0 ? header_checksum : compute_checksum();
    return ipv4_encode_raw(*this, w, sum);
}
Result<Bytes> Ipv4Header::encode() const {
    packet::BitWriter w;
    if (auto s = encode_into(w); !s) return std::unexpected(s.error());
    return w.take();
}
Result<Ipv4Header> Ipv4Header::decode(ByteView data, bool verify_checksum) {
    if (data.size() < ipv4::min_header_size) return fail(Errc::truncated, data.size());
    packet::BitReader r{data};
    Ipv4Header h;
    const auto version = rd(r, 4);
    if (version != 4) return fail(Errc::bad_version, 0);
    const auto ihl = static_cast<std::size_t>(rd(r, 4));
    if (ihl < 5) return fail(Errc::bad_length, 0);
    const std::size_t hlen = ihl * 4;
    if (hlen > data.size()) return fail(Errc::truncated, data.size());
    h.dscp = static_cast<std::uint8_t>(rd(r, 6));
    h.ecn = static_cast<std::uint8_t>(rd(r, 2));
    h.total_length = static_cast<std::uint16_t>(rd(r, 16));
    if (h.total_length != 0 && h.total_length < hlen) return fail(Errc::bad_length, 2);
    h.identification = static_cast<std::uint16_t>(rd(r, 16));
    h.reserved_flag = rd(r, 1) != 0;
    h.dont_fragment = rd(r, 1) != 0;
    h.more_fragments = rd(r, 1) != 0;
    h.fragment_offset = static_cast<std::uint16_t>(rd(r, 13));
    h.ttl = static_cast<std::uint8_t>(rd(r, 8));
    h.protocol = static_cast<std::uint8_t>(rd(r, 8));
    h.header_checksum = static_cast<std::uint16_t>(rd(r, 16));
    h.src = Ipv4Address{static_cast<std::uint32_t>(rd(r, 32))};
    h.dst = Ipv4Address{static_cast<std::uint32_t>(rd(r, 32))};
    h.options.assign(data.begin() + 20, data.begin() + static_cast<std::ptrdiff_t>(hlen));
    if (verify_checksum && !internet_checksum_valid(data.first(hlen))) return fail(Errc::bad_checksum, 10);
    return h;
}

// ---------------------------------------------------------------- IPv6
Status Ipv6Header::encode_into(packet::BitWriter& w) const {
    if (flow_label > 0xFFFFF) return fail(Errc::invalid_argument, 1);
    w.put(6, 4);
    w.put(traffic_class, 8);
    w.put(flow_label, 20);
    w.put(payload_length, 16);
    w.put(next_header, 8);
    w.put(hop_limit, 8);
    for (auto b : src.bytes()) w.put(b, 8);
    for (auto b : dst.bytes()) w.put(b, 8);
    return {};
}
Result<Bytes> Ipv6Header::encode() const {
    packet::BitWriter w;
    if (auto s = encode_into(w); !s) return std::unexpected(s.error());
    return w.take();
}
Result<Ipv6Header> Ipv6Header::decode(ByteView data) {
    if (data.size() < ipv6::header_size) return fail(Errc::truncated, data.size());
    packet::BitReader r{data};
    if (rd(r, 4) != 6) return fail(Errc::bad_version, 0);
    Ipv6Header h;
    h.traffic_class = static_cast<std::uint8_t>(rd(r, 8));
    h.flow_label = static_cast<std::uint32_t>(rd(r, 20));
    h.payload_length = static_cast<std::uint16_t>(rd(r, 16));
    h.next_header = static_cast<std::uint8_t>(rd(r, 8));
    h.hop_limit = static_cast<std::uint8_t>(rd(r, 8));
    h.src = Ipv6Address{rd_bytes<16>(r)};
    h.dst = Ipv6Address{rd_bytes<16>(r)};
    return h;
}

// ---------------------------------------------------------------- ICMP
Status IcmpHeader::encode_into(packet::BitWriter& w) const {
    w.put(type, 8);
    w.put(code, 8);
    w.put(checksum, 16);
    w.put(rest, 32);
    return {};
}
Result<IcmpHeader> IcmpHeader::decode(ByteView data) {
    if (data.size() < 8) return fail(Errc::truncated, data.size());
    packet::BitReader r{data};
    IcmpHeader h;
    h.type = static_cast<std::uint8_t>(rd(r, 8));
    h.code = static_cast<std::uint8_t>(rd(r, 8));
    h.checksum = static_cast<std::uint16_t>(rd(r, 16));
    h.rest = static_cast<std::uint32_t>(rd(r, 32));
    return h;
}

namespace {
Bytes icmp_bytes(const IcmpHeader& h, ByteView body, std::uint16_t checksum) {
    IcmpHeader c = h;
    c.checksum = checksum;
    packet::BitWriter w;
    (void)c.encode_into(w);
    put_bytes(w, body);
    return w.take();
}
void add_ipv6_pseudo(InternetChecksum& c, const Ipv6Address& src, const Ipv6Address& dst, std::uint32_t length,
                     std::uint8_t next_header) {
    c.add(to_bytes(src));
    c.add(to_bytes(dst));
    c.add_u32(length);
    c.add_u32(next_header);  // 3 zero bytes + next header
}
}  // namespace

Result<Bytes> encode_icmpv4(const IcmpHeader& h, ByteView body) {
    if (h.checksum != 0) return icmp_bytes(h, body, h.checksum);
    Bytes b = icmp_bytes(h, body, 0);
    const std::uint16_t sum = internet_checksum(as_view(b));
    b[2] = std::byte{static_cast<std::uint8_t>(sum >> 8)};
    b[3] = std::byte{static_cast<std::uint8_t>(sum & 0xFF)};
    return b;
}
bool icmpv4_checksum_valid(ByteView message) { return message.size() >= 8 && internet_checksum_valid(message); }

Result<Bytes> encode_icmpv6(const IcmpHeader& h, ByteView body, const Ipv6Address& src, const Ipv6Address& dst) {
    if (h.checksum != 0) return icmp_bytes(h, body, h.checksum);
    Bytes b = icmp_bytes(h, body, 0);
    InternetChecksum c;
    add_ipv6_pseudo(c, src, dst, static_cast<std::uint32_t>(b.size()), ipproto::icmpv6);
    c.add(as_view(b));
    const std::uint16_t sum = c.finish();
    b[2] = std::byte{static_cast<std::uint8_t>(sum >> 8)};
    b[3] = std::byte{static_cast<std::uint8_t>(sum & 0xFF)};
    return b;
}
bool icmpv6_checksum_valid(ByteView message, const Ipv6Address& src, const Ipv6Address& dst) {
    if (message.size() < 8) return false;
    InternetChecksum c;
    add_ipv6_pseudo(c, src, dst, static_cast<std::uint32_t>(message.size()), ipproto::icmpv6);
    c.add(message);
    return c.finish() == 0;
}

// ---------------------------------------------------------------- pseudo headers
std::uint16_t transport_checksum(Ipv4Address src, Ipv4Address dst, std::uint8_t protocol, ByteView header,
                                 ByteView payload) {
    InternetChecksum c;
    c.add_u32(src.value());
    c.add_u32(dst.value());
    c.add_u8(0);
    c.add_u8(protocol);
    c.add_u16(static_cast<std::uint16_t>(header.size() + payload.size()));
    c.add(header);
    c.add(payload);
    return c.finish();
}
std::uint16_t transport_checksum(const Ipv6Address& src, const Ipv6Address& dst, std::uint8_t next_header,
                                 ByteView header, ByteView payload) {
    InternetChecksum c;
    add_ipv6_pseudo(c, src, dst, static_cast<std::uint32_t>(header.size() + payload.size()), next_header);
    c.add(header);
    c.add(payload);
    return c.finish();
}

// ---------------------------------------------------------------- UDP
Status UdpHeader::encode_into(packet::BitWriter& w) const {
    w.put(src_port.value(), 16);
    w.put(dst_port.value(), 16);
    w.put(length, 16);
    w.put(checksum, 16);
    return {};
}
Result<Bytes> UdpHeader::encode() const {
    packet::BitWriter w;
    (void)encode_into(w);
    return w.take();
}
Result<UdpHeader> UdpHeader::decode(ByteView data) {
    if (data.size() < 8) return fail(Errc::truncated, data.size());
    packet::BitReader r{data};
    UdpHeader h;
    h.src_port = Port{static_cast<std::uint16_t>(rd(r, 16))};
    h.dst_port = Port{static_cast<std::uint16_t>(rd(r, 16))};
    h.length = static_cast<std::uint16_t>(rd(r, 16));
    h.checksum = static_cast<std::uint16_t>(rd(r, 16));
    if (h.length < 8) return fail(Errc::bad_length, 4);
    return h;
}

namespace {
template <class Addr>
std::uint16_t udp_checksum_impl(const UdpHeader& h, ByteView payload, const Addr& src, const Addr& dst) {
    UdpHeader z = h;
    z.checksum = 0;
    const Bytes hb = *z.encode();
    const std::uint16_t sum = transport_checksum(src, dst, ipproto::udp, as_view(hb), payload);
    return sum == 0 ? 0xFFFF : sum;
}
}  // namespace
std::uint16_t udp_checksum(const UdpHeader& h, ByteView payload, Ipv4Address src, Ipv4Address dst) {
    return udp_checksum_impl(h, payload, src, dst);
}
std::uint16_t udp_checksum(const UdpHeader& h, ByteView payload, const Ipv6Address& src, const Ipv6Address& dst) {
    return udp_checksum_impl(h, payload, src, dst);
}

// ---------------------------------------------------------------- TCP
std::size_t TcpOptions::raw_size() const {
    std::size_t n = 0;
    if (mss) n += 4;
    if (sack_permitted) n += 2;
    if (window_scale) n += 3;
    if (timestamps) n += 10;
    if (!sack.empty()) n += 2 + 8 * sack.size();
    for (const auto& o : other) n += 2 + o.data.size();
    return n;
}

namespace {
Status tcp_options_into(const TcpOptions& options, packet::BitWriter& w) {
    if (options.raw_size() > TcpHeader::max_size - TcpHeader::min_size) return fail(Errc::invalid_argument, 0);
    for (const auto& o : options.other) {
        if (o.kind == tcp_option::end || o.kind == tcp_option::nop || o.data.size() > 253) {
            return fail(Errc::invalid_argument, 0);
        }
    }
    // Canonical option order: MSS, SACK-permitted, window scale, timestamps, SACK, others, pad.
    if (options.mss) {
        w.put(tcp_option::mss, 8);
        w.put(4, 8);
        w.put(*options.mss, 16);
    }
    if (options.sack_permitted) {
        w.put(tcp_option::sack_permitted, 8);
        w.put(2, 8);
    }
    if (options.window_scale) {
        w.put(tcp_option::window_scale, 8);
        w.put(3, 8);
        w.put(*options.window_scale, 8);
    }
    if (options.timestamps) {
        w.put(tcp_option::timestamps, 8);
        w.put(10, 8);
        w.put(options.timestamps->value, 32);
        w.put(options.timestamps->echo_reply, 32);
    }
    if (!options.sack.empty()) {
        w.put(tcp_option::sack, 8);
        w.put(2 + 8 * options.sack.size(), 8);
        for (const auto& b : options.sack) {
            w.put(b.left, 32);
            w.put(b.right, 32);
        }
    }
    for (const auto& o : options.other) {
        w.put(o.kind, 8);
        w.put(2 + o.data.size(), 8);
        put_bytes(w, as_view(o.data));
    }
    for (std::size_t i = options.raw_size(); i % 4 != 0; ++i) w.put(tcp_option::end, 8);
    return {};
}
}  // namespace

Result<Bytes> encode_tcp_options(const TcpOptions& o) {
    packet::BitWriter w;
    if (auto s = tcp_options_into(o, w); !s) return std::unexpected(s.error());
    return w.take();
}

Result<TcpOptions> decode_tcp_options(ByteView area) {
    TcpOptions out;
    const std::size_t hlen = area.size();
    std::size_t pos = 0;
    while (pos < hlen) {
        const auto kind = std::to_integer<std::uint8_t>(area[pos]);
        if (kind == tcp_option::end) break;
        if (kind == tcp_option::nop) {
            ++pos;
            continue;
        }
        if (pos + 1 >= hlen) return fail(Errc::bad_length, pos);
        const auto len = std::to_integer<std::uint8_t>(area[pos + 1]);
        if (len < 2 || pos + len > hlen) return fail(Errc::bad_length, pos + 1);
        const ByteView body = area.subspan(pos + 2, static_cast<std::size_t>(len) - 2);
        packet::BitReader br{body};
        switch (kind) {
            case tcp_option::mss:
                if (len != 4) return fail(Errc::bad_length, pos + 1);
                out.mss = static_cast<std::uint16_t>(rd(br, 16));
                break;
            case tcp_option::window_scale:
                if (len != 3) return fail(Errc::bad_length, pos + 1);
                out.window_scale = static_cast<std::uint8_t>(rd(br, 8));
                break;
            case tcp_option::sack_permitted:
                if (len != 2) return fail(Errc::bad_length, pos + 1);
                out.sack_permitted = true;
                break;
            case tcp_option::timestamps:
                if (len != 10) return fail(Errc::bad_length, pos + 1);
                out.timestamps =
                    TcpTimestamps{static_cast<std::uint32_t>(rd(br, 32)), static_cast<std::uint32_t>(rd(br, 32))};
                break;
            case tcp_option::sack: {
                if (len < 10 || (len - 2) % 8 != 0) return fail(Errc::bad_length, pos + 1);
                for (std::size_t i = 0; i < (static_cast<std::size_t>(len) - 2) / 8; ++i) {
                    out.sack.push_back(
                        TcpSackBlock{static_cast<std::uint32_t>(rd(br, 32)), static_cast<std::uint32_t>(rd(br, 32))});
                }
                break;
            }
            default: out.other.push_back(TcpRawOption{kind, to_byte_vector(body)}); break;
        }
        pos += len;
    }
    return out;
}

Status TcpHeader::encode_into(packet::BitWriter& w) const {
    if (options.raw_size() > max_size - min_size) return fail(Errc::invalid_argument, 20);
    if (reserved > 7 || flags > 0x1FF) return fail(Errc::invalid_argument, 12);
    w.put(src_port.value(), 16);
    w.put(dst_port.value(), 16);
    w.put(seq, 32);
    w.put(ack, 32);
    w.put(data_offset(), 4);
    w.put(reserved, 3);
    w.put(flags, 9);
    w.put(window, 16);
    w.put(checksum, 16);
    w.put(urgent_pointer, 16);
    if (auto s = tcp_options_into(options, w); !s) return fail(s.error().code, min_size + s.error().pos);
    return {};
}
Result<Bytes> TcpHeader::encode() const {
    packet::BitWriter w;
    if (auto s = encode_into(w); !s) return std::unexpected(s.error());
    return w.take();
}
Result<TcpHeader> TcpHeader::decode(ByteView data) {
    if (data.size() < min_size) return fail(Errc::truncated, data.size());
    packet::BitReader r{data};
    TcpHeader h;
    h.src_port = Port{static_cast<std::uint16_t>(rd(r, 16))};
    h.dst_port = Port{static_cast<std::uint16_t>(rd(r, 16))};
    h.seq = static_cast<std::uint32_t>(rd(r, 32));
    h.ack = static_cast<std::uint32_t>(rd(r, 32));
    const auto doff = static_cast<std::size_t>(rd(r, 4));
    if (doff < 5) return fail(Errc::bad_length, 12);
    const std::size_t hlen = doff * 4;
    if (hlen > data.size()) return fail(Errc::truncated, data.size());
    h.reserved = static_cast<std::uint8_t>(rd(r, 3));
    h.flags = static_cast<std::uint16_t>(rd(r, 9));
    h.window = static_cast<std::uint16_t>(rd(r, 16));
    h.checksum = static_cast<std::uint16_t>(rd(r, 16));
    h.urgent_pointer = static_cast<std::uint16_t>(rd(r, 16));
    auto opts = decode_tcp_options(data.subspan(min_size, hlen - min_size));
    if (!opts) return fail(opts.error().code, min_size + opts.error().pos);
    h.options = std::move(*opts);
    return h;
}

namespace {
template <class Addr>
std::uint16_t tcp_checksum_impl(const TcpHeader& h, ByteView payload, const Addr& src, const Addr& dst) {
    TcpHeader z = h;
    z.checksum = 0;
    auto hb = z.encode();
    if (!hb) return 0;
    return transport_checksum(src, dst, ipproto::tcp, as_view(*hb), payload);
}
}  // namespace
std::uint16_t tcp_checksum(const TcpHeader& h, ByteView payload, Ipv4Address src, Ipv4Address dst) {
    return tcp_checksum_impl(h, payload, src, dst);
}
std::uint16_t tcp_checksum(const TcpHeader& h, ByteView payload, const Ipv6Address& src, const Ipv6Address& dst) {
    return tcp_checksum_impl(h, payload, src, dst);
}

}  // namespace netlab::netaddr
