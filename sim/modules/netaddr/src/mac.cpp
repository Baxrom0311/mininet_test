#include "netlab/netaddr/mac.hpp"

// Compile-time self checks: the whole type is constexpr, so these run in every build.
namespace netlab::netaddr {
namespace {

constexpr MacAddress k_sample{0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E};
static_assert(MacAddress::parse("00:1a:2b:3c:4d:5e") == k_sample);
static_assert(MacAddress::parse("00-1A-2B-3C-4D-5E") == k_sample);
static_assert(MacAddress::parse("001a.2b3c.4d5e") == k_sample);
static_assert(MacAddress::parse("001A2B3C4D5E") == k_sample);
static_assert(!MacAddress::parse("00:1a:2b:3c:4d"));
static_assert(!MacAddress::parse("00:1a-2b:3c:4d:5e"));
static_assert(k_sample.to_chars() == "00:1a:2b:3c:4d:5e");
static_assert(k_sample.to_chars(MacAddress::Style::cisco) == "001a.2b3c.4d5e");
static_assert(k_sample.to_uint64() == 0x001A2B3C4D5EULL);
static_assert(MacAddress::from_uint64(0x001A2B3C4D5EULL) == k_sample);
static_assert(MacAddress::broadcast().is_broadcast() && MacAddress::broadcast().is_multicast());
static_assert(k_sample.is_unicast() && k_sample.is_universally_administered());
static_assert(k_sample.oui() == 0x001A2B);

}  // namespace
}  // namespace netlab::netaddr
