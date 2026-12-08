#include "netlab/netaddr/ipv6.hpp"

namespace netlab::netaddr {
namespace {

static_assert(Ipv6Address::parse("::") == Ipv6Address{});
static_assert(Ipv6Address::parse("::1") == Ipv6Address::loopback());
static_assert(Ipv6Address::parse("2001:db8::1") == Ipv6Address{0x20010db800000000ULL, 1});
static_assert(Ipv6Address::parse("2001:0DB8:0000:0000:0000:0000:0000:0001") == Ipv6Address{0x20010db800000000ULL, 1});
static_assert(Ipv6Address::parse("::ffff:192.0.2.128") == Ipv6Address::ipv4_mapped(Ipv4Address{192, 0, 2, 128}));
static_assert(!Ipv6Address::parse("1::2::3"));
static_assert(!Ipv6Address::parse(":::"));
static_assert(!Ipv6Address::parse("12345::"));
static_assert(!Ipv6Address::parse("1:2:3:4:5:6:7:8:9"));
static_assert(!Ipv6Address::parse("fe80::1%eth0"));
static_assert(Ipv6Address{0x20010db800000000ULL, 1}.to_chars() == "2001:db8::1");
static_assert(Ipv6Address::parse("2001:db8:0:0:1:0:0:1")->to_chars() == "2001:db8::1:0:0:1");
static_assert(Ipv6Address::parse("2001:db8:0:1:1:1:1:1")->to_chars() == "2001:db8:0:1:1:1:1:1");
static_assert(Ipv6Address::parse("::ffff:192.0.2.128")->to_chars() == "::ffff:192.0.2.128");
static_assert(Ipv6Address::link_local_from_mac(MacAddress{0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E}).to_chars() ==
              "fe80::21a:2bff:fe3c:4d5e");
static_assert(Ipv6Prefix::parse("2001:db8::/32")->contains(Ipv6Address{0x20010db8dead0000ULL, 7}));
static_assert(Ipv6Prefix::parse("2001:db8::1/64")->to_chars() == "2001:db8::/64");
static_assert(!Ipv6Prefix::parse("2001:db8::/129"));

}  // namespace
}  // namespace netlab::netaddr
