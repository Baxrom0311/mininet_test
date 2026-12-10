#include "netlab/rtesupport/prefix.hpp"

namespace netlab::rtesupport {

netaddr::Ipv4Prefix classful_network(netaddr::Ipv4Address a) {
    return netaddr::Ipv4Prefix{a, a.classful_prefix_length()};
}

bool is_classful_network(netaddr::Ipv4Address a) {
    const unsigned len = a.classful_prefix_length();
    if (len == 32) return false;  // classes D and E have no network part
    return netaddr::Ipv4Prefix{a, len}.network() == a;
}

}  // namespace netlab::rtesupport
