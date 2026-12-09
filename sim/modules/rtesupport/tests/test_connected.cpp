// Connected and local routes, interface up/down events and the node-wide protocol mask
// (spec sections 5 and 12; acceptance tests 8-11).
#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "netlab/rtesupport/connected.hpp"

using namespace netlab::rtesupport;
using netlab::netaddr::Ipv4Address;
using netlab::netaddr::Ipv4Prefix;

namespace {

Ipv4Address addr(std::string_view s) { return *Ipv4Address::parse(s); }

// A table plus an `ip::IfaceTable`, wired together the way the control-plane process does.
struct Harness {
    netlab::ip::IfaceTable ifaces;
    std::unique_ptr<CommonRouteTable> table;
    std::vector<std::pair<TableStat, double>> stats;

    Harness() {
        TableConfig cfg;
        cfg.node_name = "router";
        table = std::make_unique<CommonRouteTable>(cfg);
        table->set_stat_sink([this](TableStat s, double v) { stats.emplace_back(s, v); });
    }
    void wire() { table->set_iface_view(make_iface_view(ifaces)); }
    std::int32_t add_iface(std::string name, std::string_view a, unsigned len, std::int32_t row,
                           netlab::ip::IfaceStatus status = netlab::ip::IfaceStatus::Active,
                           bool unnumbered = false, std::uint32_t protos = 0) {
        netlab::ip::Iface f;
        f.name = std::move(name);
        f.primary.addr = addr(a);
        f.primary.prefix = Ipv4Prefix{addr(a), len};
        f.has_address = !unnumbered;
        f.unnumbered = unnumbered;
        f.status = status;
        f.addr_index = row;
        f.config_row = row;
        f.in_strm = row;
        f.out_strm = row;
        f.routing_protocols = protos;
        return ifaces.add(f);
    }
    std::size_t count(TableStat s) const {
        std::size_t n = 0;
        for (const auto& p : stats) {
            if (p.first == s) ++n;
        }
        return n;
    }
    double last(TableStat s) const {
        double v = -1;
        for (const auto& p : stats) {
            if (p.first == s) v = p.second;
        }
        return v;
    }
};

}  // namespace

TEST_CASE("acceptance 8: four /24 interfaces give eight entries and four addition samples") {
    Harness h;
    for (int i = 0; i < 4; ++i) {
        h.add_iface("IF" + std::to_string(i), "10.0." + std::to_string(i) + ".1", 24, i);
    }
    h.wire();
    REQUIRE(insert_connected_routes(*h.table, h.ifaces) == 8);
    REQUIRE(h.table->num_entries() == 8);
    // The table's own counter counts the `Local` routes, but their insertion writes no sample,
    // so the last `Size` sample is the one the fourth *connected* route wrote, with the fourth
    // `Local` route still to come: 7, not 8. The samples are 1, 3, 5, 7.
    REQUIRE(h.last(TableStat::Size) == 7);
    REQUIRE(h.count(TableStat::RouteAdditions) == 4);
    REQUIRE(h.count(TableStat::TotalUpdates) == 4);
    REQUIRE(h.count(TableStat::Size) == 4);
    // The /32 `Local` routes exist, are owned by protocol code 18 and are not displayed.
    const RouteEntry* local = h.table->find(Prefix::v4(Ipv4Prefix::host(addr("10.0.0.1"))));
    REQUIRE(local != nullptr);
    REQUIRE(proto_of(local->route_src_proto) == RouteProto::Local);
    REQUIRE(local->flag(entry_flag::kDontDisplay));
    const RouteEntry* conn = h.table->find(Prefix::v4(Ipv4Prefix{addr("10.0.0.0"), 24}));
    REQUIRE(conn != nullptr);
    REQUIRE(proto_of(conn->route_src_proto) == RouteProto::DirectlyConnected);
    REQUIRE(conn->admin_distance == 0);
    REQUIRE(conn->next_hop_list.front().route_metric == 0);
    REQUIRE(conn->next_hop_list.front().port.iface == 0);
}

TEST_CASE("acceptance 9: a link failure deletes two entries and a recovery re-adds them") {
    Harness h;
    for (int i = 0; i < 4; ++i) {
        h.add_iface("IF" + std::to_string(i), "10.0." + std::to_string(i) + ".1", 24, i);
    }
    h.wire();
    REQUIRE(insert_connected_routes(*h.table, h.ifaces) == 8);
    h.stats.clear();
    iface_link_event(*h.table, h.ifaces, 1, /*up=*/false);
    REQUIRE(h.count(TableStat::RouteDeletions) == 2);
    // Both routes go out through the one-next-hop entry point of spec 8.1, which writes
    // `Number of Next Hop Updates` once and `Total Number of Updates` TWICE per entry.
    REQUIRE(h.count(TableStat::NextHopUpdates) == 2);
    REQUIRE(h.count(TableStat::TotalUpdates) == 4);
    REQUIRE(h.table->num_entries() == 6);
    REQUIRE(h.last(TableStat::Size) == 6);
    h.stats.clear();
    iface_link_event(*h.table, h.ifaces, 1, /*up=*/true);
    REQUIRE(h.table->num_entries() == 8);
    // Again the `Local` route raises the counter silently, so the last sample is 7.
    REQUIRE(h.last(TableStat::Size) == 7);
    // Only the connected route of the pair writes an addition sample; the `Local` one is silent.
    REQUIRE(h.count(TableStat::RouteAdditions) == 1);
}

TEST_CASE("acceptance 10: a shutdown or unnumbered interface contributes nothing") {
    Harness h;
    h.add_iface("IF0", "10.0.0.1", 24, 0, netlab::ip::IfaceStatus::Shutdown);
    h.add_iface("IF1", "10.0.1.1", 24, 1, netlab::ip::IfaceStatus::Active, /*unnumbered=*/true);
    h.wire();
    REQUIRE(insert_connected_routes(*h.table, h.ifaces) == 0);
    REQUIRE(h.table->num_entries() == 0);
    // A failed link contributes nothing either.
    Harness g;
    const std::int32_t i0 = g.add_iface("IF0", "10.0.0.1", 24, 0);
    g.ifaces.at(i0).link_up = false;
    g.wire();
    REQUIRE(insert_connected_routes(*g.table, g.ifaces) == 0);
}

TEST_CASE("acceptance 11: a /32 interface address contributes exactly one entry") {
    Harness h;
    h.add_iface("IF0", "10.0.0.1", 32, 0);
    h.wire();
    REQUIRE(insert_connected_routes(*h.table, h.ifaces) == 1);
    REQUIRE(h.table->num_entries() == 1);
    const RouteEntry* e = h.table->find(Prefix::v4(Ipv4Prefix::host(addr("10.0.0.1"))));
    REQUIRE(e != nullptr);
    REQUIRE(proto_of(e->route_src_proto) == RouteProto::DirectlyConnected);
    // A MANET interface makes every connected prefix a /32, with the same consequence.
    Harness g;
    g.add_iface("IF0", "10.0.0.1", 24, 0);
    g.wire();
    REQUIRE(insert_connected_routes(*g.table, g.ifaces, /*manet=*/true) == 1);
    const Prefix manet_route = Prefix::v4(Ipv4Prefix::host(addr("10.0.0.1")));
    REQUIRE(g.table->find(manet_route) != nullptr);
    REQUIRE(proto_of(g.table->find(manet_route)->route_src_proto) == RouteProto::DirectlyConnected);
    // And the withdrawal must look for the same /32, under the same protocol: the configured /24
    // was never installed, and the /32 is Directly Connected, not Local.
    g.stats.clear();
    iface_link_event(*g.table, g.ifaces, 0, /*up=*/false, /*manet=*/true);
    REQUIRE(g.table->find(manet_route) == nullptr);
    REQUIRE(g.table->num_entries() == 0);
    REQUIRE(g.count(TableStat::RouteDeletions) == 1);
    REQUIRE(g.count(TableStat::NextHopUpdates) == 1);
    // One entry only: no `Local` route was inserted for a /32, so none is withdrawn either.
    REQUIRE(withdraw_connected_routes_of(*g.table, g.ifaces, 0, /*manet=*/true) == 0);
    // And the recovery brings exactly the one /32 back.
    iface_link_event(*g.table, g.ifaces, 0, /*up=*/true, /*manet=*/true);
    REQUIRE(g.table->num_entries() == 1);
    REQUIRE(g.table->find(manet_route) != nullptr);
}

TEST_CASE("spec 12: a withdrawal reports only the entries that really left the table") {
    Harness h;
    h.add_iface("IF0", "10.0.0.1", 24, 0);
    h.add_iface("IF1", "10.0.1.1", 24, 1);
    h.wire();
    REQUIRE(insert_connected_routes(*h.table, h.ifaces) == 4);
    // Another protocol holds a backup of IF1's connected network, so the withdrawal promotes it
    // instead of removing the entry.
    RouteInfo info;
    info.inet_install_proc = [](void*, CommonRouteTable& t, const Prefix& prefix) {
        AddRequest req;
        req.prefix = prefix;
        req.next_hop = Address::v4(addr("10.0.0.9"));
        req.port = PortInfo{0, 0};
        req.proto = routeproc_id(RouteProto::Ospf);
        req.admin_distance = 110;
        req.opt.indirect_next_hop = true;
        return t.add(req).ok;
    };
    h.table->set_route_info(routeproc_id(RouteProto::Ospf), info);
    AddRequest backup;
    backup.prefix = Prefix::v4(Ipv4Prefix{addr("10.0.1.0"), 24});
    backup.next_hop = Address::v4(addr("10.0.0.9"));
    backup.port = PortInfo{0, 0};
    backup.proto = routeproc_id(RouteProto::Ospf);
    backup.admin_distance = 110;
    backup.opt.indirect_next_hop = true;
    REQUIRE(h.table->add(backup).outcome == AddOutcome::Backed);
    // The connected /24 is promoted to OSPF and stays; only the `Local` /32 leaves.
    REQUIRE(withdraw_connected_routes_of(*h.table, h.ifaces, 1) == 1);
    const RouteEntry* promoted = h.table->find(backup.prefix);
    REQUIRE(promoted != nullptr);
    REQUIRE(proto_of(promoted->route_src_proto) == RouteProto::Ospf);
    REQUIRE(h.table->find(Prefix::v4(Ipv4Prefix::host(addr("10.0.1.1")))) == nullptr);
}

TEST_CASE("spec 12: a secondary address produces its own connected and local routes") {
    Harness h;
    const std::int32_t i0 = h.add_iface("IF0", "10.0.0.1", 24, 0);
    netlab::ip::AddressRange sec;
    sec.addr = addr("172.16.0.1");
    sec.prefix = Ipv4Prefix{addr("172.16.0.1"), 16};
    h.ifaces.at(i0).secondary.push_back(sec);
    h.wire();
    REQUIRE(insert_connected_routes(*h.table, h.ifaces) == 4);
    REQUIRE(h.table->find(Prefix::v4(Ipv4Prefix{addr("172.16.0.0"), 16})) != nullptr);
    REQUIRE(h.table->find(Prefix::v4(Ipv4Prefix::host(addr("172.16.0.1")))) != nullptr);
}

TEST_CASE("spec 5.5: a link failure takes the sub-interfaces of the same physical interface down") {
    Harness h;
    // Two records sharing `addr_index` 0 are sub-interfaces of one physical interface.
    h.add_iface("IF0.1", "10.0.0.1", 24, 0);
    h.add_iface("IF0.2", "10.0.1.1", 24, 0);
    h.add_iface("IF1", "10.0.2.1", 24, 1);
    h.wire();
    REQUIRE(insert_connected_routes(*h.table, h.ifaces) == 6);
    iface_link_event(*h.table, h.ifaces, 0, /*up=*/false);
    REQUIRE(h.table->num_entries() == 2);
    REQUIRE(h.table->find(Prefix::v4(Ipv4Prefix{addr("10.0.1.0"), 24})) == nullptr);
    REQUIRE(h.table->find(Prefix::v4(Ipv4Prefix{addr("10.0.2.0"), 24})) != nullptr);
    iface_link_event(*h.table, h.ifaces, 0, /*up=*/true);
    REQUIRE(h.table->num_entries() == 6);
}

TEST_CASE("spec 12: a failing link promotes another protocol's backup for the same prefix") {
    Harness h;
    h.add_iface("IF0", "10.0.0.1", 24, 0);
    h.add_iface("IF1", "10.0.1.1", 24, 1);
    h.wire();
    REQUIRE(insert_connected_routes(*h.table, h.ifaces) == 4);
    // OSPF offers the same prefix and sits in the connected entry's backup list.
    int calls = 0;
    RouteInfo info;
    info.table_handle = &calls;
    info.inet_install_proc = [](void* handle, CommonRouteTable& t, const Prefix& prefix) {
        ++*static_cast<int*>(handle);
        AddRequest req;
        req.prefix = prefix;
        req.next_hop = Address::v4(addr("10.0.1.9"));
        req.port = PortInfo{1, 0};
        req.metric = 4;
        req.proto = routeproc_id(RouteProto::Ospf);
        req.admin_distance = 110;
        return t.add(req).ok;
    };
    h.table->set_route_info(routeproc_id(RouteProto::Ospf), info);
    AddRequest ospf;
    ospf.prefix = Prefix::v4(Ipv4Prefix{addr("10.0.0.0"), 24});
    ospf.next_hop = Address::v4(addr("10.0.1.9"));
    ospf.port = PortInfo{1, 0};
    ospf.proto = routeproc_id(RouteProto::Ospf);
    ospf.admin_distance = 110;
    REQUIRE(h.table->add(ospf).outcome == AddOutcome::Backed);
    iface_link_event(*h.table, h.ifaces, 0, /*up=*/false);
    REQUIRE(calls == 1);
    const RouteEntry* e = h.table->find(ospf.prefix);
    REQUIRE(e != nullptr);
    REQUIRE(proto_of(e->route_src_proto) == RouteProto::Ospf);
}

TEST_CASE("spec 5.3: the node-wide routing-protocol mask ORs every interface") {
    Harness h;
    h.add_iface("IF0", "10.0.0.1", 24, 0, netlab::ip::IfaceStatus::Active, false, rte_bit::rip);
    h.add_iface("IF1", "10.0.1.1", 24, 1, netlab::ip::IfaceStatus::Active, false, rte_bit::ospf);
    h.add_iface("IF2", "10.0.2.1", 24, 2, netlab::ip::IfaceStatus::Active, false, rte_bit::ospf);
    REQUIRE(node_routing_protocol_mask(h.ifaces) == (rte_bit::rip | rte_bit::ospf));
    // BGP is set from the node-level configuration, independently of any interface.
    REQUIRE(node_routing_protocol_mask(h.ifaces, true) == (rte_bit::rip | rte_bit::ospf | rte_bit::bgp));
}

TEST_CASE("spec 6.2: IPv4 is active when the node has a loopback interface") {
    Harness h;
    h.add_iface("IF0", "10.0.0.1", 24, 0);
    REQUIRE_FALSE(node_ipv4_active(h.ifaces));
    h.add_iface("Loopback", "127.0.0.1", 32, 1, netlab::ip::IfaceStatus::Loopback);
    REQUIRE(node_ipv4_active(h.ifaces));
}

TEST_CASE("spec 7.1: the interface view answers the four questions the table asks") {
    Harness h;
    h.add_iface("IF0", "10.0.0.1", 24, 0);
    h.add_iface("IF1", "10.0.1.1", 24, 1, netlab::ip::IfaceStatus::Active, /*unnumbered=*/true);
    const IfaceView v = make_iface_view(h.ifaces);
    REQUIRE(v.exists(0));
    REQUIRE_FALSE(v.exists(9));
    REQUIRE_FALSE(v.unnumbered(0));
    REQUIRE(v.unnumbered(1));
    REQUIRE(v.in_range(0, Address::v4(addr("10.0.0.9"))));
    REQUIRE_FALSE(v.in_range(0, Address::v4(addr("10.0.1.9"))));
    REQUIRE(v.local_network_lookup(Address::v4(addr("10.0.0.9"))).iface == 0);
    REQUIRE_FALSE(v.local_network_lookup(Address::v4(addr("203.0.113.9"))).defined());
}
