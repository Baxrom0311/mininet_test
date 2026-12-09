#include "netlab/netaddr/ids.hpp"

namespace netlab::netaddr {
namespace {

static_assert(Port::parse("65535") == Port{65535});
static_assert(!Port::parse("65536"));
static_assert(!Port::parse("-1"));
static_assert(Port{80}.is_well_known());
static_assert(VlanId::parse("4094")->is_usable());
static_assert(VlanId::parse("4095")->is_reserved());
static_assert(!VlanId::parse("4096"));
static_assert(Asn::parse("65536") == Asn{65536});
static_assert(Asn::parse("1.0") == Asn{65536});
static_assert(Asn::parse("1.10") == Asn{65546});
static_assert(!Asn::parse("65536.1"));
static_assert(!Asn::parse("4294967296"));
static_assert(Asn{65546}.to_chars_asdot() == "1.10");
static_assert(Asn{65546}.to_chars() == "65546");
static_assert(Asn{64512}.is_private() && Asn{23456} == Asn::as_trans());
static_assert(RouterId::parse("1.1.1.1")->value() == 0x01010101u);

}  // namespace
}  // namespace netlab::netaddr
