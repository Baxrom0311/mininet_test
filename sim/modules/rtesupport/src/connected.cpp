#include "netlab/rtesupport/connected.hpp"

#include <algorithm>

namespace netlab::rtesupport {

namespace {

// Spec 12: `IPC_DIRECTLY_CONNECTED_ADMIN_WEIGHT`.
constexpr std::int64_t kConnectedAdminWeight = 0;

std::size_t add_range(CommonRouteTable& table, std::int32_t index, const ip::AddressRange& range, bool manet) {
    std::size_t added = 0;
    const unsigned len = manet ? 32u : range.prefix.length();
    AddRequest req;
    req.prefix = Prefix::v4(netaddr::Ipv4Prefix{range.addr, len});
    req.next_hop = Address::v4(range.addr);
    req.port = PortInfo{index, 0};
    req.metric = 0;
    req.proto = routeproc_id(RouteProto::DirectlyConnected);
    req.admin_distance = kConnectedAdminWeight;
    if (table.add(req).outcome == AddOutcome::Created) ++added;
    if (len != 32) {
        AddRequest loc = req;
        loc.prefix = Prefix::v4(netaddr::Ipv4Prefix::host(range.addr));
        loc.proto = routeproc_id(RouteProto::Local);
        if (table.add(loc).outcome == AddOutcome::Created) {
            ++added;
            // The `Local` /32 route is not displayed in the exported table on a non-Juniper node.
            if (auto* e = const_cast<RouteEntry*>(table.find(loc.prefix))) e->set_flag(entry_flag::kDontDisplay);
        }
    }
    return added;
}

}  // namespace

IfaceView make_iface_view(const ip::IfaceTable& ifaces) {
    IfaceView v;
    v.local_network_lookup = [&ifaces](const Address& a) -> PortInfo {
        if (a.family != Family::Ipv4 || !a.valid()) return PortInfo{};
        const std::int32_t idx = ifaces.containing(a.a4);
        if (idx == ip::kIfaceInvalid) return PortInfo{};
        return PortInfo{idx, 0};
    };
    v.exists = [&ifaces](std::int32_t index) { return ifaces.valid(index); };
    v.unnumbered = [&ifaces](std::int32_t index) {
        return ifaces.valid(index) && (ifaces.at(index).unnumbered || !ifaces.at(index).has_address);
    };
    v.in_range = [&ifaces](std::int32_t index, const Address& a) {
        if (!ifaces.valid(index) || a.family != Family::Ipv4) return false;
        return ifaces.range_containing(index, a.a4) != nullptr;
    };
    return v;
}

bool node_ipv4_active(const ip::IfaceTable& ifaces) { return ifaces.first_loopback() != ip::kIfaceInvalid; }

std::uint32_t node_routing_protocol_mask(const ip::IfaceTable& ifaces, bool bgp_configured_on_node) {
    std::uint32_t mask = 0;
    for (const ip::Iface& f : ifaces.all()) mask |= f.routing_protocols;
    // BGP is special: the bit is also set unconditionally from the node-level configuration, not
    // only from an interface (spec 5.3).
    if (bgp_configured_on_node) mask |= rte_bit::bgp;
    return mask;
}

std::size_t insert_connected_routes_of(CommonRouteTable& table, const ip::IfaceTable& ifaces, std::int32_t index,
                                       bool manet) {
    if (!ifaces.valid(index)) return 0;
    const ip::Iface& f = ifaces.at(index);
    if (f.status == ip::IfaceStatus::Shutdown || !f.link_up || !f.has_address || f.unnumbered) return 0;
    std::size_t added = add_range(table, index, f.primary, manet);
    for (const ip::AddressRange& r : f.secondary) added += add_range(table, index, r, manet);
    return added;
}

std::size_t insert_connected_routes(CommonRouteTable& table, const ip::IfaceTable& ifaces, bool manet) {
    std::size_t added = 0;
    for (std::size_t k = 0; k < ifaces.size(); ++k) {
        added += insert_connected_routes_of(table, ifaces, static_cast<std::int32_t>(k), manet);
    }
    return added;
}

std::size_t withdraw_connected_routes_of(CommonRouteTable& table, const ip::IfaceTable& ifaces, std::int32_t index,
                                         bool manet) {
    if (!ifaces.valid(index)) return 0;
    const std::int32_t major = ifaces.at(index).addr_index;
    std::size_t removed = 0;
    // Each route is withdrawn through the ONE-NEXT-HOP entry point of spec 8.1, with the
    // interface's own address as the next hop -- exactly the hop the insert used -- and not
    // through the whole-route entry point of 8.2. The two write different statistics: 8.1 writes
    // `Number of Next Hop Updates` once and `Total Number of Updates` twice.
    auto withdraw = [&table, &removed](const Prefix& p, const Address& hop, RouteProto proto) {
        if (table.find(p) == nullptr) return;
        (void)table.entry_delete(p, hop, routeproc_id(proto));
        // A removal is only a removal when the entry really left: a connected route with a
        // backup from another protocol is promoted, not removed.
        if (table.find(p) == nullptr) ++removed;
    };
    // The routes of the physical interface AND of every sub-interface on it (spec 5.5).
    for (std::size_t k = 0; k < ifaces.size(); ++k) {
        const auto i = static_cast<std::int32_t>(k);
        const ip::Iface& f = ifaces.at(i);
        if (i != index && f.addr_index != major) continue;
        if (!f.has_address || f.unnumbered) continue;
        std::vector<ip::AddressRange> ranges;
        ranges.push_back(f.primary);
        for (const ip::AddressRange& r : f.secondary) ranges.push_back(r);
        for (const ip::AddressRange& r : ranges) {
            // The prefix must be built the way `add_range` built it: a MANET interface's
            // connected route is the /32, whatever the configured mask says.
            const unsigned len = manet ? 32u : r.prefix.length();
            const Prefix p = Prefix::v4(netaddr::Ipv4Prefix{r.addr, len});
            const Address hop = Address::v4(r.addr);
            withdraw(p, hop, RouteProto::DirectlyConnected);
            // The `Local` /32 exists only when the connected prefix was not itself a /32.
            if (len != 32) {
                withdraw(Prefix::v4(netaddr::Ipv4Prefix::host(r.addr)), hop, RouteProto::Local);
            }
        }
    }
    return removed;
}

void iface_link_event(CommonRouteTable& table, ip::IfaceTable& ifaces, std::int32_t index, bool up, bool manet) {
    if (!ifaces.valid(index)) return;
    const std::int32_t major = ifaces.at(index).addr_index;
    if (!up) {
        (void)withdraw_connected_routes_of(table, ifaces, index, manet);
        for (std::size_t k = 0; k < ifaces.size(); ++k) {
            const auto i = static_cast<std::int32_t>(k);
            if (i == index || ifaces.at(i).addr_index == major) ifaces.at(i).link_up = false;
        }
        return;
    }
    for (std::size_t k = 0; k < ifaces.size(); ++k) {
        const auto i = static_cast<std::int32_t>(k);
        if (i == index || ifaces.at(i).addr_index == major) ifaces.at(i).link_up = true;
    }
    for (std::size_t k = 0; k < ifaces.size(); ++k) {
        const auto i = static_cast<std::int32_t>(k);
        if (i == index || ifaces.at(i).addr_index == major) {
            (void)insert_connected_routes_of(table, ifaces, i, manet);
        }
    }
}

}  // namespace netlab::rtesupport
