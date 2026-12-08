#include <catch2/catch_test_macros.hpp>
#include <format>

#include "netlab/netaddr/ipv6.hpp"
#include "netlab/netaddr/prefix.hpp"

using namespace netlab::netaddr;

namespace {
Ipv6Address a6(std::string_view s) {
    auto r = Ipv6Address::parse(s);
    REQUIRE(r);
    return *r;
}
}  // namespace

TEST_CASE("ipv6: RFC 4291 text forms parse to the same address") {
    const auto want = Ipv6Address::from_hextets({0x2001, 0xdb8, 0, 0, 8, 0x800, 0x200c, 0x417a});
    CHECK(a6("2001:0db8:0000:0000:0008:0800:200c:417a") == want);
    CHECK(a6("2001:db8:0:0:8:800:200C:417A") == want);
    CHECK(a6("2001:db8::8:800:200c:417a") == want);
    CHECK(a6("::") == Ipv6Address::unspecified());
    CHECK(a6("::1") == Ipv6Address::loopback());
    CHECK(a6("0:0:0:0:0:0:0:1") == Ipv6Address::loopback());
    CHECK(a6("ff01::101") == Ipv6Address::from_hextets({0xff01, 0, 0, 0, 0, 0, 0, 0x101}));
    CHECK(a6("1::") == Ipv6Address::from_hextets({1, 0, 0, 0, 0, 0, 0, 0}));
    CHECK(a6("1::2") == Ipv6Address::from_hextets({1, 0, 0, 0, 0, 0, 0, 2}));
    CHECK(a6("1:2:3:4:5:6:7::") == Ipv6Address::from_hextets({1, 2, 3, 4, 5, 6, 7, 0}));
    CHECK(a6("::2:3:4:5:6:7:8") == Ipv6Address::from_hextets({0, 2, 3, 4, 5, 6, 7, 8}));
    // Embedded IPv4.
    CHECK(a6("::ffff:192.0.2.128") == Ipv6Address::ipv4_mapped(Ipv4Address{192, 0, 2, 128}));
    CHECK(a6("::192.0.2.128") == Ipv6Address::ipv4_compatible(Ipv4Address{192, 0, 2, 128}));
    CHECK(a6("0:0:0:0:0:ffff:192.0.2.128") == Ipv6Address::ipv4_mapped(Ipv4Address{192, 0, 2, 128}));
    CHECK(a6("64:ff9b::192.0.2.33") == Ipv6Address::from_hextets({0x64, 0xff9b, 0, 0, 0, 0, 0xc000, 0x221}));
    CHECK(a6("1:2:3:4:5:6:1.2.3.4") == Ipv6Address::from_hextets({1, 2, 3, 4, 5, 6, 0x102, 0x304}));
}

TEST_CASE("ipv6: strict rejections") {
    auto e = [](std::string_view s) { return Ipv6Address::parse(s).error(); };
    CHECK(e("").code == ParseErrc::empty);
    CHECK(e(":").code == ParseErrc::bad_separator);
    CHECK(e(":1").code == ParseErrc::bad_separator);
    CHECK(e("1:").code == ParseErrc::bad_separator);
    CHECK(e(":::").code == ParseErrc::bad_separator);
    CHECK(e("1::2::3").code == ParseErrc::bad_separator);
    CHECK(e("1:2:3:4:5:6:7").code == ParseErrc::too_short);
    CHECK(e("1:2:3:4:5:6:7:8:9").code == ParseErrc::too_long);
    CHECK(e("1:2:3:4:5:6:7:8::").code == ParseErrc::too_long);  // :: must stand for at least one group
    CHECK(e("::1:2:3:4:5:6:7:8").code == ParseErrc::too_long);
    CHECK(e("12345::").code == ParseErrc::out_of_range);
    CHECK(e("1::g").code == ParseErrc::invalid_character);
    CHECK(e("1::1%eth0").code == ParseErrc::unsupported_form);
    CHECK(e("fe80::%1").code == ParseErrc::unsupported_form);
    CHECK(e("[::1]").code == ParseErrc::invalid_character);
    CHECK(e("::1 ").code == ParseErrc::invalid_character);
    CHECK(e("1.2.3.4").code == ParseErrc::too_short);  // just an IPv4 = two groups
    CHECK(e("::1.2.3").code == ParseErrc::too_short);
    CHECK(e("::1.2.3.4.5").code == ParseErrc::invalid_character);
    CHECK(e("::1.2.3.256").code == ParseErrc::out_of_range);
    CHECK(e("1:2:3:4:5:6:7:1.2.3.4").code == ParseErrc::too_long);
    CHECK(e("::ffff:1.2.3.4:5").code == ParseErrc::invalid_character);
    CHECK(e("1:2:3:4:5:6:7:08.1.2.3").code == ParseErrc::invalid_character);
}

TEST_CASE("ipv6: RFC 5952 canonical text") {
    auto canon = [](std::string_view s) { return a6(s).to_string(); };
    CHECK(canon("2001:db8:0:0:1:0:0:1") == "2001:db8::1:0:0:1");  // longest run wins
    CHECK(canon("2001:0db8::0001") == "2001:db8::1");               // leading zeros dropped
    CHECK(canon("2001:db8::1:0:0:1") == "2001:db8::1:0:0:1");
    CHECK(canon("2001:db8:0:1:1:1:1:1") == "2001:db8:0:1:1:1:1:1");  // single zero group not compressed
    CHECK(canon("2001:DB8::1") == "2001:db8::1");                     // lower case
    CHECK(canon("::ffff:192.0.2.1") == "::ffff:192.0.2.1");          // mixed notation for mapped
    CHECK(canon("::1") == "::1");
    CHECK(canon("::") == "::");
    CHECK(canon("1::") == "1::");
    CHECK(canon("1:0:0:0:0:0:0:1") == "1::1");
    CHECK(canon("0:0:0:1:2:0:0:0") == "::1:2:0:0:0");  // equal runs (3 and 3): the first is shortened (RFC 5952 4.2.3)
    CHECK(canon("0:0:1:0:0:0:0:1") == "0:0:1::1");    // longest (4) wins over earlier (2)
    CHECK(canon("1:0:0:2:0:0:0:3") == "1:0:0:2::3");
    CHECK(canon("::2:3:4:5:6:7:8") == "0:2:3:4:5:6:7:8");  // single leading zero group is not "::"
    CHECK(canon("2001:db8::") == "2001:db8::");
    CHECK(canon("::192.0.2.1") == "::c000:201");  // compatible form is deprecated: plain hex
    CHECK(a6("2001:db8::1").to_full_string() == "2001:0db8:0000:0000:0000:0000:0000:0001");
    CHECK(std::format("{}", a6("2001:DB8::1")) == "2001:db8::1");
    CHECK(std::format("{:f}", a6("::1")) == "0000:0000:0000:0000:0000:0000:0000:0001");
    // Canonical text parses back to the same address (idempotent).
    for (auto s : {"2001:db8:0:0:1:0:0:1", "::ffff:1.2.3.4", "fe80::1", "1:0:0:2:0:0:0:3", "0:0:0:1:2:0:0:0", "ff02::1:ff00:1"})
        CHECK(a6(a6(s).to_string()) == a6(s));
}

TEST_CASE("ipv6: classification") {
    static_assert(Ipv6Address::unspecified().is_unspecified());
    static_assert(Ipv6Address::loopback().is_loopback());
    static_assert(!Ipv6Address::loopback().is_ipv4_compatible());
    CHECK(a6("ff02::1").is_multicast());
    CHECK(a6("ff02::1").multicast_scope() == std::uint8_t{2});
    CHECK(a6("ff05::2").multicast_scope() == std::uint8_t{5});
    CHECK(a6("fe80::1").multicast_scope() == std::nullopt);
    CHECK(a6("fe80::1").is_link_local());
    CHECK(a6("febf::1").is_link_local());
    CHECK(!a6("fec0::1").is_link_local());
    CHECK(a6("fec0::1").is_site_local());
    CHECK(a6("fc00::1").is_unique_local());
    CHECK(a6("fdff::1").is_unique_local());
    CHECK(!a6("fe00::1").is_unique_local());
    CHECK(a6("2001:db8::1").is_global_unicast());
    CHECK(a6("3fff::1").is_global_unicast());
    CHECK(!a6("4000::1").is_global_unicast());
    CHECK(a6("::ffff:1.2.3.4").is_ipv4_mapped());
    CHECK(a6("::1.2.3.4").is_ipv4_compatible());
    CHECK(!a6("::1").is_ipv4_compatible());
    CHECK(a6("2002:c000:0204::1").is_6to4());
    CHECK(a6("ff02::1:ff00:1").is_solicited_node_multicast());
    CHECK(!a6("ff02::1").is_solicited_node_multicast());
    CHECK(a6("::ffff:1.2.3.4").embedded_ipv4() == Ipv4Address{1, 2, 3, 4});
    CHECK(a6("::1.2.3.4").embedded_ipv4() == Ipv4Address{1, 2, 3, 4});
    CHECK(a6("2002:c000:0204::1").embedded_ipv4() == Ipv4Address{192, 0, 2, 4});
    CHECK(a6("2001:db8::1").embedded_ipv4() == std::nullopt);
    CHECK(Ipv6Address::all_nodes_link_local() == a6("ff02::1"));
    CHECK(Ipv6Address::all_routers_link_local() == a6("ff02::2"));
    CHECK(Ipv6Address::all_routers_site_local() == a6("ff05::2"));
}

TEST_CASE("ipv6: derived addresses") {
    // RFC 4291 appendix A: MAC 34-56-78-9A-BC-DE -> interface id 3656:78ff:fe9a:bcde (U/L bit flipped).
    MacAddress mac{0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde};
    CHECK(Ipv6Address::modified_eui64(mac) == 0x365678fffe9abcdeULL);
    CHECK(Ipv6Address::link_local_from_mac(mac) == a6("fe80::3656:78ff:fe9a:bcde"));
    CHECK(Ipv6Address::from_prefix64_and_mac(a6("2001:db8:1:2::"), mac) == a6("2001:db8:1:2:3656:78ff:fe9a:bcde"));
    // RFC 4291 2.7.1 example: 4037::01:800:200e:8c6c -> ff02::1:ff0e:8c6c
    CHECK(a6("4037::01:800:200e:8c6c").solicited_node_multicast() == a6("ff02::1:ff0e:8c6c"));
    // RFC 2464 7: ff02::1 -> 33:33:00:00:00:01
    CHECK(a6("ff02::1").multicast_mac() == MacAddress{0x33, 0x33, 0, 0, 0, 1});
    CHECK(a6("ff02::1:ff0e:8c6c").multicast_mac() == MacAddress{0x33, 0x33, 0xff, 0x0e, 0x8c, 0x6c});
}

TEST_CASE("ipv6: bit helpers") {
    static_assert(Ipv6Address::from_mask_length(0) == Ipv6Address{});
    static_assert(Ipv6Address::from_mask_length(128) == Ipv6Address::all_ones());
    static_assert(Ipv6Address::from_mask_length(64) == Ipv6Address::from_u64(~0ULL, 0));
    static_assert(Ipv6Address::from_mask_length(65) == Ipv6Address::from_u64(~0ULL, 1ULL << 63));
    static_assert(Ipv6Address::from_mask_length(1) == Ipv6Address::from_u64(1ULL << 63, 0));
    static_assert(Ipv6Address::from_mask_length(64).mask_length() == 64u);
    static_assert(Ipv6Address::from_mask_length(100).mask_length() == 100u);
    static_assert(!Ipv6Address::from_u64(~0ULL, 1).mask_length());
    CHECK(Ipv6Address::common_prefix_length(a6("2001:db8::1"), a6("2001:db8::2")) == 126);
    CHECK(Ipv6Address::common_prefix_length(a6("2001:db8::1"), a6("2001:db9::1")) == 31);
    CHECK(Ipv6Address::common_prefix_length(a6("::1"), a6("::1")) == 128);
    CHECK(Ipv6Address::common_prefix_length(a6("::"), a6("8000::")) == 0);
    CHECK(a6("2001:db8:1:2:3:4:5:6").masked(64) == a6("2001:db8:1:2::"));
    CHECK(a6("2001:db8:1:2:3:4:5:6").masked(32) == a6("2001:db8::"));
    CHECK(a6("2001:db8:1:2:3:4:5:6").matches(a6("2001:db8::"), 32));
    CHECK(!a6("2001:db9:1:2:3:4:5:6").matches(a6("2001:db8::"), 32));
    CHECK(a6("8000::").bit(0));
    CHECK(a6("::1").bit(127));
    CHECK(a6("::ffff:ffff:ffff:ffff").next() == a6("0:0:0:1::"));
    CHECK(a6("0:0:0:1::").prev() == a6("::ffff:ffff:ffff:ffff"));
    CHECK(Ipv6Address::all_ones().next() == Ipv6Address{});
    CHECK(a6("2001:db8::1").hextets() == Ipv6Address::Hextets{0x2001, 0xdb8, 0, 0, 0, 0, 0, 1});
}

TEST_CASE("ipv6 prefix") {
    auto p = *Ipv6Prefix::parse("2001:db8::/32");
    CHECK(p.network() == a6("2001:db8::"));
    CHECK(p.length() == 32);
    CHECK(p.to_string() == "2001:db8::/32");
    CHECK(std::format("{}", p) == "2001:db8::/32");
    CHECK(p.contains(a6("2001:db8:ffff::1")));
    CHECK(!p.contains(a6("2001:db9::1")));
    CHECK(p.contains(*Ipv6Prefix::parse("2001:db8:1::/48")));
    CHECK(p.last_address() == a6("2001:db8:ffff:ffff:ffff:ffff:ffff:ffff"));
    CHECK(Ipv6Prefix{a6("2001:db8:1:2:3::"), 48}.network() == a6("2001:db8:1::"));
    CHECK(Ipv6Prefix::parse("::/0") == Ipv6Prefix::default_route());
    CHECK(Ipv6Prefix::parse("::1/128") == Ipv6Prefix::host(Ipv6Address::loopback()));
    CHECK(Ipv6Prefix::parse("2001:db8::1/32").error().code == ParseErrc::host_bits_set);
    CHECK(Ipv6Prefix::parse("2001:db8::/129").error() == ParseError{ParseErrc::bad_prefix_length, 11});
    CHECK(Ipv6Prefix::parse("2001:db8::/ffff::").error().code == ParseErrc::bad_prefix_length);  // no mask form for v6
    CHECK(Ipv6Prefix::parse("2001:db8::").error().code == ParseErrc::bad_prefix_length);
    CHECK(Ipv6Prefix::aggregate(*Ipv6Prefix::parse("2001:db8::/33"), *Ipv6Prefix::parse("2001:db8:8000::/33")) == p);
    CHECK(Ipv6Prefix::common(*Ipv6Prefix::parse("2001:db8::/48"), *Ipv6Prefix::parse("2001:db8:ffff::/48")) == p);
    CHECK(p.child(true) == Ipv6Prefix::parse("2001:db8:8000::/33"));
    CHECK(p.parent() == Ipv6Prefix::parse("2001:db8::/31"));
}
