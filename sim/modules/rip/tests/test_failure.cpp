// Failure and recovery: sim/docs/spec-rip.md section 13 and acceptance tests 56 to 59.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>

#include "ripnet.hpp"

using namespace netlab;
using namespace netlab::rip;
using namespace netlab::rip::testing;

namespace {
std::size_t fib_rip_routes(const ip::ModuleData& md) {
    const auto all = md.fib.entries();
    return static_cast<std::size_t>(
        std::count_if(all.begin(), all.end(), [](const ip::RouteEntry& e) { return e.proto == ip::RouteProto::Rip; }));
}
}  // namespace

TEST_CASE("acceptance 56: node failure with Retain Route Table keeps the table and no timers") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t, rip_cfg(2), rip_cfg(2, "constant (8.0)"));
    REQUIRE(t.run(sec(50), false).has_value());
    const std::size_t before = t.state("R1")->global().rip_rte_table.size();
    REQUIRE(before == 3);
    REQUIRE(t.net().fail(t.node("R1").node, sec(50)).has_value());
    REQUIRE(t.run(sec(51), false).has_value());

    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->global().rip_rte_table.size() == before);
    // Not one RIP event is left pending: both update timers and every route timer are cancelled.
    CHECK_FALSE(s->global().regular_update_timer.valid());
    CHECK_FALSE(s->global().triggered_update_timer.valid());
    for (const RteEntry* e : s->global().rip_rte_table.entries()) {
        CHECK_FALSE(e->timer.valid());
        CHECK_FALSE(e->garbage_collection_started);
    }
    const std::uint64_t sent_before = s->messages_sent;

    // On recovery every entry's change flag is set, a triggered update fires within [1, 5] s and
    // the next regular update is exactly 30 s after the recovery.
    REQUIRE(t.net().recover(t.node("R1").node, sec(100)).has_value());
    REQUIRE(t.run(sec(100), false).has_value());
    CHECK(s->global().regular_update_timer.valid());
    CHECK(process::kp::op_ev_time(s->global().regular_update_timer) == sec(130.0));
    REQUIRE(s->triggered_delay_draws.size() >= 1);
    const double delay = s->triggered_delay_draws.back();
    CHECK(delay >= 1.0);
    CHECK(delay <= 5.0);
    REQUIRE(t.run(sec(106), false).has_value());
    CHECK(s->messages_sent > sent_before);
    REQUIRE(t.run(sec(140)).has_value());
}

TEST_CASE("acceptance 57: node failure with Clear Route Table empties both tables") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(2);
    c.processes.front().failure_impact_clear = true;
    build_s1(t, c, rip_cfg(2, "constant (8.0)"));
    REQUIRE(t.run(sec(50), false).has_value());
    REQUIRE(t.state("R1")->global().rip_rte_table.size() == 3);
    REQUIRE(fib_rip_routes(*t.ip_data("R1")) == 1);
    REQUIRE(t.net().fail(t.node("R1").node, sec(50)).has_value());
    REQUIRE(t.run(sec(51), false).has_value());
    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->global().rip_rte_table.size() == 0);
    CHECK(fib_rip_routes(*t.ip_data("R1")) == 0);

    // On recovery only the primary connected route of each interface returns.
    REQUIRE(t.net().recover(t.node("R1").node, sec(100)).has_value());
    REQUIRE(t.run(sec(101), false).has_value());
    CHECK(s->global().rip_rte_table.size() == 2);
    CHECK(t.route("R1", "10.0.1.0/24") != nullptr);
    CHECK(t.route("R1", "10.0.2.0/24") != nullptr);
    REQUIRE(t.run(sec(140)).has_value());
}

TEST_CASE("acceptance 58: link failure poisons every route learned on that interface") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t, rip_cfg(2), rip_cfg(2, "constant (8.0)"));
    REQUIRE(t.run(sec(50), false).has_value());
    REQUIRE(t.route("R1", "10.0.3.0/24") != nullptr);
    const std::uint64_t trig_before = t.state("R1")->triggered_updates_scheduled;
    // The interface-event injection of sim/modules/ip: the observer relays -9001 to RIP.
    REQUIRE(ip::post_iface_event(t.net(), t.node("R1").ip, 1, true, sec(50)).has_value());
    REQUIRE(t.run(sec(50.5), false).has_value());

    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    const RteEntry* learned = t.route("R1", "10.0.3.0/24");
    REQUIRE(learned != nullptr);
    CHECK(learned->metric == RIPC_METRIC_INFINITY);
    CHECK(learned->garbage_collection_started);
    CHECK(learned->route_change_flag);
    CHECK_FALSE(learned->permanent);
    CHECK(learned->timer.valid());
    CHECK(process::kp::op_ev_time(learned->timer) == sec(110.0));  // now + the 60 s flush interval
    // The connected route of the failed interface is poisoned but gets NO flush timer, so it
    // stays in the table until the link recovers.
    const RteEntry* connected = t.route("R1", "10.0.2.0/24");
    REQUIRE(connected != nullptr);
    CHECK(connected->metric == RIPC_METRIC_INFINITY);
    CHECK_FALSE(connected->timer.valid());
    // Both left the FIB, and exactly one triggered update was scheduled.
    CHECK(t.ip_data("R1")->fib.find(*netaddr::Ipv4Prefix::parse("10.0.3.0/24")) == nullptr);
    CHECK(s->triggered_updates_scheduled == trig_before + 1);

    // The learned route disappears at the flush; the connected one is still there.
    REQUIRE(t.run(sec(111), false).has_value());
    CHECK(t.route("R1", "10.0.3.0/24") == nullptr);
    const RteEntry* still = t.route("R1", "10.0.2.0/24");
    REQUIRE(still != nullptr);
    CHECK(still->metric == RIPC_METRIC_INFINITY);
    REQUIRE(t.run(sec(115)).has_value());
}

TEST_CASE("acceptance 59: link recovery depends on the node at the far end") {
    SECTION("the far node is still down: no route change and no triggered update") {
        Topology t;
        disable_sim_efficiency(t.net());
        RipHooks hooks;
        hooks.peer_up = [](std::int32_t) { return false; };
        t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), rip_cfg(2), 0, hooks);
        t.add_host("H1", plain_host({"10.0.1.2/24"}));
        t.add_host("H2", plain_host({"10.0.2.2/24"}));
        t.connect("R1", 0, "H1", 0, SimTime{});
        t.connect("R1", 1, "H2", 0, SimTime{});
        REQUIRE(t.run(sec(50), false).has_value());
        REQUIRE(ip::post_iface_event(t.net(), t.node("R1").ip, 1, true, sec(50)).has_value());
        REQUIRE(t.run(sec(60), false).has_value());
        const std::uint64_t trig_before = t.state("R1")->triggered_updates_scheduled;
        const int metric_before = t.route("R1", "10.0.2.0/24")->metric;
        REQUIRE(ip::post_iface_event(t.net(), t.node("R1").ip, 1, false, sec(70)).has_value());
        REQUIRE(t.run(sec(71), false).has_value());
        CHECK(t.route("R1", "10.0.2.0/24")->metric == metric_before);
        CHECK(t.state("R1")->triggered_updates_scheduled == trig_before);
        REQUIRE(t.run(sec(80)).has_value());
    }
    SECTION("the far node is up: the connected route returns and one triggered update follows") {
        Topology t;
        disable_sim_efficiency(t.net());
        build_s1(t, rip_cfg(2), rip_cfg(2, "constant (8.0)"));
        REQUIRE(t.run(sec(50), false).has_value());
        REQUIRE(ip::post_iface_event(t.net(), t.node("R1").ip, 1, true, sec(50)).has_value());
        REQUIRE(t.run(sec(60), false).has_value());
        REQUIRE(t.route("R1", "10.0.2.0/24")->metric == RIPC_METRIC_INFINITY);
        const std::uint64_t trig_before = t.state("R1")->triggered_updates_scheduled;
        REQUIRE(ip::post_iface_event(t.net(), t.node("R1").ip, 1, false, sec(70)).has_value());
        REQUIRE(t.run(sec(71), false).has_value());
        const RteEntry* e = t.route("R1", "10.0.2.0/24");
        REQUIRE(e != nullptr);
        CHECK(e->metric == 0);
        CHECK(e->next_addr == a4("10.0.2.1"));
        CHECK_FALSE(e->timer.valid());  // a metric-0 entry is never aged
        CHECK(t.state("R1")->triggered_updates_scheduled == trig_before + 1);
        REQUIRE(t.run(sec(120)).has_value());
        // ... and the route through R2 is learned again once R2's updates resume.
        CHECK(t.route("R1", "10.0.3.0/24") != nullptr);
    }
}

TEST_CASE("spec 13.3: a link failure on an interface RIP does not run on changes nothing") {
    Topology t;
    disable_sim_efficiency(t.net());
    ip::NodeIpConfig cfg = rip_router({"10.0.1.1/24", "10.0.2.1/24"});
    cfg.interfaces[0].routing_protocols = 0;  // RIP is not enabled on IF0
    t.add("R1", cfg, rip_cfg(2));
    t.add_host("H1", plain_host({"10.0.1.2/24"}));
    t.add_host("H2", plain_host({"10.0.2.2/24"}));
    t.connect("R1", 0, "H1", 0, SimTime{});
    t.connect("R1", 1, "H2", 0, SimTime{});
    REQUIRE(t.run(sec(50), false).has_value());
    const std::size_t before = t.state("R1")->global().rip_rte_table.size();
    const std::uint64_t trig_before = t.state("R1")->triggered_updates_scheduled;
    REQUIRE(ip::post_iface_event(t.net(), t.node("R1").ip, 0, true, sec(50)).has_value());
    REQUIRE(t.run(sec(55)).has_value());
    CHECK(t.state("R1")->global().rip_rte_table.size() == before);
    CHECK(t.state("R1")->triggered_updates_scheduled == trig_before);
}

TEST_CASE("spec 8.9: the install hook runs when IP's connected route is withdrawn") {
    // RIP installs its own metric-0 connected routes at distance 120, so they sit in the backup
    // list of IP's Direct entries. A link failure withdraws the Direct entry, the FIB promotes
    // the head backup and calls that owner's install procedure - RIP's - and RIP's own link
    // failure handler then poisons and withdraws the route. The net effect has to be that no RIP
    // entry for the prefix is left in the FIB; a hook that re-installed with the wrong prefix
    // (the defect of spec 18.12a) or that dereferenced a missing entry (18.12b) would show here.
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t, rip_cfg(2), rip_cfg(2, "constant (8.0)"));
    REQUIRE(t.run(sec(50), false).has_value());
    const ip::ModuleData* md = t.ip_data("R1");
    REQUIRE(md != nullptr);
    {
        // Before the failure the connected entry is IP's own, with RIP's route as its backup.
        const ip::RouteEntry* e = md->fib.find(*netaddr::Ipv4Prefix::parse("10.0.2.0/24"));
        REQUIRE(e != nullptr);
        CHECK(e->proto == ip::RouteProto::DirectlyConnected);
        const bool rip_backup = std::any_of(e->backups.begin(), e->backups.end(), [](const ip::Backup& b) {
            return b.proto == ip::RouteProto::Rip;
        });
        CHECK(rip_backup);
    }
    REQUIRE(ip::post_iface_event(t.net(), t.node("R1").ip, 1, true, sec(50)).has_value());
    REQUIRE(t.run(sec(51), false).has_value());
    const auto all = md->fib.entries();
    for (const ip::RouteEntry& e : all) {
        CHECK(e.proto != ip::RouteProto::Rip);  // nothing of RIP's survived the failure
    }
    CHECK(fib_rip_routes(*md) == 0);
    REQUIRE(t.run(sec(55)).has_value());
}
