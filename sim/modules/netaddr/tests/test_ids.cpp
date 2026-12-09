#include <catch2/catch_test_macros.hpp>

#include <format>

#include "netlab/netaddr/ids.hpp"

using namespace netlab::netaddr;

TEST_CASE("port: parse, ranges, format") {
    CHECK(Port::parse("0") == Port{0});
    CHECK(Port::parse("80") == Port{80});
    CHECK(Port::parse("65535") == Port{65535});
    CHECK(Port::parse("65536").error().code == Errc::out_of_range);
    CHECK(Port::parse("99999").error().code == Errc::out_of_range);
    CHECK(Port::parse("100000").error().code == Errc::out_of_range);
    CHECK(Port::parse("-1").error().code == Errc::invalid_syntax);
    CHECK(Port::parse("").error().code == Errc::invalid_syntax);
    CHECK(Port::parse("080").error().code == Errc::invalid_syntax);
    CHECK(Port::parse("80 ").error().code == Errc::trailing_data);
    CHECK(Port::parse("8o").error().code == Errc::trailing_data);
    CHECK(Port::parse("+80").error().code == Errc::invalid_syntax);

    CHECK(Port{80}.is_well_known());
    CHECK(Port{1023}.is_well_known());
    CHECK_FALSE(Port{1024}.is_well_known());
    CHECK(Port{1024}.is_registered());
    CHECK(Port{49151}.is_registered());
    CHECK_FALSE(Port{49152}.is_registered());
    CHECK(Port{49152}.is_dynamic());
    CHECK(Port{65535}.is_dynamic());

    CHECK(Port{443}.to_string() == "443");
    CHECK(std::format("{}", Port{65535}) == "65535");
    CHECK(std::format("{}", Port{0}) == "0");
    CHECK(ports::http == Port{80});
    CHECK(ports::bgp == Port{179});
    CHECK(ports::rip == Port{520});
    CHECK(ports::dns == Port{53});
    CHECK(Port{79} < Port{80});
    CHECK(Port{80} == Port::parse(Port{80}.to_chars().view()));
}

TEST_CASE("vlan id: 12-bit range and reserved values") {
    CHECK(VlanId::parse("1") == VlanId{1});
    CHECK(VlanId::parse("4094") == VlanId{4094});
    CHECK(VlanId::parse("4095")->is_reserved());
    CHECK(VlanId::parse("0")->is_null());
    CHECK(VlanId::parse("4096").error().code == Errc::out_of_range);
    CHECK(VlanId::parse("10000").error().code == Errc::out_of_range);
    CHECK(VlanId::parse("01").error().code == Errc::invalid_syntax);
    CHECK(VlanId::parse("").error().code == Errc::invalid_syntax);
    CHECK(VlanId::parse("1x").error().code == Errc::trailing_data);
    CHECK(VlanId::make(4095));
    CHECK_FALSE(VlanId::make(4096));
    CHECK_FALSE(VlanId::make(0x10000));
    CHECK(VlanId{4096}.value() == 0);  // constructor keeps the low 12 bits
    CHECK(VlanId{0x1FFF}.value() == 4095);
    CHECK(VlanId{1}.is_usable());
    CHECK(VlanId{4094}.is_usable());
    CHECK_FALSE(VlanId{0}.is_usable());
    CHECK_FALSE(VlanId{4095}.is_usable());
    CHECK(VlanId::default_id == 1);
    CHECK(std::format("{}", VlanId{100}) == "100");
    CHECK(VlanId{100}.to_string() == "100");
    CHECK(VlanId{2} < VlanId{10});
}

TEST_CASE("asn: asplain and asdot forms") {
    CHECK(Asn::parse("0") == Asn{0});
    CHECK(Asn::parse("65535") == Asn{65535});
    CHECK(Asn::parse("65536") == Asn{65536});
    CHECK(Asn::parse("4294967295") == Asn{4294967295u});
    CHECK(Asn::parse("4294967296").error().code == Errc::out_of_range);
    CHECK(Asn::parse("99999999999").error().code == Errc::out_of_range);
    CHECK(Asn::parse("1.0") == Asn{65536});
    CHECK(Asn::parse("1.10") == Asn{65546});
    CHECK(Asn::parse("0.1") == Asn{1});  // asdot+ for a 2-byte value
    CHECK(Asn::parse("65535.65535") == Asn{4294967295u});
    CHECK(Asn::parse("65536.0").error().code == Errc::out_of_range);
    CHECK(Asn::parse("1.65536").error().code == Errc::out_of_range);
    CHECK(Asn::parse("1.").error().code == Errc::invalid_syntax);
    CHECK(Asn::parse(".5").error().code == Errc::invalid_syntax);
    CHECK(Asn::parse("1.2.3").error().code == Errc::trailing_data);
    CHECK(Asn::parse("1.02").error().code == Errc::invalid_syntax);
    CHECK(Asn::parse("AS65000").error().code == Errc::invalid_syntax);
    CHECK(Asn::parse("65000 ").error().code == Errc::trailing_data);
    CHECK(Asn::parse("").error().code == Errc::invalid_syntax);

    CHECK(Asn{65546}.to_string() == "65546");
    CHECK(Asn{65546}.to_chars_asdot() == "1.10");
    CHECK(Asn{65535}.to_chars_asdot() == "65535");
    CHECK(Asn{65536}.to_chars_asdot() == "1.0");
    CHECK(Asn{4294967295u}.to_chars_asdot() == "65535.65535");
    CHECK(std::format("{}", Asn{65546}) == "65546");
    CHECK(std::format("{:d}", Asn{65546}) == "1.10");
    CHECK(std::format("{:d}", Asn{64512}) == "64512");

    CHECK(Asn{65535}.is_two_byte());
    CHECK_FALSE(Asn{65536}.is_two_byte());
    CHECK(Asn{65536}.is_four_byte_only());
    CHECK(Asn{65546}.high() == 1);
    CHECK(Asn{65546}.low() == 10);
    CHECK(Asn::as_trans() == Asn{23456});
    CHECK(Asn{64512}.is_private());
    CHECK(Asn{65534}.is_private());
    CHECK_FALSE(Asn{65535}.is_private());
    CHECK(Asn{65535}.is_reserved());
    CHECK(Asn{0}.is_reserved());
    CHECK(Asn{4294967295u}.is_reserved());
    CHECK(Asn{4200000000u}.is_private());
    CHECK(Asn{4294967294u}.is_private());
    CHECK_FALSE(Asn{4199999999u}.is_private());
    CHECK(Asn{64496}.is_documentation());
    CHECK(Asn{64511}.is_documentation());
    CHECK(Asn{65536}.is_documentation());
    CHECK(Asn{65551}.is_documentation());
    CHECK_FALSE(Asn{65552}.is_documentation());
    CHECK(Asn{1} < Asn{65536});
    for (std::uint32_t v : {0u, 1u, 65535u, 65536u, 65546u, 4294967295u}) {
        CHECK(Asn::parse(Asn{v}.to_chars().view()) == Asn{v});
        CHECK(Asn::parse(Asn{v}.to_chars_asdot().view()) == Asn{v});
    }
}

TEST_CASE("router id: dotted quad over 32 bits") {
    CHECK(RouterId::parse("1.1.1.1")->value() == 0x01010101u);
    CHECK(RouterId::parse("0.0.0.0")->is_unset());
    CHECK_FALSE(RouterId::parse("1.1.1.1")->is_unset());
    CHECK(RouterId::parse("1.1.1.1")->as_ipv4() == Ipv4Address{1, 1, 1, 1});
    CHECK(RouterId{Ipv4Address{10, 0, 0, 1}}.value() == 0x0A000001u);
    CHECK_FALSE(RouterId::parse("1.1.1"));
    CHECK_FALSE(RouterId::parse("1.1.1.256"));
    CHECK(RouterId{0x01010101u}.to_string() == "1.1.1.1");
    CHECK(std::format("{}", RouterId{0xC0A80001u}) == "192.168.0.1");
    CHECK(RouterId{1} < RouterId{2});
    CHECK(RouterId{0xFFFFFFFFu} > RouterId{0x7FFFFFFFu});
}

TEST_CASE("protocol constants") {
    CHECK(ethertype::ipv4 == 0x0800);
    CHECK(ethertype::arp == 0x0806);
    CHECK(ethertype::vlan == 0x8100);
    CHECK(ethertype::ipv6 == 0x86DD);
    CHECK(ipproto::icmp == 1);
    CHECK(ipproto::tcp == 6);
    CHECK(ipproto::udp == 17);
    CHECK(ipproto::icmpv6 == 58);
    CHECK(ipproto::ospf == 89);
}
