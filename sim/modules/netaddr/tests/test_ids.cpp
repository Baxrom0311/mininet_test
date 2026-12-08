#include <catch2/catch_test_macros.hpp>
#include <format>

#include "netlab/netaddr/ids.hpp"

using namespace netlab::netaddr;

TEST_CASE("port") {
    CHECK(Port::parse("80") == Port{80});
    CHECK(Port::parse("0") == Port{0});
    CHECK(Port::parse("65535") == Port{65535});
    CHECK(Port::parse("65536").error().code == ParseErrc::out_of_range);
    CHECK(Port::parse("080").error().code == ParseErrc::invalid_character);
    CHECK(Port::parse("-1").error().code == ParseErrc::invalid_character);
    CHECK(Port::parse("8o").error() == ParseError{ParseErrc::invalid_character, 1});
    CHECK(Port::parse("").error().code == ParseErrc::empty);
    CHECK(Port{80}.to_string() == "80");
    CHECK(std::format("{:>5}", Port{80}) == "   80");
    static_assert(Port{80}.is_well_known());
    static_assert(Port{1024}.is_registered());
    static_assert(Port{49152}.is_dynamic());
    static_assert(ports::http == Port{80});
    static_assert(ports::bgp.value() == 179);
    static_assert(Port{1} < Port{2});
}

TEST_CASE("vlan id") {
    CHECK(VlanId::parse("100") == VlanId{100});
    CHECK(VlanId::parse("4095") == VlanId{4095});
    CHECK(VlanId::parse("4096").error().code == ParseErrc::out_of_range);
    CHECK(VlanId{0x1fff}.value() == 0x0fff);  // truncated to 12 bits
    static_assert(VlanId{0}.is_null());
    static_assert(VlanId{4095}.is_reserved());
    static_assert(VlanId{1}.is_usable());
    static_assert(VlanId{4094}.is_usable());
    static_assert(!VlanId{0}.is_usable());
    static_assert(!VlanId{4095}.is_usable());
    CHECK(std::format("{}", VlanId{7}) == "7");
}

TEST_CASE("asn") {
    CHECK(Asn::parse("65000") == Asn{65000});
    CHECK(Asn::parse("4294967295") == Asn{0xffffffffu});
    CHECK(Asn::parse("4294967296").error().code == ParseErrc::out_of_range);
    CHECK(Asn::parse("1.10") == Asn{65546});  // asdot
    CHECK(Asn::parse("0.65000") == Asn{65000});
    CHECK(Asn::parse("65535.65535") == Asn{0xffffffffu});
    CHECK(Asn::parse("65536.1").error().code == ParseErrc::out_of_range);
    CHECK(Asn::parse("1.65536").error() == ParseError{ParseErrc::out_of_range, 2});
    CHECK(Asn::parse("1.").error().code == ParseErrc::empty);
    CHECK(Asn::parse(".1").error().code == ParseErrc::empty);
    CHECK(Asn::parse("1.2.3").error().code == ParseErrc::invalid_character);
    CHECK(Asn::parse("").error().code == ParseErrc::empty);
    CHECK(Asn{65546}.to_string() == "65546");
    CHECK(Asn{65546}.to_asdot_string() == "1.10");
    CHECK(Asn{65000}.to_asdot_string() == "0.65000");
    CHECK(std::format("{}", Asn{65546}) == "65546");
    CHECK(std::format("{:d}", Asn{65546}) == "1.10");
    static_assert(Asn{65000}.is_private());
    static_assert(Asn{4200000000u}.is_private());
    static_assert(!Asn{64511}.is_private());
    static_assert(Asn{64511}.is_documentation());
    static_assert(Asn{65000}.is_2byte());
    static_assert(Asn{70000}.is_4byte_only());
    static_assert(Asn{0}.is_reserved());
    static_assert(Asn::as_trans == 23456);
    static_assert(Asn{65546}.high() == 1 && Asn{65546}.low() == 10);
}

TEST_CASE("router id") {
    CHECK(RouterId::parse("1.1.1.1") == RouterId{0x01010101u});
    CHECK(RouterId::parse("1.1.1").error().code == ParseErrc::too_short);
    CHECK(RouterId{Ipv4Address{10, 0, 0, 1}}.to_string() == "10.0.0.1");
    CHECK(RouterId{Ipv4Address{10, 0, 0, 1}}.as_ipv4() == Ipv4Address{10, 0, 0, 1});
    CHECK(std::format("{}", RouterId{0x01010101u}) == "1.1.1.1");
    static_assert(RouterId{}.is_unassigned());
    static_assert(RouterId{1} < RouterId{2});
}
