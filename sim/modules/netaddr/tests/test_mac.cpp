#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <format>
#include <vector>

#include "netlab/netaddr/mac.hpp"

using namespace netlab::netaddr;

namespace {
constexpr MacAddress k_mac{0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E};
}

TEST_CASE("mac: every accepted text form parses to the same address") {
    for (const char* s : {"00:1a:2b:3c:4d:5e", "00:1A:2B:3C:4D:5E", "00-1a-2b-3c-4d-5e", "00-1A-2b-3C-4d-5E",
                          "001a.2b3c.4d5e", "001A.2B3C.4D5E", "001a2b3c4d5e", "001A2B3C4D5E"}) {
        auto r = MacAddress::parse(s);
        REQUIRE(r);
        CHECK(*r == k_mac);
    }
}

TEST_CASE("mac: hostile text is rejected with a position") {
    struct Case {
        const char* text;
        Errc code;
    };
    const Case cases[] = {
        {"", Errc::truncated},
        {"00:1a:2b:3c:4d", Errc::invalid_syntax},  // 14 chars: matches no accepted shape
        {"00:1a:2b:3c:4d:", Errc::invalid_syntax},
        {"00:1a:2b:3c:4d:5", Errc::invalid_syntax},
        {"00:1a:2b:3c:4d:5e:6f", Errc::trailing_data},
        {"00:1a-2b:3c:4d:5e", Errc::invalid_syntax},  // mixed separators
        {"00:1a:2b:3c:4d:5g", Errc::invalid_syntax},
        {"001a.2b3c.4d5", Errc::invalid_syntax},
        {"001a2b3c4d5", Errc::truncated},
        {"001a:2b3c:4d5e", Errc::invalid_syntax},
        {"00 1a 2b 3c 4d 5e", Errc::invalid_syntax},
        {"0:1a:2b:3c:4d:5e", Errc::invalid_syntax},
        {" 001a2b3c4d5e", Errc::invalid_syntax},
        {"001a2b3c4d5e ", Errc::invalid_syntax},
        {"zz1a2b3c4d5e", Errc::invalid_syntax},
    };
    for (const auto& c : cases) {
        auto r = MacAddress::parse(c.text);
        REQUIRE_FALSE(r);
        CHECK(r.error().code == c.code);
    }
    auto bad = MacAddress::parse("00:1a:2b:3c:4d:5g");
    REQUIRE_FALSE(bad);
    CHECK(bad.error().pos == 16);
}

TEST_CASE("mac: formatting styles and std::format specs") {
    CHECK(k_mac.to_string() == "00:1a:2b:3c:4d:5e");
    CHECK(k_mac.to_string(MacAddress::Style::colon_upper) == "00:1A:2B:3C:4D:5E");
    CHECK(k_mac.to_string(MacAddress::Style::dash) == "00-1a-2b-3c-4d-5e");
    CHECK(k_mac.to_string(MacAddress::Style::dash_upper) == "00-1A-2B-3C-4D-5E");
    CHECK(k_mac.to_string(MacAddress::Style::cisco) == "001a.2b3c.4d5e");
    CHECK(k_mac.to_string(MacAddress::Style::bare) == "001a2b3c4d5e");
    CHECK(std::format("{}", k_mac) == "00:1a:2b:3c:4d:5e");
    CHECK(std::format("{:C}", k_mac) == "00:1A:2B:3C:4D:5E");
    CHECK(std::format("{:d}", k_mac) == "00-1a-2b-3c-4d-5e");
    CHECK(std::format("{:D}", k_mac) == "00-1A-2B-3C-4D-5E");
    CHECK(std::format("{:.}", k_mac) == "001a.2b3c.4d5e");
    CHECK(std::format("{:b}", k_mac) == "001a2b3c4d5e");
    CHECK(std::format("{}", MacAddress::zero()) == "00:00:00:00:00:00");
    CHECK(std::format("{}", MacAddress::broadcast()) == "ff:ff:ff:ff:ff:ff");
}

TEST_CASE("mac: text round trip for every style") {
    const MacAddress samples[] = {k_mac, MacAddress::zero(), MacAddress::broadcast(),
                                  MacAddress{0x01, 0x00, 0x5E, 0x7F, 0xFF, 0xFA},
                                  MacAddress{0x02, 0x42, 0xAC, 0x11, 0x00, 0x02}};
    for (const auto& m : samples) {
        for (auto st : {MacAddress::Style::colon, MacAddress::Style::colon_upper, MacAddress::Style::dash,
                        MacAddress::Style::dash_upper, MacAddress::Style::cisco, MacAddress::Style::bare}) {
            auto back = MacAddress::parse(m.to_chars(st).view());
            REQUIRE(back);
            CHECK(*back == m);
        }
    }
}

TEST_CASE("mac: address classification bits") {
    CHECK(MacAddress::broadcast().is_broadcast());
    CHECK(MacAddress::broadcast().is_multicast());
    CHECK_FALSE(MacAddress::broadcast().is_unicast());
    CHECK(MacAddress::zero().is_zero());
    CHECK_FALSE(k_mac.is_zero());

    const MacAddress ipv4_mcast{0x01, 0x00, 0x5E, 0x00, 0x00, 0x01};  // 224.0.0.1 group address
    CHECK(ipv4_mcast.is_multicast());
    CHECK_FALSE(ipv4_mcast.is_broadcast());
    CHECK(ipv4_mcast.is_universally_administered());

    const MacAddress ipv6_mcast{0x33, 0x33, 0x00, 0x00, 0x00, 0x01};
    CHECK(ipv6_mcast.is_multicast());
    CHECK(ipv6_mcast.is_locally_administered());  // 0x33 has the U/L bit set

    const MacAddress local{0x02, 0x42, 0xAC, 0x11, 0x00, 0x02};  // typical container MAC
    CHECK(local.is_unicast());
    CHECK(local.is_locally_administered());

    CHECK(k_mac.is_unicast());
    CHECK(k_mac.is_universally_administered());
    CHECK(k_mac.oui() == 0x001A2Bu);
    CHECK(k_mac.nic_specific() == 0x3C4D5Eu);
}

TEST_CASE("mac: integer conversions") {
    CHECK(k_mac.to_uint64() == 0x001A2B3C4D5EULL);
    CHECK(MacAddress::from_uint64(0x001A2B3C4D5EULL) == k_mac);
    // Only the low 48 bits count.
    CHECK(MacAddress::from_uint64(0xFFFF001A2B3C4D5EULL) == k_mac);
    CHECK(MacAddress::broadcast().to_uint64() == 0xFFFFFFFFFFFFULL);
    const MacAddress::Bytes b{1, 2, 3, 4, 5, 6};
    CHECK(MacAddress{b}.bytes() == b);
}

TEST_CASE("mac: total order is big-endian byte order") {
    std::vector<MacAddress> v = {MacAddress::broadcast(), k_mac, MacAddress::zero(),
                                 MacAddress{0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5F},
                                 MacAddress{0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5D}, MacAddress{0x80, 0, 0, 0, 0, 0}};
    std::sort(v.begin(), v.end());
    CHECK(v[0] == MacAddress::zero());
    CHECK(v[1] == MacAddress{0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5D});
    CHECK(v[2] == k_mac);
    CHECK(v[3] == MacAddress{0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5F});
    CHECK(v[4] == MacAddress{0x80, 0, 0, 0, 0, 0});
    CHECK(v[5] == MacAddress::broadcast());
    CHECK(k_mac < MacAddress::broadcast());
    CHECK(MacAddress::zero() <= MacAddress::zero());
    CHECK((k_mac <=> k_mac) == std::strong_ordering::equal);
}
