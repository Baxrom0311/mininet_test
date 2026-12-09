#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <format>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"

using namespace netlab::netaddr;

namespace {
Ipv4Address a4(const char* s) { return Ipv4Address::parse(s).value(); }
Ipv4Prefix p4(const char* s) { return Ipv4Prefix::parse(s).value(); }
}  // namespace

TEST_CASE("ipv4: strict dotted decimal") {
    CHECK(a4("0.0.0.0").value() == 0u);
    CHECK(a4("255.255.255.255").value() == 0xFFFFFFFFu);
    CHECK(a4("192.0.2.1") == Ipv4Address{192, 0, 2, 1});
    CHECK(a4("1.2.3.4").value() == 0x01020304u);
    CHECK(a4("10.0.0.1").bytes() == std::array<std::uint8_t, 4>{10, 0, 0, 1});
    CHECK(a4("10.20.30.40").octet(2) == 30);

    struct Case {
        const char* text;
        Errc code;
        std::uint32_t pos;
    };
    const Case bad[] = {
        {"", Errc::invalid_syntax, 0},
        {"192.0.2", Errc::truncated, 7},
        {"192.0.2.", Errc::invalid_syntax, 8},
        {"192.0.2.1.5", Errc::trailing_data, 9},
        {"192.0.2.256", Errc::out_of_range, 8},
        {"192.0.2.1000", Errc::out_of_range, 11},
        {"192.0.02.1", Errc::invalid_syntax, 6},  // leading zero (octal ambiguity)
        {"192.0.2.1 ", Errc::trailing_data, 9},
        {" 192.0.2.1", Errc::invalid_syntax, 0},
        {"192..2.1", Errc::invalid_syntax, 4},
        {"192.0.2.-1", Errc::invalid_syntax, 8},
        {"192.0.2.a", Errc::invalid_syntax, 8},
        {"0x7f.0.0.1", Errc::invalid_syntax, 1},
        {"192,0,2,1", Errc::invalid_syntax, 3},
        {"3232235777", Errc::out_of_range, 3},  // single integer form is not accepted
    };
    for (const auto& c : bad) {
        auto r = Ipv4Address::parse(c.text);
        REQUIRE_FALSE(r);
        CHECK(r.error().code == c.code);
        CHECK(r.error().pos == c.pos);
    }
}

TEST_CASE("ipv4: formatting and round trip") {
    CHECK(a4("192.0.2.1").to_string() == "192.0.2.1");
    CHECK(std::format("{}", a4("10.255.0.7")) == "10.255.0.7");
    CHECK(std::format("{}", Ipv4Address::broadcast()) == "255.255.255.255");
    CHECK(std::format("{}", Ipv4Address::unspecified()) == "0.0.0.0");
    for (std::uint32_t v : {0u, 1u, 0x7F000001u, 0xC0A80001u, 0xFFFFFFFFu, 0x01020304u, 0xE0000001u}) {
        const Ipv4Address a{v};
        CHECK(Ipv4Address::parse(a.to_chars().view()) == a);
    }
}

TEST_CASE("ipv4: classification") {
    CHECK(Ipv4Address::unspecified().is_unspecified());
    CHECK(a4("127.0.0.1").is_loopback());
    CHECK(a4("127.255.255.254").is_loopback());
    CHECK_FALSE(a4("128.0.0.1").is_loopback());
    CHECK(a4("224.0.0.1").is_multicast());
    CHECK(a4("239.255.255.255").is_multicast());
    CHECK_FALSE(a4("223.255.255.255").is_multicast());
    CHECK_FALSE(a4("240.0.0.1").is_multicast());
    CHECK(Ipv4Address::broadcast().is_limited_broadcast());
    CHECK(a4("169.254.1.1").is_link_local());
    CHECK_FALSE(a4("169.253.1.1").is_link_local());
    CHECK(a4("10.0.0.1").is_private());
    CHECK(a4("172.16.0.1").is_private());
    CHECK(a4("172.31.255.255").is_private());
    CHECK_FALSE(a4("172.32.0.1").is_private());
    CHECK_FALSE(a4("172.15.255.255").is_private());
    CHECK(a4("192.168.1.1").is_private());
    CHECK_FALSE(a4("192.169.1.1").is_private());
    CHECK(a4("192.0.2.1").is_documentation());
    CHECK(a4("198.51.100.9").is_documentation());
    CHECK(a4("203.0.113.200").is_documentation());
    CHECK_FALSE(a4("203.0.114.1").is_documentation());

    CHECK(a4("1.0.0.0").address_class() == Ipv4Class::a);
    CHECK(a4("127.255.255.255").address_class() == Ipv4Class::a);
    CHECK(a4("128.0.0.0").address_class() == Ipv4Class::b);
    CHECK(a4("191.255.255.255").address_class() == Ipv4Class::b);
    CHECK(a4("192.0.0.0").address_class() == Ipv4Class::c);
    CHECK(a4("223.255.255.255").address_class() == Ipv4Class::c);
    CHECK(a4("224.0.0.0").address_class() == Ipv4Class::d);
    CHECK(a4("240.0.0.0").address_class() == Ipv4Class::e);
    CHECK(a4("10.0.0.1").classful_prefix_length() == 8);
    CHECK(a4("172.16.0.1").classful_prefix_length() == 16);
    CHECK(a4("192.168.0.1").classful_prefix_length() == 24);
    CHECK(a4("224.0.0.1").classful_prefix_length() == 32);
}

TEST_CASE("ipv4 prefix: construction and derived addresses") {
    const Ipv4Prefix p{a4("10.1.2.3"), 24};  // host bits cleared
    CHECK(p.network() == a4("10.1.2.0"));
    CHECK(p.length() == 24);
    CHECK(p.mask() == a4("255.255.255.0"));
    CHECK(p.wildcard() == a4("0.0.0.255"));
    CHECK(p.broadcast() == a4("10.1.2.255"));
    CHECK(p.first_host() == a4("10.1.2.1"));
    CHECK(p.last_host() == a4("10.1.2.254"));
    CHECK(p.address_count() == 256);
    CHECK_FALSE(p.is_host());
    CHECK_FALSE(p.is_default());

    const Ipv4Prefix p31{a4("10.0.0.0"), 31};
    CHECK(p31.first_host() == a4("10.0.0.0"));
    CHECK(p31.last_host() == a4("10.0.0.1"));
    CHECK(p31.address_count() == 2);
    const Ipv4Prefix p32 = Ipv4Prefix::host(a4("10.0.0.9"));
    CHECK(p32.is_host());
    CHECK(p32.first_host() == a4("10.0.0.9"));
    CHECK(p32.last_host() == a4("10.0.0.9"));
    CHECK(p32.address_count() == 1);

    const Ipv4Prefix def = Ipv4Prefix::default_route();
    CHECK(def.is_default());
    CHECK(def.mask() == Ipv4Address::unspecified());
    CHECK(def.address_count() == (std::uint64_t{1} << 32));
    CHECK(def.contains(Ipv4Address::broadcast()));

    CHECK(Ipv4Prefix{a4("10.0.0.0"), 99}.length() == 32);  // clamped
    CHECK_FALSE(Ipv4Prefix::make(a4("10.0.0.0"), 33));
    CHECK(Ipv4Prefix::make(a4("10.0.0.0"), 32));
    CHECK_FALSE(Ipv4Prefix::make_exact(a4("10.0.0.1"), 24));
    CHECK(Ipv4Prefix::make_exact(a4("10.0.0.0"), 24));
}

TEST_CASE("ipv4 prefix: masks") {
    CHECK(Ipv4Prefix::mask_length(a4("255.255.255.0")) == 24u);
    CHECK(Ipv4Prefix::mask_length(a4("255.255.255.255")) == 32u);
    CHECK(Ipv4Prefix::mask_length(a4("0.0.0.0")) == 0u);
    CHECK(Ipv4Prefix::mask_length(a4("255.255.254.0")) == 23u);
    CHECK(Ipv4Prefix::mask_length(a4("128.0.0.0")) == 1u);
    CHECK_FALSE(Ipv4Prefix::mask_length(a4("255.0.255.0")));
    CHECK_FALSE(Ipv4Prefix::mask_length(a4("0.0.0.1")));
    CHECK_FALSE(Ipv4Prefix::mask_length(a4("255.255.255.1")));
    CHECK(Ipv4Prefix::from_mask(a4("10.1.2.3"), a4("255.255.0.0")) == Ipv4Prefix{a4("10.1.0.0"), 16});
    CHECK_FALSE(Ipv4Prefix::from_mask(a4("10.1.2.3"), a4("255.0.255.0")));
}

TEST_CASE("ipv4 prefix: text forms") {
    CHECK(p4("10.1.2.0/24") == Ipv4Prefix{a4("10.1.2.0"), 24});
    CHECK(p4("10.1.2.3/24") == Ipv4Prefix{a4("10.1.2.0"), 24});  // host bits dropped
    CHECK(p4("10.1.2.0/255.255.255.0") == Ipv4Prefix{a4("10.1.2.0"), 24});
    CHECK(p4("0.0.0.0/0").is_default());
    CHECK(p4("10.0.0.1/32").is_host());
    CHECK(Ipv4Prefix::parse_exact("10.1.2.0/24"));
    CHECK_FALSE(Ipv4Prefix::parse_exact("10.1.2.3/24"));
    CHECK(Ipv4Prefix::parse_exact("10.1.2.3/24").error().code == Errc::invalid_argument);

    CHECK(Ipv4Prefix::parse("10.1.2.0").error().code == Errc::truncated);
    CHECK(Ipv4Prefix::parse("10.1.2.0/").error().code == Errc::invalid_syntax);
    CHECK(Ipv4Prefix::parse("10.1.2.0/33").error().code == Errc::out_of_range);
    CHECK(Ipv4Prefix::parse("10.1.2.0/024").error().code == Errc::invalid_syntax);
    CHECK(Ipv4Prefix::parse("10.1.2.0/255.0.255.0").error().code == Errc::invalid_syntax);
    CHECK(Ipv4Prefix::parse("10.1.2.0/24/8").error().code == Errc::trailing_data);
    CHECK(Ipv4Prefix::parse("10.1.2.0 /24").error().code == Errc::invalid_syntax);
    CHECK(Ipv4Prefix::parse("10.1.2.0/24 ").error().code == Errc::trailing_data);
    CHECK(Ipv4Prefix::parse("/24").error().code == Errc::invalid_syntax);
    CHECK(Ipv4Prefix::parse("10.1.2.0/-1").error().code == Errc::invalid_syntax);

    CHECK(p4("10.1.2.3/24").to_string() == "10.1.2.0/24");
    CHECK(std::format("{}", p4("192.168.0.0/16")) == "192.168.0.0/16");
    CHECK(std::format("{}", Ipv4Prefix::default_route()) == "0.0.0.0/0");
    for (const char* s : {"0.0.0.0/0", "10.0.0.0/8", "172.16.0.0/12", "192.0.2.128/25", "198.51.100.7/32"}) {
        CHECK(p4(s).to_string() == s);
    }
}

TEST_CASE("ipv4 prefix: containment, aggregation and supernets") {
    const auto net = p4("10.1.2.0/24");
    CHECK(net.contains(a4("10.1.2.0")));
    CHECK(net.contains(a4("10.1.2.255")));
    CHECK_FALSE(net.contains(a4("10.1.3.0")));
    CHECK_FALSE(net.contains(a4("10.1.1.255")));
    CHECK(net.contains(p4("10.1.2.128/25")));
    CHECK(net.contains(net));
    CHECK_FALSE(net.contains(p4("10.1.0.0/16")));
    CHECK(p4("10.1.0.0/16").contains(net));
    CHECK(net.is_more_specific_than(p4("10.1.0.0/16")));
    CHECK_FALSE(net.is_more_specific_than(p4("10.9.0.0/24")));

    CHECK(net.parent() == p4("10.1.2.0/23"));
    CHECK(p4("10.1.3.0/24").parent() == p4("10.1.2.0/23"));
    CHECK_FALSE(Ipv4Prefix::default_route().parent());
    CHECK(net.sibling() == p4("10.1.3.0/24"));
    CHECK(p4("10.1.3.0/24").sibling() == net);
    CHECK(p4("128.0.0.0/1").sibling() == p4("0.0.0.0/1"));
    CHECK_FALSE(Ipv4Prefix::default_route().sibling());

    CHECK(Ipv4Prefix::aggregate(p4("10.0.0.0/24"), p4("10.0.1.0/24")) == p4("10.0.0.0/23"));
    CHECK(Ipv4Prefix::aggregate(p4("10.0.1.0/24"), p4("10.0.0.0/24")) == p4("10.0.0.0/23"));
    CHECK_FALSE(Ipv4Prefix::aggregate(p4("10.0.1.0/24"), p4("10.0.2.0/24")));  // adjacent, not siblings
    CHECK_FALSE(Ipv4Prefix::aggregate(p4("10.0.0.0/24"), p4("10.0.0.0/25")));  // different lengths
    CHECK_FALSE(Ipv4Prefix::aggregate(p4("10.0.0.0/24"), p4("10.0.0.0/24")));  // same prefix
    CHECK_FALSE(Ipv4Prefix::aggregate(p4("0.0.0.0/0"), p4("0.0.0.0/0")));
    CHECK(Ipv4Prefix::aggregate(p4("0.0.0.0/1"), p4("128.0.0.0/1")) == Ipv4Prefix::default_route());

    CHECK(Ipv4Prefix::supernet(p4("10.0.1.0/24"), p4("10.0.2.0/24")) == p4("10.0.0.0/22"));
    CHECK(Ipv4Prefix::supernet(p4("10.0.0.0/8"), p4("10.1.2.0/24")) == p4("10.0.0.0/8"));
    CHECK(Ipv4Prefix::supernet(p4("10.0.0.0/8"), p4("11.0.0.0/8")) == p4("10.0.0.0/7"));
    CHECK(Ipv4Prefix::supernet(p4("0.0.0.0/8"), p4("128.0.0.0/8")) == Ipv4Prefix::default_route());
    CHECK(Ipv4Prefix::supernet(net, net) == net);
}

TEST_CASE("ipv4 prefix: ordering is (network, length)") {
    std::vector<Ipv4Prefix> v = {p4("10.0.0.0/8"), p4("0.0.0.0/0"), p4("10.0.0.0/16"), p4("10.0.1.0/24"),
                                 p4("9.255.255.255/32"), p4("10.0.0.0/24"), p4("192.168.0.0/16")};
    std::sort(v.begin(), v.end());
    const std::vector<Ipv4Prefix> want = {p4("0.0.0.0/0"), p4("9.255.255.255/32"), p4("10.0.0.0/8"),
                                          p4("10.0.0.0/16"), p4("10.0.0.0/24"), p4("10.0.1.0/24"),
                                          p4("192.168.0.0/16")};
    CHECK(v == want);
    CHECK(p4("10.0.0.0/8") < p4("10.0.0.0/9"));
    CHECK(p4("10.0.0.0/9") < p4("10.0.1.0/24"));
    CHECK(p4("10.0.0.0/8") == Ipv4Prefix{a4("10.3.4.5"), 8});
}
