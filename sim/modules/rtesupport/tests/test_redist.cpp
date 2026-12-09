// Route redistribution: the matrix, the engine's three UPDATE_DIRECT cases, the combined target
// list, the IBGP filter, the metric sentinels (spec sections 13 and 14; acceptance tests 45-59).
#include <catch2/catch_test_macros.hpp>

#include "netlab/rtesupport/redist_config.hpp"
#include "rtefix.hpp"

using namespace netlab::rtesupport;
using namespace netlab::rtesupport::testing;

namespace {

Fixture redist_router() {
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.add_local(1, "10.0.1.0", 24);
    return f;
}

// A node with one connected /24 in the FIB.
Fixture connected_node() {
    Fixture f = redist_router();
    AddRequest conn;
    conn.prefix = p4("10.0.0.0", 24);
    conn.next_hop = h4("10.0.0.1");
    conn.port = PortInfo{0, 0};
    conn.proto = routeproc_id(RouteProto::DirectlyConnected);
    conn.admin_distance = 0;
    REQUIRE(f.table().add(conn).ok);
    f.clear_records();
    return f;
}

}  // namespace

TEST_CASE("acceptance 45: no matrix row means no interrupt") {
    Fixture f = redist_router();
    f.add_process(RouteProto::Ospf, 0, 1);
    REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.9"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
    REQUIRE(f.injected().empty());
}

TEST_CASE("acceptance 46: one row produces one ADD with a copy of the entry") {
    Fixture f = redist_router();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip, 7);
    const Prefix p = p4("172.16.0.0", 16);
    REQUIRE(f.install(p, h4("10.0.0.9"), RouteProto::Rip, 120, 3).outcome == AddOutcome::Created);
    REQUIRE(f.injected().size() == 1);
    const Injected& i = f.injected().front();
    REQUIRE(i.type == RedistType::Add);
    REQUIRE(static_cast<int>(i.type) == 0);
    REQUIRE(i.target == Fixture::handle(1));
    REQUIRE(i.entry.dest_prefix == p.masked());
    REQUIRE(proto_of(i.entry.route_src_proto) == RouteProto::Rip);
    // It is a copy: the live entry is a different object.
    REQUIRE(&i.entry != f.table().find(p));
    REQUIRE(i.entry.next_hop_list.size() == 1);
    REQUIRE(i.entry.next_hop_list.front().route_metric == 3);
    // The configured metric of the pair is what the target protocol reads back.
    REQUIRE(f.table().redist_metric(routeproc_id(RouteProto::Ospf), routeproc_id(RouteProto::Rip),
                                    Family::Ipv4) == 7);
    REQUIRE(static_cast<int>(RedistType::Withdraw) == 1);
    REQUIRE(static_cast<int>(RedistType::Update) == 2);
    REQUIRE(static_cast<int>(RedistType::UpdateDirect) == 4);
    REQUIRE(kCodeRedistribute == -100);
}

TEST_CASE("acceptance 47: a change of owner sends an UPDATE and a WITHDRAW to the right targets") {
    SECTION("the new owner's target gets the UPDATE") {
        Fixture f = redist_router();
        f.add_process(RouteProto::Isis, 0, 1);
        f.add_matrix(RouteProto::Isis, RouteProto::Ospf);
        const Prefix p = p4("172.16.0.0", 16);
        REQUIRE(f.install(p, h4("10.0.0.9"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
        f.clear_records();
        REQUIRE(f.install(p, h4("10.0.1.9"), RouteProto::Ospf, 110).outcome == AddOutcome::Replaced);
        REQUIRE(f.injected().size() == 1);
        REQUIRE(f.injected().front().type == RedistType::Update);
        REQUIRE(proto_of(f.injected().front().entry.route_src_proto) == RouteProto::Ospf);
    }
    SECTION("a target that only the old owner fed gets a WITHDRAW naming the old owner") {
        Fixture f = redist_router();
        f.add_process(RouteProto::Isis, 0, 1);
        f.add_matrix(RouteProto::Isis, RouteProto::Rip);  // only RIP -> IS-IS
        const Prefix p = p4("172.16.0.0", 16);
        REQUIRE(f.install(p, h4("10.0.0.9"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
        f.clear_records();
        REQUIRE(f.install(p, h4("10.0.1.9"), RouteProto::Ospf, 110).outcome == AddOutcome::Replaced);
        REQUIRE(f.injected().size() == 1);
        REQUIRE(f.injected().front().type == RedistType::Withdraw);
        REQUIRE(proto_of(f.injected().front().entry.route_src_proto) == RouteProto::Rip);
    }
    SECTION("both rows: the new owner's target first, then the withdrawal") {
        Fixture f = redist_router();
        f.add_process(RouteProto::Isis, 0, 1);
        f.add_process(RouteProto::Eigrp, 0, 2);
        f.add_matrix(RouteProto::Isis, RouteProto::Ospf);
        f.add_matrix(RouteProto::Eigrp, RouteProto::Rip);
        const Prefix p = p4("172.16.0.0", 16);
        REQUIRE(f.install(p, h4("10.0.0.9"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
        f.clear_records();
        REQUIRE(f.install(p, h4("10.0.1.9"), RouteProto::Ospf, 110).outcome == AddOutcome::Replaced);
        REQUIRE(f.injected().size() == 2);
        REQUIRE(f.injected()[0].type == RedistType::Update);
        REQUIRE(f.injected()[0].target == Fixture::handle(1));
        REQUIRE(f.injected()[1].type == RedistType::Withdraw);
        REQUIRE(f.injected()[1].target == Fixture::handle(2));
    }
    SECTION("a target both owners feed gets only the update, once") {
        Fixture f = redist_router();
        f.add_process(RouteProto::Isis, 0, 1);
        f.add_matrix(RouteProto::Isis, RouteProto::Ospf);
        f.add_matrix(RouteProto::Isis, RouteProto::Rip);
        const Prefix p = p4("172.16.0.0", 16);
        REQUIRE(f.install(p, h4("10.0.0.9"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
        f.clear_records();
        REQUIRE(f.install(p, h4("10.0.1.9"), RouteProto::Ospf, 110).outcome == AddOutcome::Replaced);
        REQUIRE(f.injected().size() == 1);
        REQUIRE(f.injected().front().type == RedistType::Update);
    }
}

TEST_CASE("acceptance 48: a matrix entry for the other address family receives nothing") {
    Fixture f(true, true);
    f.add_local(0, "10.0.0.0", 24);
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip, 1, 0, 0, Family::Ipv6);
    REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.9"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
    REQUIRE(f.injected().empty());
    REQUIRE_FALSE(f.table()
                      .redist_metric(routeproc_id(RouteProto::Ospf), routeproc_id(RouteProto::Rip), Family::Ipv4)
                      .has_value());
    REQUIRE(f.table()
                .redist_metric(routeproc_id(RouteProto::Ospf), routeproc_id(RouteProto::Rip), Family::Ipv6)
                .has_value());
    // An IPv6 route does reach it.
    AddRequest v6;
    v6.prefix = p6("2001:db8::", 32);
    v6.next_hop = h6("2001:db8::1");
    v6.port = PortInfo{0, 0};
    v6.proto = routeproc_id(RouteProto::Rip);
    v6.admin_distance = 120;
    v6.opt.indirect_next_hop = true;
    REQUIRE(f.table().add(v6).outcome == AddOutcome::Created);
    REQUIRE(f.injected().size() == 1);
}

TEST_CASE("acceptance 49: the IBGP filter suppresses an EBGP-only target") {
    const Prefix p = p4("172.16.0.0", 16);
    SECTION("EBGP only: nothing is injected") {
        Fixture f = redist_router();
        f.add_process(RouteProto::Ospf, 0, 1);
        f.add_matrix(RouteProto::Ospf, RouteProto::Bgp, 1, 0, 0, Family::Ipv4, kBgpEbgpOnly);
        // An IBGP route normalises to BGP, so the BGP row is the one consulted.
        REQUIRE(f.install(p, h4("10.0.0.9"), RouteProto::Ibgp, 200).outcome == AddOutcome::Created);
        REQUIRE(f.injected().empty());
    }
    SECTION("IBGP and EBGP: one injection whose copy says BGP") {
        Fixture f = redist_router();
        f.add_process(RouteProto::Ospf, 0, 1);
        f.add_matrix(RouteProto::Ospf, RouteProto::Bgp, 1, 0, 0, Family::Ipv4, kBgpIbgpAndEbgp);
        REQUIRE(f.install(p, h4("10.0.0.9"), RouteProto::Ibgp, 200).outcome == AddOutcome::Created);
        REQUIRE(f.injected().size() == 1);
        REQUIRE(protocol_of(f.injected().front().entry.route_src_proto) ==
                static_cast<std::int32_t>(RouteProto::Bgp));
    }
    SECTION("an EBGP route is not filtered") {
        Fixture f = redist_router();
        f.add_process(RouteProto::Ospf, 0, 1);
        f.add_matrix(RouteProto::Ospf, RouteProto::Bgp, 1, 0, 0, Family::Ipv4, kBgpEbgpOnly);
        REQUIRE(f.install(p, h4("10.0.0.9"), RouteProto::Bgp, 20).outcome == AddOutcome::Created);
        REQUIRE(f.injected().size() == 1);
    }
}

TEST_CASE("acceptance 50: UPDATE_DIRECT case 1 -- a backup protocol feeds the target") {
    const Prefix p = p4("10.0.0.0", 24);
    SECTION("the RIP -> OSPF row keeps RIP in the pruned backup list") {
        Fixture f = connected_node();
        f.add_process(RouteProto::Ospf, 0, 1);
        f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
        REQUIRE(f.install(p, h4("10.0.1.9"), RouteProto::Rip, 120).outcome == AddOutcome::Backed);
        REQUIRE(f.injected().size() == 1);
        const Injected& i = f.injected().front();
        REQUIRE(i.type == RedistType::UpdateDirect);
        REQUIRE(i.entry.backup_list.size() == 1);
        REQUIRE(proto_of(i.entry.backup_list.front().route_proto) == RouteProto::Rip);
        REQUIRE(proto_of(i.entry.route_src_proto) == RouteProto::DirectlyConnected);
    }
    SECTION("an IGRP -> OSPF row instead gives OSPF nothing") {
        Fixture f = connected_node();
        f.add_process(RouteProto::Ospf, 0, 1);
        f.add_matrix(RouteProto::Ospf, RouteProto::Igrp);
        REQUIRE(f.install(p, h4("10.0.1.9"), RouteProto::Rip, 120).outcome == AddOutcome::Backed);
        REQUIRE(f.injected().empty());
    }
}

TEST_CASE("acceptance 51: UPDATE_DIRECT case 2 -- the connected source itself is redistributed") {
    Fixture f = connected_node();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::DirectlyConnected);
    // Re-announcing the connected prefix is enough to trigger the UPDATE_DIRECT path.
    REQUIRE(f.install(p4("10.0.0.0", 24), h4("10.0.1.9"), RouteProto::Rip, 120).outcome == AddOutcome::Backed);
    REQUIRE(f.injected().size() == 1);
    REQUIRE(f.injected().front().type == RedistType::UpdateDirect);
    REQUIRE(f.injected().front().entry.backup_list.empty());
    REQUIRE(f.table().process_redistributes_direct(routeproc_id(RouteProto::Ospf), Family::Ipv4));
    REQUIRE_FALSE(f.table().process_redistributes_direct(routeproc_id(RouteProto::Isis), Family::Ipv4));
}

TEST_CASE("acceptance 52: UPDATE_DIRECT case 3 -- a departed backup becomes a WITHDRAW") {
    Fixture f = connected_node();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
    const Prefix p = p4("10.0.0.0", 24);
    REQUIRE(f.install(p, h4("10.0.1.9"), RouteProto::Rip, 120).outcome == AddOutcome::Backed);
    f.clear_records();
    REQUIRE(f.table().route_delete(p, routeproc_id(RouteProto::Rip)));
    REQUIRE(f.injected().size() == 1);
    REQUIRE(f.injected().front().type == RedistType::Withdraw);
    REQUIRE(proto_of(f.injected().front().entry.route_src_proto) == RouteProto::Rip);
    REQUIRE(f.table().find(p) != nullptr);  // the connected route itself survives
}

TEST_CASE("acceptance 53: UPDATE_DIRECT walks the processes in ascending routeproc-id order") {
    Fixture f = connected_node();
    // Registered out of order on purpose.
    f.add_process(RouteProto::Eigrp, 5, 3);
    f.add_process(RouteProto::Rip, 0, 2);
    f.add_process(RouteProto::Ospf, 1, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::DirectlyConnected, 1, 1);
    f.add_matrix(RouteProto::Rip, RouteProto::DirectlyConnected);
    f.add_matrix(RouteProto::Eigrp, RouteProto::DirectlyConnected, 1, 5);
    REQUIRE(f.table().routing_processes().size() == 3);
    REQUIRE(f.table().routing_processes()[0].id == routeproc_id(RouteProto::Ospf, 1));
    REQUIRE(f.table().routing_processes()[1].id == routeproc_id(RouteProto::Rip, 0));
    REQUIRE(f.table().routing_processes()[2].id == routeproc_id(RouteProto::Eigrp, 5));
    REQUIRE(f.install(p4("10.0.0.0", 24), h4("10.0.1.9"), RouteProto::Isis, 115).outcome == AddOutcome::Backed);
    REQUIRE(f.injected().size() == 3);
    REQUIRE(f.injected()[0].target == Fixture::handle(1));
    REQUIRE(f.injected()[1].target == Fixture::handle(2));
    REQUIRE(f.injected()[2].target == Fixture::handle(3));
}

TEST_CASE("acceptance 54: a target process that does not exist yet is skipped silently") {
    Fixture f = redist_router();
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip);  // no OSPF process registered
    REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.9"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
    REQUIRE(f.injected().empty());
    REQUIRE(f.errors().empty());
}

TEST_CASE("acceptance 55: no interrupt at all while the table is being imported") {
    Fixture f = connected_node();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
    f.add_matrix(RouteProto::Ospf, RouteProto::DirectlyConnected);
    f.table().set_import_in_progress(true);
    REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.9"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
    REQUIRE(f.install(p4("10.0.0.0", 24), h4("10.0.1.9"), RouteProto::Rip, 120).outcome == AddOutcome::Backed);
    REQUIRE(f.table().route_delete(p4("172.16.0.0", 16), routeproc_id(RouteProto::Rip)));
    REQUIRE(f.table().redistribute_whole_table() == 1);
    REQUIRE(f.injected().empty());
}

TEST_CASE("acceptance 56: the whole-table entry point does one round per entry") {
    SECTION("an IPv4-only router") {
        Fixture f = redist_router();
        f.add_process(RouteProto::Ospf, 0, 1);
        f.add_matrix(RouteProto::Ospf, RouteProto::DirectlyConnected);
        for (int i = 0; i < 3; ++i) {
            const Prefix p = Prefix::v4(Ipv4Prefix{Ipv4Address{0xAC100000u + static_cast<std::uint32_t>(i) * 65536u},
                                                   16});
            REQUIRE(f.install(p, h4("10.0.0.9"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
        }
        f.clear_records();
        REQUIRE(f.table().redistribute_whole_table() == 3);
    }
    SECTION("deviation 22.14: an IPv6-only node -- fixed, with the original behaviour available") {
        Fixture f(false, true);
        f.add_process(RouteProto::Ripng, 0, 1);
        f.add_matrix(RouteProto::Ripng, RouteProto::DirectlyConnected);
        AddRequest v6;
        v6.prefix = p6("2001:db8::", 32);
        v6.next_hop = h6("2001:db8::1");
        v6.port = PortInfo{0, 0};
        v6.proto = routeproc_id(RouteProto::Ripng);
        v6.admin_distance = 120;
        v6.opt.indirect_next_hop = true;
        REQUIRE(f.table().add(v6).outcome == AddOutcome::Created);
        // Our implementation skips the absent IPv4 family and still redistributes the IPv6 tree.
        REQUIRE(f.table().redistribute_whole_table() == 1);
        // The real model leaves the function at the absent family, so nothing is redistributed.
        f.table().deviations().whole_table_skips_absent_family = false;
        REQUIRE(f.table().redistribute_whole_table() == 0);
    }
}

TEST_CASE("acceptance 57: the matrix answers per (target, source, family)") {
    Fixture f = redist_router();
    f.add_matrix(RouteProto::Rip, RouteProto::Ospf, 7);
    REQUIRE(f.table().redist_metric(routeproc_id(RouteProto::Rip), routeproc_id(RouteProto::Ospf), Family::Ipv4) ==
            7);
    REQUIRE_FALSE(f.table()
                      .redist_metric(routeproc_id(RouteProto::Rip), routeproc_id(RouteProto::Ospf), Family::Ipv6)
                      .has_value());
    REQUIRE_FALSE(f.table()
                      .redist_metric(routeproc_id(RouteProto::Ospf), routeproc_id(RouteProto::Rip), Family::Ipv4)
                      .has_value());
    // The matrix rows stay sorted by ascending source id, whatever the installation order.
    f.add_matrix(RouteProto::Rip, RouteProto::Isis);
    f.add_matrix(RouteProto::Rip, RouteProto::DirectlyConnected);
    const auto& rows = f.table().redist_matrix().rows();
    REQUIRE(rows.size() == 3);
    for (std::size_t i = 1; i < rows.size(); ++i) REQUIRE(rows[i - 1].routeproc_id < rows[i].routeproc_id);
}

TEST_CASE("acceptance 59: a process never installs a matrix row to itself") {
    // Rule 1 of spec 14.2 belongs to the PROTOCOL-side configuration algorithm, not to the
    // core's installer: the real installer has no such test at all.
    Fixture f = redist_router();
    PolicyEngine policy;
    RedistConfig cfg;
    cfg.enabled = true;
    cfg.default_metric = 1;
    RedistPairConfig row;
    cfg.rows[RouteProto::Rip].push_back(row);
    REQUIRE(configure_redistribution(f.table(), policy, routeproc_id(RouteProto::Rip), cfg) == 0);
    REQUIRE(f.table().redist_matrix().size() == 0);
    // ...with `single_process` off the row is still skipped, by the from_id test.
    cfg.single_process = false;
    REQUIRE(configure_redistribution(f.table(), policy, routeproc_id(RouteProto::Rip), cfg) == 0);
    REQUIRE(f.table().redist_matrix().size() == 0);
    // Two processes of the same protocol are different owners, so that pair IS installed.
    cfg.rows.clear();
    cfg.rows[RouteProto::Ospf].push_back(RedistPairConfig{});
    cfg.rows[RouteProto::Ospf].front().process_tag = 2;
    REQUIRE(configure_redistribution(f.table(), policy, routeproc_id(RouteProto::Ospf, 1), cfg) == 1);
    REQUIRE(f.table().redist_matrix().size() == 1);
    // The core's installer itself does not second-guess the caller.
    REQUIRE(f.table().install_redist_matrix_entry(routeproc_id(RouteProto::Rip), routeproc_id(RouteProto::Rip), 1,
                                                  kBgpNotBgp, Family::Ipv4, nullptr));
}

TEST_CASE("spec 13.5: the backup list is pruned per target") {
    Fixture f = connected_node();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_process(RouteProto::Isis, 0, 2);
    // RIP feeds OSPF; IGRP feeds IS-IS.
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
    f.add_matrix(RouteProto::Isis, RouteProto::Igrp);
    const Prefix p = p4("10.0.0.0", 24);
    REQUIRE(f.install(p, h4("10.0.1.9"), RouteProto::Rip, 120).outcome == AddOutcome::Backed);
    REQUIRE(f.install(p, h4("10.0.1.8"), RouteProto::Igrp, 100).outcome == AddOutcome::Backed);
    f.clear_records();
    // Another protocol's offer triggers one UPDATE_DIRECT per target, each with its own pruned
    // backup list.
    REQUIRE(f.install(p, h4("10.0.1.7"), RouteProto::Eigrp, 170).outcome == AddOutcome::Backed);
    REQUIRE(f.injected().size() == 2);
    for (const Injected& i : f.injected()) {
        REQUIRE(i.type == RedistType::UpdateDirect);
        REQUIRE(i.entry.backup_list.size() == 1);
        if (i.target == Fixture::handle(1)) {
            REQUIRE(proto_of(i.entry.backup_list.front().route_proto) == RouteProto::Rip);
        } else {
            REQUIRE(proto_of(i.entry.backup_list.front().route_proto) == RouteProto::Igrp);
        }
    }
}

TEST_CASE("spec 13.3: the per-target copy carries normalised protocol codes") {
    Fixture f = connected_node();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Eigrp);
    const Prefix p = p4("10.0.0.0", 24);
    // An External EIGRP backup must appear as EIGRP in the copy.
    REQUIRE(f.install(p, h4("10.0.1.9"), RouteProto::ExternalEigrp, 170).outcome == AddOutcome::Backed);
    REQUIRE(f.injected().size() == 1);
    REQUIRE(proto_of(f.injected().front().entry.backup_list.front().route_proto) == RouteProto::Eigrp);
}

TEST_CASE("spec 14.4: the metric-interpretation switch per target protocol") {
    using C = DciMetricCode;
    auto code = [](RouteProto target, C c) { return interpret_metric(target, c); };
    // BGP
    REQUIRE(code(RouteProto::Bgp, C::UseIgpMetric).enabled);
    REQUIRE(code(RouteProto::Bgp, C::UseIgpMetric).metric == -2);
    REQUIRE(code(RouteProto::Bgp, C::UseRedistProtoMetric).metric == -2);
    REQUIRE_FALSE(code(RouteProto::Bgp, C::NoRedistribution).enabled);
    REQUIRE_FALSE(code(RouteProto::Bgp, C::NativeMetric).enabled);
    REQUIRE(code(RouteProto::Bgp, C::UseRouteMap).metric == -7);
    // OSPF, IS-IS, RIP and RIPng substitute the redistributed protocol's metric.
    for (RouteProto t : {RouteProto::Ospf, RouteProto::Isis, RouteProto::Rip, RouteProto::Ripng}) {
        REQUIRE(code(t, C::UseIgpMetric).metric == -3);
        REQUIRE(code(t, C::UseRedistProtoMetric).metric == -3);
        REQUIRE(code(t, C::UseRouteMap).metric == -7);
        REQUIRE_FALSE(code(t, C::UseInterfaceInfo).enabled);
    }
    // EIGRP and IGRP substitute the interface-info metric for the native metric.
    for (RouteProto t : {RouteProto::Eigrp, RouteProto::Igrp}) {
        REQUIRE(code(t, C::NativeMetric).metric == -5);
        REQUIRE(code(t, C::UseInterfaceInfo).metric == -5);
        REQUIRE_FALSE(code(t, C::UseIgpMetric).enabled);
        REQUIRE(code(t, C::UseRouteMap).metric == -7);
    }
    // Directly Connected and Static pass the code through.
    REQUIRE(code(RouteProto::Static, C::UseIgpMetric).metric == -2);
    REQUIRE(code(RouteProto::DirectlyConnected, C::NativeMetric).metric == -3);
    // The two sentinel sets and the infinity constant.
    REQUIRE(static_cast<int>(RteMetricCode::Invalid) == -7);
    REQUIRE(static_cast<int>(RteMetricCode::NoDefaultMetric) == -6);
    REQUIRE(static_cast<int>(RteMetricCode::UseInterfaceInfo) == -5);
    REQUIRE(static_cast<int>(RteMetricCode::NativeMetric) == -4);
    REQUIRE(static_cast<int>(RteMetricCode::UseRedistProtoMetric) == -3);
    REQUIRE(static_cast<int>(RteMetricCode::UseIgpMetric) == -2);
    REQUIRE(kRedistInfinity == 1.0e20);
}

TEST_CASE("spec 14.3: the vendor/OS matrix has no data of its own and answers no-redistribution") {
    VendorMetricTable t;
    REQUIRE(t.empty());
    REQUIRE(t.lookup_code(RouteProto::Rip, RouteProto::Ospf, "cisco", 12.4) == DciMetricCode::NoRedistribution);
    REQUIRE_FALSE(t.lookup(RouteProto::Rip, RouteProto::Ospf, "cisco", 12.4).has_value());
    // A loaded range answers, and an unknown vendor falls back to Cisco.
    VendorMetricTable::Range r;
    r.vendor = VendorMetricTable::kDefaultVendor;
    r.min_os_version = 12.0;
    r.max_os_version = 15.0;
    r.cells.assign(kDciSourceProtocols * kDciTargetProtocols, -1);
    r.cells[static_cast<std::size_t>(DciProtocol::Rip) * kDciTargetProtocols +
            static_cast<std::size_t>(DciProtocol::Ospf)] = -2;
    t.add(r);
    REQUIRE(t.lookup_code(RouteProto::Rip, RouteProto::Ospf, "juniper", 12.4) == DciMetricCode::UseIgpMetric);
    REQUIRE(t.lookup_code(RouteProto::Rip, RouteProto::Ospf, "cisco", 20.0) == DciMetricCode::NoRedistribution);
    REQUIRE(dci_protocol_of(RouteProto::Ibgp) == DciProtocol::Bgp);
    REQUIRE(dci_protocol_of(RouteProto::ExternalEigrp) == DciProtocol::Eigrp);
    REQUIRE_FALSE(dci_protocol_of(RouteProto::Local).has_value());
    REQUIRE(kDciSourceProtocols == 8);
    REQUIRE(kDciTargetProtocols == 6);
}

TEST_CASE("spec 14.5: the five legacy external metrics are dead constants") {
    REQUIRE(legacy_external_metric::rip == 0);
    REQUIRE(legacy_external_metric::igrp == 1'000'000'000.0);
    REQUIRE(legacy_external_metric::eigrp == 1'000'000'000.0);
    REQUIRE(legacy_external_metric::bgp == 0);
    REQUIRE(legacy_external_metric::ospf == 100);
    REQUIRE(kOspfExtMetricTypeDefault == 2);
    REQUIRE(kOspfExtMetricType1 == 1);
    REQUIRE(kOspfExtMetricTypeUnused == -1);
    // Nothing in the routing core reads them: a redistributed route's metric comes from the
    // matrix cell the configuration installed, never from these.
    Fixture f = redist_router();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip, 42);
    REQUIRE(f.table().redist_metric(routeproc_id(RouteProto::Ospf), routeproc_id(RouteProto::Rip), Family::Ipv4) ==
            42);
}

TEST_CASE("spec 13.6: the payload names the table and carries the type") {
    Fixture f = redist_router();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
    REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.9"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
    REQUIRE(f.injected().size() == 1);
    REQUIRE(to_string(RedistType::Add) == "ADD");
    REQUIRE(to_string(RedistType::Withdraw) == "WITHDRAW");
    REQUIRE(to_string(RedistType::Update) == "UPDATE");
    REQUIRE(to_string(RedistType::UpdateDirect) == "UPDATE_DIRECT");
}
