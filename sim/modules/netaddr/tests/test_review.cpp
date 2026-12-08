// Adversarial review tests: cases the original suite did not cover, written to break the module.
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <map>
#include <random>
#include <set>
#include <string_view>
#include <vector>

#include "netlab/netaddr/arp.hpp"
#include "netlab/netaddr/checksum.hpp"
#include "netlab/netaddr/ethernet.hpp"
#include "netlab/netaddr/icmp.hpp"
#include "netlab/netaddr/ids.hpp"
#include "netlab/netaddr/ip.hpp"
#include "netlab/netaddr/lpm.hpp"
#include "netlab/netaddr/mac.hpp"
#include "netlab/netaddr/prefix.hpp"
#include "netlab/netaddr/tcp.hpp"
#include "netlab/netaddr/udp.hpp"

using namespace netlab::netaddr;
namespace packet = netlab::packet;

namespace {
Bytes B(std::initializer_list<unsigned> v) {
    Bytes b;
    for (auto x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}
Bytes cat(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Ipv4Address ip4(const char* s) { return *Ipv4Address::parse(s); }
Ipv6Address ip6(const char* s) { return *Ipv6Address::parse(s); }
Ipv4Prefix p4(const char* s) { return *Ipv4Prefix::parse(s); }
}  // namespace

// ------------------------------------------------------------------ codecs

TEST_CASE("review: a default-constructed IPv4 header round-trips through encode_ipv4") {
    Ipv4Header h;
    h.protocol = ipproto::udp;
    h.src = ip4("10.0.0.1");
    h.dst = ip4("10.0.0.2");
    // Plain encode writes total_length = 0 as given; the decoder rightly refuses it.
    CHECK(decode<Ipv4Header>(*encode(h)).error().code == CodecErrc::invalid_format);
    // encode_ipv4 derives total_length from header + payload.
    Bytes payload(13, std::byte{0x5a});
    auto dgram = encode_ipv4(h, payload);
    REQUIRE(dgram);
    CHECK(dgram->size() == 20 + 13);
    auto d = decode<Ipv4Header>(*dgram);
    REQUIRE(d);
    CHECK(d->header.total_length == 33);
    CHECK(d->header.payload_length() == 13);
    CHECK(d->header.checksum_ok);
    CHECK(std::equal(dgram->begin() + 20, dgram->end(), payload.begin(), payload.end()));
    // With options the header size counts too.
    h.options = B({0x94, 0x04, 0, 0});
    CHECK(decode<Ipv4Header>(*encode_ipv4(h, payload))->header.total_length == 24 + 13);
    // Too long for the 16-bit field: 24-byte header + 65512 = 65536.
    Bytes huge(65536 - 24, std::byte{0});
    CHECK(encode_ipv4(h, huge).error().code == CodecErrc::out_of_range);
    huge.pop_back();  // exactly 65535
    auto max = encode_ipv4(h, huge);
    REQUIRE(max);
    CHECK(decode<Ipv4Header>(*max)->header.total_length == 65535);
}

TEST_CASE("review: IPv4 checksum verification works at non-byte bit offsets") {
    Bytes wire = B({0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11, 0xb8, 0x61, 0xc0, 0xa8, 0x00, 0x01, 0xc0, 0xa8,
                    0x00, 0xc7});
    // Shift the whole header right by 3 bits inside a larger buffer.
    packet::BitWriter w;
    w.put(0b101, 3);
    w.put_bytes(wire);
    w.put(0, 5);
    Bytes shifted = w.take();
    auto good = decode<Ipv4Header>(shifted, 3);
    REQUIRE(good);
    CHECK(good->header.checksum_ok);
    CHECK(good->header.header_checksum == 0xb861);
    // Corrupt one bit of the TTL and the unaligned decode must notice (the old code reported ok).
    wire[8] ^= std::byte{0x01};
    packet::BitWriter w2;
    w2.put(0b101, 3);
    w2.put_bytes(wire);
    w2.put(0, 5);
    auto bad = decode<Ipv4Header>(w2.take(), 3);
    REQUIRE(bad);
    CHECK(!bad->header.checksum_ok);
}

TEST_CASE("review: ipv4_header_checksum never reads past a short buffer") {
    for (std::size_t n = 0; n < 12; ++n) {
        Bytes b(n, std::byte{0xab});
        CHECK(ipv4_header_checksum(b) == internet_checksum(b));
    }
    Bytes twelve = B({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0xff, 0xff});
    CHECK(ipv4_header_checksum(twelve) == internet_checksum(B({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0, 0})));
}

TEST_CASE("review: transport encoders refuse segments the pseudo-header cannot describe") {
    TcpHeader t;
    Bytes payload(65536 - 20, std::byte{0});  // header + payload = 65536
    CHECK(encode_tcp(t, payload, ip4("1.1.1.1"), ip4("2.2.2.2")).error().code == CodecErrc::out_of_range);
    CHECK(encode_tcp(t, payload, ip6("::1"), ip6("::2")).error().code == CodecErrc::out_of_range);
    payload.pop_back();
    auto seg = encode_tcp(t, payload, ip4("1.1.1.1"), ip4("2.2.2.2"));
    REQUIRE(seg);
    CHECK(seg->size() == 65535);
    CHECK(verify_tcp(*seg, ip4("1.1.1.1"), ip4("2.2.2.2")));
    UdpHeader u;
    Bytes up(65535 - 8, std::byte{1});
    auto dg = encode_udp(u, up, ip4("1.1.1.1"), ip4("2.2.2.2"));
    REQUIRE(dg);
    CHECK(verify_udp(*dg, ip4("1.1.1.1"), ip4("2.2.2.2")));
    up.push_back(std::byte{1});
    CHECK(encode_udp(u, up, ip6("::1"), ip6("::2")).error().code == CodecErrc::out_of_range);
}

TEST_CASE("review: verifiers reject messages shorter than their fixed header") {
    for (std::size_t n = 0; n < 8; ++n) {
        Bytes b(n, std::byte{0});
        CHECK(!verify_icmpv4(b));
        CHECK(!verify_icmpv6(b, ip6("::1"), ip6("::2")));
        CHECK(!verify_udp(b, ip4("1.1.1.1"), ip4("2.2.2.2")));
    }
    for (std::size_t n = 0; n < 20; ++n) CHECK(!verify_tcp(Bytes(n, std::byte{0}), ip4("1.1.1.1"), ip4("2.2.2.2")));
    // An all-zero ICMP message of exactly 8 bytes sums to 0 -> complement 0xffff, so it does NOT verify.
    CHECK(!verify_icmpv4(Bytes(8, std::byte{0})));
}

TEST_CASE("review: ethernet tag edge cases") {
    // TPID present but TCI truncated.
    CHECK(decode<EthernetHeader>(B({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x81, 0x00, 0xa0})).error().code == CodecErrc::truncated);
    // TPID + TCI present but the inner type is missing.
    CHECK(decode<EthernetHeader>(B({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x81, 0x00, 0xa0, 0x64, 0x08})).error().code ==
          CodecErrc::truncated);
    // A tagged frame whose inner type is itself 0x8100 (Q-in-Q with the legacy TPID) decodes one tag only.
    auto d = decode<EthernetHeader>(B({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x81, 0x00, 0x00, 0x01, 0x81, 0x00, 0x00, 0x02, 0x08, 0x00}));
    REQUIRE(d);
    CHECK(d->header.tag->vid == VlanId{1});
    CHECK(d->header.ethertype == ethertype::vlan);
    CHECK(d->end_byte() == 18);
    // 0x88A8 (802.1ad) is not treated as a tag by this wave.
    auto q = decode<EthernetHeader>(B({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x88, 0xa8}));
    REQUIRE(q);
    CHECK(!q->header.tag);
    CHECK(q->header.ethertype == ethertype::qinq);
    // TCI <-> fields is a bijection over all 16-bit values.
    for (unsigned t = 0; t < 65536; ++t) CHECK(VlanTag::from_tci(static_cast<std::uint16_t>(t)).tci() == t);
    // CRC-32 of nothing is 0, so four zero bytes are exactly "empty frame + its FCS"; five are not.
    CHECK(verify_fcs(B({0, 0, 0, 0})));
    CHECK(append_fcs({}) == B({0, 0, 0, 0}));
    CHECK(!verify_fcs(B({0, 0, 0, 0, 0})));
    CHECK(verify_fcs(append_fcs(B({0}))));
}

TEST_CASE("review: TCP option area corner cases") {
    auto base = B({0, 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0x60, 0x00, 0, 0, 0, 0, 0, 0});
    auto with = [&](Bytes opts) { return cat(base, opts); };
    // An EOL in the middle followed by zero padding ends the list (no options after it).
    auto d = decode<TcpHeader>(with(B({1, 0, 0, 0})));
    REQUIRE(d);
    CHECK(d->header.options == std::vector<TcpOption>{TcpOptionNop{}});
    // An unknown kind with length 2 (no data) round-trips.
    d = decode<TcpHeader>(with(B({30, 2, 0, 0})));
    REQUIRE(d);
    REQUIRE(d->header.options.size() == 1);
    CHECK(std::get<TcpOptionUnknown>(d->header.options[0]) == TcpOptionUnknown{30, {}});
    CHECK(*encode(d->header) == with(B({30, 2, 0, 0})));
    // Unknown option whose declared length is exactly the remaining area is fine; one more is not.
    CHECK(decode<TcpHeader>(with(B({30, 4, 9, 9}))));
    CHECK(decode<TcpHeader>(with(B({30, 5, 9, 9}))).error().code == CodecErrc::invalid_format);
    // SACK length 34 = 4 blocks is the maximum; 42 would be 5 blocks.
    Bytes sack34 = B({5, 34});
    for (int i = 0; i < 32; ++i) sack34.push_back(std::byte{0});
    base[12] = std::byte{0xe0};  // data offset 14 -> 36 option bytes
    auto s4 = decode<TcpHeader>(cat(base, cat(sack34, B({0, 0}))));
    REQUIRE(s4);
    CHECK(std::get<TcpOptionSack>(s4->header.options[0]).blocks.size() == 4);
    // Encoding an "unknown" option that is really NOP or EOL is refused; data > 253 bytes is refused.
    TcpHeader h;
    h.options = {TcpOptionUnknown{tcpopt::nop, {}}};
    CHECK(encode(h).error().code == CodecErrc::not_serializable);
    h.options = {TcpOptionUnknown{200, Bytes(254, std::byte{0})}};
    CHECK(encode(h).error().code == CodecErrc::not_serializable);
    // Option area exactly 40 bytes: 4 x timestamps (10 each).
    h.options = {TcpOptionTimestamps{}, TcpOptionTimestamps{}, TcpOptionTimestamps{}, TcpOptionTimestamps{}};
    auto full = encode(h);
    REQUIRE(full);
    CHECK(full->size() == 60);
    CHECK(decode<TcpHeader>(*full)->header.data_offset == 15);
    // The option-area helpers agree with the header codec.
    auto area = encode_tcp_options(h.options);
    REQUIRE(area);
    CHECK(area->size() == 40);
    CHECK(*decode_tcp_options(*area) == h.options);
}

TEST_CASE("review: ARP and ICMP decoders with hostile fixed fields") {
    // ARP: an opcode outside {1,2} is carried, not rejected (the model decides).
    Bytes arp = *encode(ArpPacket::request(MacAddress{}, Ipv4Address{}, Ipv4Address{}));
    arp[7] = std::byte{9};
    auto a = decode<ArpPacket>(arp);
    REQUIRE(a);
    CHECK(static_cast<std::uint16_t>(a->header.operation) == 9);
    CHECK(!a->header.is_request());
    CHECK(!a->header.is_reply());
    // ICMP echo views of `rest`.
    IcmpHeader e;
    e.set_echo(0xffff, 0x0001);
    CHECK(e.identifier() == 0xffff);
    CHECK(e.sequence() == 1);
    e.rest = 0xdeadbeef;
    CHECK(e.pointer() == 0xde);
    CHECK(e.mtu() == 0xdeadbeef);
    // encode_icmpv4 ignores a caller-supplied checksum and recomputes.
    e.checksum = 0x1234;
    auto m = encode_icmpv4(e, {});
    REQUIRE(m);
    CHECK(verify_icmpv4(*m));
    CHECK((*m)[2] != std::byte{0x12});
}

// ------------------------------------------------------------------ value types

TEST_CASE("review: text forms the first suite did not pin") {
    // MAC: a 5-group address is "too short", not "bad separator" (builder's claim).
    CHECK(MacAddress::parse("aa:bb:cc:dd:ee").error().code == ParseErrc::too_short);
    CHECK(MacAddress::parse("aabb.ccdd").error().code == ParseErrc::too_short);
    // Upper-case hex and the Cisco form with upper case.
    CHECK(MacAddress::parse("AABB.CCDD.EEFF") == MacAddress{0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff});
    // IPv6: "::" standing for a single group is accepted on input but never produced on output.
    auto one = Ipv6Address::parse("1:2:3:4:5:6:7::");
    REQUIRE(one);
    CHECK(one->to_string() == "1:2:3:4:5:6:7:0");
    CHECK(Ipv6Address::parse("1:2:3:4:5:6::8")->to_string() == "1:2:3:4:5:6:0:8");
    // IPv4-mapped with the all-zero / all-ones embedded address.
    CHECK(Ipv6Address::parse("::ffff:0.0.0.0")->to_string() == "::ffff:0.0.0.0");
    CHECK(Ipv6Address::parse("::ffff:255.255.255.255")->to_string() == "::ffff:255.255.255.255");
    CHECK(Ipv6Address::parse("::fffe:1.2.3.4")->to_string() == "::fffe:102:304");  // not mapped: hex form
    // A group of exactly four hex digits followed by more digits is out_of_range at the group start.
    CHECK(Ipv6Address::parse("1:00000::").error() == ParseError{ParseErrc::out_of_range, 2});
    // Prefix with a dotted mask of all zeros or all ones.
    CHECK(Ipv4Prefix::parse("0.0.0.0/0.0.0.0") == Ipv4Prefix::default_route());
    CHECK(Ipv4Prefix::parse("1.2.3.4/255.255.255.255") == Ipv4Prefix::host(ip4("1.2.3.4")));
    CHECK(Ipv4Prefix::parse("1.2.3.4/0.0.0.0").error().code == ParseErrc::host_bits_set);
    // Prefix length with a sign or whitespace.
    CHECK(Ipv4Prefix::parse("10.0.0.0/+8").error().code == ParseErrc::bad_prefix_length);
    CHECK(Ipv4Prefix::parse("10.0.0.0/ 8").error().code == ParseErrc::bad_prefix_length);
    CHECK(Ipv6Prefix::parse("::/00").error().code == ParseErrc::bad_prefix_length);
    // Asn asdot with leading zeros in a component is rejected like asplain.
    CHECK(Asn::parse("01.2").error().code == ParseErrc::invalid_character);
    CHECK(Asn::parse("1.02").error().code == ParseErrc::invalid_character);
    // Every value type formats to text that parses back, for the extremes.
    CHECK(Ipv4Address::parse(Ipv4Address::limited_broadcast().to_string()) == Ipv4Address::limited_broadcast());
    CHECK(Ipv6Address::parse(Ipv6Address::all_ones().to_string()) == Ipv6Address::all_ones());
    CHECK(Ipv6Prefix::parse(Ipv6Prefix::host(Ipv6Address::all_ones()).to_string()) == Ipv6Prefix::host(Ipv6Address::all_ones()));
    CHECK(Asn::parse(Asn{0xffffffffu}.to_asdot_string()) == Asn{0xffffffffu});
}

TEST_CASE("review: hashes are tagged per type and prefixes hash by (network, length)") {
    // Same 32-bit value, different types -> different hashes (tags differ).
    CHECK(hash_value(Ipv4Address{0x01020304u}) != hash_value(RouterId{0x01020304u}));
    CHECK(hash_value(Asn{80}) != hash_value(Port{80}));
    // Prefix hash does not collide with the bare network address hash.
    CHECK(hash_value(Ipv4Prefix::host(ip4("1.2.3.4"))) != hash_value(ip4("1.2.3.4")));
    // StableHasher is order sensitive.
    CHECK(StableHasher{}.add_byte(1).add_byte(2).finish() != StableHasher{}.add_byte(2).add_byte(1).finish());
    // add_u32 == four add_byte calls in network order.
    CHECK(StableHasher{}.add_u32(0x01020304u).finish() == StableHasher{}.add_byte(1).add_byte(2).add_byte(3).add_byte(4).finish());
}

TEST_CASE("review: prefix set operations at the extremes") {
    // common() of a prefix with itself is itself; with the default route is the default route.
    auto p = p4("10.1.0.0/16");
    CHECK(Ipv4Prefix::common(p, p) == p);
    CHECK(Ipv4Prefix::common(p, Ipv4Prefix::default_route()) == Ipv4Prefix::default_route());
    // common() of two host routes differing in the last bit is the /31.
    CHECK(Ipv4Prefix::common(Ipv4Prefix::host(ip4("1.1.1.0")), Ipv4Prefix::host(ip4("1.1.1.1"))) == p4("1.1.1.0/31"));
    // aggregate of two /1 halves is the default route.
    CHECK(Ipv4Prefix::aggregate(p4("0.0.0.0/1"), p4("128.0.0.0/1")) == Ipv4Prefix::default_route());
    // child/parent are inverses.
    for (unsigned len = 0; len < 32; ++len) {
        Ipv4Prefix q{ip4("203.0.113.77"), len};
        CHECK(q.child(false)->parent() == q);
        CHECK(q.child(true)->parent() == q);
        CHECK(Ipv4Prefix::aggregate(*q.child(false), *q.child(true)) == q);
    }
    for (unsigned len = 0; len < 128; ++len) {
        Ipv6Prefix q{ip6("2001:db8:85a3::8a2e:370:7334"), len};
        CHECK(q.child(false)->parent() == q);
        CHECK(q.child(true)->parent() == q);
        CHECK(Ipv6Prefix::aggregate(*q.child(false), *q.child(true)) == q);
        CHECK(q.contains(*q.child(true)));
        CHECK(!q.child(true)->contains(q));
    }
    // last_address of a host route is itself; of the default route is all ones.
    CHECK(Ipv6Prefix::host(ip6("::1")).last_address() == ip6("::1"));
    CHECK(Ipv6Prefix::default_route().last_address() == Ipv6Address::all_ones());
}

// ------------------------------------------------------------------ LPM

TEST_CASE("review: lpm chain of nested prefixes survives erasure in every order") {
    // 0.0.0.0/0, 10/8, 10.1/16, ..., 10.1.2.3/32 all on one path: every node is an ancestor of the next.
    std::vector<Ipv4Prefix> chain;
    for (unsigned len = 0; len <= 32; ++len) chain.emplace_back(ip4("10.1.2.3"), len);
    std::mt19937_64 g(42);
    for (int round = 0; round < 30; ++round) {
        LpmTable<Ipv4Address, unsigned> t;
        std::vector<Ipv4Prefix> ins = chain;
        std::shuffle(ins.begin(), ins.end(), g);
        for (auto& p : ins) REQUIRE(t.insert(p, p.length()));
        REQUIRE(t.size() == 33);
        CHECK(t.node_count() == 33);  // no branch nodes needed on a single path
        auto all = t.lookup_all(ip4("10.1.2.3"));
        REQUIRE(all.size() == 33);
        for (unsigned i = 0; i < 33; ++i) CHECK(all[i].prefix.length() == i);
        std::vector<Ipv4Prefix> del = chain;
        std::shuffle(del.begin(), del.end(), g);
        std::set<unsigned> alive;
        for (unsigned i = 0; i <= 32; ++i) alive.insert(i);
        for (auto& p : del) {
            REQUIRE(t.erase(p));
            alive.erase(p.length());
            // Longest match for 10.1.2.3 is the longest alive length; for 10.1.2.2 the longest alive <= 31.
            auto m = t.lookup(ip4("10.1.2.3"));
            if (alive.empty()) CHECK(!m);
            else CHECK(m->prefix.length() == *alive.rbegin());
            auto m2 = t.lookup(ip4("10.1.2.2"));
            auto it = alive.lower_bound(32);
            if (it == alive.begin()) CHECK(!m2);
            else CHECK(m2->prefix.length() == *std::prev(it));
            CHECK(t.node_count() <= (t.size() == 0 ? 0 : 2 * t.size() - 1));
        }
        CHECK(t.empty());
        CHECK(t.node_count() == 0);
    }
}

TEST_CASE("review: lpm node bound holds through interleaved insert/erase, and values are stable") {
    LpmTable<Ipv4Address, std::string> t;
    std::map<Ipv4Prefix, std::string> ref;
    std::mt19937_64 g(7);
    for (int i = 0; i < 20000; ++i) {
        Ipv4Prefix p{Ipv4Address{static_cast<std::uint32_t>(g()) & 0xffff0000u}, static_cast<unsigned>(g() % 33)};
        if (g() % 3 == 0) {
            CHECK(t.erase(p) == (ref.erase(p) > 0));
        } else {
            std::string v = std::to_string(i);
            CHECK(t.insert(p, v) == ref.insert_or_assign(p, v).second);
        }
        REQUIRE(t.size() == ref.size());
        REQUIRE(t.node_count() <= (ref.empty() ? 0 : 2 * ref.size() - 1));
    }
    // Replacing a value does not change the node count or the size.
    auto nodes = t.node_count();
    for (auto& [p, v] : ref) CHECK(!t.insert(p, v + "!"));
    CHECK(t.node_count() == nodes);
    CHECK(t.size() == ref.size());
    for (auto& [p, v] : ref) CHECK(*t.find(p) == v + "!");
    // find() of a branch-only node is null: pick two siblings whose parent is not an entry.
    LpmTable<Ipv4Address, int> s;
    s.insert(p4("10.0.0.0/9"), 1);
    s.insert(p4("10.128.0.0/9"), 2);
    CHECK(s.node_count() == 3);
    CHECK(s.find(p4("10.0.0.0/8")) == nullptr);
    CHECK(!s.contains(p4("10.0.0.0/8")));
    CHECK(!s.lookup(ip4("10.0.0.1")) == false);
    CHECK(*s.lookup(ip4("10.200.0.1"))->value == 2);
    CHECK(!s.lookup(ip4("11.0.0.1")));
    // The branch node disappears when one sibling goes.
    CHECK(s.erase(p4("10.0.0.0/9")));
    CHECK(s.node_count() == 1);
    CHECK(!s.lookup(ip4("10.0.0.1")));
    CHECK(*s.lookup(ip4("10.200.0.1"))->value == 2);
}

TEST_CASE("review: lpm with /128, /0 and all-ones keys (no out-of-range bit reads)") {
    LpmTable<Ipv6Address, int> t;
    CHECK(t.insert(Ipv6Prefix::host(Ipv6Address::all_ones()), 1));
    CHECK(t.insert(Ipv6Prefix::host(Ipv6Address::unspecified()), 2));
    CHECK(t.insert(Ipv6Prefix{Ipv6Address::all_ones(), 127}, 3));
    CHECK(*t.lookup(Ipv6Address::all_ones())->value == 1);
    CHECK(*t.lookup(Ipv6Address::all_ones().prev())->value == 3);
    CHECK(*t.lookup(Ipv6Address::unspecified())->value == 2);
    CHECK(!t.lookup(Ipv6Address::loopback()));
    CHECK(t.insert(Ipv6Prefix::default_route(), 0));
    CHECK(*t.lookup(Ipv6Address::loopback())->value == 0);
    CHECK(t.lookup_all(Ipv6Address::all_ones()).size() == 3);
    CHECK(t.erase(Ipv6Prefix::host(Ipv6Address::all_ones())));
    CHECK(*t.lookup(Ipv6Address::all_ones())->value == 3);
    // entries() is sorted exactly like std::map<Prefix>.
    auto e = t.entries();
    CHECK(std::is_sorted(e.begin(), e.end(), [](auto& a, auto& b) { return a.prefix < b.prefix; }));
    LpmTable<Ipv4Address, int> v4;
    v4.insert(Ipv4Prefix::host(Ipv4Address::all_ones()), 9);
    v4.insert(Ipv4Prefix{Ipv4Address::all_ones(), 31}, 8);
    CHECK(*v4.lookup(Ipv4Address::all_ones())->value == 9);
    CHECK(*v4.lookup(Ipv4Address::all_ones().prev())->value == 8);
    CHECK(!v4.lookup(Ipv4Address{}));
}

TEST_CASE("review: lpm iteration is identical for two tables with the same content but different history") {
    std::mt19937_64 g(3);
    std::vector<std::pair<Ipv6Prefix, int>> items;
    for (int i = 0; i < 500; ++i)
        items.emplace_back(Ipv6Prefix{Ipv6Address::from_u64(g() & 0xffffff0000000000ULL, 0), static_cast<unsigned>(g() % 65)}, i);
    LpmTable<Ipv6Address, int> a, b;
    for (auto& [p, v] : items) a.insert(p, v);
    // b: insert everything twice with junk in between, then erase the junk.
    std::vector<Ipv6Prefix> junk;
    for (int i = 0; i < 300; ++i) junk.emplace_back(Ipv6Address::from_u64(g(), g()), static_cast<unsigned>(g() % 129));
    for (auto& j : junk) b.insert(j, -1);
    for (auto it = items.rbegin(); it != items.rend(); ++it) b.insert(it->first, it->second);
    for (auto& j : junk) b.erase(j);
    // Junk may have coincided with an item; re-apply item values so content matches.
    for (auto& [p, v] : items) b.insert(p, v);
    REQUIRE(a.size() == b.size());
    auto ea = a.entries(), eb = b.entries();
    REQUIRE(ea.size() == eb.size());
    for (std::size_t i = 0; i < ea.size(); ++i) {
        CHECK(ea[i].prefix == eb[i].prefix);
        CHECK(ea[i].value == eb[i].value);
    }
}
