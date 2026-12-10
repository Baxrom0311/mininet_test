#pragma once
// The node's multicast address registration list (spec 4.2): one record per
// (group, interface, application port). It answers "is this node a member of G on interface i",
// which is the only multicast filter in the model -- IP multicast rides Ethernet BROADCAST
// frames (spec 5.2), so every station sees every frame and the filtering happens here.
#include <cstdint>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/multicast/types.hpp"

namespace netlab::multicast {

struct McastAddrInfo {
    netaddr::Ipv4Address group{};
    std::int32_t intf = kNoPort;  // kNoPort (-1) stored = "every interface"
    std::int32_t port = kNoPort;  // the application's port, or -1 for "any"
    bool operator==(const McastAddrInfo&) const = default;
};

// Append-ordered and linearly searched, exactly as the model's list is: the order is observable
// through `all()` and through which record a deregistration removes.
class McastAddrList {
public:
    enum class RegisterResult : std::uint8_t {
        Added,
        NotMulticast,  // the address is not class D: refused
        AlreadyKnown,  // the asymmetric lookup below already found a match
    };

    // Appends `(group, intf, port)` only if `get(group, intf, port)` finds nothing. Note that
    // the guard is the asymmetric lookup, not an equality test: registering (G, i, -1) when
    // (G, i, 5) is already present adds nothing, because a queried port of -1 matches any
    // stored port (spec 4.2).
    RegisterResult register_addr(netaddr::Ipv4Address group, std::int32_t intf, std::int32_t port);
    // Removes the FIRST matching record. With `port == kNoPort` it matches on
    // (address, interface) only. Returns false when nothing matched (the model prints a major
    // ODB warning and does nothing).
    bool deregister(netaddr::Ipv4Address group, std::int32_t intf, std::int32_t port);

    // The asymmetric lookup: the ports are equal OR the QUERIED port is -1; and the interfaces
    // are equal OR the STORED interface is -1; and the addresses are equal.
    const McastAddrInfo* get(netaddr::Ipv4Address group, std::int32_t intf, std::int32_t port) const;
    // "Is this node a member?" and the same question with a wildcard port.
    bool accept(netaddr::Ipv4Address group, std::int32_t intf, std::int32_t port) const {
        return get(group, intf, port) != nullptr;
    }
    bool dest_is_local(netaddr::Ipv4Address group, std::int32_t intf) const {
        return get(group, intf, kNoPort) != nullptr;
    }

    const std::vector<McastAddrInfo>& all() const { return list_; }
    std::size_t size() const { return list_.size(); }
    void clear() { list_.clear(); }

private:
    std::vector<McastAddrInfo> list_;
};

}  // namespace netlab::multicast
