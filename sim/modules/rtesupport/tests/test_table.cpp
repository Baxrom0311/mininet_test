// The common route table: creation, the four insertion cases, backups, withdrawal and backup
// promotion, lookup, multipath and recursion (spec sections 6-9; acceptance tests 6, 12-32,
// 76, 77).
#include <catch2/catch_test_macros.hpp>

#include "rtefix.hpp"

using namespace netlab::rtesupport;
using namespace netlab::rtesupport::testing;

namespace {

Fixture make_router() {
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.add_local(1, "10.0.1.0", 24);
    f.add_local(2, "10.0.2.0", 24);
    return f;
}

}  // namespace

TEST_CASE("acceptance 6: a freshly created table has the creation values") {
    Fixture f(true, false);
    CommonRouteTable& t = f.table();
    REQUIRE(t.family_active(Family::Ipv4));
    REQUIRE_FALSE(t.family_active(Family::Ipv6));
    REQUIRE(t.num_entries() == 0);
    REQUIRE(t.usage_threshold() == 1);
    REQUIRE(t.load_type() == 0);  // per packet, while the attribute default is per destination
    REQUIRE(t.gateway_of_last_resort() == nullptr);
    REQUIRE(t.last_update_time() == netlab::SimTime{});
    REQUIRE(kTableStatCount == 6);
    REQUIRE(stat_name(TableStat::TotalUpdates) == "Route Table.Total Number of Updates");
    REQUIRE(stat_name(TableStat::RouteAdditions) == "Route Table.Number of Route Additions");
    REQUIRE(stat_name(TableStat::RouteDeletions) == "Route Table.Number of Route Deletions");
    REQUIRE(stat_name(TableStat::NextHopUpdates) == "Route Table.Number of Next Hop Updates");
    REQUIRE(stat_name(TableStat::Size) == "Route Table.Size (number of entries)");
    REQUIRE(stat_name(TableStat::TimeBetweenUpdates) == "Route Table.Time Between Updates (sec)");
    REQUIRE(convergence_stat_name(0) == "Route Table.Forwarding Table Convergence Duration");
    REQUIRE(convergence_stat_name(1) == "Route Table.Forwarding Table Convergence Activity");
    REQUIRE(convergence_stat_name(2) == "IP.Network Convergence Duration (sec)");
    REQUIRE(convergence_stat_name(3) == "IP.Network Convergence Activity");
}

TEST_CASE("acceptance 12: a free prefix creates an entry and one ADD redistribution") {
    Fixture f = make_router();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
    f.add_local(3, "192.168.1.0", 24);
    const auto r = f.install(p4("172.16.0.0", 16), h4("192.168.1.1"), RouteProto::Rip, 120, 5);
    REQUIRE(r.outcome == AddOutcome::Created);
    const RouteEntry* e = f.table().find(p4("172.16.0.0", 16));
    REQUIRE(e != nullptr);
    REQUIRE(e->next_hop_list.size() == 1);
    REQUIRE(f.injected().size() == 1);
    REQUIRE(f.injected().front().type == RedistType::Add);
    REQUIRE(f.count(TableStat::RouteAdditions) == 1);
    REQUIRE(f.count(TableStat::TotalUpdates) == 1);
    REQUIRE(f.last(TableStat::Size) == 1);
}

TEST_CASE("acceptance 13: a second hop from the same owner writes no statistic but the time sample") {
    Fixture f = make_router();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
    REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.1"), RouteProto::Rip, 120, 5).outcome ==
            AddOutcome::Created);
    f.clear_records();
    const auto r = f.install(p4("172.16.0.0", 16), h4("10.0.1.1"), RouteProto::Rip, 120, 9);
    REQUIRE(r.outcome == AddOutcome::HopAdded);
    const RouteEntry* e = f.table().find(p4("172.16.0.0", 16));
    REQUIRE(e->next_hop_list.size() == 2);
    // The appended hop lands at the TAIL, whatever its metric.
    REQUIRE(e->next_hop_list.back().route_metric == 9);
    REQUIRE(f.count(TableStat::NextHopUpdates) == 0);
    REQUIRE(f.count(TableStat::TotalUpdates) == 0);
    REQUIRE(f.count(TableStat::Size) == 0);
    REQUIRE(f.count(TableStat::RouteAdditions) == 0);
    REQUIRE(f.count(TableStat::TimeBetweenUpdates) == 1);
    REQUIRE(f.count_type(RedistType::Update) == 1);
}

TEST_CASE("acceptance 14/15: administrative distance decides, the loser becomes a backup") {
    SECTION("OSPF then RIP: OSPF keeps the entry, RIP is a backup, no redistribution") {
        Fixture f = make_router();
        f.add_process(RouteProto::Eigrp, 0, 1);
        f.add_matrix(RouteProto::Eigrp, RouteProto::Rip);
        REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.1"), RouteProto::Ospf, 110).outcome ==
                AddOutcome::Created);
        f.clear_records();
        const auto r = f.install(p4("172.16.0.0", 16), h4("10.0.1.1"), RouteProto::Rip, 120);
        REQUIRE(r.outcome == AddOutcome::Backed);
        const RouteEntry* e = f.table().find(p4("172.16.0.0", 16));
        REQUIRE(proto_of(e->route_src_proto) == RouteProto::Ospf);
        REQUIRE(e->backup_list.size() == 1);
        REQUIRE(e->backup_list.front().admin_distance == 120);
        REQUIRE(f.injected().empty());
    }
    SECTION("RIP then OSPF: the owner changes and one UPDATE is issued") {
        Fixture f = make_router();
        f.add_process(RouteProto::Eigrp, 0, 1);
        f.add_matrix(RouteProto::Eigrp, RouteProto::Ospf);
        REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.1"), RouteProto::Rip, 120).outcome ==
                AddOutcome::Created);
        f.clear_records();
        const auto r = f.install(p4("172.16.0.0", 16), h4("10.0.1.1"), RouteProto::Ospf, 110);
        REQUIRE(r.outcome == AddOutcome::Replaced);
        const RouteEntry* e = f.table().find(p4("172.16.0.0", 16));
        REQUIRE(proto_of(e->route_src_proto) == RouteProto::Ospf);
        REQUIRE(e->backup_list.size() == 1);
        REQUIRE(e->backup_list.front().admin_distance == 120);
        REQUIRE(proto_of(e->backup_list.front().route_proto) == RouteProto::Rip);
        REQUIRE(f.count_type(RedistType::Update) == 1);
        // The replacement creates no entry, so no addition statistic is written.
        REQUIRE(f.count(TableStat::RouteAdditions) == 0);
        REQUIRE(f.count(TableStat::TotalUpdates) == 0);
    }
}

TEST_CASE("acceptance 16: equal distance from two protocols is first come, first served") {
    for (int order = 0; order < 2; ++order) {
        Fixture f = make_router();
        const RouteProto first = order == 0 ? RouteProto::Ospf : RouteProto::Isis;
        const RouteProto second = order == 0 ? RouteProto::Isis : RouteProto::Ospf;
        REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.1"), first, 110).outcome == AddOutcome::Created);
        REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.1.1"), second, 110).outcome == AddOutcome::Backed);
        const RouteEntry* e = f.table().find(p4("172.16.0.0", 16));
        REQUIRE(proto_of(e->route_src_proto) == first);
        REQUIRE(e->backup_list.size() == 1);
        REQUIRE(proto_of(e->backup_list.front().route_proto) == second);
    }
}

TEST_CASE("acceptance 17: the backup list is ascending, equals sort in front") {
    Fixture f = make_router();
    const Prefix p = p4("172.16.0.0", 16);
    REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Ospf, 110).outcome == AddOutcome::Created);
    REQUIRE(f.install(p, h4("10.0.0.2"), RouteProto::Eigrp, 90).outcome == AddOutcome::Replaced);
    REQUIRE(f.install(p, h4("10.0.0.3"), RouteProto::Isis, 200).outcome == AddOutcome::Backed);
    REQUIRE(f.install(p, h4("10.0.0.4"), RouteProto::Rip, 120).outcome == AddOutcome::Backed);
    const RouteEntry* e = f.table().find(p);
    REQUIRE(proto_of(e->route_src_proto) == RouteProto::Eigrp);
    REQUIRE(e->backup_list.size() == 3);
    REQUIRE(e->backup_list[0].admin_distance == 110);
    REQUIRE(e->backup_list[1].admin_distance == 120);
    REQUIRE(e->backup_list[2].admin_distance == 200);
    // A newcomer that merely ties with an existing distance lands in FRONT of it.
    REQUIRE(f.install(p, h4("10.0.0.5"), RouteProto::Bgp, 120).outcome == AddOutcome::Backed);
    e = f.table().find(p);
    REQUIRE(e->backup_list.size() == 4);
    REQUIRE(proto_of(e->backup_list[1].route_proto) == RouteProto::Bgp);
    REQUIRE(proto_of(e->backup_list[2].route_proto) == RouteProto::Rip);
    // A second offer from a protocol that already holds a backup is silently discarded.
    REQUIRE(f.install(p, h4("10.0.0.6"), RouteProto::Rip, 115).outcome == AddOutcome::Backed);
    e = f.table().find(p);
    REQUIRE(e->backup_list.size() == 4);
}

TEST_CASE("acceptance 18/19: a connected route wins and is never a backup") {
    Fixture f = make_router();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::DirectlyConnected);
    const Prefix p = p4("10.0.0.0", 24);
    SECTION("connected first, then OSPF") {
        AddRequest req;
        req.prefix = p;
        req.next_hop = h4("10.0.0.1");
        req.port = PortInfo{0, 0};
        req.proto = routeproc_id(RouteProto::DirectlyConnected);
        req.admin_distance = 0;
        REQUIRE(f.table().add(req).outcome == AddOutcome::Created);
        f.clear_records();
        REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Ospf, 110).outcome == AddOutcome::Backed);
        const RouteEntry* e = f.table().find(p);
        REQUIRE(proto_of(e->route_src_proto) == RouteProto::DirectlyConnected);
        REQUIRE(e->backup_list.size() == 1);
        REQUIRE(f.count_type(RedistType::UpdateDirect) == 1);
        REQUIRE(f.injected().size() == 1);
    }
    SECTION("OSPF first, then connected") {
        REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Ospf, 110).outcome == AddOutcome::Created);
        AddRequest req;
        req.prefix = p;
        req.next_hop = h4("10.0.0.1");
        req.port = PortInfo{0, 0};
        req.proto = routeproc_id(RouteProto::DirectlyConnected);
        req.admin_distance = 0;
        REQUIRE(f.table().add(req).outcome == AddOutcome::Replaced);
        const RouteEntry* e = f.table().find(p);
        REQUIRE(proto_of(e->route_src_proto) == RouteProto::DirectlyConnected);
        REQUIRE(e->backup_list.size() == 1);
        REQUIRE(proto_of(e->backup_list.front().route_proto) == RouteProto::Ospf);
        // The connected route itself never appears in a backup list.
        for (const Backup& b : e->backup_list) {
            REQUIRE(proto_of(b.route_proto) != RouteProto::DirectlyConnected);
        }
        // And `route_src_obj_ptr` of a connected entry points at the entry itself.
        REQUIRE(e->src_obj == static_cast<const void*>(e));
    }
}

TEST_CASE("acceptance 20: a custom protocol inserts only into a free prefix") {
    Fixture f = make_router();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
    const std::int32_t custom = f.table().custom_protocols().register_label("mypro");
    REQUIRE(custom == 100);
    const Prefix free_prefix = p4("172.16.0.0", 16);
    AddRequest req;
    req.prefix = free_prefix;
    req.next_hop = h4("10.0.0.1");
    req.port = PortInfo{0, 0};
    req.proto = routeproc_id(custom, 0);
    req.admin_distance = 50;
    REQUIRE(f.table().add(req).outcome == AddOutcome::Created);
    // A second hop from the same custom protocol fails.
    f.clear_records();
    AddRequest again = req;
    again.next_hop = h4("10.0.1.1");
    again.port = PortInfo{1, 0};
    REQUIRE(f.table().add(again).outcome == AddOutcome::Rejected);
    REQUIRE(f.table().find(free_prefix)->next_hop_list.size() == 1);
    REQUIRE(f.stats().empty());
    REQUIRE(f.injected().empty());
    // A taken prefix is refused as well.
    const Prefix taken = p4("172.17.0.0", 16);
    REQUIRE(f.install(taken, h4("10.0.0.1"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
    f.clear_records();
    AddRequest clash = req;
    clash.prefix = taken;
    REQUIRE(f.table().add(clash).outcome == AddOutcome::Rejected);
    REQUIRE(proto_of(f.table().find(taken)->route_src_proto) == RouteProto::Rip);
    REQUIRE(f.stats().empty());
    REQUIRE(f.injected().empty());
    // A custom protocol's route never enters a backup list either.
    AddRequest worse = req;
    worse.prefix = taken;
    worse.admin_distance = 200;
    REQUIRE(f.table().add(worse).outcome == AddOutcome::Rejected);
    REQUIRE(f.table().find(taken)->backup_list.empty());
}

TEST_CASE("acceptance 21: withdrawing one of two hops") {
    Fixture f = make_router();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
    const Prefix p = p4("172.16.0.0", 16);
    REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120, 5).outcome == AddOutcome::Created);
    REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Rip, 120, 5).outcome == AddOutcome::HopAdded);
    f.clear_records();
    REQUIRE(f.table().entry_delete(p, h4("10.0.0.1"), routeproc_id(RouteProto::Rip)));
    REQUIRE(f.table().find(p)->next_hop_list.size() == 1);
    REQUIRE(f.count(TableStat::NextHopUpdates) == 1);
    REQUIRE(f.count(TableStat::TotalUpdates) == 1);
    REQUIRE(f.count_type(RedistType::Update) == 1);
    // An address the entry does not have is a failure and writes nothing.
    f.clear_records();
    REQUIRE_FALSE(f.table().entry_delete(p, h4("10.0.2.9"), routeproc_id(RouteProto::Rip)));
    REQUIRE(f.stats().empty());
    REQUIRE(f.injected().empty());
}

TEST_CASE("acceptance 22: the two withdrawal entry points differ in the statistics") {
    const Prefix p = p4("172.16.0.0", 16);
    SECTION("through the next-hop entry point: Total Number of Updates twice") {
        Fixture f = make_router();
        f.add_process(RouteProto::Ospf, 0, 1);
        f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
        REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120, 5).outcome == AddOutcome::Created);
        f.clear_records();
        REQUIRE(f.table().entry_delete(p, h4("10.0.0.1"), routeproc_id(RouteProto::Rip)));
        REQUIRE(f.table().find(p) == nullptr);
        REQUIRE(f.count(TableStat::NextHopUpdates) == 1);
        REQUIRE(f.count(TableStat::RouteDeletions) == 1);
        REQUIRE(f.count(TableStat::Size) == 1);
        REQUIRE(f.count(TableStat::TotalUpdates) == 2);
        REQUIRE(f.last(TableStat::Size) == 0);
        REQUIRE(f.count_type(RedistType::Withdraw) == 1);
    }
    SECTION("through the whole-route entry point: once, and no next-hop write") {
        Fixture f = make_router();
        f.add_process(RouteProto::Ospf, 0, 1);
        f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
        REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120, 5).outcome == AddOutcome::Created);
        f.clear_records();
        REQUIRE(f.table().route_delete(p, routeproc_id(RouteProto::Rip)));
        REQUIRE(f.table().find(p) == nullptr);
        REQUIRE(f.count(TableStat::NextHopUpdates) == 0);
        REQUIRE(f.count(TableStat::RouteDeletions) == 1);
        REQUIRE(f.count(TableStat::TotalUpdates) == 1);
        REQUIRE(f.count_type(RedistType::Withdraw) == 1);
    }
}

TEST_CASE("acceptance 23: the head backup's install procedure is called exactly once") {
    Fixture f = make_router();
    const Prefix p = p4("172.16.0.0", 16);
    int calls = 0;
    Prefix seen{};
    RouteInfo info;
    info.table_handle = &calls;
    info.inet_install_proc = [&](void* handle, CommonRouteTable& t, const Prefix& prefix) {
        ++*static_cast<int*>(handle);
        seen = prefix;
        AddRequest req;
        req.prefix = prefix;
        req.next_hop = h4("10.0.2.1");
        req.port = PortInfo{2, 0};
        req.metric = 7;
        req.proto = routeproc_id(RouteProto::Ospf);
        req.admin_distance = 110;
        return t.add(req).ok;
    };
    f.table().set_route_info(routeproc_id(RouteProto::Ospf), info);

    REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Eigrp, 90).outcome == AddOutcome::Created);
    REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Ospf, 110).outcome == AddOutcome::Backed);
    f.clear_records();
    REQUIRE(f.table().route_delete(p, routeproc_id(RouteProto::Eigrp)));
    REQUIRE(calls == 1);
    REQUIRE(seen == p.masked());
    const RouteEntry* e = f.table().find(p);
    REQUIRE(e != nullptr);
    REQUIRE(proto_of(e->route_src_proto) == RouteProto::Ospf);
    REQUIRE(e->admin_distance == 110);
    REQUIRE(e->backup_list.empty());
    REQUIRE(e->next_hop_list.size() == 1);
    REQUIRE(e->next_hop_list.front().route_metric == 7);
    REQUIRE(f.count_log(LogKind::RouteLostBackupExists) == 1);
    REQUIRE(f.count(TableStat::RouteDeletions) == 0);
}

TEST_CASE("acceptance 24: a non-owner's withdrawal removes only its backup") {
    Fixture f = make_router();
    const Prefix p = p4("172.16.0.0", 16);
    REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Eigrp, 90).outcome == AddOutcome::Created);
    REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Ospf, 110).outcome == AddOutcome::Backed);
    f.clear_records();
    REQUIRE(f.table().route_delete(p, routeproc_id(RouteProto::Ospf)));
    const RouteEntry* e = f.table().find(p);
    REQUIRE(e != nullptr);
    REQUIRE(proto_of(e->route_src_proto) == RouteProto::Eigrp);
    REQUIRE(e->backup_list.empty());
    REQUIRE(f.count(TableStat::RouteDeletions) == 0);
    // A non-owner calling withdraw-next-hop changes nothing at all and returns success.
    f.clear_records();
    REQUIRE(f.table().entry_delete(p, h4("10.0.0.1"), routeproc_id(RouteProto::Ospf)));
    REQUIRE(f.table().find(p)->next_hop_list.size() == 1);
    REQUIRE(f.stats().empty());
}

TEST_CASE("acceptance 25: a failed promotion -- the real behaviour and our fix") {
    const Prefix p = p4("172.16.0.0", 16);
    SECTION("deviation 22.21 reproduced: the entry stays, poisoned") {
        Fixture f = make_router();
        f.table().deviations().fix_failed_promotion = false;
        REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Eigrp, 90).outcome == AddOutcome::Created);
        REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Ospf, 110).outcome == AddOutcome::Backed);
        f.clear_records();
        REQUIRE(f.table().route_delete(p, routeproc_id(RouteProto::Eigrp)));
        const RouteEntry* e = f.table().find(p);
        REQUIRE(e != nullptr);
        REQUIRE(proto_of(e->route_src_proto) == RouteProto::Eigrp);
        REQUIRE(e->admin_distance == kAdminDistanceInfinity);
        REQUIRE(e->backup_list.empty());
        REQUIRE(e->next_hop_list.size() == 1);
        REQUIRE(f.errors().size() == 1);
        REQUIRE(f.count(TableStat::RouteDeletions) == 0);
        REQUIRE(f.injected().empty());
        // A subsequent add from any protocol then replaces the poisoned entry (case 3).
        REQUIRE(f.install(p, h4("10.0.2.1"), RouteProto::Rip, 120).outcome == AddOutcome::Replaced);
        REQUIRE(f.table().find(p)->admin_distance == 120);
        REQUIRE(f.table().find(p)->backup_list.empty());
    }
    SECTION("our fix: the entry is removed and the WITHDRAW is issued") {
        Fixture f = make_router();
        f.add_process(RouteProto::Rip, 0, 1);
        f.add_matrix(RouteProto::Rip, RouteProto::Eigrp);
        REQUIRE(f.table().deviations().fix_failed_promotion);
        REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Eigrp, 90).outcome == AddOutcome::Created);
        REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Ospf, 110).outcome == AddOutcome::Backed);
        f.clear_records();
        REQUIRE(f.table().route_delete(p, routeproc_id(RouteProto::Eigrp)));
        REQUIRE(f.table().find(p) == nullptr);
        REQUIRE(f.errors().size() == 1);
        REQUIRE(f.count(TableStat::RouteDeletions) == 1);
        REQUIRE(f.count_type(RedistType::Withdraw) == 1);
    }
}

TEST_CASE("the classful install form needs a fast address, and EIGRP is the only exemption") {
    const Prefix p = p4("172.16.0.0", 16);
    auto build = [&p](RouteProto backup_proto, bool converter) {
        auto f = std::make_unique<Fixture>();
        f->add_local(0, "10.0.0.0", 24);
        f->add_local(1, "10.0.1.0", 24);
        f->table().deviations().fix_failed_promotion = false;
        if (converter) {
            f->table().set_fast_address_converter([](netlab::netaddr::Ipv4Address) { return 3; });
        } else {
            f->table().set_fast_address_converter(
                [](netlab::netaddr::Ipv4Address) { return std::optional<std::int32_t>{}; });
        }
        RouteInfo info;
        info.install_proc = [](std::int32_t fast, void*, CommonRouteTable& t, netlab::netaddr::Ipv4Address dest,
                               netlab::netaddr::Ipv4Address mask) {
            (void)fast;
            auto len = netlab::netaddr::Ipv4Prefix::mask_length(mask);
            AddRequest req;
            req.prefix = Prefix::v4(netlab::netaddr::Ipv4Prefix{dest, len.value_or(32)});
            req.next_hop = h4("10.0.1.9");
            req.port = PortInfo{1, 0};
            req.proto = routeproc_id(RouteProto::Rip);
            req.admin_distance = 120;
            return t.add(req).ok;
        };
        f->table().set_route_info(routeproc_id(backup_proto), info);
        REQUIRE(f->install(p, h4("10.0.0.1"), RouteProto::Ospf, 110).outcome == AddOutcome::Created);
        REQUIRE(f->install(p, h4("10.0.1.1"), backup_proto, 170).outcome == AddOutcome::Backed);
        f->table().route_delete(p, routeproc_id(RouteProto::Ospf));
        return f;
    };
    SECTION("RIP without a fast address is not reinstalled") {
        auto f = build(RouteProto::Rip, false);
        REQUIRE(f->table().find(p)->admin_distance == kAdminDistanceInfinity);
    }
    SECTION("RIP with a fast address is reinstalled") {
        auto f = build(RouteProto::Rip, true);
        REQUIRE(f->table().find(p)->admin_distance == 120);
    }
    SECTION("EIGRP is reinstalled even without a fast address") {
        auto f = build(RouteProto::Eigrp, false);
        REQUIRE(f->table().find(p)->admin_distance == 120);
    }
    REQUIRE(uses_prefix_install_form(static_cast<std::int32_t>(RouteProto::Ospf)));
    REQUIRE(uses_prefix_install_form(static_cast<std::int32_t>(RouteProto::Isis)));
    REQUIRE(uses_prefix_install_form(static_cast<std::int32_t>(RouteProto::Bgp)));
    REQUIRE(uses_prefix_install_form(static_cast<std::int32_t>(RouteProto::Ripng)));
    REQUIRE(uses_prefix_install_form(static_cast<std::int32_t>(RouteProto::Static)));
    REQUIRE_FALSE(uses_prefix_install_form(static_cast<std::int32_t>(RouteProto::Rip)));
    REQUIRE_FALSE(uses_prefix_install_form(static_cast<std::int32_t>(RouteProto::Igrp)));
    REQUIRE_FALSE(uses_prefix_install_form(static_cast<std::int32_t>(RouteProto::Eigrp)));
}

TEST_CASE("spec 3.2: the quoted per-process routing-information attribute names") {
    REQUIRE(routing_information_attr_name(routeproc_id(RouteProto::Ospf, 0)) == "\"routing information 0\"");
    REQUIRE(routing_information_attr_name(routeproc_id(RouteProto::Eigrp, 65000)) ==
            "\"routing information 65000\"");
    REQUIRE(routing_information_attr_name(routeproc_id(RouteProto::Rip)) == "routing information");
    REQUIRE(routing_information_attr_name(routeproc_id(RouteProto::Bgp)) == "routing information");
    REQUIRE(routing_information_attr_name(routeproc_id(RouteProto::Isis)) == "routing information");
    REQUIRE(routing_information_attr_name(routeproc_id(RouteProto::Ripng)) == "routing information");
    REQUIRE(routing_information_attr_name(routeproc_id(RouteProto::Static)) == "routing information");
}

TEST_CASE("spec 8.4: the in-place update") {
    Fixture f = make_router();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
    f.add_matrix(RouteProto::Ospf, RouteProto::DirectlyConnected);
    const Prefix p = p4("172.16.0.0", 16);
    REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120, 5).outcome == AddOutcome::Created);
    REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Rip, 120, 6).outcome == AddOutcome::HopAdded);
    f.clear_records();
    SECTION("a valid new next hop collapses the hop list to the named old hop") {
        REQUIRE(f.table().entry_update(p, h4("10.0.0.1"), routeproc_id(RouteProto::Rip), h4("10.0.2.1"),
                                       PortInfo{2, 0}, 8, nullptr));
        const RouteEntry* e = f.table().find(p);
        REQUIRE(e->next_hop_list.size() == 1);
        REQUIRE(e->next_hop_list.front().next_hop == h4("10.0.2.1"));
        REQUIRE(e->next_hop_list.front().route_metric == 8);
        REQUIRE(f.count(TableStat::NextHopUpdates) == 1);
        REQUIRE(f.count(TableStat::TotalUpdates) == 1);
        // The type is ALWAYS plain UPDATE here, never UPDATE_DIRECT.
        REQUIRE(f.count_type(RedistType::Update) == 1);
        REQUIRE(f.count_type(RedistType::UpdateDirect) == 0);
    }
    SECTION("a call from a non-owner refreshes that protocol's backup source object") {
        int marker = 0;
        REQUIRE(f.install(p, h4("10.0.2.1"), RouteProto::Ospf, 110).outcome == AddOutcome::Replaced);
        REQUIRE(f.table().entry_update(p, h4("10.0.0.1"), routeproc_id(RouteProto::Rip), Address{}, PortInfo{}, 0,
                                       &marker));
        const RouteEntry* e = f.table().find(p);
        REQUIRE(proto_of(e->route_src_proto) == RouteProto::Ospf);
        REQUIRE(e->backup_list.size() == 1);
        REQUIRE(e->backup_list.front().src_obj == static_cast<const void*>(&marker));
    }
    SECTION("a connected entry updated in place still produces a plain UPDATE") {
        Fixture g = make_router();
        g.add_process(RouteProto::Ospf, 0, 1);
        g.add_matrix(RouteProto::Ospf, RouteProto::DirectlyConnected);
        AddRequest req;
        req.prefix = p4("10.0.0.0", 24);
        req.next_hop = h4("10.0.0.1");
        req.port = PortInfo{0, 0};
        req.proto = routeproc_id(RouteProto::DirectlyConnected);
        req.admin_distance = 0;
        REQUIRE(g.table().add(req).outcome == AddOutcome::Created);
        g.clear_records();
        REQUIRE(g.table().entry_update(req.prefix, h4("10.0.0.1"), req.proto, h4("10.0.0.2"), PortInfo{0, 0}, 3,
                                       nullptr));
        REQUIRE(g.count_type(RedistType::Update) == 1);
        REQUIRE(g.count_type(RedistType::UpdateDirect) == 0);
    }
}

TEST_CASE("spec 7.1: port-info verification corrects and logs") {
    Fixture f = make_router();
    SECTION("a named interface that cannot reach the next hop is corrected and logged") {
        AddRequest req;
        req.prefix = p4("172.16.0.0", 16);
        req.next_hop = h4("10.0.1.9");
        req.port = PortInfo{0, 0};  // interface 0 owns 10.0.0.0/24, not 10.0.1.0/24
        req.proto = routeproc_id(RouteProto::Rip);
        req.admin_distance = 120;
        REQUIRE(f.table().add(req).outcome == AddOutcome::Created);
        REQUIRE(f.table().find(req.prefix)->next_hop_list.front().port.iface == 1);
        REQUIRE(f.count_log(LogKind::InvalidPortInfo) == 1);
    }
    SECTION("no interface named but the next hop is directly connected: filled in and logged") {
        AddRequest req;
        req.prefix = p4("172.16.0.0", 16);
        req.next_hop = h4("10.0.2.9");
        req.proto = routeproc_id(RouteProto::Rip);
        req.admin_distance = 120;
        REQUIRE(f.table().add(req).outcome == AddOutcome::Created);
        REQUIRE(f.table().find(req.prefix)->next_hop_list.front().port.iface == 2);
        REQUIRE(f.count_log(LogKind::PortInfoNotSpecified) == 1);
    }
    SECTION("Null0 and an unnumbered interface are exempt from the check") {
        f.add_local(5, "192.168.9.0", 24, /*unnumbered=*/true);
        AddRequest req;
        req.prefix = p4("172.16.0.0", 16);
        req.next_hop = h4("203.0.113.1");
        req.port = PortInfo{kIfaceNull0, 0};
        req.proto = routeproc_id(RouteProto::Rip);
        req.admin_distance = 120;
        REQUIRE(f.table().add(req).outcome == AddOutcome::Created);
        REQUIRE(f.table().find(req.prefix)->next_hop_list.front().port.iface == kIfaceNull0);
        AddRequest unn = req;
        unn.prefix = p4("172.17.0.0", 16);
        unn.port = PortInfo{5, 0};
        REQUIRE(f.table().add(unn).outcome == AddOutcome::Created);
        REQUIRE(f.table().find(unn.prefix)->next_hop_list.front().port.iface == 5);
        REQUIRE(f.count_log(LogKind::InvalidPortInfo) == 0);
    }
    SECTION("an indirect add refuses an undefined interface index") {
        AddRequest req;
        req.prefix = p4("172.16.0.0", 16);
        req.next_hop = h4("203.0.113.1");
        req.port = PortInfo{kIfaceInvalid, 0};
        req.proto = routeproc_id(RouteProto::Aodv);
        req.admin_distance = 50;
        req.opt.indirect_next_hop = true;
        REQUIRE(f.table().add(req).outcome == AddOutcome::Rejected);
    }
}

TEST_CASE("spec 7.3: replacement clears the whole hop list (deviation 22.4 fixed)") {
    const Prefix p = p4("172.16.0.0", 16);
    SECTION("our fix") {
        Fixture f = make_router();
        f.table().set_usage_threshold(1);
        REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120, 5).outcome == AddOutcome::Created);
        REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Rip, 120, 5).outcome == AddOutcome::HopAdded);
        REQUIRE(f.install(p, h4("10.0.2.1"), RouteProto::Ospf, 110, 1).outcome == AddOutcome::Replaced);
        REQUIRE(f.table().find(p)->next_hop_list.size() == 1);
    }
    SECTION("the real model's behaviour leaves the surplus hops behind") {
        Fixture f = make_router();
        f.table().set_usage_threshold(1);
        f.table().deviations().replace_clears_all_hops = false;
        REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120, 5).outcome == AddOutcome::Created);
        REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Rip, 120, 5).outcome == AddOutcome::HopAdded);
        REQUIRE(f.install(p, h4("10.0.2.1"), RouteProto::Ospf, 110, 1).outcome == AddOutcome::Replaced);
        REQUIRE(f.table().find(p)->next_hop_list.size() == 2);
    }
}
