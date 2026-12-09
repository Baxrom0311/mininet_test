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

void store_u16(Bytes& b, std::size_t at, std::uint16_t v) {
    b[at] = std::byte{static_cast<std::uint8_t>(v >> 8)};
    b[at + 1] = std::byte{static_cast<std::uint8_t>(v & 0xFF)};
}
std::uint16_t load_u16(ByteView b, std::size_t at) {
    return static_cast<std::uint16_t>((std::to_integer<unsigned>(b[at]) << 8) | std::to_integer<unsigned>(b[at + 1]));
}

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
    Bytes frame = w.take();
    const std::size_t body = h.encoded_size() + payload.size();
    const std::size_t padded_body =
        pad_to_minimum ? std::max(body, ethernet::min_frame_size - ethernet::fcs_size) : body;
    frame.reserve(padded_body + ethernet::fcs_size);
    frame.insert(frame.end(), payload.begin(), payload.end());
    frame.resize(padded_body, std::byte{0});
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
Status ipv4_validate(const Ipv4Header& h) {
    if (h.options.size() > ipv4::max_options_size) return fail(Errc::invalid_argument, 20);
    if (h.dscp > 63 || h.ecn > 3 || h.fragment_offset > 0x1FFF) return fail(Errc::invalid_argument, 1);
    if (h.total_length != 0 && h.total_length < h.header_length()) return fail(Errc::invalid_argument, 2);
    return {};
}
std::uint16_t ipv4_flags_word(const Ipv4Header& h) {
    return static_cast<std::uint16_t>((h.reserved_flag ? 0x8000u : 0u) | (h.dont_fragment ? 0x4000u : 0u) |
                                      (h.more_fragments ? 0x2000u : 0u) | h.fragment_offset);
}
// The header checksum straight from the fields, word by word in wire order with the checksum
// field zero. Trailing End-of-Options padding is zero and does not change the sum.
std::uint16_t ipv4_sum(const Ipv4Header& h) {
    InternetChecksum c;
    c.add_u16(static_cast<std::uint16_t>((4u << 12) | (static_cast<unsigned>(h.ihl()) << 8) | h.tos()));
    c.add_u16(h.total_length);
    c.add_u16(h.identification);
    c.add_u16(ipv4_flags_word(h));
    c.add_u16(static_cast<std::uint16_t>((static_cast<unsigned>(h.ttl) << 8) | h.protocol));
    c.add_u16(0);
    c.add_u32(h.src.value());
    c.add_u32(h.dst.value());
    c.add(as_view(h.options));
    return c.finish();
}
}  // namespace

Result<std::uint16_t> Ipv4Header::compute_checksum() const {
    if (auto s = ipv4_validate(*this); !s) return std::unexpected(s.error());
    return ipv4_sum(*this);
}
Status Ipv4Header::encode_into(packet::BitWriter& w, std::optional<std::uint16_t> checksum) const {
    if (auto s = ipv4_validate(*this); !s) return s;
    const std::uint16_t sum = checksum ? *checksum : ipv4_sum(*this);
    w.put(4, 4);
    w.put(ihl(), 4);
    w.put(dscp, 6);
    w.put(ecn, 2);
    w.put(total_length, 16);
    w.put(identification, 16);
    w.put(ipv4_flags_word(*this), 16);
    w.put(ttl, 8);
    w.put(protocol, 8);
    w.put(sum, 16);
    w.put(src.value(), 32);
    w.put(dst.value(), 32);
    put_bytes(w, as_view(options));
    for (std::size_t i = options.size(); i % 4 != 0; ++i) w.put(0, 8);  // End of Option List
    return {};
}
Result<Bytes> Ipv4Header::encode(std::optional<std::uint16_t> checksum) const {
    packet::BitWriter w;
    if (auto s = encode_into(w, checksum); !s) return std::unexpected(s.error());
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
// Header (checksum field zero) followed by the body, in one buffer.
Bytes icmp_bytes(const IcmpHeader& h, ByteView body) {
    IcmpHeader c = h;
    c.checksum = 0;
    packet::BitWriter w;
    (void)c.encode_into(w);
    Bytes b = w.take();
    b.insert(b.end(), body.begin(), body.end());
    return b;
}
void add_ipv6_pseudo(InternetChecksum& c, const Ipv6Address& src, const Ipv6Address& dst, std::uint32_t length,
                     std::uint8_t next_header) {
    c.add(to_bytes(src));
    c.add(to_bytes(dst));
    c.add_u32(length);
    c.add_u32(next_header);  // 3 zero bytes + next header
}
}  // namespace

Result<Bytes> encode_icmpv4(const IcmpHeader& h, ByteView body, std::optional<std::uint16_t> checksum) {
    Bytes b = icmp_bytes(h, body);
    store_u16(b, 2, checksum ? *checksum : internet_checksum(as_view(b)));
    return b;
}
bool icmpv4_checksum_valid(ByteView message) { return message.size() >= 8 && internet_checksum_valid(message); }

Result<Bytes> encode_icmpv6(const IcmpHeader& h, ByteView body, const Ipv6Address& src, const Ipv6Address& dst,
                            std::optional<std::uint16_t> checksum) {
    Bytes b = icmp_bytes(h, body);
    if (!checksum) {
        InternetChecksum c;
        add_ipv6_pseudo(c, src, dst, static_cast<std::uint32_t>(b.size()), ipproto::icmpv6);
        c.add(as_view(b));
        checksum = c.finish();
    }
    store_u16(b, 2, *checksum);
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
Result<std::uint16_t> transport_checksum(Ipv4Address src, Ipv4Address dst, std::uint8_t protocol, ByteView header,
                                         ByteView payload) {
    const std::size_t total = header.size() + payload.size();
    if (total > 0xFFFF) return fail(Errc::invalid_argument, total);
    InternetChecksum c;
    c.add_u32(src.value());
    c.add_u32(dst.value());
    c.add_u8(0);
    c.add_u8(protocol);
    c.add_u16(static_cast<std::uint16_t>(total));
    c.add(header);
    c.add(payload);
    return c.finish();
}
Result<std::uint16_t> transport_checksum(const Ipv6Address& src, const Ipv6Address& dst, std::uint8_t next_header,
                                         ByteView header, ByteView payload) {
    const std::size_t total = header.size() + payload.size();
    if (total > 0xFFFFFFFFu) return fail(Errc::invalid_argument, 0);
    InternetChecksum c;
    add_ipv6_pseudo(c, src, dst, static_cast<std::uint32_t>(total), next_header);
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
constexpr std::size_t udp_checksum_offset = 6;
constexpr std::size_t tcp_checksum_offset = 16;

template <class Addr>
Result<std::uint16_t> udp_checksum_impl(const UdpHeader& h, ByteView payload, const Addr& src, const Addr& dst) {
    Bytes hb = *h.encode();  // encoded once; the checksum field is cleared in place
    store_u16(hb, udp_checksum_offset, 0);
    auto sum = transport_checksum(src, dst, ipproto::udp, as_view(hb), payload);
    if (!sum) return sum;
    return *sum == 0 ? std::uint16_t{0xFFFF} : *sum;
}
template <class Addr>
bool udp_checksum_valid_impl(ByteView datagram, const Addr& src, const Addr& dst, bool zero_means_none) {
    if (datagram.size() < UdpHeader::encoded_size()) return false;
    if (load_u16(datagram, udp_checksum_offset) == 0) return zero_means_none;
    auto sum = transport_checksum(src, dst, ipproto::udp, datagram, {});
    return sum && *sum == 0;
}
}  // namespace
Result<std::uint16_t> udp_checksum(const UdpHeader& h, ByteView payload, Ipv4Address src, Ipv4Address dst) {
    return udp_checksum_impl(h, payload, src, dst);
}
Result<std::uint16_t> udp_checksum(const UdpHeader& h, ByteView payload, const Ipv6Address& src,
                                   const Ipv6Address& dst) {
    return udp_checksum_impl(h, payload, src, dst);
}
bool udp_checksum_valid(ByteView datagram, Ipv4Address src, Ipv4Address dst) {
    return udp_checksum_valid_impl(datagram, src, dst, true);
}
bool udp_checksum_valid(ByteView datagram, const Ipv6Address& src, const Ipv6Address& dst) {
    return udp_checksum_valid_impl(datagram, src, dst, false);
}

// ---------------------------------------------------------------- TCP
namespace {
// Leading NOP bytes each option gets in the word-aligned layout so that it ends on a 32-bit
// boundary: SACK-permitted (2 bytes) and timestamps (10) take two, window scale (3) one,
// SACK (2 + 8n) two. MSS is already a whole word.
constexpr std::size_t nops_before(std::uint8_t kind, TcpOptionLayout layout) {
    if (layout == TcpOptionLayout::compact) return 0;
    switch (kind) {
        case tcp_option::sack_permitted:
        case tcp_option::timestamps:
        case tcp_option::sack: return 2;
        case tcp_option::window_scale: return 1;
        default: return 0;
    }
}
bool is_typed_kind(std::uint8_t kind) {
    return kind == tcp_option::end || kind == tcp_option::nop || kind == tcp_option::mss ||
           kind == tcp_option::window_scale || kind == tcp_option::sack_permitted || kind == tcp_option::sack ||
           kind == tcp_option::timestamps;
}
}  // namespace

std::size_t TcpOptions::raw_size(TcpOptionLayout layout) const {
    std::size_t n = 0;
    if (mss) n += 4;
    if (sack_permitted) n += 2 + nops_before(tcp_option::sack_permitted, layout);
    if (window_scale) n += 3 + nops_before(tcp_option::window_scale, layout);
    if (timestamps) n += 10 + nops_before(tcp_option::timestamps, layout);
    if (!sack.empty()) n += 2 + 8 * sack.size() + nops_before(tcp_option::sack, layout);
    for (const auto& o : other) n += 2 + o.data.size();
    return n;
}

namespace {
Status tcp_options_into(const TcpOptions& options, packet::BitWriter& w, TcpOptionLayout layout) {
    if (options.raw_size(layout) > TcpHeader::max_size - TcpHeader::min_size) return fail(Errc::invalid_argument, 0);
    for (const auto& o : options.other) {
        if (is_typed_kind(o.kind) || o.data.size() > 253) return fail(Errc::invalid_argument, 0);
    }
    const auto pad = [&](std::uint8_t kind) {
        for (std::size_t i = 0; i < nops_before(kind, layout); ++i) w.put(tcp_option::nop, 8);
    };
    // Canonical option order: MSS, SACK-permitted, window scale, timestamps, SACK, others, pad.
    if (options.mss) {
        w.put(tcp_option::mss, 8);
        w.put(4, 8);
        w.put(*options.mss, 16);
    }
    if (options.sack_permitted) {
        pad(tcp_option::sack_permitted);
        w.put(tcp_option::sack_permitted, 8);
        w.put(2, 8);
    }
    if (options.window_scale) {
        pad(tcp_option::window_scale);
        w.put(tcp_option::window_scale, 8);
        w.put(3, 8);
        w.put(*options.window_scale, 8);
    }
    if (options.timestamps) {
        pad(tcp_option::timestamps);
        w.put(tcp_option::timestamps, 8);
        w.put(10, 8);
        w.put(options.timestamps->value, 32);
        w.put(options.timestamps->echo_reply, 32);
    }
    if (!options.sack.empty()) {
        pad(tcp_option::sack);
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
    for (std::size_t i = options.raw_size(layout); i % 4 != 0; ++i) w.put(tcp_option::end, 8);
    return {};
}
}  // namespace

Result<Bytes> encode_tcp_options(const TcpOptions& o, TcpOptionLayout layout) {
    packet::BitWriter w;
    if (auto s = tcp_options_into(o, w, layout); !s) return std::unexpected(s.error());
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

Status TcpHeader::encode_into(packet::BitWriter& w, TcpOptionLayout layout) const {
    if (options.raw_size(layout) > max_size - min_size) return fail(Errc::invalid_argument, 20);
    if (reserved > 7 || flags > 0x1FF) return fail(Errc::invalid_argument, 12);
    w.put(src_port.value(), 16);
    w.put(dst_port.value(), 16);
    w.put(seq, 32);
    w.put(ack, 32);
    w.put(data_offset(layout), 4);
    w.put(reserved, 3);
    w.put(flags, 9);
    w.put(window, 16);
    w.put(checksum, 16);
    w.put(urgent_pointer, 16);
    if (auto s = tcp_options_into(options, w, layout); !s) return fail(s.error().code, min_size + s.error().pos);
    return {};
}
Result<Bytes> TcpHeader::encode(TcpOptionLayout layout) const {
    packet::BitWriter w;
    if (auto s = encode_into(w, layout); !s) return std::unexpected(s.error());
    return w.take();
}
Result<TcpHeader::Segment> TcpHeader::decode_segment(ByteView data) {
    if (data.size() < min_size) return fail(Errc::truncated, data.size());
    packet::BitReader r{data};
    Segment s;
    TcpHeader& h = s.header;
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
    s.header_length = hlen;
    s.payload = data.subspan(hlen);
    return s;
}
Result<TcpHeader> TcpHeader::decode(ByteView data) {
    auto s = decode_segment(data);
    if (!s) return std::unexpected(s.error());
    return std::move(s->header);
}

namespace {
template <class Addr>
Result<std::uint16_t> tcp_checksum_impl(const TcpHeader& h, ByteView payload, const Addr& src, const Addr& dst) {
    auto hb = h.encode();  // encoded once; the checksum field is cleared in place
    if (!hb) return std::unexpected(hb.error());
    store_u16(*hb, tcp_checksum_offset, 0);
    return transport_checksum(src, dst, ipproto::tcp, as_view(*hb), payload);
}
template <class Addr>
bool tcp_checksum_valid_impl(ByteView segment, const Addr& src, const Addr& dst) {
    if (segment.size() < TcpHeader::min_size) return false;
    auto sum = transport_checksum(src, dst, ipproto::tcp, segment, {});
    return sum && *sum == 0;
}
}  // namespace
Result<std::uint16_t> tcp_checksum(const TcpHeader& h, ByteView payload, Ipv4Address src, Ipv4Address dst) {
    return tcp_checksum_impl(h, payload, src, dst);
}
Result<std::uint16_t> tcp_checksum(const TcpHeader& h, ByteView payload, const Ipv6Address& src,
                                   const Ipv6Address& dst) {
    return tcp_checksum_impl(h, payload, src, dst);
}
bool tcp_checksum_valid(ByteView segment, Ipv4Address src, Ipv4Address dst) {
    return tcp_checksum_valid_impl(segment, src, dst);
}
bool tcp_checksum_valid(ByteView segment, const Ipv6Address& src, const Ipv6Address& dst) {
    return tcp_checksum_valid_impl(segment, src, dst);
}

}  // namespace netlab::netaddr
