#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <format>
#include <vector>

#include "netlab/netaddr/ipv6.hpp"

using namespace netlab::netaddr;

namespace {
Ipv6Address a6(const char* s) {
    auto r = Ipv6Address::parse(s);
    REQUIRE(r);
    return *r;
}
Ipv6Prefix p6(const char* s) {
    auto r = Ipv6Prefix::parse(s);
    REQUIRE(r);
    return *r;
}
Ipv6Address g(std::uint16_t a, std::uint16_t b, std::uint16_t c, std::uint16_t d, std::uint16_t e, std::uint16_t f,
              std::uint16_t h, std::uint16_t i) {
    return Ipv6Address::from_groups({a, b, c, d, e, f, h, i});
}
}  // namespace

TEST_CASE("ipv6: RFC 4291 text forms are accepted") {
    const Ipv6Address doc1{0x20010db800000000ULL, 1};
    CHECK(a6("2001:db8::1") == doc1);
    CHECK(a6("2001:DB8::1") == doc1);
    CHECK(a6("2001:0db8:0000:0000:0000:0000:0000:0001") == doc1);
    CHECK(a6("2001:0DB8:0:0:0:0:0:1") == doc1);
    CHECK(a6("2001:db8:0:0:0::1") == doc1);
    CHECK(a6("::") == Ipv6Address::unspecified());
    CHECK(a6("::1") == Ipv6Address::loopback());
    CHECK(a6("0:0:0:0:0:0:0:1") == Ipv6Address::loopback());
    CHECK(a6("1::") == g(1, 0, 0, 0, 0, 0, 0, 0));
    CHECK(a6("1::8") == g(1, 0, 0, 0, 0, 0, 0, 8));
    CHECK(a6("::8") == g(0, 0, 0, 0, 0, 0, 0, 8));
    CHECK(a6("1:2:3:4:5:6:7:8") == g(1, 2, 3, 4, 5, 6, 7, 8));
    CHECK(a6("1:2:3:4:5:6:7::") == g(1, 2, 3, 4, 5, 6, 7, 0));
    CHECK(a6("::2:3:4:5:6:7:8") == g(0, 2, 3, 4, 5, 6, 7, 8));
    CHECK(a6("ff02::1") == Ipv6Address::all_nodes_link_local());
    CHECK(a6("ff02::2") == Ipv6Address::all_routers_link_local());
    // Embedded IPv4 forms stand for the last two groups.
    CHECK(a6("::ffff:192.0.2.128") == Ipv6Address::ipv4_mapped(Ipv4Address{192, 0, 2, 128}));
    CHECK(a6("::ffff:192.0.2.128") == g(0, 0, 0, 0, 0, 0xffff, 0xc000, 0x0280));
    CHECK(a6("::192.0.2.128") == g(0, 0, 0, 0, 0, 0, 0xc000, 0x0280));
    CHECK(a6("64:ff9b::192.0.2.33") == g(0x64, 0xff9b, 0, 0, 0, 0, 0xc000, 0x0221));
    CHECK(a6("1:2:3:4:5:6:192.0.2.1") == g(1, 2, 3, 4, 5, 6, 0xc000, 0x0201));
}

TEST_CASE("ipv6: hostile text is rejected") {
    for (const char* s : {"", ":", ":::", "::::", "1:2:3:4:5:6:7:8:9", "1::2::3", "12345::1", "1:2:3:4:5:6:7",
                          "1:2:3:4:5:6:7:8::", "::1.2.3", "1:2:3:4:5:6:7:1.2.3.4", "fe80::1%eth0",
                          "1:2:3:4:5:6:7:8 ", " ::1", "[::1]", "::g", "1::2:", "1:::2", ":1::", "1:2:3:4:5:6:7:8:",
                          "::1::", "1.2.3.4", "::ffff:1.2.3.256", "::ffff:1.2.3", "2001:db8::1/64", "-::1",
                          "1:2:3:4:5:6::1.2.3.4", "::ffff:01.2.3.4", "0x1::1"}) {
        auto r = Ipv6Address::parse(s);
        CHECK_FALSE(r);
    }
    CHECK(Ipv6Address::parse("1::2::3").error().code == Errc::invalid_syntax);
    CHECK(Ipv6Address::parse("1::2::3").error().pos == 4);
    CHECK(Ipv6Address::parse("12345::1").error().code == Errc::invalid_syntax);
    CHECK(Ipv6Address::parse("1:2:3:4:5:6:7").error().code == Errc::truncated);
    CHECK(Ipv6Address::parse("fe80::1%eth0").error().code == Errc::trailing_data);
    CHECK(Ipv6Address::parse("fe80::1%eth0").error().pos == 7);
    CHECK(Ipv6Address::parse("1:2:3:4:5:6:7:8:9").error().code == Errc::invalid_syntax);  // ninth group
    CHECK(Ipv6Address::parse("1:2:3:4:5:6:7:8:9").error().pos == 16);
    CHECK(Ipv6Address::parse("1:2:3:4:5:6:7:8 9").error().code == Errc::trailing_data);
    CHECK(Ipv6Address::parse("").error().code == Errc::truncated);
}

TEST_CASE("ipv6: RFC 5952 canonical output") {
    // 4.1 leading zeros dropped, 4.2.1 longest run compressed, 4.2.2 never for one group,
    // 4.2.3 first run wins a tie, 4.3 lowercase.
    CHECK(a6("2001:0db8:0000:0000:0000:0000:0000:0001").to_string() == "2001:db8::1");
    CHECK(a6("2001:db8:0:0:1:0:0:1").to_string() == "2001:db8::1:0:0:1");
    CHECK(a6("2001:0:0:1:0:0:0:1").to_string() == "2001:0:0:1::1");
    CHECK(a6("2001:db8:0:1:1:1:1:1").to_string() == "2001:db8:0:1:1:1:1:1");
    CHECK(a6("2001:DB8::ABCD").to_string() == "2001:db8::abcd");
    CHECK(a6("1:0:0:2:0:0:3:4").to_string() == "1::2:0:0:3:4");
    CHECK(a6("1:0:0:0:0:0:0:0").to_string() == "1::");
    CHECK(a6("0:0:0:0:0:0:0:1").to_string() == "::1");
    CHECK(a6("0:0:0:0:0:0:0:0").to_string() == "::");
    CHECK(a6("2001:db8:0:0:0:0:1:0").to_string() == "2001:db8::1:0");
    CHECK(a6("2001:db8::").to_string() == "2001:db8::");
    CHECK(a6("1:2:3:4:5:6:7:8").to_string() == "1:2:3:4:5:6:7:8");
    CHECK(a6("ff02::1").to_string() == "ff02::1");
    CHECK(a6("::ffff:192.0.2.128").to_string() == "::ffff:192.0.2.128");
    CHECK(a6("::192.0.2.128").to_string() == "::c000:280");  // IPv4-compatible form is deprecated; printed as hex
    CHECK(std::format("{}", Ipv6Address::loopback()) == "::1");
    CHECK(std::format("{}", a6("FE80::0000:1")) == "fe80::1");
}

TEST_CASE("ipv6: text round trip over structured samples") {
    std::vector<Ipv6Address> samples;
    for (unsigned zeros = 0; zeros < 8; ++zeros) {
        for (unsigned start = 0; start + zeros <= 8; ++start) {
            Ipv6Address::Groups gr{};
            for (unsigned i = 0; i < 8; ++i) gr[i] = static_cast<std::uint16_t>(0x1000 + i);
            for (unsigned i = start; i < start + zeros; ++i) gr[i] = 0;
            samples.push_back(Ipv6Address::from_groups(gr));
        }
    }
    samples.push_back(Ipv6Address::ipv4_mapped(Ipv4Address{1, 2, 3, 4}));
    samples.push_back(Ipv6Address::ipv4_mapped(Ipv4Address{0, 0, 0, 0}));
    samples.push_back(Ipv6Address::ipv4_mapped(Ipv4Address{255, 255, 255, 255}));
    for (const auto& a : samples) {
        auto back = Ipv6Address::parse(a.to_chars().view());
        REQUIRE(back);
        CHECK(*back == a);
    }
}

TEST_CASE("ipv6: classification and derived addresses") {
    CHECK(Ipv6Address::unspecified().is_unspecified());
    CHECK(Ipv6Address::loopback().is_loopback());
    CHECK(a6("ff02::1").is_multicast());
    CHECK(a6("ff02::1").multicast_scope() == 2);
    CHECK(a6("ff05::2").multicast_scope() == 5);
    CHECK(a6("ff0e::1").multicast_scope() == 0xe);
    CHECK(a6("fe80::1").is_link_local());
    CHECK(a6("febf::1").is_link_local());
    CHECK_FALSE(a6("fec0::1").is_link_local());
    CHECK(a6("fc00::1").is_unique_local());
    CHECK(a6("fd12:3456::1").is_unique_local());
    CHECK_FALSE(a6("fe00::1").is_unique_local());
    CHECK(a6("2001:db8::1").is_global_unicast());
    CHECK(a6("2001:db8::1").is_documentation());
    CHECK_FALSE(a6("2001:db9::1").is_documentation());
    CHECK_FALSE(a6("fe80::1").is_global_unicast());
    CHECK_FALSE(a6("::ffff:1.2.3.4").is_global_unicast());
    CHECK(a6("::ffff:1.2.3.4").is_ipv4_mapped());
    CHECK(a6("::ffff:1.2.3.4").to_ipv4_mapped() == Ipv4Address{1, 2, 3, 4});
    CHECK_FALSE(a6("::1.2.3.4").is_ipv4_mapped());
    CHECK_FALSE(a6("2001:db8::1").to_ipv4_mapped());

    CHECK(a6("2001:db8::1").hi() == 0x20010db800000000ULL);
    CHECK(a6("2001:db8::1").lo() == 1);
    CHECK(a6("1:2:3:4:5:6:7:8").group(6) == 7);
    CHECK(a6("1:2:3:4:5:6:7:8").groups() == Ipv6Address::Groups{1, 2, 3, 4, 5, 6, 7, 8});

    // RFC 4291 appendix A: modified EUI-64 from a MAC; the U/L bit is inverted.
    const MacAddress mac{0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E};
    CHECK(Ipv6Address::interface_id_from_mac(mac) == 0x021a2bfffe3c4d5eULL);
    CHECK(Ipv6Address::link_local_from_mac(mac) == a6("fe80::21a:2bff:fe3c:4d5e"));
    CHECK(Ipv6Address::from_mac(a6("2001:db8:1:2::"), mac) == a6("2001:db8:1:2:21a:2bff:fe3c:4d5e"));
    CHECK(Ipv6Address::interface_id_from_mac(MacAddress{0x02, 0, 0, 0, 0, 1}) == 0x000000fffe000001ULL);
    // RFC 4291 2.7.1 solicited-node example.
    CHECK(Ipv6Address::solicited_node(a6("4037::01:800:200e:8c6c")) == a6("ff02::1:ff0e:8c6c"));
}

TEST_CASE("ipv6: total order is byte order") {
    std::vector<Ipv6Address> v = {a6("ff02::1"), a6("2001:db8::1"), a6("::1"), a6("::"), a6("1::"),
                                  a6("2001:db8::2"), a6("::ffff:1.2.3.4")};
    std::sort(v.begin(), v.end());
    const std::vector<Ipv6Address> want = {a6("::"), a6("::1"), a6("::ffff:1.2.3.4"), a6("1::"), a6("2001:db8::1"),
                                           a6("2001:db8::2"), a6("ff02::1")};
    CHECK(v == want);
    CHECK((a6("::1") <=> a6("::1")) == std::strong_ordering::equal);
}

TEST_CASE("ipv6 prefix: construction, text and containment") {
    const auto doc = p6("2001:db8::/32");
    CHECK(doc.network() == a6("2001:db8::"));
    CHECK(doc.length() == 32);
    CHECK(doc.contains(a6("2001:db8::1")));
    CHECK(doc.contains(a6("2001:db8:ffff:ffff:ffff:ffff:ffff:ffff")));
    CHECK_FALSE(doc.contains(a6("2001:db9::")));
    CHECK(doc.contains(p6("2001:db8:1::/48")));
    CHECK_FALSE(p6("2001:db8:1::/48").contains(doc));
    CHECK(p6("2001:db8::1/64").network() == a6("2001:db8::"));  // host bits cleared
    CHECK(p6("2001:db8::1/64").to_string() == "2001:db8::/64");
    CHECK(Ipv6Prefix::parse_exact("2001:db8::/64"));
    CHECK_FALSE(Ipv6Prefix::parse_exact("2001:db8::1/64"));
    CHECK(p6("::/0").is_default());
    CHECK(p6("::/0").contains(a6("ff02::1")));
    CHECK(p6("::1/128").is_host());
    CHECK(Ipv6Prefix::host(a6("::1")) == p6("::1/128"));
    CHECK(Ipv6Prefix{a6("2001:db8::"), 200}.length() == 128);  // clamped
    CHECK_FALSE(Ipv6Prefix::make(a6("::"), 129));
    CHECK_FALSE(Ipv6Prefix::make_exact(a6("2001:db8::1"), 64));

    CHECK_FALSE(Ipv6Prefix::parse("2001:db8::/129"));
    CHECK_FALSE(Ipv6Prefix::parse("2001:db8::"));
    CHECK_FALSE(Ipv6Prefix::parse("2001:db8::/"));
    CHECK_FALSE(Ipv6Prefix::parse("2001:db8::/064"));
    CHECK_FALSE(Ipv6Prefix::parse("2001:db8::/64/1"));
    CHECK_FALSE(Ipv6Prefix::parse("2001:db8:: /64"));
    CHECK(Ipv6Prefix::parse("2001:db8::/129").error().code == Errc::out_of_range);
    CHECK(Ipv6Prefix::parse("2001:db8::").error().code == Errc::truncated);

    CHECK(p6("2001:db8::/64").mask() == a6("ffff:ffff:ffff:ffff::"));
    CHECK(p6("2001:db8::/65").mask() == a6("ffff:ffff:ffff:ffff:8000::"));
    CHECK(p6("::/0").mask() == Ipv6Address::unspecified());
    CHECK(p6("::/128").mask() == a6("ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff"));
    CHECK(p6("2001:db8::/64").last_address() == a6("2001:db8::ffff:ffff:ffff:ffff"));
    CHECK(p6("2001:db8::/32").last_address() == a6("2001:db8:ffff:ffff:ffff:ffff:ffff:ffff"));
    CHECK(std::format("{}", p6("2001:DB8:0:0::/48")) == "2001:db8::/48");
}

TEST_CASE("ipv6 prefix: tree relations across the 64-bit boundary") {
    CHECK(p6("2001:db8::/32").sibling() == p6("2001:db9::/32"));
    CHECK(p6("2001:db9::/32").parent() == p6("2001:db8::/31"));
    CHECK(p6("::/65").sibling() == p6("0:0:0:0:8000::/65"));
    CHECK(p6("0:0:0:0:8000::/65").sibling() == p6("::/65"));
    CHECK(p6("::/64").sibling() == p6("0:0:0:1::/64"));
    CHECK(p6("::1/128").sibling() == p6("::/128"));
    CHECK(p6("8000::/1").sibling() == p6("::/1"));
    CHECK_FALSE(p6("::/0").sibling());
    CHECK_FALSE(p6("::/0").parent());

    CHECK(Ipv6Prefix::aggregate(p6("2001:db8::/33"), p6("2001:db8:8000::/33")) == p6("2001:db8::/32"));
    CHECK(Ipv6Prefix::aggregate(p6("2001:db8::/64"), p6("2001:db8:0:1::/64")) == p6("2001:db8::/63"));
    CHECK_FALSE(Ipv6Prefix::aggregate(p6("2001:db8:0:1::/64"), p6("2001:db8:0:2::/64")));
    CHECK_FALSE(Ipv6Prefix::aggregate(p6("2001:db8::/32"), p6("2001:db8::/33")));
    CHECK(Ipv6Prefix::aggregate(p6("::/1"), p6("8000::/1")) == Ipv6Prefix::default_route());

    CHECK(Ipv6Prefix::supernet(p6("2001:db8::/32"), p6("2001:db9::/32")) == p6("2001:db8::/31"));
    CHECK(Ipv6Prefix::supernet(p6("2001:db8::/32"), p6("2001:db8:1::/48")) == p6("2001:db8::/32"));
    CHECK(Ipv6Prefix::supernet(p6("2001:db8::1/128"), p6("2001:db8::2/128")) == p6("2001:db8::/126"));
    CHECK(Ipv6Prefix::supernet(p6("::/8"), p6("8000::/8")) == Ipv6Prefix::default_route());

    CHECK(Ipv6Prefix::common_prefix_length(a6("2001:db8::1"), a6("2001:db8::2")) == 126);
    CHECK(Ipv6Prefix::common_prefix_length(a6("2001:db8::1"), a6("2001:db8::1")) == 128);
    CHECK(Ipv6Prefix::common_prefix_length(a6("::"), a6("8000::")) == 0);
    CHECK(Ipv6Prefix::common_prefix_length(a6("2001:db8::"), a6("2001:db9::")) == 31);
    CHECK(Ipv6Prefix::common_prefix_length(a6("::"), a6("::1")) == 127);
    CHECK(Ipv6Prefix::common_prefix_length(a6("::"), a6("0:0:0:0:8000::")) == 64);
}

TEST_CASE("ipv6 prefix: ordering is (network, length)") {
    std::vector<Ipv6Prefix> v = {p6("2001:db8::/32"), p6("::/0"), p6("2001:db8::/48"), p6("2001:db8:1::/48"),
                                 p6("::1/128"), p6("2001:db8::/64")};
    std::sort(v.begin(), v.end());
    const std::vector<Ipv6Prefix> want = {p6("::/0"), p6("::1/128"), p6("2001:db8::/32"), p6("2001:db8::/48"),
                                          p6("2001:db8::/64"), p6("2001:db8:1::/48")};
    CHECK(v == want);
}
