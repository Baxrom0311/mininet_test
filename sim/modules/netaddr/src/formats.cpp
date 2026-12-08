#include "netlab/netaddr/formats.hpp"

#include <string>

namespace netlab::netaddr::formats {

using packet::FieldDef;
using packet::FormatDef;

namespace {

std::string n(std::string_view s) { return std::string(s); }

// Accumulates the first failure of a sequence of sets.
struct Setter {
    packet::Record& r;
    packet::Status st;
    void u(std::string_view f, std::uint64_t v) {
        if (st) st = r.set_uint(f, v);
    }
    void b(std::string_view f, Bytes v) {
        if (st) st = r.set_bytes(f, std::move(v));
    }
};

// Reads fields, remembering the first failure.
struct Getter {
    const packet::Record& r;
    std::optional<packet::Error> err;
    std::uint64_t u(std::string_view f) {
        if (err) return 0;
        auto v = r.get_uint(f);
        if (!v) {
            err = v.error();
            return 0;
        }
        return *v;
    }
    Bytes b(std::string_view f) {
        if (err) return {};
        auto v = r.get_bytes(f);
        if (!v) {
            err = v.error();
            return {};
        }
        return std::move(*v);
    }
    template <class T>
    packet::Result<T> done(T value) const {
        if (err) return std::unexpected(*err);
        return value;
    }
};

Bytes ipv6_bytes(const Ipv6Address& a) {
    const auto b = to_bytes(a);
    return Bytes(b.begin(), b.end());
}

void ethernet_fields(FormatDef& d, bool tagged) {
    d.fields.push_back(FieldDef::uint_("dst_mac", 48));
    d.fields.push_back(FieldDef::uint_("src_mac", 48));
    if (tagged) {
        d.fields.push_back(FieldDef::uint_("tpid", 16));
        d.fields.push_back(FieldDef::uint_("pcp", 3));
        d.fields.push_back(FieldDef::uint_("dei", 1));
        d.fields.push_back(FieldDef::uint_("vid", 12));
    }
    d.fields.push_back(FieldDef::uint_("ethertype", 16));
    d.fields.push_back(FieldDef::uint_("fcs", 32));
}

}  // namespace

FormatDef ethernet_ii() {
    FormatDef d{n(ethernet_ii_name), {}};
    ethernet_fields(d, false);
    return d;
}
FormatDef ethernet_802_1q() {
    FormatDef d{n(ethernet_802_1q_name), {}};
    ethernet_fields(d, true);
    return d;
}
FormatDef arp() {
    return FormatDef{n(arp_name),
                     {FieldDef::uint_("hardware_type", 16), FieldDef::uint_("protocol_type", 16),
                      FieldDef::uint_("hardware_len", 8), FieldDef::uint_("protocol_len", 8),
                      FieldDef::uint_("opcode", 16), FieldDef::uint_("sender_mac", 48), FieldDef::uint_("sender_ip", 32),
                      FieldDef::uint_("target_mac", 48), FieldDef::uint_("target_ip", 32)}};
}
FormatDef ipv4() {
    return FormatDef{n(ipv4_name),
                     {FieldDef::uint_("version", 4), FieldDef::uint_("ihl", 4), FieldDef::uint_("dscp", 6),
                      FieldDef::uint_("ecn", 2), FieldDef::uint_("total_length", 16),
                      FieldDef::uint_("identification", 16), FieldDef::uint_("reserved_flag", 1),
                      FieldDef::uint_("dont_fragment", 1), FieldDef::uint_("more_fragments", 1),
                      FieldDef::uint_("fragment_offset", 13), FieldDef::uint_("ttl", 8), FieldDef::uint_("protocol", 8),
                      FieldDef::uint_("header_checksum", 16), FieldDef::uint_("src_addr", 32),
                      FieldDef::uint_("dst_addr", 32), FieldDef::bytes("options", 0)}};
}
FormatDef ipv6() {
    return FormatDef{n(ipv6_name),
                     {FieldDef::uint_("version", 4), FieldDef::uint_("traffic_class", 8),
                      FieldDef::uint_("flow_label", 20), FieldDef::uint_("payload_length", 16),
                      FieldDef::uint_("next_header", 8), FieldDef::uint_("hop_limit", 8),
                      FieldDef::bytes("src_addr", 128), FieldDef::bytes("dst_addr", 128)}};
}
FormatDef icmp() {
    return FormatDef{n(icmp_name),
                     {FieldDef::uint_("type", 8), FieldDef::uint_("code", 8), FieldDef::uint_("checksum", 16),
                      FieldDef::uint_("rest", 32)}};
}
FormatDef udp() {
    return FormatDef{n(udp_name),
                     {FieldDef::uint_("src_port", 16), FieldDef::uint_("dst_port", 16), FieldDef::uint_("length", 16),
                      FieldDef::uint_("checksum", 16)}};
}
FormatDef tcp() {
    return FormatDef{n(tcp_name),
                     {FieldDef::uint_("src_port", 16), FieldDef::uint_("dst_port", 16), FieldDef::uint_("seq", 32),
                      FieldDef::uint_("ack", 32), FieldDef::uint_("data_offset", 4), FieldDef::uint_("reserved", 3),
                      FieldDef::uint_("flags", 9), FieldDef::uint_("window", 16), FieldDef::uint_("checksum", 16),
                      FieldDef::uint_("urgent_pointer", 16), FieldDef::bytes("options", 0)}};
}

std::vector<FormatDef> all() {
    return {ethernet_ii(), ethernet_802_1q(), arp(), ipv4(), ipv6(), icmp(), udp(), tcp()};
}
packet::Status register_all(packet::FormatRegistry& reg) {
    for (auto& d : all()) {
        if (auto r = reg.add(std::move(d)); !r) return std::unexpected(r.error());
    }
    return {};
}

// ---------------------------------------------------------------- typed field access
packet::Status set_mac(packet::Record& r, std::string_view field, const MacAddress& m) {
    return r.set_uint(field, m.to_uint64());
}
packet::Result<MacAddress> get_mac(const packet::Record& r, std::string_view field) {
    auto v = r.get_uint(field);
    if (!v) return std::unexpected(v.error());
    return MacAddress::from_uint64(*v);
}
packet::Status set_ipv4(packet::Record& r, std::string_view field, Ipv4Address a) {
    return r.set_uint(field, a.value());
}
packet::Result<Ipv4Address> get_ipv4(const packet::Record& r, std::string_view field) {
    auto v = r.get_uint(field);
    if (!v) return std::unexpected(v.error());
    return Ipv4Address{static_cast<std::uint32_t>(*v)};
}
packet::Status set_ipv6(packet::Record& r, std::string_view field, const Ipv6Address& a) {
    return r.set_bytes(field, ipv6_bytes(a));
}
packet::Result<Ipv6Address> get_ipv6(const packet::Record& r, std::string_view field) {
    auto v = r.get_bytes(field);
    if (!v) return std::unexpected(v.error());
    if (v->size() != 16) return packet::fail(packet::Errc::type_mismatch, "ipv6 field is not 16 bytes");
    Ipv6Address::Bytes b{};
    for (std::size_t i = 0; i < 16; ++i) b[i] = std::to_integer<std::uint8_t>((*v)[i]);
    return Ipv6Address{b};
}

// ---------------------------------------------------------------- struct <-> record
packet::Status to_record(const EthernetHeader& h, packet::Record& r) {
    const bool tagged_format = r.format() && r.format()->index_of("vid").has_value();
    if (h.vlan.has_value() != tagged_format) {
        return packet::fail(packet::Errc::invalid_argument, "ethernet: vlan tag presence does not match the format");
    }
    Setter s{r, {}};
    s.u("dst_mac", h.dst.to_uint64());
    s.u("src_mac", h.src.to_uint64());
    if (h.vlan) {
        s.u("tpid", ethertype::vlan);
        s.u("pcp", h.vlan->pcp);
        s.u("dei", h.vlan->dei ? 1 : 0);
        s.u("vid", h.vlan->vid.value());
    }
    s.u("ethertype", h.ethertype);
    return s.st;
}
packet::Result<EthernetHeader> from_record(const packet::Record& r, EthernetHeader*) {
    Getter g{r, {}};
    EthernetHeader h;
    h.dst = MacAddress::from_uint64(g.u("dst_mac"));
    h.src = MacAddress::from_uint64(g.u("src_mac"));
    if (r.format() && r.format()->index_of("vid").has_value()) {
        VlanTag t;
        t.pcp = static_cast<std::uint8_t>(g.u("pcp"));
        t.dei = g.u("dei") != 0;
        t.vid = VlanId{static_cast<std::uint16_t>(g.u("vid"))};
        h.vlan = t;
    }
    h.ethertype = static_cast<std::uint16_t>(g.u("ethertype"));
    return g.done(std::move(h));
}

packet::Status to_record(const ArpPacket& h, packet::Record& r) {
    Setter s{r, {}};
    s.u("hardware_type", h.hardware_type);
    s.u("protocol_type", h.protocol_type);
    s.u("hardware_len", 6);
    s.u("protocol_len", 4);
    s.u("opcode", h.opcode);
    s.u("sender_mac", h.sender_mac.to_uint64());
    s.u("sender_ip", h.sender_ip.value());
    s.u("target_mac", h.target_mac.to_uint64());
    s.u("target_ip", h.target_ip.value());
    return s.st;
}
packet::Result<ArpPacket> from_record(const packet::Record& r, ArpPacket*) {
    Getter g{r, {}};
    ArpPacket p;
    p.hardware_type = static_cast<std::uint16_t>(g.u("hardware_type"));
    p.protocol_type = static_cast<std::uint16_t>(g.u("protocol_type"));
    const auto hlen = g.u("hardware_len");
    const auto plen = g.u("protocol_len");
    p.opcode = static_cast<std::uint16_t>(g.u("opcode"));
    p.sender_mac = MacAddress::from_uint64(g.u("sender_mac"));
    p.sender_ip = Ipv4Address{static_cast<std::uint32_t>(g.u("sender_ip"))};
    p.target_mac = MacAddress::from_uint64(g.u("target_mac"));
    p.target_ip = Ipv4Address{static_cast<std::uint32_t>(g.u("target_ip"))};
    if (!g.err && (hlen != 6 || plen != 4)) {
        return packet::fail(packet::Errc::invalid_argument, "arp: only Ethernet/IPv4 address lengths are modelled");
    }
    return g.done(p);
}

packet::Status to_record(const Ipv4Header& h, packet::Record& r) {
    if (h.options.size() > ipv4::max_options_size) {
        return packet::fail(packet::Errc::out_of_range, "ipv4: options longer than 40 bytes");
    }
    Setter s{r, {}};
    s.u("version", 4);
    s.u("ihl", h.ihl());
    s.u("dscp", h.dscp);
    s.u("ecn", h.ecn);
    s.u("total_length", h.total_length);
    s.u("identification", h.identification);
    s.u("reserved_flag", h.reserved_flag ? 1 : 0);
    s.u("dont_fragment", h.dont_fragment ? 1 : 0);
    s.u("more_fragments", h.more_fragments ? 1 : 0);
    s.u("fragment_offset", h.fragment_offset);
    s.u("ttl", h.ttl);
    s.u("protocol", h.protocol);
    s.u("header_checksum", h.header_checksum);
    s.u("src_addr", h.src.value());
    s.u("dst_addr", h.dst.value());
    Bytes padded = h.options;
    while (padded.size() % 4 != 0) padded.push_back(std::byte{0});
    s.b("options", std::move(padded));
    return s.st;
}
packet::Result<Ipv4Header> from_record(const packet::Record& r, Ipv4Header*) {
    Getter g{r, {}};
    Ipv4Header h;
    const auto version = g.u("version");
    const auto ihl = g.u("ihl");
    h.dscp = static_cast<std::uint8_t>(g.u("dscp"));
    h.ecn = static_cast<std::uint8_t>(g.u("ecn"));
    h.total_length = static_cast<std::uint16_t>(g.u("total_length"));
    h.identification = static_cast<std::uint16_t>(g.u("identification"));
    h.reserved_flag = g.u("reserved_flag") != 0;
    h.dont_fragment = g.u("dont_fragment") != 0;
    h.more_fragments = g.u("more_fragments") != 0;
    h.fragment_offset = static_cast<std::uint16_t>(g.u("fragment_offset"));
    h.ttl = static_cast<std::uint8_t>(g.u("ttl"));
    h.protocol = static_cast<std::uint8_t>(g.u("protocol"));
    h.header_checksum = static_cast<std::uint16_t>(g.u("header_checksum"));
    h.src = Ipv4Address{static_cast<std::uint32_t>(g.u("src_addr"))};
    h.dst = Ipv4Address{static_cast<std::uint32_t>(g.u("dst_addr"))};
    h.options = g.b("options");
    if (g.err) return std::unexpected(*g.err);
    if (version != 4) return packet::fail(packet::Errc::invalid_argument, "ipv4: version field is not 4");
    if (h.options.size() > ipv4::max_options_size) {
        return packet::fail(packet::Errc::out_of_range, "ipv4: options longer than 40 bytes");
    }
    if (ihl != h.ihl()) return packet::fail(packet::Errc::invalid_argument, "ipv4: ihl does not match options");
    return h;
}

packet::Status to_record(const Ipv6Header& h, packet::Record& r) {
    Setter s{r, {}};
    s.u("version", 6);
    s.u("traffic_class", h.traffic_class);
    s.u("flow_label", h.flow_label);
    s.u("payload_length", h.payload_length);
    s.u("next_header", h.next_header);
    s.u("hop_limit", h.hop_limit);
    s.b("src_addr", ipv6_bytes(h.src));
    s.b("dst_addr", ipv6_bytes(h.dst));
    return s.st;
}
packet::Result<Ipv6Header> from_record(const packet::Record& r, Ipv6Header*) {
    Getter g{r, {}};
    Ipv6Header h;
    const auto version = g.u("version");
    h.traffic_class = static_cast<std::uint8_t>(g.u("traffic_class"));
    h.flow_label = static_cast<std::uint32_t>(g.u("flow_label"));
    h.payload_length = static_cast<std::uint16_t>(g.u("payload_length"));
    h.next_header = static_cast<std::uint8_t>(g.u("next_header"));
    h.hop_limit = static_cast<std::uint8_t>(g.u("hop_limit"));
    if (g.err) return std::unexpected(*g.err);
    auto src = get_ipv6(r, "src_addr");
    if (!src) return std::unexpected(src.error());
    auto dst = get_ipv6(r, "dst_addr");
    if (!dst) return std::unexpected(dst.error());
    h.src = *src;
    h.dst = *dst;
    if (version != 6) return packet::fail(packet::Errc::invalid_argument, "ipv6: version field is not 6");
    return h;
}

packet::Status to_record(const IcmpHeader& h, packet::Record& r) {
    Setter s{r, {}};
    s.u("type", h.type);
    s.u("code", h.code);
    s.u("checksum", h.checksum);
    s.u("rest", h.rest);
    return s.st;
}
packet::Result<IcmpHeader> from_record(const packet::Record& r, IcmpHeader*) {
    Getter g{r, {}};
    IcmpHeader h;
    h.type = static_cast<std::uint8_t>(g.u("type"));
    h.code = static_cast<std::uint8_t>(g.u("code"));
    h.checksum = static_cast<std::uint16_t>(g.u("checksum"));
    h.rest = static_cast<std::uint32_t>(g.u("rest"));
    return g.done(h);
}

packet::Status to_record(const UdpHeader& h, packet::Record& r) {
    Setter s{r, {}};
    s.u("src_port", h.src_port.value());
    s.u("dst_port", h.dst_port.value());
    s.u("length", h.length);
    s.u("checksum", h.checksum);
    return s.st;
}
packet::Result<UdpHeader> from_record(const packet::Record& r, UdpHeader*) {
    Getter g{r, {}};
    UdpHeader h;
    h.src_port = Port{static_cast<std::uint16_t>(g.u("src_port"))};
    h.dst_port = Port{static_cast<std::uint16_t>(g.u("dst_port"))};
    h.length = static_cast<std::uint16_t>(g.u("length"));
    h.checksum = static_cast<std::uint16_t>(g.u("checksum"));
    return g.done(h);
}

packet::Status to_record(const TcpHeader& h, packet::Record& r) {
    auto opts = encode_tcp_options(h.options);
    if (!opts) return packet::fail(packet::Errc::out_of_range, "tcp: options do not fit in 40 bytes");
    Setter s{r, {}};
    s.u("src_port", h.src_port.value());
    s.u("dst_port", h.dst_port.value());
    s.u("seq", h.seq);
    s.u("ack", h.ack);
    s.u("data_offset", h.data_offset());
    s.u("reserved", h.reserved);
    s.u("flags", h.flags);
    s.u("window", h.window);
    s.u("checksum", h.checksum);
    s.u("urgent_pointer", h.urgent_pointer);
    s.b("options", std::move(*opts));
    return s.st;
}
packet::Result<TcpHeader> from_record(const packet::Record& r, TcpHeader*) {
    Getter g{r, {}};
    TcpHeader h;
    h.src_port = Port{static_cast<std::uint16_t>(g.u("src_port"))};
    h.dst_port = Port{static_cast<std::uint16_t>(g.u("dst_port"))};
    h.seq = static_cast<std::uint32_t>(g.u("seq"));
    h.ack = static_cast<std::uint32_t>(g.u("ack"));
    const auto doff = g.u("data_offset");
    h.reserved = static_cast<std::uint8_t>(g.u("reserved"));
    h.flags = static_cast<std::uint16_t>(g.u("flags"));
    h.window = static_cast<std::uint16_t>(g.u("window"));
    h.checksum = static_cast<std::uint16_t>(g.u("checksum"));
    h.urgent_pointer = static_cast<std::uint16_t>(g.u("urgent_pointer"));
    const Bytes area = g.b("options");
    if (g.err) return std::unexpected(*g.err);
    if (area.size() > TcpHeader::max_size - TcpHeader::min_size || area.size() % 4 != 0) {
        return packet::fail(packet::Errc::out_of_range, "tcp: option area must be a 4-byte multiple of at most 40");
    }
    auto opts = decode_tcp_options(std::span<const std::byte>{area});
    if (!opts) return packet::fail(packet::Errc::invalid_argument, "tcp: malformed options");
    h.options = std::move(*opts);
    if (doff != TcpHeader::min_size / 4 + area.size() / 4) {
        return packet::fail(packet::Errc::invalid_argument, "tcp: data_offset does not match options");
    }
    return h;
}

}  // namespace netlab::netaddr::formats
