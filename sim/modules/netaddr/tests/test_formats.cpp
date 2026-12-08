// OPNET-style abstract formats: sizes equal the wire sizes and the record bridges round-trip.
#include <catch2/catch_test_macros.hpp>

#include "netlab/netaddr/formats.hpp"
#include "netlab/packet/packet.hpp"

using namespace netlab::netaddr;
using namespace netlab::netaddr::formats;
using netlab::SimTime;
namespace pk = netlab::packet;

namespace {
struct Env {
    pk::FormatRegistry reg;
    pk::PacketIdGenerator ids{1};
    Env() { REQUIRE(register_all(reg)); }
    pk::Packet make(const char* name) {
        auto f = reg.find(name);
        REQUIRE(f);
        return pk::Packet::create(ids, SimTime{}, f);
    }
};
Bytes B(std::initializer_list<unsigned> v) {
    Bytes b;
    for (auto x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}
}  // namespace

TEST_CASE("formats: registration and declared bit sizes") {
    Env e;
    CHECK(e.reg.all().size() == 8);
    auto fixed = [&](const char* n) { return e.reg.find(n)->fixed_bits(); };
    CHECK(fixed(names::ethernet) == 208u);         // 64 preamble + 112 header + 32 FCS
    CHECK(fixed(names::ethernet_tagged) == 240u);  // + 32-bit tag
    CHECK(fixed(names::arp) == 224u);              // 28 bytes
    CHECK(fixed(names::ipv6) == 320u);             // 40 bytes
    CHECK(fixed(names::icmp) == 64u);
    CHECK(fixed(names::udp) == 64u);
    CHECK(!fixed(names::ipv4));  // variable options
    CHECK(!fixed(names::tcp));
    CHECK(e.reg.find(names::ethernet)->serializable());
    CHECK(!e.reg.find(names::tcp)->serializable());
    // Registering twice is an error from the packet module, surfaced unchanged.
    CHECK(register_all(e.reg).error().code == pk::Errc::duplicate_format);
    // A packet created from the format has the wire size without any serialisation.
    CHECK(e.make(names::ipv4).size_bits() == 160);
    CHECK(e.make(names::tcp).size_bits() == 160);
    CHECK(e.make(names::ethernet).size_bits() == 208);
}

TEST_CASE("formats: ethernet bridge, tagged and untagged") {
    Env e;
    EthernetHeader h{MacAddress{1, 2, 3, 4, 5, 6}, MacAddress{7, 8, 9, 10, 11, 12}, std::nullopt, ethertype::ipv6};
    auto p = e.make(names::ethernet);
    REQUIRE(store(h, p.rec_mut()));
    CHECK(*p.get_uint("dst_addr") == 0x010203040506ULL);
    CHECK(*p.get_uint("type") == 0x86DD);
    CHECK(load<EthernetHeader>(p.rec()) == h);
    // Tagged header into an untagged format fails (no vid field); into the tagged format works.
    h.tag = VlanTag{3, true, VlanId{200}};
    CHECK(store(h, p.rec_mut()).error().code == pk::Errc::unknown_field);
    auto t = e.make(names::ethernet_tagged);
    REQUIRE(store(h, t.rec_mut()));
    CHECK(*t.get_uint("tpid") == 0x8100);
    CHECK(*t.get_uint("vid") == 200);
    CHECK(*t.get_uint("pcp") == 3);
    CHECK(*t.get_uint("dei") == 1);
    CHECK(load<EthernetHeader>(t.rec()) == h);
    // Abstract size vs wire size: 208 bits = 14 header + 8 preamble + 4 FCS bytes.
    CHECK(p.size_bits() == (EthernetHeader::untagged_size + ethernet_limits::preamble_sfd + 4) * 8);
    CHECK(t.size_bits() == (EthernetHeader::tagged_size + ethernet_limits::preamble_sfd + 4) * 8);
}

TEST_CASE("formats: arp / ipv6 / icmp / udp bridges") {
    Env e;
    auto arp = ArpPacket::reply(MacAddress{1, 2, 3, 4, 5, 6}, Ipv4Address{10, 0, 0, 1}, MacAddress{7, 8, 9, 10, 11, 12},
                                Ipv4Address{10, 0, 0, 2});
    auto pa = e.make(names::arp);
    REQUIRE(store(arp, pa.rec_mut()));
    CHECK(*pa.get_uint("opcode") == 2);
    CHECK(load<ArpPacket>(pa.rec()) == arp);
    CHECK(pa.size_bits() == ArpPacket::size * 8);

    Ipv6Header v6;
    v6.flow_label = 0xfffff;
    v6.payload_length = 1000;
    v6.next_header = ipproto::tcp;
    v6.hop_limit = 3;
    v6.src = *Ipv6Address::parse("2001:db8::1");
    v6.dst = *Ipv6Address::parse("ff02::1");
    auto p6 = e.make(names::ipv6);
    REQUIRE(store(v6, p6.rec_mut()));
    CHECK(*p6.get_uint("version") == 6);
    CHECK(load<Ipv6Header>(p6.rec()) == v6);
    CHECK(p6.size_bits() == Ipv6Header::size * 8);
    // The packet module accepts a shorter value in a fixed-width bytes field; the bridge rejects it
    // on load (an IPv6 address must be exactly 16 bytes), and a longer value is refused up front.
    REQUIRE(p6.set_bytes("src_addr", B({1, 2, 3})));
    CHECK(load<Ipv6Header>(p6.rec()).error().code == pk::Errc::type_mismatch);
    CHECK(p6.set_bytes("src_addr", Bytes(17)).error().code == pk::Errc::out_of_range);

    IcmpHeader ic;
    ic.type = icmpv6::neighbor_solicitation;
    ic.rest = 0;
    auto pi = e.make(names::icmp);
    REQUIRE(store(ic, pi.rec_mut()));
    CHECK(load<IcmpHeader>(pi.rec()) == ic);

    UdpHeader u;
    u.src_port = Port{520};
    u.dst_port = Port{520};
    u.length = 32;
    u.checksum = 0xabcd;
    auto pu = e.make(names::udp);
    REQUIRE(store(u, pu.rec_mut()));
    CHECK(load<UdpHeader>(pu.rec()) == u);
    CHECK(pu.size_bits() == 64);
}

TEST_CASE("formats: ipv4 and tcp bridges with options; abstract size tracks the wire") {
    Env e;
    Ipv4Header h;
    h.total_length = 60;
    h.ttl = 7;
    h.protocol = ipproto::tcp;
    h.dont_fragment = true;
    h.src = Ipv4Address{1, 1, 1, 1};
    h.dst = Ipv4Address{2, 2, 2, 2};
    h.options = B({0x94, 0x04, 0x00, 0x00});
    auto p = e.make(names::ipv4);
    REQUIRE(store(h, p.rec_mut()));
    CHECK(*p.get_uint("ihl") == 6);
    CHECK(*p.get_uint("flags") == 2);
    CHECK(load<Ipv4Header>(p.rec()) == h);
    CHECK(p.size_bits() == encode(h)->size() * 8);  // 192

    TcpHeader t;
    t.src_port = Port{1};
    t.dst_port = Port{2};
    t.seq = 10;
    t.ack = 20;
    t.flags.syn = t.flags.ack = true;
    t.window = 65535;
    t.options = {TcpOptionMss{1460}, TcpOptionSackPermitted{}, TcpOptionTimestamps{5, 6}, TcpOptionNop{}, TcpOptionWindowScale{9}};
    auto pt = e.make(names::tcp);
    REQUIRE(store(t, pt.rec_mut()));
    CHECK(*pt.get_uint("data_offset") == 10);
    CHECK(*pt.get_uint("flags") == 0x12);
    CHECK(pt.get_bytes("options")->size() == 20);
    CHECK(load<TcpHeader>(pt.rec()) == t);
    CHECK(pt.size_bits() == encode(t)->size() * 8);  // 320
    // Invalid options are rejected by the bridge the same way the codec rejects them.
    t.options = {TcpOptionSack{}};
    CHECK(store(t, pt.rec_mut()).error().code == pk::Errc::not_serializable);
    // Garbage in the options field is rejected on load.
    REQUIRE(pt.set_bytes("options", B({2, 9})));
    CHECK(load<TcpHeader>(pt.rec()).error().code == pk::Errc::invalid_format);
    // Wrong format -> unknown_field, not a crash.
    t.options.clear();
    CHECK(load<TcpHeader>(p.rec()).error().code == pk::Errc::unknown_field);
    CHECK(store(t, p.rec_mut()).error().code == pk::Errc::unknown_field);
}

TEST_CASE("formats: a stack of abstract headers sizes like the real datagram") {
    Env e;
    auto eth = e.make(names::ethernet);
    auto ip = e.make(names::ipv4);
    auto tcp = e.make(names::tcp);
    auto payload = pk::Packet::abstract(e.ids, SimTime{}, 1000 * 8);
    tcp.encapsulate(std::move(payload));
    ip.encapsulate(std::move(tcp));
    eth.encapsulate(std::move(ip));
    // 26 (preamble+eth+fcs) + 20 + 20 + 1000 bytes
    CHECK(eth.size_bits() == (26 + 20 + 20 + 1000) * 8);
    CHECK(eth.depth() == 3);
}
