// Every timer and its jitter (spec-ospf.md section 13; acceptance tests 63-68).
#include <algorithm>
#include <cmath>

#include <catch2/catch_test_macros.hpp>

#include "netlab/rng/generator.hpp"
#include "ospfnet.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

struct Spread {
    double mean = 0;
    double min = 0;
    double max = 0;
    std::size_t count = 0;
};

Spread inter_hello(const std::vector<netlab::SimTime>& times) {
    Spread s;
    if (times.size() < 2) return s;
    s.min = 1e100;
    s.max = -1e100;
    double sum = 0;
    for (std::size_t i = 1; i < times.size(); ++i) {
        const double d = (times[i] - times[i - 1]).seconds();
        sum += d;
        s.min = std::min(s.min, d);
        s.max = std::max(s.max, d);
        ++s.count;
    }
    s.mean = sum / static_cast<double>(s.count);
    return s;
}

}  // namespace

TEST_CASE("acceptance 63: the Hello period is HelloInterval + U(0, HelloInterval/10)") {
    Topology topo;
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2");
    r1.start_time = 1.0;
    r2.start_time = 1.0;
    topo.add(r1);
    topo.add(r2);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(50000.0).has_value());

    const OspfInterface& i = *topo.router("R1")->interfaces.front();
    const Spread s = inter_hello(i.hello_times);
    REQUIRE(s.count > 4000);
    CHECK(s.mean > 10.45);
    CHECK(s.mean < 10.55);
    CHECK(s.min >= 10.0);
    CHECK(s.max < 11.0);
}

TEST_CASE("acceptance 64: the first Hello after an interface leaves Down is within [0, 0.1)") {
    // The distribution itself is checked on the draw below, because 10 000 whole runs is not a
    // sensible unit test; the run checks that the first Hello really uses that draw.
    for (std::uint64_t seed = 1; seed <= 8; ++seed) {
        netlab::process::NetworkConfig cfg;
        cfg.seed = seed;
        Topology topo(cfg);
        NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
        r1.start_time = 5.0;
        topo.add(r1);
        topo.add(p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2"));
        topo.connect(Link{"R1", 0, "R2", 0, 1.0});
        REQUIRE(topo.run(30.0).has_value());
        const OspfInterface& i = *topo.router("R1")->interfaces.front();
        REQUIRE(!i.hello_times.empty());
        const double offset = (i.hello_times.front() - i.came_up).seconds();
        CHECK(offset >= 0.0);
        CHECK(offset < 0.1);
    }
    // The draw itself: 10 000 samples of U(0, 0.1) have mean 0.05.
    netlab::rng::Rng r(12345);
    double sum = 0;
    double lo = 1.0;
    double hi = -1.0;
    for (int k = 0; k < 10000; ++k) {
        const double v = ospf_uniform(&r, 0.1);
        sum += v;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    const double mean = sum / 10000.0;
    CHECK(mean > 0.048);
    CHECK(mean < 0.052);
    CHECK(lo >= 0.0);
    CHECK(hi < 0.1);
}

TEST_CASE("acceptance 65: the wait timer fires in [RouterDeadInterval, +1) seconds") {
    for (std::uint64_t seed = 1; seed <= 6; ++seed) {
        netlab::process::NetworkConfig cfg;
        cfg.seed = seed;
        Topology topo(cfg);
        // A lone broadcast router: it enters Waiting and leaves on its own wait timer.
        NodeSpec r = bcast_router("R1", {{"10.0.0.1", "255.255.255.0"}}, "1.1.1.1");
        r.start_time = 5.0;
        topo.add(r);
        topo.add_segment("LAN", {{"R1", 0}});
        REQUIRE(topo.run(80.0).has_value());
        const OspfInterface& i = *topo.router("R1")->interfaces.front();
        // Waiting first, then DR (it is the only eligible router).
        REQUIRE(i.state_history.size() >= 2);
        CHECK(i.state_history[0] == InterfaceState::Waiting);
        CHECK(i.state_history[1] == InterfaceState::Dr);
        const double waited = (i.state_times[1] - i.state_times[0]).seconds();
        CHECK(waited >= 40.0);
        CHECK(waited < 41.0);
    }
}

TEST_CASE("acceptance 66: the inactivity timer has no jitter at all") {
    Topology topo;
    topo.add(p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1"));
    topo.add(p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2"));
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(100.0, false).has_value());
    REQUIRE(topo.router("R1")->interfaces.front()->neighbors.front()->state == NeighborState::Full);
    // Silence R2 only: its interface goes down, so R1 keeps hearing nothing.
    topo.mark_link("R2", 0, false, 100.0);
    REQUIRE(topo.run(200.0).has_value());

    const OspfNeighbor& n = *topo.router("R1")->interfaces.front()->neighbors.front();
    CHECK(n.state == NeighborState::Down);
    REQUIRE(n.went_down != netlab::SimTime{});
    const double gap = (n.went_down - n.last_hello).seconds();
    CHECK(gap == 40.0);
}

TEST_CASE("acceptance 68: simulation efficiency stops the Hellos and the calculation") {
    Topology topo;
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2");
    r1.sim_efficiency = true;
    r1.stop_time = 300.0;
    r2.sim_efficiency = true;
    r2.stop_time = 300.0;
    topo.add(r1);
    topo.add(r2);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(600.0).has_value());

    const OspfInterface& i = *topo.router("R1")->interfaces.front();
    REQUIRE(!i.hello_times.empty());
    // Not one Hello after the stop time; the last one is at least HelloInterval before it,
    // because the reschedule stops as soon as now + HelloInterval reaches the stop time.
    for (const netlab::SimTime t : i.hello_times) CHECK(t.seconds() < 300.0);
    CHECK(i.hello_times.back().seconds() <= 300.0);
    // The neighbour never went down, because the inactivity timer was not re-armed either.
    const OspfNeighbor& n = *i.neighbors.front();
    CHECK(n.state == NeighborState::Full);
    CHECK(n.went_down == netlab::SimTime{});
    // The routing-table calculation stops too.
    const std::uint64_t runs = topo.router("R1")->spf_runs;
    CHECK(runs > 0);
    CHECK(topo.router("R1")->table.last_calc_time.seconds() <= 300.0);
}

TEST_CASE("a virtual interface's Hello timer has no jitter (acceptance 61, formula)") {
    // The physical path adds U(0, HelloInterval/10); the virtual path adds nothing (spec 13).
    netlab::rng::Rng r(7);
    CHECK(ospf_uniform(&r, 0.0) == 0.0);
    CHECK(ospf_uniform(nullptr, 1.0) == 0.0);
    double sum = 0;
    for (int k = 0; k < 1000; ++k) sum += ospf_uniform(&r, 1.0);
    CHECK(sum > 0.0);  // the physical path really does draw
}

TEST_CASE("the first inactivity timer is armed unconditionally; only the reset is guarded") {
    // Spec 6.8: the `Down` exit executive and the `Hello_Rcvd` dispatch cell are two different
    // entry points. The first arms the timer with no simulation-efficiency test at all, so a
    // neighbour that leaves Down within RouterDeadInterval of `OSPF Stop Time` is still torn down
    // at that expiry; the second cancels and then declines to re-arm once the stop time is in
    // reach, which is what stops the Hello/timer churn at the end of a run.
    struct Fix {
        OspfModuleData md;
        OspfRouter router;
        OspfInterface intf;
        OspfNeighbor nbr;
    };
    auto fx = std::make_shared<Fix>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->md.sim_efficiency = true;
        fx->md.stop_time = 30.0;
        fx->router.module_data = &fx->md;
        fx->router.router_id = a4("1.1.1.1");
        fx->intf.router = &fx->router;
        fx->intf.router_dead_interval = 40.0;
        fx->nbr.interface = &fx->intf;
        fx->nbr.nbr_id = a4("2.2.2.2");
    });
    script.emplace_back(5.0, [fx] {
        // now + dead interval = 45 s, past the 30 s stop time -- and it is armed anyway.
        neighbor_inactive_timer_start(fx->nbr);
        REQUIRE(kp::op_ev_valid(fx->nbr.inactive_timer));
        CHECK(kp::op_ev_pending(fx->nbr.inactive_timer).value_or(false));
        CHECK(fx->nbr.last_hello.seconds() == 5.0);
    });
    script.emplace_back(6.0, [fx] {
        // The reset cancels it and, because the stop time is in reach, arms nothing.
        neighbor_inactive_reset(fx->nbr);
        CHECK(!kp::op_ev_valid(fx->nbr.inactive_timer));
    });
    (void)in_process_at(std::move(script), 10.0);
}
