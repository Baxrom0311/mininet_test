// OPNET-style abstract formats: field sizes equal the real header sizes, so size_bits() of a
// record equals the wire length, and where a format is fully fixed-width the packet module's
// generic serializer must produce the same bytes as the hand-written codec.
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <initializer_list>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/formats.hpp"
#include "netlab/packet/packet.hpp"

using namespace netlab::netaddr;
namespace pk = netlab::packet;

namespace {
Bytes bytes_of(std::initializer_list<unsigned> v) {
    Bytes out;
    for (unsigned x : v) out.push_back(std::byte{static_cast<std::uint8_t>(x)});
    return out;
}
std::shared_ptr<const pk::Format> fmt(pk::FormatDef d) {
    auto f = pk::Format::make(std::move(d));
    REQUIRE(f);
    return *f;
}
Ipv4Address a4(const char* s) { return Ipv4Address::parse(s).value(); }
Ipv6Address a6(const char* s) { return Ipv6Address::parse(s).value(); }
MacAddress mac(const char* s) { return MacAddress::parse(s).value(); }

// Serialises a header through a Packet with the given abstract format.
template <class H>
Bytes via_packet(const H& h, pk::FormatDef def) {
    pk::PacketIdGenerator ids{1};
    pk::Packet p = pk::Packet::create(ids, netlab::SimTime{}, fmt(std::move(def)));
    auto st = formats::to_record(h, p.rec_mut());
    REQUIRE(st);
    auto b = p.to_bytes();
    REQUIRE(b);
    return *b;
}
}  // namespace

TEST_CASE("formats: registry, names and declared sizes") {
    pk::FormatRegistry reg;
    REQUIRE(formats::register_all(reg));
    CHECK(reg.all().size() == 8);
    CHECK(formats::all().size() == 8);
    CHECK(reg.all()[0]->name() == formats::ethernet_ii_name);
    CHECK(reg.all()[7]->name() == formats::tcp_name);
    CHECK(formats::register_all(reg).error().code == pk::Errc::duplicate_format);

    CHECK(*reg.find(formats::ethernet_ii_name)->fixed_bits() == 144);  // 14 header bytes + 4 FCS
    CHECK(*reg.find(formats::ethernet_802_1q_name)->fixed_bits() == 176);
    CHECK(*reg.find(formats::arp_name)->fixed_bits() == 224);
    CHECK(*reg.find(formats::ipv6_name)->fixed_bits() == 320);
    CHECK(*reg.find(formats::icmp_name)->fixed_bits() == 64);
    CHECK(*reg.find(formats::udp_name)->fixed_bits() == 64);
    CHECK_FALSE(reg.find(formats::ipv4_name)->fixed_bits());  // variable options
    CHECK_FALSE(reg.find(formats::tcp_name)->fixed_bits());
    CHECK(reg.find(formats::ethernet_ii_name)->serializable());
    CHECK_FALSE(reg.find(formats::ipv4_name)->serializable());

    // Fixed part of the variable formats is the minimum header: 160 bits each.
    std::uint64_t ipv4_fixed = 0, tcp_fixed = 0;
    for (const auto& f : reg.find(formats::ipv4_name)->fields()) ipv4_fixed += f.bits;
    for (const auto& f : reg.find(formats::tcp_name)->fields()) tcp_fixed += f.bits;
    CHECK(ipv4_fixed == 160);
    CHECK(tcp_fixed == 160);
    CHECK(reg.find(formats::ipv4_name)->fields().size() == 16);
    CHECK(reg.find(formats::tcp_name)->fields().size() == 11);
}

TEST_CASE("formats: ethernet record round trip and serializer cross-check") {
    EthernetHeader h{mac("00:1a:2b:3c:4d:5e"), mac("00:11:22:33:44:55"), std::nullopt, ethertype::ipv4};
    pk::Record r{fmt(formats::ethernet_ii())};
    REQUIRE(formats::to_record(h, r));
    CHECK(r.size_bits() == 144);
    CHECK(formats::get_mac(r, "dst_mac") == h.dst);
    CHECK(*r.get_uint("ethertype") == 0x0800);
    auto back = formats::from_record<EthernetHeader>(r);
    REQUIRE(back);
    CHECK(*back == h);
    const Bytes wire = via_packet(h, formats::ethernet_ii());
    CHECK(wire.size() == 18);
    CHECK(Bytes(wire.begin(), wire.begin() + 14) == *h.encode());

    EthernetHeader t = h;
    t.vlan = VlanTag{5, false, VlanId{100}};
    pk::Record rt{fmt(formats::ethernet_802_1q())};
    REQUIRE(formats::to_record(t, rt));
    CHECK(rt.size_bits() == 176);
    CHECK(*rt.get_uint("tpid") == 0x8100);
    CHECK(*rt.get_uint("pcp") == 5);
    CHECK(*rt.get_uint("vid") == 100);
    CHECK(formats::from_record<EthernetHeader>(rt) == t);
    const Bytes tw = via_packet(t, formats::ethernet_802_1q());
    CHECK(Bytes(tw.begin(), tw.begin() + 18) == *t.encode());

    // Tag presence must match the format.
    CHECK(formats::to_record(t, r).error().code == pk::Errc::invalid_argument);
    CHECK(formats::to_record(h, rt).error().code == pk::Errc::invalid_argument);
}

TEST_CASE("formats: arp, ipv6, icmp and udp are bit-exact through the generic serializer") {
    ArpPacket arp;
    arp.sender_mac = mac("00:1a:2b:3c:4d:5e");
    arp.sender_ip = a4("192.0.2.1");
    arp.target_ip = a4("192.0.2.2");
    pk::Record ra{fmt(formats::arp())};
    REQUIRE(formats::to_record(arp, ra));
    CHECK(ra.size_bits() == 224);
    CHECK(formats::from_record<ArpPacket>(ra) == arp);
    CHECK(via_packet(arp, formats::arp()) == *arp.encode());
    REQUIRE(ra.set_uint("hardware_len", 8));
    CHECK(formats::from_record<ArpPacket>(ra).error().code == pk::Errc::invalid_argument);

    Ipv6Header v6;
    v6.payload_length = 14;
    v6.next_header = ipproto::udp;
    v6.flow_label = 0x12345;
    v6.src = a6("2001:db8::1");
    v6.dst = a6("2001:db8::2");
    pk::Record r6{fmt(formats::ipv6())};
    REQUIRE(formats::to_record(v6, r6));
    CHECK(r6.size_bits() == 320);
    CHECK(formats::get_ipv6(r6, "dst_addr") == v6.dst);
    CHECK(formats::from_record<Ipv6Header>(r6) == v6);
    CHECK(via_packet(v6, formats::ipv6()) == *v6.encode());
    REQUIRE(r6.set_uint("version", 4));
    CHECK(formats::from_record<Ipv6Header>(r6).error().code == pk::Errc::invalid_argument);

    const IcmpHeader icmp = IcmpHeader::echo(8, 0x1234, 1);
    pk::Record ri{fmt(formats::icmp())};
    REQUIRE(formats::to_record(icmp, ri));
    CHECK(ri.size_bits() == 64);
    CHECK(formats::from_record<IcmpHeader>(ri) == icmp);
    pk::BitWriter w;
    REQUIRE(icmp.encode_into(w));
    CHECK(via_packet(icmp, formats::icmp()) == w.take());

    UdpHeader udp{Port{12345}, Port{53}, 14, 0x072c};
    pk::Record ru{fmt(formats::udp())};
    REQUIRE(formats::to_record(udp, ru));
    CHECK(ru.size_bits() == 64);
    CHECK(formats::from_record<UdpHeader>(ru) == udp);
    CHECK(via_packet(udp, formats::udp()) == *udp.encode());
}

TEST_CASE("formats: ipv4 record size follows the options and validates derived fields") {
    Ipv4Header h;
    h.ttl = 64;
    h.protocol = ipproto::udp;
    h.total_length = 115;
    h.dont_fragment = true;
    h.header_checksum = 0xb861;
    h.src = a4("192.168.0.1");
    h.dst = a4("192.168.0.199");
    pk::Record r{fmt(formats::ipv4())};
    REQUIRE(formats::to_record(h, r));
    CHECK(r.size_bits() == 160);
    CHECK(*r.get_uint("version") == 4);
    CHECK(*r.get_uint("ihl") == 5);
    CHECK(*r.get_uint("dont_fragment") == 1);
    CHECK(formats::get_ipv4(r, "dst_addr") == h.dst);
    CHECK(formats::from_record<Ipv4Header>(r) == h);

    h.options = bytes_of({0x94, 0x04, 0x00, 0x00});
    REQUIRE(formats::to_record(h, r));
    CHECK(r.size_bits() == 192);
    CHECK(*r.get_uint("ihl") == 6);
    CHECK(formats::from_record<Ipv4Header>(r) == h);
    h.options = bytes_of({0x01});  // padded to a whole word in the record, as on the wire
    REQUIRE(formats::to_record(h, r));
    CHECK(r.size_bits() == 192);
    CHECK(formats::from_record<Ipv4Header>(r)->options == bytes_of({0x01, 0x00, 0x00, 0x00}));
    h.options = Bytes(41);
    CHECK(formats::to_record(h, r).error().code == pk::Errc::out_of_range);

    h.options.clear();
    REQUIRE(formats::to_record(h, r));
    REQUIRE(r.set_uint("ihl", 6));
    CHECK(formats::from_record<Ipv4Header>(r).error().code == pk::Errc::invalid_argument);
    REQUIRE(r.set_uint("ihl", 5));
    REQUIRE(r.set_uint("version", 5));
    CHECK(formats::from_record<Ipv4Header>(r).error().code == pk::Errc::invalid_argument);

    // The variable options field makes the generic serializer refuse; models use the codec.
    pk::PacketIdGenerator ids{1};
    pk::Packet p = pk::Packet::create(ids, netlab::SimTime{}, fmt(formats::ipv4()));
    REQUIRE(formats::to_record(h, p.rec_mut()));
    CHECK(p.to_bytes().error().code == pk::Errc::not_serializable);
    CHECK(p.size_bits() == 160);
}

TEST_CASE("formats: tcp record carries encoded options and the matching data offset") {
    TcpHeader h;
    h.src_port = Port{40000};
    h.dst_port = Port{80};
    h.seq = 0x11223344;
    h.flags = tcp_flags::syn;
    h.window = 65535;
    h.options.mss = 1460;
    h.options.sack_permitted = true;
    h.options.window_scale = 7;
    h.options.timestamps = TcpTimestamps{1000, 0};
    pk::Record r{fmt(formats::tcp())};
    REQUIRE(formats::to_record(h, r));
    CHECK(r.size_bits() == 320);
    CHECK(*r.get_uint("data_offset") == 10);
    CHECK(*r.get_uint("flags") == tcp_flags::syn);
    CHECK(r.get_bytes("options")->size() == 20);
    CHECK(*r.get_bytes("options") == *encode_tcp_options(h.options));
    CHECK(formats::from_record<TcpHeader>(r) == h);

    h.options = TcpOptions{};
    REQUIRE(formats::to_record(h, r));
    CHECK(r.size_bits() == 160);
    CHECK(*r.get_uint("data_offset") == 5);
    CHECK(formats::from_record<TcpHeader>(r) == h);

    REQUIRE(r.set_uint("data_offset", 6));
    CHECK(formats::from_record<TcpHeader>(r).error().code == pk::Errc::invalid_argument);
    REQUIRE(r.set_uint("data_offset", 5));
    REQUIRE(r.set_bytes("options", bytes_of({0x02, 0x03, 0x00, 0x00})));  // MSS with length 3
    REQUIRE(r.set_uint("data_offset", 6));
    CHECK(formats::from_record<TcpHeader>(r).error().code == pk::Errc::invalid_argument);
    REQUIRE(r.set_bytes("options", bytes_of({0x01, 0x01, 0x01})));  // not a word multiple
    CHECK(formats::from_record<TcpHeader>(r).error().code == pk::Errc::out_of_range);

    for (int i = 0; i < 5; ++i) h.options.sack.push_back({0, 1});  // 42 bytes of options
    CHECK(formats::to_record(h, r).error().code == pk::Errc::out_of_range);
}

TEST_CASE("formats: typed address accessors validate field kinds and widths") {
    pk::Record r{fmt(formats::ipv6())};
    CHECK(formats::set_ipv6(r, "src_addr", a6("fe80::1")));
    CHECK(formats::get_ipv6(r, "src_addr") == a6("fe80::1"));
    CHECK(formats::set_ipv6(r, "flow_label", a6("::1")).error().code == pk::Errc::type_mismatch);
    CHECK(formats::get_ipv6(r, "nope").error().code == pk::Errc::unknown_field);
    CHECK(formats::set_ipv4(r, "version", a4("1.2.3.4")).error().code == pk::Errc::out_of_range);
    CHECK(formats::set_mac(r, "src_addr", MacAddress::broadcast()).error().code == pk::Errc::type_mismatch);

    pk::Record e{fmt(formats::ethernet_ii())};
    CHECK(formats::set_mac(e, "src_mac", MacAddress::broadcast()));
    CHECK(formats::get_mac(e, "src_mac") == MacAddress::broadcast());
    CHECK(formats::set_mac(e, "ethertype", MacAddress::broadcast()).error().code == pk::Errc::out_of_range);
    CHECK(formats::set_ipv4(e, "fcs", a4("1.2.3.4")));  // any 32-bit field works
    CHECK(formats::get_ipv4(e, "fcs") == a4("1.2.3.4"));

    // A shorter byte value in a 128-bit field is accepted by the record but not as an address.
    pk::Record short6{fmt(formats::ipv6())};
    REQUIRE(short6.set_bytes("dst_addr", bytes_of({1, 2, 3, 4})));
    CHECK(formats::get_ipv6(short6, "dst_addr").error().code == pk::Errc::type_mismatch);
}
