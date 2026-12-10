// The routing-convergence statistics of spec-ospf.md section 14.5 (convergence.hpp): the
// idle-timer rule that decides when a convergence cycle is over, and the two series it writes.
#include <memory>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "netlab/ospf/convergence.hpp"
#include "ospfnet.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;
using Catch::Approx;

namespace {

// A bare module-data object the unit tests drive the convergence package with directly. It is
// held by shared_ptr because `convergence_trigger` hands its address to a call interrupt that
// fires after the script function has returned.
using Md = std::shared_ptr<OspfModuleData>;

Md fresh_md(double tau = kRoutingActivityIdleTimerDefault) {
    auto md = std::make_shared<OspfModuleData>();
    md->setup.routing_activity_idle_timer = tau;
    return md;
}

}  // namespace

TEST_CASE("14.5: a cycle closes one idle-timer after the activity time it was given") {
    Md md = fresh_md();
    auto net = in_process_at(
        {
            {10.0, [md] { convergence_register(*md); convergence_trigger(*md, netlab::SimTime::from_seconds(10.0)); }},
            {12.0, [md] { convergence_trigger(*md, netlab::SimTime::from_seconds(20.0)); }},
        },
        40.0);
    // The first trigger opened the cycle at t = 10 and armed the timer at 15; the second moved it
    // to 20 + 5 = 25, because 15 is earlier than that. The cycle therefore spans [10, 20).
    REQUIRE(md->convergence.cycles == 1);
    CHECK(md->convergence.starts.front() == Approx(10.0));
    CHECK(md->convergence.durations.front() == Approx(10.0));
    CHECK(md->convergence.idle());
}

TEST_CASE("14.5: a later idle timer is never replaced by an earlier one") {
    Md md = fresh_md();
    auto net = in_process_at(
        {
            {10.0, [md] { convergence_register(*md); convergence_trigger(*md, netlab::SimTime::from_seconds(30.0)); }},
            // 12 + 5 = 17 is earlier than the pending 35, so this event changes nothing at all.
            {12.0, [md] { convergence_trigger(*md, netlab::SimTime::from_seconds(12.0)); }},
        },
        50.0);
    REQUIRE(md->convergence.cycles == 1);
    CHECK(md->convergence.starts.front() == Approx(10.0));
    CHECK(md->convergence.durations.front() == Approx(20.0));
}

TEST_CASE("14.5: an activity time already in the past arms the timer at now + tau") {
    Md md = fresh_md();
    auto net = in_process_at(
        {
            // 0 + 5 = 5 is not in the future at t = 10, so the timer goes to 10 + 5 = 15 and the
            // cycle has zero length.
            {10.0, [md] { convergence_register(*md); convergence_trigger(*md, netlab::SimTime{}); }},
        },
        30.0);
    REQUIRE(md->convergence.cycles == 1);
    CHECK(md->convergence.durations.front() == Approx(0.0));
}

TEST_CASE("14.5: two separated disturbances are two cycles") {
    Md md = fresh_md();
    auto net = in_process_at(
        {
            {10.0, [md] { convergence_register(*md); convergence_trigger(*md, netlab::SimTime::from_seconds(11.0)); }},
            {40.0, [md] { convergence_trigger(*md, netlab::SimTime::from_seconds(42.0)); }},
            {41.0, [md] { convergence_trigger(*md, netlab::SimTime::from_seconds(43.0)); }},
        },
        60.0);
    REQUIRE(md->convergence.cycles == 2);
    CHECK(md->convergence.durations[0] == Approx(1.0));   // [10, 11)
    CHECK(md->convergence.durations[1] == Approx(3.0));   // [40, 43)
    CHECK(md->convergence.starts[1] == Approx(40.0));
}

TEST_CASE("14.5: the idle timer comes from the Routing Activity Idle Timer attribute") {
    Md md = fresh_md(20.0);
    auto net = in_process_at(
        {
            {10.0, [md] { convergence_register(*md); convergence_trigger(*md, netlab::SimTime::from_seconds(10.0)); }},
            // Still inside the 20 s idle window, so this extends the same cycle.
            {25.0, [md] { convergence_trigger(*md, netlab::SimTime::from_seconds(25.0)); }},
        },
        80.0);
    CHECK(md->convergence.tau == Approx(20.0));
    REQUIRE(md->convergence.cycles == 1);
    CHECK(md->convergence.durations.front() == Approx(15.0));
}

TEST_CASE("14.5: the two series carry the cycle, written at the instants the package uses") {
    Md md = fresh_md();
    auto net = in_process_at(
        {
            {10.0, [md] { convergence_register(*md); convergence_trigger(*md, netlab::SimTime::from_seconds(14.0)); }},
        },
        30.0);
    REQUIRE(net != nullptr);
    REQUIRE(!net->modules().empty());
    const netlab::process::ObjId module = net->modules().front()->objid();
    const auto* dur = net->local_stat(module, stat_name::router_convergence_duration);
    const auto* act = net->local_stat(module, stat_name::router_convergence_activity);
    REQUIRE(dur != nullptr);
    REQUIRE(act != nullptr);
    // One sample, the duration, written at the END of the cycle and not at the timer's expiry.
    REQUIRE(dur->size() == 1);
    CHECK((*dur)[0].value == Approx(4.0));
    CHECK((*dur)[0].time.seconds() == Approx(14.0));
    // The activity series is the rectangle [start, end] x {1}, closed with a 0.
    REQUIRE(act->size() == 2);
    CHECK((*act)[0].value == Approx(1.0));
    CHECK((*act)[0].time.seconds() == Approx(10.0));
    CHECK((*act)[1].value == Approx(0.0));
    CHECK((*act)[1].time.seconds() == Approx(14.0));
}

// ---- on a real topology -----------------------------------------------------------------------

namespace {

// The four-router chain of test_convergence.cpp, with pinned start times so that the convergence
// cycle is a function of the protocol and not of a random draw.
void build_chain(Topology& topo, double start = 5.0) {
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}, {"10.0.2.1", "255.255.255.0"}}, "2.2.2.2");
    NodeSpec r3 = p2p_router("R3", {{"10.0.2.2", "255.255.255.0"}, {"10.0.3.1", "255.255.255.0"}}, "3.3.3.3");
    NodeSpec r4 = p2p_router("R4", {{"10.0.3.2", "255.255.255.0"}}, "4.4.4.4");
    for (NodeSpec* s : {&r1, &r2, &r3, &r4}) s->start_time = start;
    topo.add(r1);
    topo.add(r2);
    topo.add(r3);
    topo.add(r4);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    topo.connect(Link{"R2", 1, "R3", 0, 1.0});
    topo.connect(Link{"R3", 1, "R4", 0, 1.0});
}

}  // namespace

TEST_CASE("14.5: bringing the chain up is one convergence cycle per router") {
    Topology topo;
    build_chain(topo);
    REQUIRE(topo.run(150.0).has_value());
    for (const char* name : {"R1", "R2", "R3", "R4"}) {
        OspfModuleData* md = topo.data(name);
        REQUIRE(md != nullptr);
        INFO("router " << name);
        // Exactly one disturbance happened, so exactly one cycle closed.
        REQUIRE(md->convergence.cycles == 1);
        // It starts no earlier than the process start time and the duration is bounded by the
        // schedule: the cycle ends at the last SPF run the bring-up caused, and SPF runs are
        // spaced by the hold time, so a handful of hold intervals is the ceiling.
        CHECK(md->convergence.starts.front() >= 5.0);
        CHECK(md->convergence.durations.front() >= 0.0);
        CHECK(md->convergence.durations.front() <= 60.0);
        CHECK(md->convergence.idle());
    }
}

TEST_CASE("14.5: failing a link in the chain opens a second cycle at the failure") {
    Topology topo;
    build_chain(topo);
    REQUIRE(topo.run(150.0, false).has_value());
    const std::uint64_t first_cycles = topo.data("R1")->convergence.cycles;
    REQUIRE(first_cycles == 1);

    topo.set_link_state("R2", 1, "R3", 0, false, 200.0);
    REQUIRE(topo.run(300.0).has_value());

    for (const char* name : {"R1", "R2", "R3", "R4"}) {
        OspfModuleData* md = topo.data(name);
        REQUIRE(md != nullptr);
        INFO("router " << name);
        REQUIRE(md->convergence.cycles == 2);
        // The second cycle begins at the failure, within one LSA flight of t = 200.
        CHECK(md->convergence.starts[1] >= 200.0);
        CHECK(md->convergence.starts[1] <= 201.0);
        // Its length is dominated by the SPF delay, which is 5 s by default.
        CHECK(md->convergence.durations[1] >= 0.0);
        CHECK(md->convergence.durations[1] <= 25.0);
    }
}

TEST_CASE("14.5: the convergence series survives a two-partition run bit for bit") {
    std::vector<double> single;
    for (std::uint32_t threads : {1u, 4u}) {
        netlab::process::NetworkConfig cfg;
        cfg.seed = 7;
        cfg.partitions = 2;
        cfg.threads = threads;
        Topology topo(cfg);
        build_chain(topo);
        REQUIRE(topo.run(150.0).has_value());
        std::vector<double> got;
        for (const char* name : {"R1", "R2", "R3", "R4"}) {
            OspfModuleData* md = topo.data(name);
            REQUIRE(md != nullptr);
            for (double d : md->convergence.durations) got.push_back(d);
            for (double s : md->convergence.starts) got.push_back(s);
        }
        if (threads == 1u) {
            single = got;
        } else {
            REQUIRE(got.size() == single.size());
            for (std::size_t i = 0; i < got.size(); ++i) {
                INFO("value " << i);
                CHECK(got[i] == single[i]);
            }
        }
    }
}
