// The attribute interface `ospf_v2` publishes, and how it meets the C++ `OspfSetup` path
// (spec-ospf.md section 12, sim/docs/ospf.md "The attribute interface").
#include <algorithm>
#include <string>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ospfnet.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

const netlab::process::AttrDef* find_attr(std::string_view name) {
    for (const netlab::process::AttrDef& a : attribute_defs())
        if (a.name == name) return &a;
    return nullptr;
}
std::int64_t attr_i(std::string_view name) {
    return std::get<std::int64_t>(find_attr(name)->default_value);
}
double attr_d(std::string_view name) { return std::get<double>(find_attr(name)->default_value); }
const std::string& attr_s(std::string_view name) {
    return std::get<std::string>(find_attr(name)->default_value);
}

NodeSpec lone_router() {
    NodeSpec s;
    s.name = "R";
    s.ifaces = {{"10.0.0.1", "255.255.255.0"}};
    s.record_history = true;
    return s;
}

}  // namespace

TEST_CASE("only ospf_v2 publishes an attribute interface, as in the reference's model files") {
    REQUIRE_FALSE(OspfRoot::table().attributes.empty());
    CHECK(OspfRoot::table().attributes.size() == attribute_defs().size());
    // `ospf_process.pr.m`, `ospf_interface_v2.pr.m`, `ospf_neighbor_v2.pr.m` and
    // `ospf_virtual_interface_v2.pr.m` carry no attribute of their own beyond the inherited
    // module settings, so an empty list on these four is the parity-correct answer.
    CHECK(OspfProcessModel::table().attributes.empty());
    CHECK(OspfInterfaceProc::table().attributes.empty());
    CHECK(OspfNeighborProc::table().attributes.empty());
    CHECK(OspfVirtualInterfaceProc::table().attributes.empty());

    std::vector<std::string> names;
    for (const netlab::process::AttrDef& a : attribute_defs()) names.push_back(a.name);
    std::sort(names.begin(), names.end());
    CHECK(std::adjacent_find(names.begin(), names.end()) == names.end());
    for (const netlab::process::AttrDef& a : attribute_defs()) CHECK_FALSE(a.doc.empty());
}

TEST_CASE("every declared default is the one spec 12 records") {
    // 12.1
    CHECK(attr_i(attr::sim_efficiency) == 1);
    CHECK(attr_d(attr::stop_time) == kStopTimeDefault);
    CHECK(attr_d(attr::routing_activity_idle_timer) == kRoutingActivityIdleTimerDefault);
    CHECK(attr_i(attr::conf_log_limit) == kDefaultLogLimit);
    CHECK(attr_i(attr::protocol_log_limit) == kDefaultLogLimit);
    CHECK(attr_i(attr::results_log_limit) == kDefaultLogLimit);
    CHECK(attr_i(attr::lowlevel_log_limit) == kDefaultLogLimit);
    // 12.3
    CHECK(attr_s(attr::router_id) == "Auto Assigned");
    CHECK(attr_s(attr::start_time) == "uniform (5.0, 10.0)");
    CHECK(attr_i(attr::admin_intra_area) == 110);
    CHECK(attr_i(attr::admin_inter_area) == 110);
    CHECK(attr_i(attr::admin_external) == 110);
    CHECK(attr_d(attr::reference_bandwidth) == 1e8);
    CHECK(attr_s(attr::spf_style) == "LSA Driven");
    CHECK(attr_d(attr::spf_delay) == 5.0);
    CHECK(attr_d(attr::spf_hold_time) == 10.0);
    CHECK(attr_s(attr::default_route_status) == "Do not Originate");
    CHECK(attr_i(attr::default_route_metric) == 1);
    CHECK(attr_s(attr::default_route_metric_type) == "External Type 2");
    CHECK(attr_s(attr::redistribution_default_metric) == "Not Configured");
    CHECK(attr_s(attr::vrf_name) == "None");
    CHECK(attr_i(attr::version) == 2);
    // 12.4: the hard-coded fall-backs of 5.11 are also these declared defaults.
    CHECK(attr_s(attr::intf_type) == "Point To Point");
    CHECK(attr_i(attr::router_priority) == 1);
    CHECK(attr_s(attr::area_id) == "0.0.0.0");
    CHECK(attr_i(attr::cost) == kCostAutoCalculate);
    CHECK(attr_d(attr::transmission_delay) == 1.0);
    CHECK(attr_d(attr::hello_interval) == 10.0);
    CHECK(attr_d(attr::router_dead_interval) == 40.0);
    CHECK(attr_d(attr::retransmission_interval) == 5.0);
    CHECK(attr_i(attr::silent_mode) == 0);
    // 12.5, 12.6
    CHECK(attr_s(attr::area_type) == "Normal");
    CHECK(attr_s(attr::metric_type) == "Type 2");
    CHECK(attr_s(attr::forwarding_address) == "None");
    // Symbol maps are per attribute: `Cost` offers Auto Calculate, `Type` offers the five
    // network types, `Area Type` the three this port accepts.
    CHECK(find_attr(attr::cost)->symbols.front().first == "Auto Calculate");
    CHECK(find_attr(attr::intf_type)->symbols.size() == 5);
    CHECK(find_attr(attr::area_type)->symbols.size() == 3);
    CHECK(find_attr(attr::admin_intra_area)->symbols.size() == 8);
}

TEST_CASE("a module built from ospf_v2 is seeded with the declared defaults") {
    Topology t;
    const NodeHandles& h = t.add(lone_router());
    for (const netlab::process::AttrDef& a : attribute_defs()) {
        INFO("attribute " << a.name);
        CHECK(t.net().attr_exists(h.ospf, a.name));
    }
}

TEST_CASE("an attribute left at its declared default leaves the C++ setup in charge") {
    Topology t;
    NodeSpec s = lone_router();
    // The fixture asks for efficiency off and a 20 s hold time, neither of which is the declared
    // default; seeding must not undo either.
    s.sim_efficiency = false;
    s.spf_hold_time = 20.0;
    s.reference_bandwidth = 1e9;
    const NodeHandles& h = t.add(s);
    REQUIRE(t.run(6.0));
    OspfModuleData* md = t.data("R");
    REQUIRE(md != nullptr);
    CHECK_FALSE(md->setup.sim_efficiency);
    CHECK(md->setup.processes.front().spf_hold_time == 20.0);
    CHECK(md->setup.processes.front().reference_bandwidth == 1e9);
    CHECK(md->setup.conf_log_limit == kDefaultLogLimit);
    (void)h;
}

TEST_CASE("an attribute moved off its declared default overrides the C++ setup") {
    SECTION("the process-wide scalars") {
        Topology t;
        const NodeHandles& h = t.add(lone_router());
        t.net().set_attr(h.ospf, attr::admin_intra_area, AttrValue{std::int64_t{90}});
        t.net().set_attr(h.ospf, attr::reference_bandwidth, AttrValue{1e9});
        t.net().set_attr(h.ospf, attr::spf_hold_time, AttrValue{7.5});
        t.net().set_attr(h.ospf, attr::spf_style, AttrValue{std::string("Periodic")});
        t.net().set_attr(h.ospf, attr::router_id, AttrValue{std::string("9.9.9.9")});
        t.net().set_attr(h.ospf, attr::default_route_status, AttrValue{std::string("Originate Always")});
        t.net().set_attr(h.ospf, attr::vrf_name, AttrValue{std::string("red")});
        REQUIRE(t.run(6.0));
        OspfModuleData* md = t.data("R");
        REQUIRE(md != nullptr);
        const ProcessConfig& p = md->setup.processes.front();
        CHECK(p.admin_intra_area == 90);
        CHECK(p.reference_bandwidth == 1e9);
        CHECK(p.spf_hold_time == 7.5);
        CHECK_FALSE(p.spf_lsa_driven);
        CHECK(p.router_id_text == "9.9.9.9");
        CHECK(p.default_route.status == kDefaultRouteOriginateAlways);
        CHECK(p.vrf_name == "red");
        // `Router ID` really reached the protocol, not just the setup.
        REQUIRE_FALSE(md->routers.empty());
        CHECK(md->routers.front()->router_id == *Ipv4Address::parse("9.9.9.9"));
    }
    SECTION("the simulation attributes, including the four log limits") {
        Topology t;
        const NodeHandles& h = t.add(lone_router());
        t.net().set_sim_attr(attr::stop_time, AttrValue{42.0});
        t.net().set_sim_attr(attr::conf_log_limit, AttrValue{std::int64_t{3}});
        t.net().set_sim_attr(attr::protocol_log_limit, AttrValue{std::int64_t{4}});
        t.net().set_sim_attr(attr::results_log_limit, AttrValue{std::int64_t{5}});
        t.net().set_sim_attr(attr::lowlevel_log_limit, AttrValue{std::int64_t{6}});
        t.net().set_sim_attr(attr::routing_activity_idle_timer, AttrValue{9.0});
        REQUIRE(t.run(6.0));
        OspfModuleData* md = t.data("R");
        REQUIRE(md != nullptr);
        CHECK(md->setup.stop_time == 42.0);
        CHECK(md->setup.routing_activity_idle_timer == 9.0);
        CHECK(md->journal.limit(LogSub::ModelConfigurationWarning) == 3);
        CHECK(md->journal.limit(LogSub::ProtocolWarning) == 4);
        CHECK(md->journal.limit(LogSub::UnexpectedResults) == 5);
        CHECK(md->journal.limit(LogSub::KpInvocationError) == 6);
        (void)h;
    }
    SECTION("`IP Routing Table Export/Import` set to Import makes the root inert") {
        Topology t;
        const NodeHandles& h = t.add(lone_router());
        t.net().set_sim_attr(attr::rte_table_export_import, AttrValue{std::string("Import")});
        REQUIRE(t.run(6.0));
        OspfModuleData* md = t.data("R");
        REQUIRE(md != nullptr);
        CHECK(md->setup.import_rte_table);
        (void)h;
    }
}
