// Hostile-input loops: parsers and decoders must never crash (ASan/UBSan clean), and whatever they
// accept must re-serialise to something they accept again with the same meaning.
#include <catch2/catch_test_macros.hpp>
#include <random>
#include <string>

#include "netlab/netaddr/arp.hpp"
#include "netlab/netaddr/ethernet.hpp"
#include "netlab/netaddr/icmp.hpp"
#include "netlab/netaddr/ids.hpp"
#include "netlab/netaddr/ip.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"
#include "netlab/netaddr/mac.hpp"
#include "netlab/netaddr/prefix.hpp"
#include "netlab/netaddr/tcp.hpp"
#include "netlab/netaddr/udp.hpp"

using namespace netlab::netaddr;

namespace {

// Explicit length: a string_view built from the literal would stop at the embedded NUL and the
// parsers would never see NUL or 0xff bytes.
constexpr char alphabet_chars[] = "0123456789abcdefABCDEFgGxX:.-/%[] \t\n+\0\xff";
constexpr std::string_view alphabet{alphabet_chars, sizeof alphabet_chars - 1};

std::string hostile(std::mt19937_64& g, std::size_t max_len) {
    std::string s;
    std::size_t n = g() % (max_len + 1);
    for (std::size_t i = 0; i < n; ++i) s.push_back(alphabet[g() % alphabet.size()]);
    return s;
}

// Mutate a valid string: delete / insert / replace / duplicate pieces.
std::string mutate(std::mt19937_64& g, std::string s) {
    int rounds = static_cast<int>(1 + g() % 3);
    for (int r = 0; r < rounds && !s.empty(); ++r) {
        std::size_t pos = g() % s.size();
        switch (g() % 4) {
            case 0: s.erase(pos, 1); break;
            case 1: s.insert(pos, 1, alphabet[g() % alphabet.size()]); break;
            case 2: s[pos] = alphabet[g() % alphabet.size()]; break;
            default: s.insert(pos, s.substr(pos, 1 + g() % 3)); break;
        }
    }
    return s;
}

template <class T>
void parser_loop(std::mt19937_64& g, std::size_t iters, std::size_t max_len, auto valid_sample) {
    for (std::size_t i = 0; i < iters; ++i) {
        std::string s = (i % 2) ? hostile(g, max_len) : mutate(g, valid_sample(g));
        auto r = T::parse(s);
        if (r) {
            // Whatever parses must format to text that parses back to the same value.
            auto again = T::parse(r->to_string());
            REQUIRE(again);
            CHECK(*again == *r);
        } else {
            CHECK(r.error().offset <= s.size());
        }
    }
}

Bytes random_bytes(std::mt19937_64& g, std::size_t max_len) {
    Bytes b(g() % (max_len + 1));
    for (auto& x : b) x = static_cast<std::byte>(g());
    return b;
}
Bytes mutate(std::mt19937_64& g, Bytes b) {
    int rounds = static_cast<int>(1 + g() % 4);
    for (int r = 0; r < rounds && !b.empty(); ++r) {
        std::size_t pos = g() % b.size();
        switch (g() % 4) {
            case 0: b[pos] = static_cast<std::byte>(g()); break;
            case 1: b[pos] ^= static_cast<std::byte>(1u << (g() % 8)); break;
            case 2: b.erase(b.begin() + static_cast<std::ptrdiff_t>(pos)); break;
            default: b.insert(b.begin() + static_cast<std::ptrdiff_t>(pos), static_cast<std::byte>(g())); break;
        }
    }
    return b;
}

// Decode; if accepted, encode and decode again: the second decode must succeed and agree.
template <class H>
void decoder_loop(std::mt19937_64& g, std::size_t iters, const Bytes& seed_vector) {
    for (std::size_t i = 0; i < iters; ++i) {
        Bytes input = (i % 3 == 0) ? random_bytes(g, 80) : mutate(g, seed_vector);
        std::size_t bit_off = (g() % 4 == 0) ? g() % 16 : 0;
        auto d = decode<H>(input, bit_off);
        if (!d) continue;
        CHECK(d->end_bit <= input.size() * 8);
        auto re = encode(d->header);
        REQUIRE(re);
        auto d2 = decode<H>(*re);
        REQUIRE(d2);
        CHECK(d2->header == d->header);
        CHECK(d2->end_byte() == re->size());
    }
}

}  // namespace

TEST_CASE("fuzz: text parsers never crash and are idempotent on accepted input") {
    std::mt19937_64 g(2024);
    parser_loop<MacAddress>(g, 4000, 24, [](std::mt19937_64& r) { return MacAddress::from_uint64(r()).to_string(); });
    parser_loop<Ipv4Address>(g, 4000, 20, [](std::mt19937_64& r) { return Ipv4Address{static_cast<std::uint32_t>(r())}.to_string(); });
    parser_loop<Ipv6Address>(g, 6000, 48, [](std::mt19937_64& r) {
        auto a = Ipv6Address::from_u64(r(), r() & (r() % 2 ? 0ULL : ~0ULL));
        return r() % 2 ? a.to_string() : a.to_full_string();
    });
    parser_loop<Ipv4Prefix>(g, 4000, 24, [](std::mt19937_64& r) {
        return Ipv4Prefix{Ipv4Address{static_cast<std::uint32_t>(r())}, static_cast<unsigned>(r() % 33)}.to_string();
    });
    parser_loop<Ipv6Prefix>(g, 4000, 48, [](std::mt19937_64& r) {
        return Ipv6Prefix{Ipv6Address::from_u64(r(), r()), static_cast<unsigned>(r() % 129)}.to_string();
    });
    parser_loop<Port>(g, 2000, 8, [](std::mt19937_64& r) { return Port{static_cast<std::uint16_t>(r())}.to_string(); });
    parser_loop<VlanId>(g, 2000, 8, [](std::mt19937_64& r) { return VlanId{static_cast<std::uint16_t>(r())}.to_string(); });
    parser_loop<Asn>(g, 3000, 14, [](std::mt19937_64& r) {
        Asn a{static_cast<std::uint32_t>(r())};
        return r() % 2 ? a.to_string() : a.to_asdot_string();
    });
    parser_loop<RouterId>(g, 2000, 20, [](std::mt19937_64& r) { return RouterId{static_cast<std::uint32_t>(r())}.to_string(); });
}

TEST_CASE("fuzz: ipv6 edge strings") {
    // Long runs of separators / digits / dots, with and without "::".
    using sv = std::string_view;
    for (sv s : {sv{"::::::::"}, sv{"1:2:3:4:5:6:7:8:9:10:11:12"}, sv{"ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff"},
                 sv{"::1.1.1.1.1.1.1.1"}, sv{"1.1.1.1::"}, sv{"::ffff:255.255.255.255"}, sv{"::ffff:256.0.0.0"},
                 sv{"a:b:c:d:e:f::g"}, sv{"00000::"}, sv{"::00000"}, sv{":::1"}, sv{"1:::"}, sv{"1::2:"}, sv{":1::2"},
                 sv{"1:2:3:4:5:6:7:"}, sv{"%"}, sv{"::%"}, sv{"::1%"}, sv{"\0\0", 2}, sv{"1:2:3:4:5:6:7:1.2.3.4"},
                 sv{"1:2:3:4:5:6:1.2.3.4:7"}}) {
        auto r = Ipv6Address::parse(s);
        if (r) CHECK(Ipv6Address::parse(r->to_string()) == *r);
        else CHECK(r.error().offset <= s.size());
    }
    CHECK(Ipv6Address::parse("::ffff:255.255.255.255"));
    CHECK(!Ipv6Address::parse("::::::::"));
}

TEST_CASE("fuzz: wire decoders never crash and re-encode stably") {
    std::mt19937_64 g(77);
    EthernetHeader eth{MacAddress{1, 2, 3, 4, 5, 6}, MacAddress{7, 8, 9, 10, 11, 12}, VlanTag{1, false, VlanId{5}}, 0x0800};
    decoder_loop<EthernetHeader>(g, 3000, *encode(eth));
    decoder_loop<ArpPacket>(g, 3000, *encode(ArpPacket::request(MacAddress{1, 2, 3, 4, 5, 6}, Ipv4Address{1, 1, 1, 1}, Ipv4Address{2, 2, 2, 2})));
    Ipv4Header ip;
    ip.total_length = 64;
    ip.options = Bytes(8, std::byte{1});
    decoder_loop<Ipv4Header>(g, 4000, *encode(ip));
    Ipv6Header ip6;
    ip6.payload_length = 10;
    decoder_loop<Ipv6Header>(g, 2000, *encode(ip6));
    IcmpHeader icmp;
    icmp.type = 8;
    decoder_loop<IcmpHeader>(g, 2000, *encode(icmp));
    UdpHeader udp;
    udp.length = 20;
    decoder_loop<UdpHeader>(g, 2000, *encode(udp));
    TcpHeader tcp;
    tcp.options = {TcpOptionMss{1460}, TcpOptionSackPermitted{}, TcpOptionTimestamps{1, 2}, TcpOptionNop{}, TcpOptionWindowScale{7},
                   TcpOptionSack{{{1, 2}, {3, 4}}}};
    decoder_loop<TcpHeader>(g, 6000, *encode(tcp));
}

TEST_CASE("fuzz: checksum verifiers on random buffers") {
    std::mt19937_64 g(5);
    for (int i = 0; i < 2000; ++i) {
        Bytes b = random_bytes(g, 100);
        Ipv4Address s{static_cast<std::uint32_t>(g())}, d{static_cast<std::uint32_t>(g())};
        Ipv6Address s6 = Ipv6Address::from_u64(g(), g()), d6 = Ipv6Address::from_u64(g(), g());
        (void)verify_udp(b, s, d);
        (void)verify_udp(b, s6, d6);
        (void)verify_tcp(b, s, d);
        (void)verify_tcp(b, s6, d6);
        (void)verify_icmpv4(b);
        (void)verify_icmpv6(b, s6, d6);
        (void)verify_fcs(b);
        if (b.size() >= 20 && (static_cast<unsigned>(b[0]) >> 4) == 4) (void)ipv4_header_checksum(std::span(b).first(20));
    }
}
