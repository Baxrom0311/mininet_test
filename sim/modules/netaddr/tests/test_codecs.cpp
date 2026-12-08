// Codec round trips and known-answer byte vectors. Vectors marked [py] were produced by an
// independent Python computation (struct + RFC 1071 checksum + socket.inet_pton); the IPv4 header is
// the widely published textbook example; others are hand-assembled from the RFC layouts.
#include <catch2/catch_test_macros.hpp>
#include <string_view>

#include "netlab/netaddr/arp.hpp"
#include "netlab/netaddr/checksum.hpp"
#include "netlab/netaddr/ethernet.hpp"
#include "netlab/netaddr/icmp.hpp"
#include "netlab/netaddr/ip.hpp"
#include "netlab/netaddr/tcp.hpp"
#include "netlab/netaddr/udp.hpp"

using namespace netlab::netaddr;

namespace {
Bytes B(std::initializer_list<unsigned> v) {
    Bytes b;
    for (auto x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}
Bytes ascii(std::string_view s) {
    Bytes b;
    for (char c : s) b.push_back(static_cast<std::byte>(c));
    return b;
}
Bytes cat(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
MacAddress mac(const char* s) { return *MacAddress::parse(s); }
Ipv4Address ip4(const char* s) { return *Ipv4Address::parse(s); }
Ipv6Address ip6(const char* s) { return *Ipv6Address::parse(s); }

template <class H>
void round_trip(const H& h, std::size_t expect_size) {
    auto bytes = encode(h);
    REQUIRE(bytes);
    CHECK(bytes->size() == expect_size);
    auto d = decode<H>(*bytes);
    REQUIRE(d);
    CHECK(d->header == h);
    CHECK(d->end_byte() == expect_size);
    // Decoding at a bit offset inside a larger buffer works too.
    Bytes padded = cat(B({0xaa, 0xbb}), *bytes);
    auto d2 = decode<H>(padded, 16);
    REQUIRE(d2);
    CHECK(d2->header == h);
    CHECK(d2->end_bit == 16 + expect_size * 8);
    // Truncation is reported, never read past the end.
    auto t = decode<H>(std::span(*bytes).first(bytes->size() - 1));
    REQUIRE(!t);
    CHECK((t.error().code == CodecErrc::truncated || t.error().code == CodecErrc::invalid_format));
}
}  // namespace

TEST_CASE("ethernet: known bytes, tagged and untagged") {
    EthernetHeader h{mac("00:11:22:33:44:55"), mac("66:77:88:99:aa:bb"), std::nullopt, ethertype::ipv4};
    CHECK(*encode(h) == B({0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0x08, 0x00}));
    round_trip(h, 14);
    // 802.1Q: TPID 8100, PCP 5, DEI 0, VID 100 -> TCI = 101 0 000001100100 = 0xa064
    h.tag = VlanTag{5, false, VlanId{100}};
    CHECK(*encode(h) == B({0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0x81, 0x00, 0xa0, 0x64, 0x08, 0x00}));
    round_trip(h, 18);
    h.tag = VlanTag{7, true, VlanId{4095}};
    CHECK(h.tag->tci() == 0xffff);
    round_trip(h, 18);
    CHECK(VlanTag::from_tci(0xa064) == VlanTag{5, false, VlanId{100}});
    // A frame whose type field is 0x8100 but ends there is truncated.
    CHECK(decode<EthernetHeader>(B({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x81, 0x00})).error().code == CodecErrc::truncated);
}

TEST_CASE("ethernet: FCS append and verify") {
    EthernetHeader h{mac("ff:ff:ff:ff:ff:ff"), mac("00:00:5e:00:53:01"), std::nullopt, ethertype::arp};
    Bytes frame = cat(*encode(h), ascii("payload"));
    Bytes with = append_fcs(frame);
    CHECK(with.size() == frame.size() + 4);
    CHECK(verify_fcs(with));
    with[5] ^= std::byte{0x01};
    CHECK(!verify_fcs(with));
    CHECK(!verify_fcs(B({1, 2, 3})));
    // Known FCS: CRC32("123456789") = cbf43926 sent as 26 39 f4 cb.
    CHECK(append_fcs(ascii("123456789")) == cat(ascii("123456789"), B({0x26, 0x39, 0xf4, 0xcb})));
}

TEST_CASE("arp: RFC 826 request/reply bytes") {
    auto req = ArpPacket::request(mac("00:00:5e:00:53:01"), ip4("192.0.2.1"), ip4("192.0.2.2"));
    CHECK(*encode(req) == B({0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01,              // eth, ipv4, 6, 4, request
                             0x00, 0x00, 0x5e, 0x00, 0x53, 0x01, 0xc0, 0x00, 0x02, 0x01,  // sender
                             0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0x00, 0x02, 0x02}));  // target
    round_trip(req, 28);
    CHECK(req.is_request());
    CHECK(!req.is_gratuitous());
    auto rep = ArpPacket::reply(mac("00:00:5e:00:53:02"), ip4("192.0.2.2"), mac("00:00:5e:00:53:01"), ip4("192.0.2.1"));
    round_trip(rep, 28);
    CHECK(rep.is_reply());
    CHECK((*encode(rep))[7] == std::byte{2});
    CHECK(ArpPacket::request(mac("00:00:5e:00:53:01"), ip4("192.0.2.1"), ip4("192.0.2.1")).is_gratuitous());
    // Unsupported lengths are rejected on both sides.
    ArpPacket odd = req;
    odd.hardware_length = 8;
    CHECK(encode(odd).error().code == CodecErrc::not_serializable);
    Bytes b = *encode(req);
    b[4] = std::byte{8};
    CHECK(decode<ArpPacket>(b).error().code == CodecErrc::not_serializable);
}

TEST_CASE("ipv4: textbook header with checksum b861") {
    Bytes wire = B({0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11, 0xb8, 0x61, 0xc0, 0xa8, 0x00, 0x01, 0xc0, 0xa8,
                    0x00, 0xc7});
    auto d = decode<Ipv4Header>(wire);
    REQUIRE(d);
    const auto& h = d->header;
    CHECK(h.ihl == 5);
    CHECK(h.dscp == 0);
    CHECK(h.ecn == 0);
    CHECK(h.total_length == 0x73);
    CHECK(h.identification == 0);
    CHECK(h.dont_fragment);
    CHECK(!h.more_fragments);
    CHECK(!h.reserved_flag);
    CHECK(h.fragment_offset == 0);
    CHECK(h.ttl == 64);
    CHECK(h.protocol == ipproto::udp);
    CHECK(h.header_checksum == 0xb861);
    CHECK(h.checksum_ok);
    CHECK(h.src == ip4("192.168.0.1"));
    CHECK(h.dst == ip4("192.168.0.199"));
    CHECK(h.options.empty());
    CHECK(h.payload_length() == 0x73 - 20);
    CHECK(d->end_byte() == 20);
    // Re-encoding the decoded fields reproduces the exact bytes (checksum recomputed).
    CHECK(*encode(h) == wire);
    CHECK(ipv4_header_checksum(wire) == 0xb861);
    // A corrupted checksum decodes but is flagged.
    wire[10] = std::byte{0x00};
    auto bad = decode<Ipv4Header>(wire);
    REQUIRE(bad);
    CHECK(!bad->header.checksum_ok);
}

TEST_CASE("ipv4: options, padding and validation") {
    Ipv4Header h;
    h.total_length = 100;
    h.identification = 0x1234;
    h.ttl = 1;
    h.protocol = ipproto::ospf;
    h.src = ip4("10.0.0.1");
    h.dst = ip4("224.0.0.5");
    h.dscp = 48;
    h.ecn = 1;
    h.more_fragments = true;
    h.fragment_offset = 0x1234;
    h.options = B({0x94, 0x04, 0x00, 0x00});  // Router Alert, 4 bytes
    round_trip(h, 24);
    auto bytes = *encode(h);
    CHECK((static_cast<unsigned>(bytes[0]) & 0x0f) == 6);  // ihl 6
    CHECK(static_cast<unsigned>(bytes[1]) == ((48u << 2) | 1u));
    CHECK(internet_checksum(bytes) == 0);  // self-verifying
    // Non-multiple-of-4 options are padded with zero (EOL); decode returns the padded option bytes.
    h.options = B({0x01, 0x01, 0x01});  // three NOPs
    bytes = *encode(h);
    CHECK(bytes.size() == 24);
    auto d = decode<Ipv4Header>(bytes);
    REQUIRE(d);
    CHECK(d->header.options == B({0x01, 0x01, 0x01, 0x00}));
    CHECK(d->header.checksum_ok);
    // 40 bytes is the maximum.
    h.options.assign(40, std::byte{1});
    CHECK(encode(h)->size() == 60);
    h.options.assign(41, std::byte{1});
    CHECK(encode(h).error().code == CodecErrc::not_serializable);
    // Validation.
    Bytes w = B({0x65, 0x00, 0x00, 0x14, 0, 0, 0, 0, 64, 6, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8});
    CHECK(decode<Ipv4Header>(w).error().code == CodecErrc::invalid_format);  // version 6
    w[0] = std::byte{0x44};
    CHECK(decode<Ipv4Header>(w).error().code == CodecErrc::invalid_format);  // ihl 4
    w[0] = std::byte{0x46};
    CHECK(decode<Ipv4Header>(w).error().code == CodecErrc::invalid_format);  // total length 20 < 24
    w[3] = std::byte{0x18};
    CHECK(decode<Ipv4Header>(w).error().code == CodecErrc::truncated);  // ihl 6 but only 20 bytes present
}

TEST_CASE("ipv6: base header bytes") {
    Ipv6Header h;
    h.traffic_class = 0xe0;
    h.flow_label = 0xabcde;
    h.payload_length = 8;
    h.next_header = ipproto::icmpv6;
    h.hop_limit = 255;
    h.src = ip6("fe80::1");
    h.dst = ip6("ff02::1");
    Bytes want = B({0x6e, 0x0a, 0xbc, 0xde, 0x00, 0x08, 0x3a, 0xff});
    want = cat(want, B({0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}));
    want = cat(want, B({0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}));
    CHECK(*encode(h) == want);
    round_trip(h, 40);
    CHECK(h.dscp() == 56);
    CHECK(h.ecn() == 0);
    want[0] = std::byte{0x4e};
    CHECK(decode<Ipv6Header>(want).error().code == CodecErrc::invalid_format);
}

TEST_CASE("icmpv4: echo request [py]") {
    IcmpHeader h;
    h.type = icmpv4::echo_request;
    h.set_echo(0x1234, 1);
    auto msg = encode_icmpv4(h, ascii("abcdefgh"));
    REQUIRE(msg);
    CHECK(*msg == B({0x08, 0x00, 0x54, 0x35, 0x12, 0x34, 0x00, 0x01, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68}));
    CHECK(verify_icmpv4(*msg));
    (*msg)[9] ^= std::byte{1};
    CHECK(!verify_icmpv4(*msg));
    auto d = decode<IcmpHeader>(*msg);
    REQUIRE(d);
    CHECK(d->header.type == 8);
    CHECK(d->header.identifier() == 0x1234);
    CHECK(d->header.sequence() == 1);
    CHECK(d->header.checksum == 0x5435);
    round_trip(d->header, 8);
    CHECK(icmpv4::is_error(icmpv4::destination_unreachable));
    CHECK(!icmpv4::is_error(icmpv4::echo_reply));
}

TEST_CASE("icmpv6: echo request with pseudo-header [py]") {
    IcmpHeader h;
    h.type = icmpv6::echo_request;
    h.set_echo(0x1234, 1);
    auto msg = encode_icmpv6(h, ascii("abcdefgh"), ip6("fe80::1"), ip6("fe80::2"));
    REQUIRE(msg);
    CHECK(*msg == B({0x80, 0x00, 0xde, 0xe5, 0x12, 0x34, 0x00, 0x01, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68}));
    CHECK(verify_icmpv6(*msg, ip6("fe80::1"), ip6("fe80::2")));
    CHECK(!verify_icmpv6(*msg, ip6("fe80::1"), ip6("fe80::3")));  // pseudo-header matters
    CHECK(icmpv6::is_informational(icmpv6::neighbor_solicitation));
    CHECK(icmpv6::is_error(icmpv6::packet_too_big));
    IcmpHeader ptb;
    ptb.type = icmpv6::packet_too_big;
    ptb.rest = 1280;
    CHECK(ptb.mtu() == 1280);
}

TEST_CASE("udp: datagram over IPv4 and IPv6 [py]") {
    UdpHeader h;
    h.src_port = Port{1234};
    h.dst_port = ports::dns;
    auto d4 = encode_udp(h, ascii("ab"), ip4("192.0.2.1"), ip4("192.0.2.2"));
    REQUIRE(d4);
    CHECK(*d4 == B({0x04, 0xd2, 0x00, 0x35, 0x00, 0x0a, 0x15, 0x6d, 0x61, 0x62}));
    CHECK(verify_udp(*d4, ip4("192.0.2.1"), ip4("192.0.2.2")));
    CHECK(!verify_udp(*d4, ip4("192.0.2.1"), ip4("192.0.2.3")));
    auto d6 = encode_udp(h, ascii("ab"), ip6("2001:db8::1"), ip6("2001:db8::2"));
    REQUIRE(d6);
    CHECK(*d6 == B({0x04, 0xd2, 0x00, 0x35, 0x00, 0x0a, 0x3d, 0xfc, 0x61, 0x62}));
    CHECK(verify_udp(*d6, ip6("2001:db8::1"), ip6("2001:db8::2")));
    auto dec = decode<UdpHeader>(*d4);
    REQUIRE(dec);
    CHECK(dec->header.src_port == Port{1234});
    CHECK(dec->header.dst_port == Port{53});
    CHECK(dec->header.length == 10);
    CHECK(dec->header.checksum == 0x156d);
    CHECK(dec->header.payload_length() == 2);
    round_trip(dec->header, 8);
    // Zero checksum: absent over IPv4 (passes), illegal over IPv6 (fails).
    Bytes nock = *d4;
    nock[6] = nock[7] = std::byte{0};
    CHECK(verify_udp(nock, ip4("1.1.1.1"), ip4("2.2.2.2")));
    CHECK(!verify_udp(nock, ip6("::1"), ip6("::2")));
    // length < 8 is rejected.
    CHECK(decode<UdpHeader>(B({0, 1, 0, 2, 0, 7, 0, 0})).error().code == CodecErrc::invalid_format);
    // Payload too long.
    Bytes big(65530, std::byte{0});
    CHECK(encode_udp(h, big, ip4("1.1.1.1"), ip4("2.2.2.2")).error().code == CodecErrc::out_of_range);
}

TEST_CASE("tcp: Linux-style SYN with MSS/SACKperm/TS/NOP/WS over IPv4 [py]") {
    TcpHeader h;
    h.src_port = Port{40000};
    h.dst_port = ports::http;
    h.seq = 0x11223344;
    h.flags.syn = true;
    h.window = 64240;
    h.options = {TcpOptionMss{1460}, TcpOptionSackPermitted{}, TcpOptionTimestamps{1000, 0}, TcpOptionNop{}, TcpOptionWindowScale{7}};
    CHECK(h.options_size() == 20);
    CHECK(h.size() == 40);
    auto seg = encode_tcp(h, {}, ip4("10.0.0.1"), ip4("10.0.0.2"));
    REQUIRE(seg);
    CHECK(*seg == B({0x9c, 0x40, 0x00, 0x50, 0x11, 0x22, 0x33, 0x44, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x02, 0xfa, 0xf0, 0x54, 0x2e,
                     0x00, 0x00, 0x02, 0x04, 0x05, 0xb4, 0x04, 0x02, 0x08, 0x0a, 0x00, 0x00, 0x03, 0xe8, 0x00, 0x00, 0x00, 0x00,
                     0x01, 0x03, 0x03, 0x07}));
    CHECK(verify_tcp(*seg, ip4("10.0.0.1"), ip4("10.0.0.2")));
    CHECK(!verify_tcp(*seg, ip4("10.0.0.1"), ip4("10.0.0.3")));
    auto d = decode<TcpHeader>(*seg);
    REQUIRE(d);
    CHECK(d->header == h);
    CHECK(d->header.data_offset == 10);
    CHECK(d->header.checksum == 0x542e);
    REQUIRE(d->header.mss());
    CHECK(d->header.mss()->mss == 1460);
    CHECK(d->header.sack_permitted());
    REQUIRE(d->header.timestamps());
    CHECK(d->header.timestamps()->value == 1000);
    REQUIRE(d->header.window_scale());
    CHECK(d->header.window_scale()->shift == 7);
    CHECK(d->header.sack() == nullptr);
    round_trip(h, 40);
}

TEST_CASE("tcp: ACK with SACK block over IPv6 and payload [py]") {
    TcpHeader h;
    h.src_port = Port{5000};
    h.dst_port = Port{6000};
    h.seq = 1;
    h.ack = 2;
    h.flags.ack = true;
    h.window = 1000;
    h.options = {TcpOptionNop{}, TcpOptionNop{}, TcpOptionSack{{{100, 200}}}};
    auto seg = encode_tcp(h, ascii("hello"), ip6("fe80::1"), ip6("fe80::2"));
    REQUIRE(seg);
    CHECK(*seg == B({0x13, 0x88, 0x17, 0x70, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x80, 0x10, 0x03, 0xe8, 0x08, 0xd3,
                     0x00, 0x00, 0x01, 0x01, 0x05, 0x0a, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0xc8, 0x68, 0x65, 0x6c, 0x6c,
                     0x6f}));
    CHECK(verify_tcp(*seg, ip6("fe80::1"), ip6("fe80::2")));
    auto d = decode<TcpHeader>(*seg);
    REQUIRE(d);
    CHECK(d->header == h);
    CHECK(d->end_byte() == 32);
    REQUIRE(d->header.sack());
    CHECK(d->header.sack()->blocks == std::vector<TcpSackBlock>{{100, 200}});
}

TEST_CASE("tcp: flags, padding, unknown options and validation") {
    TcpHeader h;
    h.flags = TcpFlags::from_bits(0x1ff);
    CHECK((h.flags.ns && h.flags.cwr && h.flags.ece && h.flags.urg && h.flags.ack && h.flags.psh && h.flags.rst &&
           h.flags.syn && h.flags.fin));
    CHECK(h.flags.to_bits() == 0x1ff);
    h.reserved = 5;
    h.urgent_pointer = 0xbeef;
    h.options = {TcpOptionWindowScale{3}};  // 3 bytes -> padded to 4 with EOL
    auto bytes = *encode(h);
    CHECK(bytes.size() == 24);
    CHECK(bytes[23] == std::byte{0});
    CHECK((static_cast<unsigned>(bytes[12]) >> 4) == 6);
    CHECK((static_cast<unsigned>(bytes[12]) & 0x0f) == ((5u << 1) | 1u));  // reserved 101, NS 1
    round_trip(h, 24);
    // Four SACK blocks = 34 bytes + 2 NOPs = 36 (fits); five blocks rejected; empty SACK rejected.
    h.options = {TcpOptionNop{}, TcpOptionNop{}, TcpOptionSack{{{1, 2}, {3, 4}, {5, 6}, {7, 8}}}};
    round_trip(h, 56);
    h.options = {TcpOptionSack{{{1, 2}, {3, 4}, {5, 6}, {7, 8}, {9, 10}}}};
    CHECK(encode(h).error().code == CodecErrc::not_serializable);
    h.options = {TcpOptionSack{}};
    CHECK(encode(h).error().code == CodecErrc::not_serializable);
    // Over 40 bytes.
    h.options = {TcpOptionTimestamps{}, TcpOptionTimestamps{}, TcpOptionTimestamps{}, TcpOptionTimestamps{}, TcpOptionMss{}};
    CHECK(encode(h).error().code == CodecErrc::not_serializable);
    // Unknown option kinds survive a round trip.
    h.options = {TcpOptionUnknown{30, B({1, 2, 3})}, TcpOptionMss{1000}};
    round_trip(h, 32);
    h.options = {TcpOptionUnknown{0, {}}};
    CHECK(encode(h).error().code == CodecErrc::not_serializable);
    // Malformed option areas.
    auto base = B({0, 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0x60, 0x00, 0, 0, 0, 0, 0, 0});
    auto with = [&](Bytes opts) { return cat(base, opts); };
    CHECK(decode<TcpHeader>(with(B({2, 4, 5, 0xb4}))));
    CHECK(decode<TcpHeader>(with(B({2, 3, 5, 0}))).error().code == CodecErrc::invalid_format);  // MSS length 3
    CHECK(decode<TcpHeader>(with(B({2, 1, 5, 0}))).error().code == CodecErrc::invalid_format);  // length < 2
    CHECK(decode<TcpHeader>(with(B({2, 8, 5, 0}))).error().code == CodecErrc::invalid_format);  // runs past area
    CHECK(decode<TcpHeader>(with(B({1, 1, 1, 2}))).error().code == CodecErrc::invalid_format);  // kind without length
    CHECK(decode<TcpHeader>(with(B({0, 0, 0, 7}))).error().code == CodecErrc::invalid_format);  // junk after EOL
    CHECK(decode<TcpHeader>(with(B({3, 3, 7, 0}))));                                          // WS + EOL pad ok
    CHECK(decode<TcpHeader>(with(B({5, 6, 0, 0}))).error().code == CodecErrc::invalid_format);  // SACK len 6
    CHECK(decode<TcpHeader>(with(B({8, 4, 0, 0}))).error().code == CodecErrc::invalid_format);  // TS len 4
    base[12] = std::byte{0x40};
    CHECK(decode<TcpHeader>(base).error().code == CodecErrc::invalid_format);  // data offset 4
    base[12] = std::byte{0xf0};
    CHECK(decode<TcpHeader>(base).error().code == CodecErrc::truncated);  // data offset 15 but 20 bytes
}

TEST_CASE("transport checksum helpers match the datagram encoders") {
    Bytes seg = B({0x04, 0xd2, 0x00, 0x35, 0x00, 0x0a, 0x00, 0x00, 0x61, 0x62});
    CHECK(transport_checksum(ip4("192.0.2.1"), ip4("192.0.2.2"), ipproto::udp, seg) == 0x156d);
    CHECK(transport_checksum(ip6("2001:db8::1"), ip6("2001:db8::2"), ipproto::udp, seg) == 0x3dfc);
}
