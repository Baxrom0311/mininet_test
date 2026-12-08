#include "netlab/netaddr/formats.hpp"

namespace netlab::netaddr::formats {

using packet::FieldDef;
using packet::FormatDef;
using packet::Record;
using packet::Result;
using packet::Status;
using F = FieldDef;

FormatDef ethernet() {
    return {names::ethernet,
            {F::uint_("preamble", 64), F::uint_("dst_addr", 48), F::uint_("src_addr", 48), F::uint_("type", 16), F::uint_("fcs", 32)}};
}
FormatDef ethernet_tagged() {
    return {names::ethernet_tagged,
            {F::uint_("preamble", 64), F::uint_("dst_addr", 48), F::uint_("src_addr", 48), F::uint_("tpid", 16), F::uint_("pcp", 3),
             F::uint_("dei", 1), F::uint_("vid", 12), F::uint_("type", 16), F::uint_("fcs", 32)}};
}
FormatDef arp() {
    return {names::arp,
            {F::uint_("hardware_type", 16), F::uint_("protocol_type", 16), F::uint_("hardware_length", 8),
             F::uint_("protocol_length", 8), F::uint_("opcode", 16), F::uint_("sender_hw_addr", 48),
             F::uint_("sender_proto_addr", 32), F::uint_("target_hw_addr", 48), F::uint_("target_proto_addr", 32)}};
}
FormatDef ipv4() {
    return {names::ipv4,
            {F::uint_("version", 4), F::uint_("ihl", 4), F::uint_("dscp", 6), F::uint_("ecn", 2), F::uint_("total_length", 16),
             F::uint_("identification", 16), F::uint_("flags", 3), F::uint_("fragment_offset", 13), F::uint_("ttl", 8),
             F::uint_("protocol", 8), F::uint_("header_checksum", 16), F::uint_("src_addr", 32), F::uint_("dst_addr", 32),
             F::bytes("options")}};
}
FormatDef ipv6() {
    return {names::ipv6,
            {F::uint_("version", 4), F::uint_("traffic_class", 8), F::uint_("flow_label", 20), F::uint_("payload_length", 16),
             F::uint_("next_header", 8), F::uint_("hop_limit", 8), F::bytes("src_addr", 128), F::bytes("dst_addr", 128)}};
}
FormatDef icmp() {
    return {names::icmp, {F::uint_("type", 8), F::uint_("code", 8), F::uint_("checksum", 16), F::uint_("rest", 32)}};
}
FormatDef udp() {
    return {names::udp, {F::uint_("src_port", 16), F::uint_("dst_port", 16), F::uint_("length", 16), F::uint_("checksum", 16)}};
}
FormatDef tcp() {
    return {names::tcp,
            {F::uint_("src_port", 16), F::uint_("dst_port", 16), F::uint_("seq", 32), F::uint_("ack", 32), F::uint_("data_offset", 4),
             F::uint_("reserved", 3), F::uint_("flags", 9), F::uint_("window", 16), F::uint_("checksum", 16),
             F::uint_("urgent_pointer", 16), F::bytes("options")}};
}

std::vector<FormatDef> all() { return {ethernet(), ethernet_tagged(), arp(), ipv4(), ipv6(), icmp(), udp(), tcp()}; }

Status register_all(packet::FormatRegistry& reg) {
    for (auto& d : all())
        if (auto r = reg.add(std::move(d)); !r) return std::unexpected(r.error());
    return {};
}

namespace {
// Chain of sets that stops at the first failure.
struct Setter {
    explicit Setter(Record& rec) : r(rec) {}
    Record& r;
    Status st{};
    Setter& u(const char* f, std::uint64_t v) {
        if (st) st = r.set_uint(f, v);
        return *this;
    }
    Setter& b(const char* f, Bytes v) {
        if (st) st = r.set_bytes(f, std::move(v));
        return *this;
    }
};
struct Getter {
    explicit Getter(const Record& rec) : r(rec) {}
    const Record& r;
    std::optional<packet::Error> err;
    std::uint64_t u(const char* f) {
        if (err) return 0;
        auto v = r.get_uint(f);
        if (!v) {
            err = v.error();
            return 0;
        }
        return *v;
    }
    Bytes b(const char* f) {
        if (err) return {};
        auto v = r.get_bytes(f);
        if (!v) {
            err = v.error();
            return {};
        }
        return *v;
    }
};
Bytes ipv6_bytes(const Ipv6Address& a) {
    Bytes out(16);
    for (std::size_t i = 0; i < 16; ++i) out[i] = static_cast<std::byte>(a.bytes()[i]);
    return out;
}
Result<Ipv6Address> ipv6_from(const Bytes& b) {
    if (b.size() != 16) return packet::fail(packet::Errc::type_mismatch, "ipv6 address field must hold 16 bytes");
    Ipv6Address::Bytes a{};
    for (std::size_t i = 0; i < 16; ++i) a[i] = static_cast<std::uint8_t>(b[i]);
    return Ipv6Address{a};
}
}  // namespace

Status store(const EthernetHeader& h, Record& r) {
    Setter s{r};
    s.u("dst_addr", h.dst.to_uint64()).u("src_addr", h.src.to_uint64()).u("type", h.ethertype);
    if (h.tag) s.u("tpid", ethertype::vlan).u("pcp", h.tag->pcp & 7u).u("dei", h.tag->dei ? 1 : 0).u("vid", h.tag->vid.value());
    return s.st;
}
template <>
Result<EthernetHeader> load<EthernetHeader>(const Record& r) {
    Getter g{r};
    EthernetHeader h;
    h.dst = MacAddress::from_uint64(g.u("dst_addr"));
    h.src = MacAddress::from_uint64(g.u("src_addr"));
    h.ethertype = static_cast<std::uint16_t>(g.u("type"));
    if (r.format() && r.format()->index_of("vid")) {
        VlanTag t;
        t.pcp = static_cast<std::uint8_t>(g.u("pcp"));
        t.dei = g.u("dei") != 0;
        t.vid = VlanId{static_cast<std::uint16_t>(g.u("vid"))};
        h.tag = t;
    }
    if (g.err) return std::unexpected(*g.err);
    return h;
}

Status store(const ArpPacket& h, Record& r) {
    return Setter{r}
        .u("hardware_type", h.hardware_type)
        .u("protocol_type", h.protocol_type)
        .u("hardware_length", h.hardware_length)
        .u("protocol_length", h.protocol_length)
        .u("opcode", static_cast<std::uint16_t>(h.operation))
        .u("sender_hw_addr", h.sender_mac.to_uint64())
        .u("sender_proto_addr", h.sender_ip.to_uint32())
        .u("target_hw_addr", h.target_mac.to_uint64())
        .u("target_proto_addr", h.target_ip.to_uint32())
        .st;
}
template <>
Result<ArpPacket> load<ArpPacket>(const Record& r) {
    Getter g{r};
    ArpPacket h;
    h.hardware_type = static_cast<std::uint16_t>(g.u("hardware_type"));
    h.protocol_type = static_cast<std::uint16_t>(g.u("protocol_type"));
    h.hardware_length = static_cast<std::uint8_t>(g.u("hardware_length"));
    h.protocol_length = static_cast<std::uint8_t>(g.u("protocol_length"));
    h.operation = static_cast<ArpPacket::Op>(g.u("opcode"));
    h.sender_mac = MacAddress::from_uint64(g.u("sender_hw_addr"));
    h.sender_ip = Ipv4Address{static_cast<std::uint32_t>(g.u("sender_proto_addr"))};
    h.target_mac = MacAddress::from_uint64(g.u("target_hw_addr"));
    h.target_ip = Ipv4Address{static_cast<std::uint32_t>(g.u("target_proto_addr"))};
    if (g.err) return std::unexpected(*g.err);
    return h;
}

Status store(const Ipv4Header& h, Record& r) {
    return Setter{r}
        .u("version", 4)
        .u("ihl", h.size() / 4)
        .u("dscp", h.dscp & 0x3f)
        .u("ecn", h.ecn & 3)
        .u("total_length", h.total_length)
        .u("identification", h.identification)
        .u("flags", h.flags())
        .u("fragment_offset", h.fragment_offset & 0x1fff)
        .u("ttl", h.ttl)
        .u("protocol", h.protocol)
        .u("header_checksum", h.header_checksum)
        .u("src_addr", h.src.to_uint32())
        .u("dst_addr", h.dst.to_uint32())
        .b("options", h.options)
        .st;
}
template <>
Result<Ipv4Header> load<Ipv4Header>(const Record& r) {
    Getter g{r};
    Ipv4Header h;
    h.ihl = static_cast<std::uint8_t>(g.u("ihl"));
    h.dscp = static_cast<std::uint8_t>(g.u("dscp"));
    h.ecn = static_cast<std::uint8_t>(g.u("ecn"));
    h.total_length = static_cast<std::uint16_t>(g.u("total_length"));
    h.identification = static_cast<std::uint16_t>(g.u("identification"));
    auto flags = g.u("flags");
    h.reserved_flag = (flags & 4) != 0;
    h.dont_fragment = (flags & 2) != 0;
    h.more_fragments = (flags & 1) != 0;
    h.fragment_offset = static_cast<std::uint16_t>(g.u("fragment_offset"));
    h.ttl = static_cast<std::uint8_t>(g.u("ttl"));
    h.protocol = static_cast<std::uint8_t>(g.u("protocol"));
    h.header_checksum = static_cast<std::uint16_t>(g.u("header_checksum"));
    h.src = Ipv4Address{static_cast<std::uint32_t>(g.u("src_addr"))};
    h.dst = Ipv4Address{static_cast<std::uint32_t>(g.u("dst_addr"))};
    h.options = g.b("options");
    if (g.err) return std::unexpected(*g.err);
    return h;
}

Status store(const Ipv6Header& h, Record& r) {
    return Setter{r}
        .u("version", 6)
        .u("traffic_class", h.traffic_class)
        .u("flow_label", h.flow_label & 0xfffff)
        .u("payload_length", h.payload_length)
        .u("next_header", h.next_header)
        .u("hop_limit", h.hop_limit)
        .b("src_addr", ipv6_bytes(h.src))
        .b("dst_addr", ipv6_bytes(h.dst))
        .st;
}
template <>
Result<Ipv6Header> load<Ipv6Header>(const Record& r) {
    Getter g{r};
    Ipv6Header h;
    h.traffic_class = static_cast<std::uint8_t>(g.u("traffic_class"));
    h.flow_label = static_cast<std::uint32_t>(g.u("flow_label"));
    h.payload_length = static_cast<std::uint16_t>(g.u("payload_length"));
    h.next_header = static_cast<std::uint8_t>(g.u("next_header"));
    h.hop_limit = static_cast<std::uint8_t>(g.u("hop_limit"));
    auto src = g.b("src_addr");
    auto dst = g.b("dst_addr");
    if (g.err) return std::unexpected(*g.err);
    auto s = ipv6_from(src);
    if (!s) return std::unexpected(s.error());
    auto d = ipv6_from(dst);
    if (!d) return std::unexpected(d.error());
    h.src = *s;
    h.dst = *d;
    return h;
}

Status store(const IcmpHeader& h, Record& r) {
    return Setter{r}.u("type", h.type).u("code", h.code).u("checksum", h.checksum).u("rest", h.rest).st;
}
template <>
Result<IcmpHeader> load<IcmpHeader>(const Record& r) {
    Getter g{r};
    IcmpHeader h;
    h.type = static_cast<std::uint8_t>(g.u("type"));
    h.code = static_cast<std::uint8_t>(g.u("code"));
    h.checksum = static_cast<std::uint16_t>(g.u("checksum"));
    h.rest = static_cast<std::uint32_t>(g.u("rest"));
    if (g.err) return std::unexpected(*g.err);
    return h;
}

Status store(const UdpHeader& h, Record& r) {
    return Setter{r}.u("src_port", h.src_port.value()).u("dst_port", h.dst_port.value()).u("length", h.length).u("checksum", h.checksum).st;
}
template <>
Result<UdpHeader> load<UdpHeader>(const Record& r) {
    Getter g{r};
    UdpHeader h;
    h.src_port = Port{static_cast<std::uint16_t>(g.u("src_port"))};
    h.dst_port = Port{static_cast<std::uint16_t>(g.u("dst_port"))};
    h.length = static_cast<std::uint16_t>(g.u("length"));
    h.checksum = static_cast<std::uint16_t>(g.u("checksum"));
    if (g.err) return std::unexpected(*g.err);
    return h;
}

Status store(const TcpHeader& h, Record& r) {
    auto opts = encode_tcp_options(h.options);
    if (!opts) return std::unexpected(opts.error());
    return Setter{r}
        .u("src_port", h.src_port.value())
        .u("dst_port", h.dst_port.value())
        .u("seq", h.seq)
        .u("ack", h.ack)
        .u("data_offset", h.size() / 4)
        .u("reserved", h.reserved & 7)
        .u("flags", h.flags.to_bits())
        .u("window", h.window)
        .u("checksum", h.checksum)
        .u("urgent_pointer", h.urgent_pointer)
        .b("options", std::move(*opts))
        .st;
}
template <>
Result<TcpHeader> load<TcpHeader>(const Record& r) {
    Getter g{r};
    TcpHeader h;
    h.src_port = Port{static_cast<std::uint16_t>(g.u("src_port"))};
    h.dst_port = Port{static_cast<std::uint16_t>(g.u("dst_port"))};
    h.seq = static_cast<std::uint32_t>(g.u("seq"));
    h.ack = static_cast<std::uint32_t>(g.u("ack"));
    h.data_offset = static_cast<std::uint8_t>(g.u("data_offset"));
    h.reserved = static_cast<std::uint8_t>(g.u("reserved"));
    h.flags = TcpFlags::from_bits(static_cast<std::uint16_t>(g.u("flags")));
    h.window = static_cast<std::uint16_t>(g.u("window"));
    h.checksum = static_cast<std::uint16_t>(g.u("checksum"));
    h.urgent_pointer = static_cast<std::uint16_t>(g.u("urgent_pointer"));
    auto opts = g.b("options");
    if (g.err) return std::unexpected(*g.err);
    auto parsed = decode_tcp_options(opts);
    if (!parsed) return std::unexpected(parsed.error());
    h.options = std::move(*parsed);
    return h;
}

}  // namespace netlab::netaddr::formats
