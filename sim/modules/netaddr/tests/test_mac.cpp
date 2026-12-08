#include <catch2/catch_test_macros.hpp>
#include <format>

#include "netlab/netaddr/mac.hpp"

using namespace netlab::netaddr;

TEST_CASE("mac: parse all accepted forms") {
    const MacAddress want{0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e};
    CHECK(MacAddress::parse("00:1a:2b:3c:4d:5e") == want);
    CHECK(MacAddress::parse("00:1A:2B:3C:4D:5E") == want);
    CHECK(MacAddress::parse("00-1a-2b-3c-4d-5e") == want);
    CHECK(MacAddress::parse("001a.2b3c.4d5e") == want);
    CHECK(MacAddress::parse("001a2b3c4d5e") == want);
}

TEST_CASE("mac: strict rejections carry offsets") {
    auto e = [](std::string_view s) { return MacAddress::parse(s).error(); };
    CHECK(e("").code == ParseErrc::empty);
    CHECK(e("00:1a:2b:3c:4d") == ParseError{ParseErrc::too_short, 14});
    CHECK(e("00:1a:2b:3c:4d:5e:6f").code == ParseErrc::too_long);
    CHECK(e("00:1a-2b:3c:4d:5e") == ParseError{ParseErrc::bad_separator, 5});  // mixed separators
    CHECK(e("0:1a:2b:3c:4d:5e") == ParseError{ParseErrc::invalid_character, 1});  // group too short: ':' where a hex digit must be
    CHECK(e("00:1g:2b:3c:4d:5e") == ParseError{ParseErrc::invalid_character, 4});
    CHECK(e(" 00:1a:2b:3c:4d:5e") == ParseError{ParseErrc::invalid_character, 0});
    CHECK(e("00:1a:2b:3c:4d:5e ") == ParseError{ParseErrc::too_long, 17});
    CHECK(e("00:1a:2b:3c:4d:5") == ParseError{ParseErrc::too_short, 16});
    CHECK(e("001a.2b3c.4d5") == ParseError{ParseErrc::too_short, 13});
    CHECK(e("001a2b3c4d5") == ParseError{ParseErrc::too_short, 11});
    CHECK(e("001a2b3c4d5e00") == ParseError{ParseErrc::too_long, 12});
    CHECK(e("001a.2b3c:4d5e") == ParseError{ParseErrc::bad_separator, 9});
    CHECK(e("001a2b3c4d5g") == ParseError{ParseErrc::invalid_character, 11});
}

TEST_CASE("mac: formatting") {
    MacAddress m{0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e};
    CHECK(m.to_string() == "00:1a:2b:3c:4d:5e");
    CHECK(m.to_string('-', true) == "00-1A-2B-3C-4D-5E");
    CHECK(m.to_string('.') == "001a.2b3c.4d5e");
    CHECK(m.to_string('\0') == "001a2b3c4d5e");
    CHECK(std::format("{}", m) == "00:1a:2b:3c:4d:5e");
    CHECK(std::format("{:-X}", m) == "00-1A-2B-3C-4D-5E");
    CHECK(std::format("{:.}", m) == "001a.2b3c.4d5e");
    CHECK(std::format("{:b}", m) == "001a2b3c4d5e");
    // Round trip through every form.
    for (auto s : {m.to_string(), m.to_string('-'), m.to_string('.'), m.to_string('\0')}) CHECK(MacAddress::parse(s) == m);
}

TEST_CASE("mac: classification bits and OUI") {
    static_assert(MacAddress::broadcast().is_broadcast());
    static_assert(MacAddress::broadcast().is_multicast());
    static_assert(!MacAddress{0x00, 0x1a, 0x2b, 0, 0, 0}.is_multicast());
    static_assert(MacAddress{0x01, 0x00, 0x5e, 0x00, 0x00, 0x01}.is_multicast());
    static_assert(MacAddress{0x01, 0x00, 0x5e, 0x00, 0x00, 0x01}.is_ipv4_multicast_group());
    static_assert(!MacAddress{0x01, 0x00, 0x5e, 0x80, 0x00, 0x01}.is_ipv4_multicast_group());
    static_assert(MacAddress{0x33, 0x33, 0, 0, 0, 1}.is_ipv6_multicast_group());
    static_assert(MacAddress{0x02, 0x42, 0xac, 0x11, 0x00, 0x02}.is_locally_administered());
    static_assert(MacAddress{0x00, 0x1a, 0x2b, 0, 0, 0}.is_universally_administered());
    static_assert(MacAddress{0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e}.oui() == 0x001a2b);
    static_assert(MacAddress{0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e}.nic() == 0x3c4d5e);
    static_assert(MacAddress::zero().is_zero());
    static_assert(MacAddress::from_uint64(0x001a2b3c4d5eULL) == MacAddress{0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e});
    static_assert(MacAddress{0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e}.to_uint64() == 0x001a2b3c4d5eULL);
    // from_uint64 ignores the top 16 bits
    CHECK(MacAddress::from_uint64(0xffff001a2b3c4d5eULL).to_uint64() == 0x001a2b3c4d5eULL);
}
