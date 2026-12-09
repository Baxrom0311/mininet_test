#include "netlab/multicast/registry.hpp"

namespace netlab::multicast {

const McastAddrInfo* McastAddrList::get(netaddr::Ipv4Address group, std::int32_t intf, std::int32_t port) const {
    for (const McastAddrInfo& e : list_) {
        if (e.group != group) continue;
        const bool port_ok = e.port == port || port == kNoPort;
        const bool intf_ok = e.intf == intf || e.intf == kNoPort;
        if (port_ok && intf_ok) return &e;
    }
    return nullptr;
}

McastAddrList::RegisterResult McastAddrList::register_addr(netaddr::Ipv4Address group, std::int32_t intf,
                                                           std::int32_t port) {
    if (!is_group(group)) return RegisterResult::NotMulticast;
    if (get(group, intf, port) != nullptr) return RegisterResult::AlreadyKnown;
    list_.push_back(McastAddrInfo{group, intf, port});
    return RegisterResult::Added;
}

bool McastAddrList::deregister(netaddr::Ipv4Address group, std::int32_t intf, std::int32_t port) {
    for (auto it = list_.begin(); it != list_.end(); ++it) {
        if (it->group != group) continue;
        if (it->intf != intf) continue;
        if (port != kNoPort && it->port != port) continue;
        list_.erase(it);
        return true;
    }
    return false;
}

}  // namespace netlab::multicast
