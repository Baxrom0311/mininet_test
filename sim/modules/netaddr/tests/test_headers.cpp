// Bit-exact codecs against known-good byte vectors.
// Verification of the vectors: the IPv4 header is the widely published checksum example
// (checksum 0xb861); every other checksum (ICMPv4/v6, UDP over v4/v6, TCP) and the Ethernet
// FCS were recomputed independently in Python (plain ones'-complement sum over the RFC pseudo
// headers; zlib.crc32 for the FCS) and the TCP byte string was assembled with struct.pack.
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <initializer_list>
#include <vector>

#include "netlab/netaddr/checksum.hpp"
#include "netlab/netaddr/headers.hpp"

using namespace netlab::netaddr;

namespace {
Bytes bytes_of(std::initializer_list<unsigned> v) {
    Bytes out;
    for (unsigned x : v) out.push_back(std::byte{static_cast<std::uint8_t>(x)});
    return out;
}
Bytes ascii(const char* s) {
    Bytes out;
    for (; *s; ++s) out.push_back(std::byte{static_cast<std::uint8_t>(*s)});
    return out;
}
ByteView sp(const Bytes& b) { return ByteView{b}; }
Bytes cat(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Ipv4Address a4(const char* s) { return Ipv4Address::parse(s).value(); }
Ipv6Address a6(const char* s) { return Ipv6Address::parse(s).value(); }
MacAddress mac(const char* s) { return MacAddress::parse(s).value(); }

const MacAddress k_dst = mac("00:1a:2b:3c:4d:5e");
const MacAddress k_src = mac("00:11:22:33:44:55");
}  // namespace

// ------------------------------------------------------------------ Ethernet
TEST_CASE("ethernet: untagged and 802.1Q headers") {
    EthernetHeader h{k_dst, k_src, std::nullopt, ethertype::ipv4};
    const Bytes want = bytes_of({0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x08, 0x00});
    CHECK(h.encoded_size() == 14);
    CHECK(h.encode() == want);
    CHECK(EthernetHeader::decode(sp(want)) == h);

    EthernetHeader t = h;
    t.vlan = VlanTag{5, false, VlanId{100}};  // TCI = 101 0 000001100100 = 0xa064
    const Bytes want_tagged = bytes_of({0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x81,
                                        0x00, 0xa0, 0x64, 0x08, 0x00});
    CHECK(t.encoded_size() == 18);
    CHECK(t.encode() == want_tagged);
    auto back = EthernetHeader::decode(sp(want_tagged));
    REQUIRE(back);
    CHECK(*back == t);
    CHECK(back->vlan->pcp == 5);
    CHECK_FALSE(back->vlan->dei);
    CHECK(back->vlan->vid == VlanId{100});
    t.vlan = VlanTag{7, true, VlanId{4095}};  // 111 1 111111111111 = 0xffff
    CHECK((*t.encode())[14] == std::byte{0xff});
    CHECK((*t.encode())[15] == std::byte{0xff});
    CHECK(EthernetHeader::decode(sp(*t.encode())) == t);

    t.vlan->pcp = 8;
    CHECK(t.encode().error().code == Errc::invalid_argument);
    CHECK(EthernetHeader::decode(sp(want).first(13)).error().code == Errc::truncated);
    CHECK(EthernetHeader::decode(sp(want_tagged).first(17)).error().code == Errc::truncated);
    CHECK(EthernetHeader::decode(sp(want_tagged).first(17)).error().pos == 17);
}

TEST_CASE("ethernet: whole frame with padding and FCS") {
    const EthernetHeader h{k_dst, k_src, std::nullopt, ethertype::ipv4};
    auto frame = ethernet_frame(h, sp(ascii("hello")));
    REQUIRE(frame);
    CHECK(frame->size() == 64);  // 14 + 5 + 41 pad + 4
    CHECK(ethernet_fcs_valid(sp(*frame)));
    // zlib.crc32 over the 60 padded bytes is 0xcc18ddf4, transmitted LSB first.
    CHECK(Bytes(frame->end() - 4, frame->end()) == bytes_of({0xf4, 0xdd, 0x18, 0xcc}));
    CHECK((*frame)[14] == std::byte{'h'});
    CHECK((*frame)[19] == std::byte{0});

    auto unpadded = ethernet_frame(h, sp(ascii("hello")), false);
    REQUIRE(unpadded);
    CHECK(unpadded->size() == 23);
    CHECK(ethernet_fcs_valid(sp(*unpadded)));

    EthernetHeader t = h;
    t.vlan = VlanTag{0, false, VlanId{1}};
    auto tagged = ethernet_frame(t, sp(ascii("hello")));
    REQUIRE(tagged);
    CHECK(tagged->size() == 64);  // tagged frames pad the payload to 42 so the total stays 64
    CHECK(ethernet_fcs_valid(sp(*tagged)));

    auto big = ethernet_frame(h, sp(Bytes(1500)));
    REQUIRE(big);
    CHECK(big->size() == 1518);
    CHECK(ethernet_frame(h, sp(Bytes(1501))).error().code == Errc::invalid_argument);
    CHECK(ethernet::min_frame_size == 64);
    CHECK(ethernet::preamble_sfd_bits == 64);
    CHECK(ethernet::interframe_gap_bits == 96);
}

// ------------------------------------------------------------------ ARP
TEST_CASE("arp: Ethernet/IPv4 request and reply") {
    ArpPacket req;
    req.sender_mac = k_dst;
    req.sender_ip = a4("192.0.2.1");
    req.target_ip = a4("192.0.2.2");
    const Bytes want = bytes_of({0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01, 0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e,
                                 0xc0, 0x00, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x00, 0x02, 0x02});
    CHECK(ArpPacket::encoded_size() == 28);
    CHECK(req.encode() == want);
    CHECK(ArpPacket::decode(sp(want)) == req);

    ArpPacket rep = req;
    rep.opcode = arp::op_reply;
    rep.sender_mac = k_src;
    rep.sender_ip = a4("192.0.2.2");
    rep.target_mac = k_dst;
    rep.target_ip = a4("192.0.2.1");
    auto enc = rep.encode();
    REQUIRE(enc);
    CHECK((*enc)[7] == std::byte{2});
    CHECK(ArpPacket::decode(sp(*enc)) == rep);

    CHECK(ArpPacket::decode(sp(want).first(27)).error().code == Errc::truncated);
    Bytes odd = want;
    odd[4] = std::byte{8};  // hardware address length 8
    CHECK(ArpPacket::decode(sp(odd)).error().code == Errc::unsupported);
    CHECK(ArpPacket::decode(sp(odd)).error().pos == 4);
    odd = want;
    odd[5] = std::byte{16};
    CHECK(ArpPacket::decode(sp(odd)).error().code == Errc::unsupported);
}

// ------------------------------------------------------------------ IPv4
TEST_CASE("ipv4 header: published checksum example decodes and re-encodes") {
    const Bytes wire = bytes_of({0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11, 0xb8, 0x61, 0xc0, 0xa8,
                                 0x00, 0x01, 0xc0, 0xa8, 0x00, 0xc7});
    auto h = Ipv4Header::decode(sp(wire));
    REQUIRE(h);
    CHECK(h->ihl() == 5);
    CHECK(h->header_length() == 20);
    CHECK(h->dscp == 0);
    CHECK(h->ecn == 0);
    CHECK(h->total_length == 115);
    CHECK(h->identification == 0);
    CHECK_FALSE(h->reserved_flag);
    CHECK(h->dont_fragment);
    CHECK_FALSE(h->more_fragments);
    CHECK(h->fragment_offset == 0);
    CHECK(h->ttl == 64);
    CHECK(h->protocol == ipproto::udp);
    CHECK(h->header_checksum == 0xb861);
    CHECK(h->src == a4("192.168.0.1"));
    CHECK(h->dst == a4("192.168.0.199"));
    CHECK(h->options.empty());
    CHECK(h->compute_checksum() == 0xb861);
    CHECK(h->encode() == wire);

    Ipv4Header mine = *h;
    mine.header_checksum = 0;  // ask the encoder to compute it
    CHECK(mine.encode() == wire);

    Bytes bad = wire;
    bad[19] = std::byte{0xc8};
    CHECK(Ipv4Header::decode(sp(bad)).error().code == Errc::bad_checksum);
    CHECK(Ipv4Header::decode(sp(bad)).error().pos == 10);
    auto lenient = Ipv4Header::decode(sp(bad), false);
    REQUIRE(lenient);
    CHECK(lenient->dst == a4("192.168.0.200"));
    CHECK(lenient->header_checksum == 0xb861);  // stored as received
    CHECK(lenient->compute_checksum() != 0xb861);
}

TEST_CASE("ipv4 header: options, padding, field limits and malformed input") {
    Ipv4Header h;
    h.ttl = 1;
    h.protocol = ipproto::igmp;
    h.src = a4("10.0.0.1");
    h.dst = a4("224.0.0.22");
    h.options = bytes_of({0x94, 0x04, 0x00, 0x00});  // router alert
    h.total_length = 32;
    CHECK(h.header_length() == 24);
    CHECK(h.ihl() == 6);
    auto enc = h.encode();
    REQUIRE(enc);
    CHECK(enc->size() == 24);
    CHECK((*enc)[0] == std::byte{0x46});
    CHECK(internet_checksum_valid(sp(*enc)));
    auto back = Ipv4Header::decode(sp(*enc));
    REQUIRE(back);
    CHECK(back->options == h.options);
    CHECK(back->ihl() == 6);

    h.options = bytes_of({0x01});  // a lone NOP is padded with End-of-Options to 4 bytes
    CHECK(h.header_length() == 24);
    enc = h.encode();
    REQUIRE(enc);
    CHECK(Bytes(enc->begin() + 20, enc->end()) == bytes_of({0x01, 0x00, 0x00, 0x00}));
    back = Ipv4Header::decode(sp(*enc));
    REQUIRE(back);
    CHECK(back->options == bytes_of({0x01, 0x00, 0x00, 0x00}));  // the wire bytes, padding included
    CHECK(back->encode() == enc);

    h.options = Bytes(40);
    CHECK(h.header_length() == 60);
    h.total_length = 60;
    CHECK(h.encode());
    h.options = Bytes(41);
    CHECK(h.encode().error().code == Errc::invalid_argument);
    h.options.clear();
    h.total_length = 19;  // smaller than the header
    CHECK(h.encode().error().code == Errc::invalid_argument);
    h.total_length = 0;  // 0 = "unset" is allowed (models fill it in later)
    CHECK(h.encode());
    h.dscp = 46;
    h.ecn = 1;
    CHECK(h.tos() == 0xB9);
    CHECK((*h.encode())[1] == std::byte{0xB9});
    h.dscp = 64;
    CHECK(h.encode().error().code == Errc::invalid_argument);
    h.dscp = 0;
    h.fragment_offset = 0x1FFF;
    h.more_fragments = true;
    enc = h.encode();
    REQUIRE(enc);
    CHECK((*enc)[6] == std::byte{0x3F});
    CHECK((*enc)[7] == std::byte{0xFF});
    CHECK(Ipv4Header::decode(sp(*enc))->fragment_offset == 0x1FFF);
    h.fragment_offset = 0x2000;
    CHECK(h.encode().error().code == Errc::invalid_argument);

    const Bytes good = bytes_of({0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11, 0xb8, 0x61, 0xc0, 0xa8,
                                 0x00, 0x01, 0xc0, 0xa8, 0x00, 0xc7});
    Bytes bad = good;
    bad[0] = std::byte{0x65};
    CHECK(Ipv4Header::decode(sp(bad)).error().code == Errc::bad_version);
    bad[0] = std::byte{0x44};
    CHECK(Ipv4Header::decode(sp(bad)).error().code == Errc::bad_length);
    bad[0] = std::byte{0x46};  // claims 24 bytes, only 20 present
    CHECK(Ipv4Header::decode(sp(bad)).error().code == Errc::truncated);
    CHECK(Ipv4Header::decode(sp(good).first(19)).error().code == Errc::truncated);
    bad = good;
    bad[2] = std::byte{0x00};
    bad[3] = std::byte{0x10};  // total length 16 < header
    CHECK(Ipv4Header::decode(sp(bad), false).error().code == Errc::bad_length);
    CHECK(Ipv4Header::decode({}).error().code == Errc::truncated);
}

// ------------------------------------------------------------------ IPv6
TEST_CASE("ipv6 header: fixed 40-byte layout") {
    Ipv6Header h;
    h.payload_length = 14;
    h.next_header = ipproto::udp;
    h.hop_limit = 64;
    h.src = a6("2001:db8::1");
    h.dst = a6("2001:db8::2");
    Bytes want = bytes_of({0x60, 0x00, 0x00, 0x00, 0x00, 0x0e, 0x11, 0x40});
    want = cat(want, bytes_of({0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01}));
    want = cat(want, bytes_of({0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x02}));
    CHECK(Ipv6Header::encoded_size() == 40);
    CHECK(h.encode() == want);
    CHECK(Ipv6Header::decode(sp(want)) == h);

    auto first_word = [](const Ipv6Header& x) {
        const Bytes e = x.encode().value();
        return Bytes(e.begin(), e.begin() + 4);
    };
    h.traffic_class = 0xff;
    CHECK(first_word(h) == bytes_of({0x6f, 0xf0, 0x00, 0x00}));
    h.traffic_class = 0;
    h.flow_label = 0x12345;
    CHECK(first_word(h) == bytes_of({0x60, 0x01, 0x23, 0x45}));
    CHECK(Ipv6Header::decode(sp(*h.encode())) == h);
    h.traffic_class = 0xb8;  // EF in the top six bits
    h.flow_label = 0xFFFFF;
    CHECK(first_word(h) == bytes_of({0x6b, 0x8f, 0xff, 0xff}));
    CHECK(Ipv6Header::decode(sp(*h.encode())) == h);
    h.flow_label = 0x100000;
    CHECK(h.encode().error().code == Errc::invalid_argument);

    Bytes bad = want;
    bad[0] = std::byte{0x40};
    CHECK(Ipv6Header::decode(sp(bad)).error().code == Errc::bad_version);
    CHECK(Ipv6Header::decode(sp(want).first(39)).error().code == Errc::truncated);
}

// ------------------------------------------------------------------ ICMP
TEST_CASE("icmpv4: echo request with independently computed checksum") {
    const IcmpHeader echo = IcmpHeader::echo(static_cast<std::uint8_t>(Icmpv4Type::echo_request), 0x1234, 1);
    CHECK(echo.identifier() == 0x1234);
    CHECK(echo.sequence() == 1);
    auto msg = encode_icmpv4(echo, sp(ascii("abcdefgh")));
    REQUIRE(msg);
    const Bytes want = cat(bytes_of({0x08, 0x00, 0x54, 0x35, 0x12, 0x34, 0x00, 0x01}), ascii("abcdefgh"));
    CHECK(*msg == want);
    CHECK(icmpv4_checksum_valid(sp(*msg)));
    auto hdr = IcmpHeader::decode(sp(*msg));
    REQUIRE(hdr);
    CHECK(hdr->type == 8);
    CHECK(hdr->code == 0);
    CHECK(hdr->checksum == 0x5435);
    CHECK(hdr->identifier() == 0x1234);
    CHECK(hdr->sequence() == 1);

    Bytes bad = *msg;
    bad[9] = std::byte{'X'};
    CHECK_FALSE(icmpv4_checksum_valid(sp(bad)));
    CHECK_FALSE(icmpv4_checksum_valid(sp(*msg).first(7)));
    CHECK(IcmpHeader::decode(sp(*msg).first(7)).error().code == Errc::truncated);

    // A caller-supplied checksum is written verbatim.
    IcmpHeader fixed = echo;
    fixed.checksum = 0xBEEF;
    auto raw = encode_icmpv4(fixed, {});
    REQUIRE(raw);
    CHECK((*raw)[2] == std::byte{0xBE});
    CHECK((*raw)[3] == std::byte{0xEF});
    // Odd-length body.
    auto odd = encode_icmpv4(echo, sp(ascii("abc")));
    REQUIRE(odd);
    CHECK(icmpv4_checksum_valid(sp(*odd)));
    // Destination unreachable, port: type 3 code 3, rest = unused/MTU.
    IcmpHeader unreach{static_cast<std::uint8_t>(Icmpv4Type::dest_unreachable),
                       static_cast<std::uint8_t>(Icmpv4Unreachable::port), 0, 0};
    auto u = encode_icmpv4(unreach, sp(bytes_of({0x45, 0x00, 0x00, 0x14})));
    REQUIRE(u);
    CHECK(icmpv4_checksum_valid(sp(*u)));
}

TEST_CASE("icmpv6: checksum covers the IPv6 pseudo header") {
    const Ipv6Address src = a6("2001:db8::1"), dst = a6("2001:db8::2");
    const IcmpHeader echo = IcmpHeader::echo(static_cast<std::uint8_t>(Icmpv6Type::echo_request), 0x1234, 1);
    auto msg = encode_icmpv6(echo, sp(ascii("abcdefgh")), src, dst);
    REQUIRE(msg);
    CHECK(Bytes(msg->begin(), msg->begin() + 4) == bytes_of({0x80, 0x00, 0x80, 0x75}));
    CHECK(icmpv6_checksum_valid(sp(*msg), src, dst));
    CHECK(icmpv6_checksum_valid(sp(*msg), dst, src));  // the ones' complement sum is commutative
    CHECK_FALSE(icmpv6_checksum_valid(sp(*msg), src, a6("2001:db8::3")));
    CHECK_FALSE(icmpv6_checksum_valid(sp(*msg), a6("2001:db8::7"), dst));
    // Same words in another order sum identically: a known limitation of the Internet checksum.
    CHECK(icmpv6_checksum_valid(sp(*msg), a6("2001:db8::1:0"), dst));
    CHECK_FALSE(icmpv4_checksum_valid(sp(*msg)));  // not a plain checksum
    CHECK_FALSE(icmpv6_checksum_valid(sp(*msg).first(7), src, dst));
    const IcmpHeader ns{static_cast<std::uint8_t>(Icmpv6Type::neighbor_solicitation), 0, 0, 0};
    auto n = encode_icmpv6(ns, sp(to_byte_vector(to_bytes(dst))), src, Ipv6Address::solicited_node(dst));
    REQUIRE(n);
    CHECK(icmpv6_checksum_valid(sp(*n), src, Ipv6Address::solicited_node(dst)));
}

// ------------------------------------------------------------------ UDP
TEST_CASE("udp: header, IPv4/IPv6 pseudo-header checksums and the zero rule") {
    UdpHeader h{Port{12345}, Port{53}, 14, 0};
    const Bytes payload = ascii("netlab");
    CHECK(udp_checksum(h, sp(payload), a4("192.0.2.1"), a4("192.0.2.2")) == 0x072c);
    h.checksum = udp_checksum(h, sp(payload), a4("192.0.2.1"), a4("192.0.2.2"));
    CHECK(h.encode() == bytes_of({0x30, 0x39, 0x00, 0x35, 0x00, 0x0e, 0x07, 0x2c}));
    // Receiver side: header+payload with the pseudo header sums to zero.
    CHECK(transport_checksum(a4("192.0.2.1"), a4("192.0.2.2"), ipproto::udp, sp(*h.encode()), sp(payload)) == 0);
    auto back = UdpHeader::decode(sp(*h.encode()));
    REQUIRE(back);
    CHECK(*back == h);
    CHECK(back->src_port == Port{12345});
    CHECK(back->dst_port == ports::dns);

    h.checksum = 0;
    CHECK(udp_checksum(h, sp(payload), a6("2001:db8::1"), a6("2001:db8::2")) == 0x2fbb);

    // Payload word 0x4b68 makes the computed sum zero; RFC 768 says send 0xFFFF instead.
    UdpHeader z{Port{12345}, Port{53}, 10, 0};
    const Bytes zp = bytes_of({0x4b, 0x68});
    CHECK(transport_checksum(a4("192.0.2.1"), a4("192.0.2.2"), ipproto::udp, sp(*z.encode()), sp(zp)) == 0);
    CHECK(udp_checksum(z, sp(zp), a4("192.0.2.1"), a4("192.0.2.2")) == 0xFFFF);

    CHECK(UdpHeader::decode(sp(bytes_of({0, 1, 0, 2, 0, 7, 0, 0}))).error().code == Errc::bad_length);
    CHECK(UdpHeader::decode(sp(bytes_of({0, 1, 0, 2, 0, 7, 0, 0}))).error().pos == 4);
    CHECK(UdpHeader::decode(sp(bytes_of({0, 1, 0, 2, 0, 8, 0}))).error().code == Errc::truncated);
}

// ------------------------------------------------------------------ TCP
namespace {
TcpHeader sample_syn() {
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
    return h;
}
const Bytes k_syn_wire = bytes_of({0x9c, 0x40, 0x00, 0x50, 0x11, 0x22, 0x33, 0x44, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x02,
                                   0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x02, 0x04, 0x05, 0xb4, 0x04, 0x02, 0x03, 0x03,
                                   0x07, 0x08, 0x0a, 0x00, 0x00, 0x03, 0xe8, 0x00, 0x00, 0x00, 0x00, 0x00});
}  // namespace

TEST_CASE("tcp: SYN with options matches the assembled vector and checksum") {
    const TcpHeader h = sample_syn();
    CHECK(h.options.raw_size() == 19);
    CHECK(h.options.encoded_size() == 20);
    CHECK(h.encoded_size() == 40);
    CHECK(h.data_offset() == 10);
    CHECK(h.encode() == k_syn_wire);
    auto back = TcpHeader::decode(sp(k_syn_wire));
    REQUIRE(back);
    CHECK(*back == h);
    CHECK(back->has(tcp_flags::syn));
    CHECK_FALSE(back->has(tcp_flags::ack));
    CHECK_FALSE(back->has(tcp_flags::syn | tcp_flags::ack));
    CHECK(*back->options.mss == 1460);
    CHECK(*back->options.window_scale == 7);
    CHECK(back->options.sack_permitted);
    CHECK(back->options.timestamps->value == 1000);

    CHECK(tcp_checksum(h, {}, a4("192.0.2.1"), a4("192.0.2.2")) == 0xf30a);
    const Bytes get = ascii("GET / HTTP/1.0\r\n\r\n");
    CHECK(tcp_checksum(h, sp(get), a4("192.0.2.1"), a4("192.0.2.2")) == 0x1459);
    TcpHeader filled = h;
    filled.checksum = 0x1459;
    CHECK(transport_checksum(a4("192.0.2.1"), a4("192.0.2.2"), ipproto::tcp, sp(*filled.encode()), sp(get)) == 0);
    // IPv6 pseudo header is a different sum.
    CHECK(tcp_checksum(h, {}, a6("2001:db8::1"), a6("2001:db8::2")) != 0xf30a);
    TcpHeader f6 = h;
    f6.checksum = tcp_checksum(h, {}, a6("2001:db8::1"), a6("2001:db8::2"));
    CHECK(transport_checksum(a6("2001:db8::1"), a6("2001:db8::2"), ipproto::tcp, sp(*f6.encode()), {}) == 0);
}

TEST_CASE("tcp: option decoding accepts any order and NOP padding") {
    // Linux-style layout: MSS, SACK-permitted, timestamps, NOP, window scale.
    Bytes wire(k_syn_wire.begin(), k_syn_wire.begin() + 20);
    wire = cat(wire, bytes_of({0x02, 0x04, 0x05, 0xb4, 0x04, 0x02, 0x08, 0x0a, 0x00, 0x00, 0x03, 0xe8, 0x00, 0x00,
                               0x00, 0x00, 0x01, 0x03, 0x03, 0x07}));
    auto h = TcpHeader::decode(sp(wire));
    REQUIRE(h);
    CHECK(h->options == sample_syn().options);
    CHECK(*h == sample_syn());
    CHECK(h->encode() == k_syn_wire);  // re-encoding is canonical

    // End-of-options stops parsing; later bytes are ignored.
    Bytes eol(k_syn_wire.begin(), k_syn_wire.begin() + 20);
    eol[12] = std::byte{0x60};  // data offset 6
    eol = cat(eol, bytes_of({0x00, 0x02, 0x04, 0x01}));
    auto e = TcpHeader::decode(sp(eol));
    REQUIRE(e);
    CHECK(e->options.empty());
    CHECK(e->encoded_size() == 20);
}

TEST_CASE("tcp: SACK blocks, timestamps, unknown options, limits") {
    TcpHeader h;
    h.flags = tcp_flags::ack;
    h.options.timestamps = TcpTimestamps{0xAABBCCDD, 0x11223344};
    h.options.sack = {{100, 200}, {300, 400}};
    CHECK(h.options.raw_size() == 28);
    CHECK(h.encoded_size() == 48);
    auto enc = h.encode();
    REQUIRE(enc);
    CHECK((*enc)[12] == std::byte{0xC0});  // data offset 12
    CHECK(TcpHeader::decode(sp(*enc)) == h);
    h.options.sack.push_back({500, 600});
    CHECK(h.options.raw_size() == 36);
    CHECK(TcpHeader::decode(sp(*h.encode())) == h);
    h.options.sack.push_back({700, 800});  // 44 bytes: too many with timestamps
    CHECK(h.encode().error().code == Errc::invalid_argument);
    CHECK(h.encode().error().pos == 20);
    h.options.timestamps.reset();  // 34 bytes: four blocks alone fit
    CHECK(h.options.raw_size() == 34);
    CHECK(TcpHeader::decode(sp(*h.encode())) == h);

    TcpOptions o;
    o.other.push_back(TcpRawOption{254, bytes_of({0xAA, 0xBB})});
    o.mss = 536;
    auto area = encode_tcp_options(o);
    REQUIRE(area);
    CHECK(*area == bytes_of({0x02, 0x04, 0x02, 0x18, 0xfe, 0x04, 0xaa, 0xbb}));
    CHECK(decode_tcp_options(sp(*area)) == o);
    o.other.push_back(TcpRawOption{tcp_option::nop, {}});
    CHECK(encode_tcp_options(o).error().code == Errc::invalid_argument);
    CHECK(encode_tcp_options(TcpOptions{}) == Bytes{});

    // NS flag is bit 8, encoded in the low bit of the data-offset byte.
    TcpHeader ns;
    ns.flags = tcp_flags::ns | tcp_flags::cwr | tcp_flags::ece | tcp_flags::syn;
    auto ne = ns.encode();
    REQUIRE(ne);
    CHECK((*ne)[12] == std::byte{0x51});
    CHECK((*ne)[13] == std::byte{0xC2});
    CHECK(TcpHeader::decode(sp(*ne)) == ns);
    ns.flags = 0x200;
    CHECK(ns.encode().error().code == Errc::invalid_argument);
    ns.flags = 0;
    ns.reserved = 7;
    CHECK((*ns.encode())[12] == std::byte{0x5E});
    ns.reserved = 8;
    CHECK(ns.encode().error().code == Errc::invalid_argument);
}

TEST_CASE("tcp: malformed headers and options are rejected with positions") {
    Bytes base(k_syn_wire.begin(), k_syn_wire.begin() + 20);
    base[12] = std::byte{0x60};  // data offset 6: one 4-byte option word follows
    auto with = [&](std::initializer_list<unsigned> opt) { return cat(base, bytes_of(opt)); };
    CHECK(TcpHeader::decode(sp(with({0x02, 0x03, 0x05, 0xb4}))).error().code == Errc::bad_length);  // MSS len 3
    CHECK(TcpHeader::decode(sp(with({0x02, 0x03, 0x05, 0xb4}))).error().pos == 21);
    CHECK(TcpHeader::decode(sp(with({0xfe, 0x00, 0x00, 0x00}))).error().code == Errc::bad_length);  // len 0
    CHECK(TcpHeader::decode(sp(with({0xfe, 0x01, 0x00, 0x00}))).error().code == Errc::bad_length);  // len 1
    CHECK(TcpHeader::decode(sp(with({0x08, 0x0a, 0x00, 0x00}))).error().code == Errc::bad_length);  // runs past area
    CHECK(TcpHeader::decode(sp(with({0x01, 0x01, 0x01, 0x02}))).error().code == Errc::bad_length);  // kind w/o len
    CHECK(TcpHeader::decode(sp(with({0x01, 0x01, 0x01, 0x02}))).error().pos == 23);
    CHECK(TcpHeader::decode(sp(with({0x03, 0x04, 0x07, 0x00}))).error().code == Errc::bad_length);  // WS len 4
    CHECK(TcpHeader::decode(sp(with({0x05, 0x04, 0x00, 0x00}))).error().code == Errc::bad_length);  // SACK len 4
    CHECK(TcpHeader::decode(sp(with({0x04, 0x03, 0x00, 0x00}))).error().code == Errc::bad_length);  // SACKperm len 3
    CHECK(TcpHeader::decode(sp(with({0x01, 0x01, 0x04, 0x02}))));  // NOP NOP SACK-permitted is fine
    CHECK(TcpHeader::decode(sp(base)).error().code == Errc::truncated);  // offset says 24, only 20 present
    base[12] = std::byte{0x40};
    CHECK(TcpHeader::decode(sp(base)).error().code == Errc::bad_length);
    CHECK(TcpHeader::decode(sp(base)).error().pos == 12);
    CHECK(TcpHeader::decode(sp(base).first(19)).error().code == Errc::truncated);
    CHECK(decode_tcp_options(sp(bytes_of({0x02}))).error().code == Errc::bad_length);
    CHECK(decode_tcp_options(sp(bytes_of({0x02, 0x05, 0x00, 0x00}))).error().code == Errc::bad_length);
}
