#include "netlab/ip/iface.hpp"

namespace netlab::ip {

std::int32_t IfaceTable::add(Iface i) {
    const auto index = static_cast<std::int32_t>(ifaces_.size());
    const bool loopback = i.status == IfaceStatus::Loopback;
    ifaces_.push_back(std::move(i));
    if (loopback && first_loopback_ == kIfaceInvalid) first_loopback_ = index;
    return index;
}

std::int32_t IfaceTable::by_in_stream(std::int32_t strm) const {
    if (strm == kPortNumInvalid) return kIfaceInvalid;
    for (std::size_t k = 0; k < ifaces_.size(); ++k) {
        if (ifaces_[k].in_strm == strm) return static_cast<std::int32_t>(k);
    }
    return kIfaceInvalid;
}

std::int32_t IfaceTable::by_out_stream(std::int32_t strm) const {
    if (strm == kPortNumInvalid) return kIfaceInvalid;
    for (std::size_t k = 0; k < ifaces_.size(); ++k) {
        if (ifaces_[k].out_strm == strm) return static_cast<std::int32_t>(k);
    }
    return kIfaceInvalid;
}

std::int32_t IfaceTable::by_address(netaddr::Ipv4Address a) const {
    if (a.is_unspecified()) return kIfaceInvalid;
    for (std::size_t k = 0; k < ifaces_.size(); ++k) {
        const Iface& f = ifaces_[k];
        if (!f.has_address) continue;
        if (f.primary.addr == a) return static_cast<std::int32_t>(k);
        for (const AddressRange& r : f.secondary) {
            if (r.addr == a) return static_cast<std::int32_t>(k);
        }
    }
    return kIfaceInvalid;
}

std::int32_t IfaceTable::containing(netaddr::Ipv4Address a) const {
    std::int32_t loopback_hit = kIfaceInvalid;
    for (std::size_t k = 0; k < ifaces_.size(); ++k) {
        const Iface& f = ifaces_[k];
        if (!f.has_address || f.status == IfaceStatus::Shutdown) continue;
        bool hit = f.primary.contains(a);
        if (!hit) {
            for (const AddressRange& r : f.secondary) {
                if (r.contains(a)) {
                    hit = true;
                    break;
                }
            }
        }
        if (!hit) continue;
        if (f.is_loopback()) {
            if (loopback_hit == kIfaceInvalid) loopback_hit = static_cast<std::int32_t>(k);
            continue;
        }
        return static_cast<std::int32_t>(k);
    }
    return loopback_hit;
}

const AddressRange* IfaceTable::range_containing(std::int32_t index, netaddr::Ipv4Address a) const {
    if (!valid(index)) return nullptr;
    const Iface& f = ifaces_[static_cast<std::size_t>(index)];
    if (!f.has_address) return nullptr;
    if (f.primary.contains(a)) return &f.primary;
    for (const AddressRange& r : f.secondary) {
        if (r.contains(a)) return &r;
    }
    return nullptr;
}

bool IfaceTable::is_local_subnet_broadcast(netaddr::Ipv4Address a) const {
    for (const Iface& f : ifaces_) {
        if (!f.has_address) continue;
        if (f.primary.is_subnet_broadcast(a)) return true;
        for (const AddressRange& r : f.secondary) {
            if (r.is_subnet_broadcast(a)) return true;
        }
    }
    return false;
}

}  // namespace netlab::ip
