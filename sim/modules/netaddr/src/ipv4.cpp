#include "netlab/netaddr/ipv4.hpp"

namespace netlab::netaddr {
namespace {

static_assert(Ipv4Address::parse("192.0.2.1") == Ipv4Address{192, 0, 2, 1});
static_assert(Ipv4Address{192, 0, 2, 1}.value() == 0xC0000201u);
static_assert(Ipv4Address{192, 0, 2, 1}.to_chars() == "192.0.2.1");
static_assert(!Ipv4Address::parse("192.0.2"));
static_assert(!Ipv4Address::parse("192.0.2.256"));
static_assert(!Ipv4Address::parse("192.0.02.1"));
static_assert(Ipv4Address::parse("0.0.0.0")->is_unspecified());

constexpr Ipv4Prefix k_net{Ipv4Address{10, 1, 2, 3}, 24};
static_assert(k_net.network() == Ipv4Address{10, 1, 2, 0});
static_assert(k_net.mask() == Ipv4Address{255, 255, 255, 0});
static_assert(k_net.broadcast() == Ipv4Address{10, 1, 2, 255});
static_assert(k_net.contains(Ipv4Address{10, 1, 2, 77}));
static_assert(!k_net.contains(Ipv4Address{10, 1, 3, 0}));
static_assert(Ipv4Prefix::parse("10.1.2.0/255.255.255.0") == k_net);
static_assert(!Ipv4Prefix::parse("10.1.2.0/255.0.255.0"));
static_assert(Ipv4Prefix::parse("10.1.2.3/24") == k_net);
static_assert(!Ipv4Prefix::parse_exact("10.1.2.3/24"));
static_assert(k_net.to_chars() == "10.1.2.0/24");
static_assert(Ipv4Prefix::aggregate(Ipv4Prefix::parse("10.0.0.0/24").value(),
                                    Ipv4Prefix::parse("10.0.1.0/24").value()) ==
              Ipv4Prefix::parse("10.0.0.0/23").value());
static_assert(!Ipv4Prefix::aggregate(Ipv4Prefix::parse("10.0.1.0/24").value(),
                                     Ipv4Prefix::parse("10.0.2.0/24").value()));
static_assert(Ipv4Prefix::supernet(Ipv4Prefix::parse("10.0.1.0/24").value(),
                                   Ipv4Prefix::parse("10.0.2.0/24").value()) ==
              Ipv4Prefix::parse("10.0.0.0/22").value());

}  // namespace
}  // namespace netlab::netaddr
