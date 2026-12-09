// Convergence on a real topology with hand-computed routing tables and hand-computed convergence
// times, and a failure/recovery scenario, all driven through the routing core's process models.
#include <algorithm>
#include <map>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "dvnet.hpp"
#include "rtefix.hpp"

using namespace netlab::rtesupport;
using namespace netlab::rtesupport::testing;

namespace {

// The line topology of `dvnet.hpp`: node i has LAN 10.i.0.0/24 and is joined to node i+1 by
// 172.16.i.0/24 with node i at .1 and node i+1 at .2. Every advertisement crosses one link in
// `d` seconds and is processed without delay, so node i installs node j's LAN at |i-j| * d with
// metric |i-j|.
constexpr int kNodes = 5;
constexpr double kLinkDelaySec = 0.001;

struct Expected {
    std::string prefix;
    RouteProto proto;
    std::int64_t distance;
    std::int64_t metric;
    std::string next_hop;
    std::int32_t iface;
};

// The table node i must hold once the scenario has converged, written out by hand.
std::vector<Expected> expected_table(int i) {
    std::vector<Expected> out;
    const std::string lan = DvScenario::lan(i).to_string();
    const std::string lan_addr = DvScenario::lan_addr(i).to_string();
    out.push_back({lan, RouteProto::DirectlyConnected, 0, 0, lan_addr, 0});
    out.push_back({lan_addr + "/32", RouteProto::Local, 0, 0, lan_addr, 0});
    if (i > 0) {
        const std::string link = netlab::netaddr::Ipv4Prefix{DvScenario::link_addr(i - 1, 2), 24}.to_string();
        const std::string me = DvScenario::link_addr(i - 1, 2).to_string();
        out.push_back({link, RouteProto::DirectlyConnected, 0, 0, me, 1});
        out.push_back({me + "/32", RouteProto::Local, 0, 0, me, 1});
    }
    if (i + 1 < kNodes) {
        const std::int32_t up = static_cast<std::int32_t>(DvScenario::up_index(i));
        const std::string link = netlab::netaddr::Ipv4Prefix{DvScenario::link_addr(i, 1), 24}.to_string();
        const std::string me = DvScenario::link_addr(i, 1).to_string();
        out.push_back({link, RouteProto::DirectlyConnected, 0, 0, me, up});
        out.push_back({me + "/32", RouteProto::Local, 0, 0, me, up});
    }
    for (int j = 0; j < kNodes; ++j) {
        if (j == i) continue;
        const std::int64_t metric = std::abs(i - j);
        const bool downwards = j < i;
        const std::string hop = downwards ? DvScenario::link_addr(i - 1, 1).to_string()
                                          : DvScenario::link_addr(i, 2).to_string();
        const std::int32_t iface = downwards ? 1 : static_cast<std::int32_t>(DvScenario::up_index(i));
        out.push_back({DvScenario::lan(j).to_string(), RouteProto::Rip, 120, metric, hop, iface});
    }
    return out;
}

}  // namespace

TEST_CASE("convergence on a five-node line: the hand-computed tables and times") {
    NetworkConfig cfg;
    cfg.seed = 7;
    DvScenario s(kNodes, netlab::SimTime::from_seconds(kLinkDelaySec), cfg, /*with_second_protocol=*/false);
    s.run(1.0);

    for (int i = 0; i < kNodes; ++i) {
        INFO("node " << i);
        RoutingCore* core = s.core(i);
        REQUIRE(core != nullptr);
        const std::vector<Expected> want = expected_table(i);
        REQUIRE(core->table.num_entries() == want.size());
        for (const Expected& e : want) {
            INFO("entry " << e.prefix);
            const auto slash = e.prefix.find('/');
            const Prefix key = p4(e.prefix.substr(0, slash), static_cast<unsigned>(std::stoul(e.prefix.substr(slash + 1))));
            const RouteEntry* got = core->table.find(key);
            REQUIRE(got != nullptr);
            REQUIRE(proto_of(got->route_src_proto) == e.proto);
            REQUIRE(got->admin_distance == e.distance);
            REQUIRE(got->next_hop_list.size() == 1);
            INFO("want next hop " << e.next_hop << " on interface " << e.iface << ", got "
                                  << got->next_hop_list.front().next_hop.to_string() << " on interface "
                                  << got->next_hop_list.front().port.iface);
            REQUIRE(got->next_hop_list.front().route_metric == static_cast<double>(e.metric));
            REQUIRE(got->next_hop_list.front().next_hop == h4(e.next_hop));
            REQUIRE(got->next_hop_list.front().port.iface == e.iface);
            REQUIRE(got->backup_list.empty());
        }
    }

    SECTION("the install times are |i - j| hops of one millisecond") {
        for (int i = 0; i < kNodes; ++i) {
            const auto rec = DvRegistry::get().record(s.rip_modules[static_cast<std::size_t>(i)]);
            REQUIRE(rec != nullptr);
            REQUIRE(rec->installs.size() == static_cast<std::size_t>(kNodes - 1));
            std::map<std::string, double> at;
            for (const auto& [when, prefix] : rec->installs) at[prefix] = when.seconds();
            for (int j = 0; j < kNodes; ++j) {
                if (j == i) continue;
                const std::string prefix = DvScenario::lan(j).to_string();
                INFO("node " << i << " learning " << prefix);
                REQUIRE(at.contains(prefix));
                REQUIRE(at[prefix] == static_cast<double>(std::abs(i - j)) * kLinkDelaySec);
            }
        }
    }

    SECTION("the network converges after (N-1) link delays") {
        double last = 0;
        for (int i = 0; i < kNodes; ++i) {
            const auto rec = DvRegistry::get().record(s.rip_modules[static_cast<std::size_t>(i)]);
            for (const auto& [when, prefix] : rec->installs) {
                (void)prefix;
                last = std::max(last, when.seconds());
            }
        }
        REQUIRE(last == static_cast<double>(kNodes - 1) * kLinkDelaySec);
    }

    SECTION("every table's last update is its own last install") {
        for (int i = 0; i < kNodes; ++i) {
            RoutingCore* core = s.core(i);
            const auto rec = DvRegistry::get().record(s.rip_modules[static_cast<std::size_t>(i)]);
            double last = 0;
            for (const auto& [when, prefix] : rec->installs) {
                (void)prefix;
                last = std::max(last, when.seconds());
            }
            REQUIRE(core->table.last_update_time().seconds() == last);
        }
    }
}

TEST_CASE("convergence scales with the link delay") {
    NetworkConfig cfg;
    cfg.seed = 7;
    DvScenario s(kNodes, netlab::SimTime::from_seconds(0.01), cfg, /*with_second_protocol=*/false);
    s.run(1.0);
    const auto rec = DvRegistry::get().record(s.rip_modules[0]);
    REQUIRE(rec != nullptr);
    std::map<std::string, double> at;
    for (const auto& [when, prefix] : rec->installs) at[prefix] = when.seconds();
    REQUIRE(at[DvScenario::lan(1).to_string()] == 0.01);
    REQUIRE(at[DvScenario::lan(4).to_string()] == 0.04);
}

TEST_CASE("redistribution both ways changes the owner and leaves the loser as a backup") {
    NetworkConfig cfg;
    cfg.seed = 7;
    DvScenario s(3, netlab::SimTime::from_seconds(kLinkDelaySec), cfg, /*with_second_protocol=*/true);
    s.run(1.0);
    // Node 0 learns 10.1.0.0/24 and 10.2.0.0/24 from RIP; the OSPF process of the same node
    // redistributes them into itself at distance 110, so OSPF owns them and RIP is the backup.
    RoutingCore* core = s.core(0);
    REQUIRE(core != nullptr);
    for (int j = 1; j < 3; ++j) {
        const Prefix p = Prefix::v4(DvScenario::lan(j));
        const RouteEntry* e = core->table.find(p);
        REQUIRE(e != nullptr);
        REQUIRE(proto_of(e->route_src_proto) == RouteProto::Ospf);
        REQUIRE(e->admin_distance == 110);
        REQUIRE(e->backup_list.size() == 1);
        REQUIRE(proto_of(e->backup_list.front().route_proto) == RouteProto::Rip);
        REQUIRE(e->backup_list.front().admin_distance == 120);
    }
    // The OSPF process received one ADD per learned prefix and nothing else of that type.
    const auto ospf = DvRegistry::get().record(s.ospf_modules[0]);
    REQUIRE(ospf != nullptr);
    std::size_t adds = 0;
    for (const RedistType t : ospf->redist_types) {
        if (t == RedistType::Add) ++adds;
    }
    REQUIRE(adds == 2);
    REQUIRE(ospf->installs.size() == 2);
}

TEST_CASE("failure and recovery: the backup is promoted and then loses the prefix again") {
    NetworkConfig cfg;
    cfg.seed = 7;
    DvScenario s(3, netlab::SimTime::from_seconds(kLinkDelaySec), cfg, /*with_second_protocol=*/false);
    s.run(1.0);
    RoutingCore* core = s.core(0);
    REQUIRE(core != nullptr);
    const Prefix p = Prefix::v4(DvScenario::lan(2));
    REQUIRE(core->table.find(p) != nullptr);
    REQUIRE(proto_of(core->table.find(p)->route_src_proto) == RouteProto::Rip);

    // A static route to the same prefix with a worse administrative weight becomes the backup...
    REQUIRE(core->table.static_route_add(p, Address::v4(DvScenario::link_addr(0, 2)), PortInfo{1, 0}, 130));
    const RouteEntry* e = core->table.find(p);
    REQUIRE(e != nullptr);
    REQUIRE(proto_of(e->route_src_proto) == RouteProto::Rip);
    REQUIRE(e->backup_list.size() == 1);
    REQUIRE(proto_of(e->backup_list.front().route_proto) == RouteProto::Static);

    // ...and is promoted when RIP withdraws, through the `routing information` record the
    // control-plane process published.
    REQUIRE(core->table.route_delete(p, routeproc_id(RouteProto::Rip)));
    e = core->table.find(p);
    REQUIRE(e != nullptr);
    REQUIRE(proto_of(e->route_src_proto) == RouteProto::Static);
    REQUIRE(e->admin_distance == 130);
    REQUIRE(e->next_hop_list.front().route_metric == 1);  // re-installed at metric 1 (spec 11.4)
    REQUIRE(e->backup_list.empty());

    // When RIP announces it again it wins the prefix back and the static route becomes the
    // backup once more.
    AddRequest again;
    again.prefix = p;
    again.next_hop = Address::v4(DvScenario::link_addr(0, 2));
    again.port = PortInfo{1, 0};
    again.metric = 2;
    again.proto = routeproc_id(RouteProto::Rip);
    again.admin_distance = 120;
    REQUIRE(core->table.add(again).outcome == AddOutcome::Replaced);
    e = core->table.find(p);
    REQUIRE(proto_of(e->route_src_proto) == RouteProto::Rip);
    REQUIRE(e->backup_list.size() == 1);
    REQUIRE(proto_of(e->backup_list.front().route_proto) == RouteProto::Static);
}

TEST_CASE("an interface failure withdraws the connected routes and a recovery restores them") {
    NetworkConfig cfg;
    cfg.seed = 7;
    DvScenario s(3, netlab::SimTime::from_seconds(kLinkDelaySec), cfg, /*with_second_protocol=*/false);
    s.run(1.0);
    RoutingCore* core = s.core(1);
    REQUIRE(core != nullptr);
    // Node 1 has three interfaces: its LAN and the two links; six connected and local routes
    // plus two learned LANs.
    REQUIRE(core->table.num_entries() == 8);
    const Prefix link = Prefix::v4(netlab::netaddr::Ipv4Prefix{DvScenario::link_addr(1, 1), 24});
    REQUIRE(core->table.find(link) != nullptr);
    iface_link_event(core->table, core->setup.ifaces, 2, /*up=*/false);
    REQUIRE(core->table.find(link) == nullptr);
    REQUIRE(core->table.num_entries() == 6);
    iface_link_event(core->table, core->setup.ifaces, 2, /*up=*/true);
    REQUIRE(core->table.find(link) != nullptr);
    REQUIRE(core->table.num_entries() == 8);
}
