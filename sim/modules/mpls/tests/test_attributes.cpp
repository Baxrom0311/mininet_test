// Attributes, defaults, timers, CSPF and the log messages
// (spec-mpls.md sections 16, 17, 18, 19, 20).
// Acceptance tests 35 and 37.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "netlab/mpls/attributes.hpp"
#include "netlab/mpls/cspf.hpp"
#include "netlab/mpls/log.hpp"
#include "netlab/mpls/node.hpp"
#include "netlab/mpls/processes.hpp"
#include "netlab/mpls/stats.hpp"

using namespace netlab;
using namespace netlab::mpls;
using Catch::Approx;

TEST_CASE("the simulation attributes carry the model's defaults") {
    const attr::SimulationDefaults d;
    CHECK(d.ldp_discovery_start_time == -1.0);
    CHECK(d.ldp_discovery_end_time == 250.0);
    CHECK(d.lsp_start_time == 150.0);
    CHECK(d.cspf_retry_timer == 45.0);
    CHECK(d.lsp_signaling_protocol == 0);  // CR-LDP
    CHECK(d.config_log_limit == 64);
    CHECK(d.ldp_log_limit == 128);
}

TEST_CASE("the MPLS Parameters defaults carry the model's values, Status Disabled included") {
    const attr::MplsParametersDefaults d;
    CHECK_FALSE(d.status);                    // Disabled
    CHECK(d.global_label_space);              // `Global (GLA)`
    CHECK(d.fast_reroute_status == FRR_STATUS_PER_LSP_CONFIG);
    CHECK(d.retry_timer == 120.0);
    CHECK(d.resource_class_rows == 32);
    CHECK_FALSE(d.iface_status);              // Disabled per interface too
    CHECK_FALSE(d.iface_te_link_cost_specified);
    CHECK(d.iface_max_bypass_tunnel_rows == 5);
    CHECK(d.reoptimization_time == 3600.0);
}

TEST_CASE("the LDP Parameters defaults arrive as the symbols map them") {
    const attr::LdpParametersDefaults d;
    CHECK_FALSE(d.status);
    CHECK(d.discovery.link_hellos);
    CHECK(d.discovery.link_hello_interval == 20.0);
    CHECK(d.discovery.link_hello_hold_time == 1000000.0);
    CHECK_FALSE(d.discovery.targeted_hellos);
    CHECK(d.discovery.targets.empty());
    // The two session timers come from symbols whose mapped value is -1.0, not from the numeric
    // slot, so keepalives are off from the start and the two == 0.0 clamps are dead defences.
    CHECK(d.session.keepalive_interval == -1.0);
    CHECK(d.session.hold_time == -1.0);
    CHECK(d.targeted_hello_interval == 0.0);
    CHECK(d.backoff_initial_delay == 15.0);
    CHECK(d.backoff_maximum_delay == 120.0);
    CHECK_FALSE(d.link_failure_through_keepalives);
    CHECK_FALSE(d.node_failure_through_keepalives);
}

TEST_CASE("the RSVP parameters defaults keep the 100% limit and the mis-mapped multiplier") {
    const attr::RsvpParametersDefaults d;
    CHECK(d.waiting_time == 1.0);
    CHECK(d.refresh_interval == 30.0);
    CHECK(d.lifetime_multiplier == 3.0);
    CHECK(d.blockade_multiplier == 1.0);
    CHECK_FALSE(d.iface_rsvp_status);       // RSVP is off on every interface by default
    CHECK(d.max_reservable_bw == "100%");   // not the 75% the description recommends
    CHECK(d.max_bandwidth_per_flow == "-1");
    // The symbol `4` is stored with the value 3.0.
    CHECK(attr::lifetime_multiplier_from_symbol("1") == 1.0);
    CHECK(attr::lifetime_multiplier_from_symbol("2") == 2.0);
    CHECK(attr::lifetime_multiplier_from_symbol("3") == 3.0);
    CHECK(attr::lifetime_multiplier_from_symbol("4") == 3.0);
}

TEST_CASE("the Maximum Reservable BW resolver always returns a bit rate") {
    double pct = 0;
    CHECK(rsvp_max_reservable_bw_get("75%", 10e6, &pct) == Approx(7.5e6));
    CHECK(pct == Approx(75.0));
    CHECK(rsvp_max_reservable_bw_get("100%", 10e6, &pct) == Approx(10e6));
    CHECK(pct == Approx(100.0));
    // An absolute bit rate is returned as it stands and the percentage is derived from it.
    CHECK(rsvp_max_reservable_bw_get("2000000", 10e6, &pct) == Approx(2e6));
    CHECK(pct == Approx(20.0));
    CHECK(rsvp_max_reservable_bw_get("-1", 10e6, &pct) == Approx(-1.0));
}

TEST_CASE("the TE bandwidth counter is a single scalar per interface") {
    TeResources te;
    TeIfaceInfo info;
    info.link_bandwidth = 10e6;
    info.max_reservable = 7.5e6;
    te.configure(1, info);
    CHECK(te.available(1) == Approx(7.5e6));
    CHECK(te.reserve(1, 3e6));
    CHECK(te.reserve(1, 3e6));
    CHECK_FALSE(te.reserve(1, 3e6));  // 9 Mbit/s would exceed the limit
    CHECK(te.available(1) == Approx(1.5e6));
    te.free(1, 3e6);
    CHECK(te.reserve(1, 3e6));
    // A reservation of zero or less is no reservation at all.
    CHECK(te.reserve(1, 0));
    CHECK(te.available(1) == Approx(1.5e6));
    // An unconfigured interface refuses.
    CHECK_FALSE(te.reserve(9, 1.0));
    // There is no per-flow limit. A single reservation that fits the interface's remaining
    // reservable bandwidth is admitted however large a share of it it takes, because the TE
    // admission check has no such case (`ip/ip_te_support.ex.c:295-328` handles Bandwidth and
    // Delay and refuses everything else). Only the interface budget bites. M22.
    TeIfaceInfo roomy;
    roomy.link_bandwidth = 10e6;
    roomy.max_reservable = 10e6;
    te.configure(2, roomy);
    CHECK(te.reserve(2, 9e6));
    CHECK(te.available(2) == Approx(1e6));
    CHECK_FALSE(te.reserve(2, 2e6));
}

TEST_CASE("the resource-class mask is built from the names and the conformance predicate is the model's") {
    ResourceClasses rc;
    CHECK(rc.all().size() == 32);
    CHECK(rc.bit_num_get("Resource_Class_0") == 0);
    CHECK(rc.bit_num_get("Resource_Class_31") == 31);
    CHECK(rc.bit_num_get("nope") == -1);
    CHECK(rc.bit_string_get("Resource_Class_0,Resource_Class_3") == 0b1001u);
    CHECK(rc.bit_string_get(" Resource_Class_1 , Resource_Class_2 ") == 0b110u);
    CHECK(rc.bit_string_get("") == 0u);

    // An empty include mask includes everything; an excluded class disqualifies the interface.
    CHECK(rc_constraint_conformance_check(0b1u, 0, 0));
    CHECK_FALSE(rc_constraint_conformance_check(0b1u, 0, 0b1u));
    // The predicate takes exactly three masks, as the reference model's exported one does, and
    // the include test is always any-of: `ConstraintInfo::include_all` is configured and read by
    // nothing (spec 16.2, 26).
    CHECK(rc_constraint_conformance_check(0b11u, 0b1u, 0));
    CHECK(rc_constraint_conformance_check(0b01u, 0b11u, 0));  // one of the two included is enough
    CHECK(rc_constraint_conformance_check(0b11u, 0b11u, 0));
    CHECK_FALSE(rc_constraint_conformance_check(0b100u, 0b11u, 0));  // none of them
}

TEST_CASE("an unspecified TE link cost is derived from the link rate") {
    TeLink l;
    l.bandwidth = 1e6;
    CHECK(te_link_cost(l) == Approx(100.0));
    l.bandwidth = 1e8;
    CHECK(te_link_cost(l) == Approx(1.0));
    l.bandwidth = 1e9;
    CHECK(te_link_cost(l) == Approx(1.0));  // never below one
    l.te_link_cost = 7.0;
    CHECK(te_link_cost(l) == Approx(7.0));  // a configured cost wins
}

TEST_CASE("CSPF finds the constrained shortest path and honours every constraint") {
    //        B
    //      /   \          A-B-D: cost 1 + 1, 100 Mbit/s each
    //     A     D         A-C-D: cost 1 + 1, 10 Mbit/s each, delay 0.1 s each
    //      \   /
    //        C
    CspfGraph g;
    auto link = [](std::string from, std::string to, double bw, double delay, std::uint32_t rc) {
        TeLink l;
        l.from_node = std::move(from);
        l.to_node = std::move(to);
        l.bandwidth = bw;
        l.reservable = bw;
        l.delay = delay;
        l.resource_classes = rc;
        return l;
    };
    g.add_duplex(link("A", "B", 1e8, 0.001, 0b01u));
    g.add_duplex(link("B", "D", 1e8, 0.001, 0b01u));
    g.add_duplex(link("A", "C", 1e7, 0.1, 0b10u));
    g.add_duplex(link("C", "D", 1e7, 0.1, 0b10u));
    CHECK(g.link_count() == 8);

    ConstraintInfo none;
    CHECK(g.compute("A", "D", none) == std::vector<std::string>{"B", "D"});

    SECTION("a bandwidth constraint only the slow path cannot meet keeps the fast one") {
        ConstraintInfo c;
        c.bandwidth = 5e7;
        CHECK(g.compute("A", "D", c) == std::vector<std::string>{"B", "D"});
    }
    SECTION("a bandwidth constraint neither path can meet finds nothing") {
        ConstraintInfo c;
        c.bandwidth = 2e8;
        CHECK(g.compute("A", "D", c).empty());
    }
    SECTION("an excluded resource class pushes the path onto the other branch") {
        ConstraintInfo c;
        c.exclude_rc_bit_stream = 0b01u;
        CHECK(g.compute("A", "D", c) == std::vector<std::string>{"C", "D"});
    }
    SECTION("an include mask selects a branch") {
        ConstraintInfo c;
        c.include_rc_bit_stream = 0b10u;
        CHECK(g.compute("A", "D", c) == std::vector<std::string>{"C", "D"});
    }
    SECTION("a delay bound rules the slow branch out") {
        ConstraintInfo c;
        c.exclude_rc_bit_stream = 0b01u;  // force the slow branch
        c.delay = 0.05;
        CHECK(g.compute("A", "D", c).empty());
    }
    SECTION("there is no hop-count constraint, because the reference ignores its own") {
        // `CspfC_Resource_Type_Hop_Count` is declared in the reference and handled by neither of
        // the two switches over `resource_type`, and no caller ever passes it. We used to accept
        // a `max_hop_count` and filter on it; nothing in this tree ever set it, so removing it
        // changes no result -- which is what the next two lines pin. M25.
        ConstraintInfo c;
        CHECK(g.compute("A", "D", c) == std::vector<std::string>{"B", "D"});
        CHECK(g.compute("A", "B", c) == std::vector<std::string>{"B"});
    }
    SECTION("a failed link is not used") {
        g.set_link_state("A", "B", false);
        CHECK(g.compute("A", "D", none) == std::vector<std::string>{"C", "D"});
    }
    SECTION("the delay metric picks the low-delay branch even when the cost is equal") {
        CspfGraph h;
        h.add_duplex(link("A", "B", 1e7, 0.001, 0));
        h.add_duplex(link("B", "D", 1e7, 0.001, 0));
        h.add_duplex(link("A", "C", 1e7, 0.5, 0));
        h.add_duplex(link("C", "D", 1e7, 0.5, 0));
        CHECK(h.compute("A", "D", none, CspfMetric::CspfC_Metric_Delay) == std::vector<std::string>{"B", "D"});
    }
    SECTION("an empty graph is a node with neither OSPF nor IS-IS") {
        const CspfGraph empty;
        CHECK(empty.empty());
        CHECK(empty.compute("A", "D", none).empty());
    }
    SECTION("an unknown endpoint finds nothing") {
        CHECK(g.compute("A", "Z", none).empty());
        CHECK(g.compute("Z", "D", none).empty());
    }
}

TEST_CASE("the CSPF result is a pure function of the graph contents") {
    auto build = [] {
        CspfGraph g;
        for (const char* pair : {"AB", "AC", "BD", "CD", "BC"}) {
            TeLink l;
            l.from_node = std::string(1, pair[0]);
            l.to_node = std::string(1, pair[1]);
            l.bandwidth = 1e7;
            l.reservable = 1e7;
            g.add_duplex(l);
        }
        return g;
    };
    const ConstraintInfo c;
    const std::vector<std::string> first = build().compute("A", "D", c);
    for (int i = 0; i < 8; ++i) CHECK(build().compute("A", "D", c) == first);
}

TEST_CASE("the flooding thresholds are the documented defaults") {
    CHECK(kFloodingThresholdsUp.size() == 13);
    CHECK(kFloodingThresholdsUp.front() == 5);
    CHECK(kFloodingThresholdsUp.back() == 100);
    CHECK(kFloodingThresholdsDown.size() == 14);
    CHECK(kFloodingThresholdsDown.front() == 100);
    CHECK(kFloodingThresholdsDown.back() == 15);
}

// Acceptance test 35.
TEST_CASE("acceptance 35: the statistic name sets are exactly the specification's") {
    CHECK(stat::object_statistics.size() == 16);
    std::set<std::string_view> names(stat::object_statistics.begin(), stat::object_statistics.end());
    CHECK(names.size() == 16);
    CHECK(names.count(stat::lsp_traffic_in_bits) == 1);
    CHECK(names.count(stat::lsp_setup_time) == 1);
    CHECK(names.count(stat::flow_throughput) == 1);

    CHECK(stat::rsvp_local_statistics.size() == 13);
    CHECK(stat::rsvp_global_statistics.size() == 2);
    std::set<std::string_view> rsvp_names(stat::rsvp_local_statistics.begin(), stat::rsvp_local_statistics.end());
    rsvp_names.insert(stat::rsvp_global_statistics.begin(), stat::rsvp_global_statistics.end());
    CHECK(rsvp_names.size() == 15);

    // Of the sixteen object statistics, fifteen are reachable with CR-LDP alone: only the RSVP
    // process registers `LSP.Setup Time (seconds)`.
    LspStatTable table;
    std::vector<std::string> registered;
    auto reg = [&registered](process::ObjId obj, std::string_view name) {
        (void)obj;
        registered.emplace_back(name);
        return process::Stathandle{0, 0, 1};
    };
    table.ensure(7, reg);
    CHECK(registered.size() == 8);  // the six of the library layer plus recovery and reroute time
    CHECK(std::find(registered.begin(), registered.end(), stat::lsp_setup_time) == registered.end());
    table.ensure_setup_time(7, reg);
    CHECK(std::find(registered.begin(), registered.end(), stat::lsp_setup_time) != registered.end());
    // Registering twice does not register twice.
    const std::size_t count = registered.size();
    table.ensure(7, reg);
    table.ensure_setup_time(7, reg);
    CHECK(registered.size() == count);
}

// Acceptance test 37.
TEST_CASE("acceptance 37: the log limits are the specification's") {
    CHECK(kMplsConfigLog.limit == 64);
    CHECK(kMplsSignalingLog.limit == 128);
    CHECK(kRsvpLogs.size() == 6);
    CHECK(kRsvpLogs[0].limit == 25);
    CHECK(kRsvpLogs[1].limit == 25);
    CHECK(kRsvpLogs[2].limit == 25);
    CHECK(kRsvpLogs[3].limit == 25);
    CHECK(kRsvpLogs[4].limit == 50);
    CHECK(kRsvpLogs[5].limit == 50);
    for (const LogHandleSpec& s : kRsvpLogs) CHECK(s.klass == "RSVP");
    CHECK(kMplsConfigLog.klass == "MPLS");

    SECTION("a log stops writing at its limit") {
        MplsLog log;
        log.open(kMplsConfigLog);  // 64
        log.set_record(true);
        for (int i = 0; i < 100; ++i) (void)log.write("entry");
        CHECK(log.written() == 64);
        CHECK(log.dropped() == 36);
        CHECK(log.entries().size() == 64);
    }
    SECTION("the simulation attribute overrides the limit") {
        MplsLog log;
        log.open(kMplsSignalingLog, 3);
        for (int i = 0; i < 10; ++i) (void)log.write("entry");
        CHECK(log.written() == 3);
    }
}

TEST_CASE("every notification message keeps the three-part shape and its cause and action counts") {
    MplsLog log;
    log.open(kMplsConfigLog);
    log.set_record(true);

    const std::string binding = invalid_binding_object_log_write(log, "trunk1", ObjectType::MplsC_Trunk);
    CHECK(log_shape(binding).causes == 1);
    CHECK(log_shape(binding).actions == 2);
    CHECK(binding.find("trunk1") != std::string::npos);

    // The CSPF failure names four causes, the third of which is the missing IGP.
    const std::string route = no_route_found(log, "R1", "10.0.9.1", "L1");
    CHECK(log_shape(route).causes == 4);
    CHECK(route.find("OSPF") != std::string::npos);
    CHECK(route.find("IS-IS") != std::string::npos);

    const std::string setup = lsp_setup_failed(log, "R1", "L1", 55.0, 2);
    CHECK(log_shape(setup).causes == 1);
    CHECK(setup.find("55") != std::string::npos);

    const std::string per_iface = per_iface_label_space_not_supported_log_write(log);
    CHECK(log_shape(per_iface).actions == 1);
    CHECK(per_iface.find("global") != std::string::npos);

    const std::string frr = notify_fast_reroute_with_ldp(log);
    CHECK(frr.find("WARNING") != std::string::npos);
    CHECK(log_shape(frr).actions == 1);

    const std::string path = notify_lsp_path_configured_not_found(log, "L1");
    CHECK(log_shape(path).causes == 2);

    const std::string bw = bypass_tunnel_bw_not_sufficient(log, "BP", "L1");
    CHECK(log_shape(bw).actions == 1);
    const std::string gla = bypass_tunnel_egress_does_not_use_gla(log, "BP", "L1");
    CHECK(gla.find("global label space") != std::string::npos);
    const std::string missing = bypass_tunnel_does_not_exist(log, "BP", "R2");
    CHECK(missing.find("BP") != std::string::npos);

    // Every bypass error code gets its own reason line.
    for (BypassTunnelErrCode code :
         {BypassTunnelErrCode::MplsC_Not_Nhop_Nnhop, BypassTunnelErrCode::MplsC_Not_Nnhop,
          BypassTunnelErrCode::MplsC_Not_Enough_BW, BypassTunnelErrCode::MplsC_Egress_Not_GLA,
          BypassTunnelErrCode::MplsC_Bypass_Does_Not_Exist}) {
        const std::string body = bypass_tunnel_not_eligible(log, "BP", "L1", code);
        CHECK(log_shape(body).causes == 1);
    }

    const std::string hop = remote_next_hop_not_supported_log_write(log, "10.9.9.9");
    CHECK(hop.find("10.9.9.9") != std::string::npos);
    CHECK(!invalid_label_space_log_write(log).empty());
    CHECK(!discovery_not_configured(log).empty());
    CHECK(!single_hop_lsp_interference_log_write(log, "L1").empty());
    CHECK(!rsvp_notif_log_higher_max_res_bw_log_write(log, "IF1").empty());
    CHECK(!rsvp_log_route_not_found(log, "10.0.0.1", "resource class mismatch").empty());
    CHECK(log_shape(rsvp_log_route_not_found(log, "10.0.0.1", "")).causes == 1);
    CHECK(log_shape(rsvp_log_route_not_found(log, "10.0.0.1", "a reason")).causes == 2);
}

TEST_CASE("the ODB trace labels are the model's") {
    CHECK(trace::mpls_data == "mpls_data");
    CHECK(trace::mpls_lsp == "mpls_lsp");
    CHECK(trace::mpls_hello == "mpls_hello");
    CHECK(trace::ldp_topo_lreq == "ldp_topo_lreq");
    CHECK(trace::rsvp_path == "rsvp_path");
    CHECK(lsp_trace::request_sent == "Request_Sent");
    CHECK(lsp_trace::mapping_received == "Mapping_Received");
    CHECK(lsp_trace::close == "Close");
}

TEST_CASE("the LSP attribute names the code reads are all present") {
    CHECK(attr::kLspAttributeNames.size() == 30);
    const std::set<std::string_view> names(attr::kLspAttributeNames.begin(), attr::kLspAttributeNames.end());
    CHECK(names.count("LSP Type") == 1);
    CHECK(names.count("Explicit Routes") == 1);
    CHECK(names.count("Recovery Parameters") == 1);
    CHECK(names.count("Label Operation") == 1);
}

// ---- the published attribute interface (spec 18) -----------------------------------------------

namespace {

const process::AttrDef* find_in(const std::vector<process::AttrDef>& v, std::string_view name) {
    for (const process::AttrDef& a : v)
        if (a.name == name) return &a;
    return nullptr;
}
void check_well_formed(const std::vector<process::AttrDef>& v) {
    REQUIRE_FALSE(v.empty());
    std::vector<std::string> names;
    for (const process::AttrDef& a : v) {
        CHECK_FALSE(a.doc.empty());
        names.push_back(a.name);
    }
    std::sort(names.begin(), names.end());
    CHECK(std::adjacent_find(names.begin(), names.end()) == names.end());
}

}  // namespace

TEST_CASE("the four models with a reference attribute interface publish it, the other four do not") {
    check_well_formed(attr::mgr_attribute_defs());
    check_well_formed(attr::config_attribute_defs());
    check_well_formed(attr::ldp_attribute_defs());
    check_well_formed(attr::rsvp_attribute_defs());
    CHECK(MplsMgr{}.fsm().attributes.size() == attr::mgr_attribute_defs().size());
    CHECK(MplsConfig{}.fsm().attributes.size() == attr::config_attribute_defs().size());
    CHECK(MplsLdpMgr{}.fsm().attributes.size() == attr::ldp_attribute_defs().size());
    CHECK(Rsvp{}.fsm().attributes.size() == attr::rsvp_attribute_defs().size());
    // The four models whose `.pr.m` carries no attribute of its own.
    CHECK(MplsDiscoveryMgr{}.fsm().attributes.empty());
    CHECK(MplsSessionMgr{}.fsm().attributes.empty());
    CHECK(MplsLspMgr{}.fsm().attributes.empty());
    CHECK(MplsLdpTopo{}.fsm().attributes.empty());
}

TEST_CASE("the declared defaults are the ones spec 18 records") {
    const std::vector<process::AttrDef>& mgr = attr::mgr_attribute_defs();
    CHECK(std::get<double>(find_in(mgr, attr::sim_ldp_discovery_start)->default_value) == -1.0);
    CHECK(std::get<double>(find_in(mgr, attr::sim_ldp_discovery_end)->default_value) == 250.0);
    CHECK(std::get<double>(find_in(mgr, attr::sim_lsp_start)->default_value) == 150.0);
    CHECK(std::get<double>(find_in(mgr, attr::sim_cspf_retry)->default_value) == 45.0);
    CHECK(std::get<std::int64_t>(find_in(mgr, attr::sim_config_log_limit)->default_value) == 64);
    CHECK(std::get<std::int64_t>(find_in(mgr, attr::sim_ldp_log_limit)->default_value) == 128);
    CHECK(std::get<std::int64_t>(find_in(mgr, "MPLS Parameters.Status")->default_value) == 0);
    CHECK(std::get<std::string>(find_in(mgr, attr::label_space_allocation)->default_value) ==
          attr::label_space_global);
    CHECK(std::get<std::string>(find_in(mgr, attr::fast_reroute_status)->default_value) == attr::frr_use_lsp);
    CHECK(std::get<double>(find_in(mgr, attr::retry_timer_attr)->default_value) == 120.0);

    const std::vector<process::AttrDef>& ldp = attr::ldp_attribute_defs();
    CHECK(std::get<std::int64_t>(find_in(ldp, "LDP Parameters.Status")->default_value) == 0);
    CHECK(std::get<double>(find_in(ldp, attr::ldp_link_hello_interval)->default_value) == 20.0);
    CHECK(std::get<double>(find_in(ldp, attr::ldp_link_hello_hold_time)->default_value) == 1000000.0);
    // Both session timers arrive as -1.0, from the symbol and not from the numeric slot.
    CHECK(std::get<double>(find_in(ldp, attr::ldp_keepalive_interval)->default_value) == -1.0);
    CHECK(std::get<double>(find_in(ldp, attr::ldp_hold_time)->default_value) == -1.0);
    CHECK(find_in(ldp, attr::ldp_keepalive_interval)->symbols.front().first ==
          attr::symbol_no_keepalive_messages);

    const std::vector<process::AttrDef>& rsvp = attr::rsvp_attribute_defs();
    CHECK(std::get<double>(find_in(rsvp, attr::rsvp_waiting_time)->default_value) == 1.0);
    CHECK(std::get<double>(find_in(rsvp, attr::rsvp_refresh_interval)->default_value) == 30.0);
    CHECK(std::get<double>(find_in(rsvp, attr::rsvp_lifetime_multiplier)->default_value) == 3.0);
    CHECK(std::get<double>(find_in(rsvp, attr::rsvp_blockade_multiplier)->default_value) == 1.0);
    CHECK(std::get<std::string>(find_in(rsvp, attr::rsvp_max_reservable_bw)->default_value) == "100%");
    CHECK(std::get<std::int64_t>(find_in(rsvp, attr::rsvp_iface_status)->default_value) == 0);
    // The symbol `4` maps to 3.0, as in the reference.
    const auto& syms = find_in(rsvp, attr::rsvp_lifetime_multiplier)->symbols;
    REQUIRE(syms.size() == 4);
    CHECK(syms.back().first == "4");
    CHECK(syms.back().second == 3.0);
}
