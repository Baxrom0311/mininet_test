// The four timers of sim/docs/spec-rip.md section 9: acceptance tests 15 to 21, 64 and 65.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>

#include "ripnet.hpp"

using namespace netlab;
using namespace netlab::rip;
using namespace netlab::rip::testing;

namespace {
std::vector<SimTime> regular_times(const RipState& s, std::int32_t iface) {
    std::vector<SimTime> out;
    for (const SentRecord& r : s.sent) {
        if (r.iface == iface && r.update_code == RIPC_REGULAR_ROUTE_UPDATE) out.push_back(r.time);
    }
    return out;
}
}  // namespace

TEST_CASE("acceptance 15 and 16: the regular update fires every 30 s with no jitter") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t);
    REQUIRE(t.run(sec(600)).has_value());
    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->regular_updates_fired == 20);
    const auto times = regular_times(*s, 1);
    REQUIRE(times.size() == 20);
    CHECK(times.front() == sec(7.0));
    CHECK(times.back() == sec(577.0));
    for (std::size_t k = 1; k < times.size(); ++k) {
        // Exactly 30 s, to the picosecond: the reference randomises nothing here (spec 18.7).
        CHECK((times[k] - times[k - 1]).ps() == 30'000'000'000'000LL);
    }
}

TEST_CASE("acceptance 18: a neighbour that keeps sending keeps the route alive") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t);
    REQUIRE(t.run(sec(1000)).has_value());
    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->route_timeouts == 0);
    CHECK(s->route_flushes == 0);
    CHECK(s->count_logs(LogSite::Timeouts) == 0);
    CHECK(s->global().rip_rte_table.size() == 3);  // two connected plus 10.0.3.0/24
    const RteEntry* e = t.route("R1", "10.0.3.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 1);
}

TEST_CASE("acceptance 17: the route-invalid timer poisons and the flush timer deletes") {
    Topology t;
    disable_sim_efficiency(t.net());
    // R2 starts one second after R1, so neither of the two route timers below falls on one of
    // R1's own regular updates (which are at 7, 37, ... and would clear the change flag the
    // poisoning sets).
    build_s1(t, rip_cfg(2, "constant (7.0)"), rip_cfg(2, "constant (8.0)"));
    // R2's node fails at 10 s, so R1's last refresh of 10.0.3.0/24 is R2's first update at 8 s.
    // The link itself stays up, which is what makes this a "the neighbour went quiet" scenario
    // rather than a link failure.
    REQUIRE(t.run(sec(10), false).has_value());
    REQUIRE(t.net().fail(t.node("R2").node, sec(10)).has_value());

    // Just before the route-invalid timer.
    REQUIRE(t.run(sec(187.9), false).has_value());
    const RteEntry* e = t.route("R1", "10.0.3.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 1);
    CHECK(t.state("R1")->route_timeouts == 0);

    // At exactly t0 + 180 = 188 the metric becomes 16 and the flush timer is pending at 248.
    REQUIRE(t.run(sec(188.0), false).has_value());
    e = t.route("R1", "10.0.3.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->metric == RIPC_METRIC_INFINITY);
    CHECK(e->garbage_collection_started);
    CHECK(e->route_change_flag);
    CHECK(process::kp::op_ev_time(e->timer) == sec(248.0));
    RipState* s = t.state("R1");
    CHECK(s->route_timeouts == 1);
    CHECK(s->count_logs(LogSite::Timeouts) == 1);
    CHECK(s->global().rip_rte_table.size() == 3);
    // A triggered update was scheduled 1 to 5 seconds out.
    REQUIRE_FALSE(s->triggered_delay_draws.empty());
    CHECK(s->triggered_delay_draws.back() >= 1.0);
    CHECK(s->triggered_delay_draws.back() <= 5.0);

    // Just before the flush timer the entry is still there; at exactly 247 it is gone from both
    // tables, and a second Timeouts entry has been written.
    REQUIRE(t.run(sec(247.9), false).has_value());
    CHECK(t.route("R1", "10.0.3.0/24") != nullptr);
    REQUIRE(t.run(sec(248.0), false).has_value());
    CHECK(t.route("R1", "10.0.3.0/24") == nullptr);
    CHECK(t.state("R1")->global().rip_rte_table.size() == 2);
    CHECK(t.state("R1")->route_flushes == 1);
    CHECK(t.state("R1")->count_logs(LogSite::Timeouts) == 2);
    const ip::ModuleData* md = t.ip_data("R1");
    REQUIRE(md != nullptr);
    CHECK(md->fib.find(*netaddr::Ipv4Prefix::parse("10.0.3.0/24")) == nullptr);
    REQUIRE(t.run(sec(249)).has_value());
}

TEST_CASE("acceptance 19: several changes inside the delay window coalesce into one update") {
    Topology t;
    disable_sim_efficiency(t.net());
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), rip_cfg(2));
    t.add_host("H1", plain_host({"10.0.1.2/24"}));
    auto hooks = std::make_shared<PeerHooks>();
    hooks->iface = 0;
    hooks->src = "10.0.2.2";
    // Three different prefixes 0.1 s apart, each a new route and therefore a change.
    for (int k = 0; k < 3; ++k) {
        PeerSend p;
        p.at = 20.0 + 0.1 * static_cast<double>(k);
        p.dest = "10.0.2.255";
        RteUpdate u;
        u.dest_net_addr = a4("172.16." + std::to_string(k) + ".0");
        u.dest_net_smask = a4("255.255.0.0");
        u.metric = 1;
        p.updates = {u};
        hooks->sends.push_back(p);
    }
    t.add_peer("P", rip_router({"10.0.2.2/24"}), hooks);
    t.connect("R1", 0, "H1", 0, SimTime{});
    t.connect("R1", 1, "P", 0, SimTime{});
    REQUIRE(t.run(sec(30)).has_value());
    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(hooks->sent == 3);
    // One triggered update, fired once, at t + U with U in [1, 5].
    CHECK(s->triggered_updates_scheduled == 1);
    CHECK(s->triggered_updates_fired == 1);
    const auto triggered = std::count_if(s->sent.begin(), s->sent.end(), [](const SentRecord& r) {
        return r.update_code == RIPC_TRIGGERED_UPDATE;
    });
    // One message per Active address range.
    CHECK(triggered == 2);
    for (const SentRecord& r : s->sent) {
        if (r.update_code != RIPC_TRIGGERED_UPDATE) continue;
        CHECK(r.time >= sec(21.0));
        CHECK(r.time <= sec(25.0));
    }
}

TEST_CASE("acceptance 20: a regular update absorbs a pending triggered update") {
    Topology t;
    disable_sim_efficiency(t.net());
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), rip_cfg(2));
    t.add_host("H1", plain_host({"10.0.1.2/24"}));
    auto hooks = std::make_shared<PeerHooks>();
    hooks->iface = 0;
    hooks->src = "10.0.2.2";
    PeerSend p;
    p.at = 33.0;  // the next regular update of R1 is at 37.0
    p.dest = "10.0.2.255";
    RteUpdate u;
    u.dest_net_addr = a4("172.16.0.0");
    u.dest_net_smask = a4("255.255.0.0");
    u.metric = 1;
    p.updates = {u};
    hooks->sends.push_back(p);
    t.add_peer("P", rip_router({"10.0.2.2/24"}), hooks);
    t.connect("R1", 0, "H1", 0, SimTime{});
    t.connect("R1", 1, "P", 0, SimTime{});
    REQUIRE(t.run(sec(100)).has_value());
    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    REQUIRE(s->triggered_updates_scheduled == 1);
    REQUIRE(s->triggered_delay_draws.size() == 1);
    const double delay = s->triggered_delay_draws.front();
    if (delay >= 4.0) {
        // The triggered update would fall at or after the regular one, which cancels it.
        CHECK(s->triggered_updates_fired == 0);
        CHECK(s->triggered_updates_cancelled == 1);
    } else {
        CHECK(s->triggered_updates_fired == 1);
        CHECK(s->triggered_updates_cancelled == 0);
    }
    // Whatever the draw was, the route is there and the regular chain is undisturbed.
    CHECK(t.route("R1", "172.16.0.0/16") != nullptr);
    CHECK(s->regular_updates_fired == 4);  // 7, 37, 67, 97
}

TEST_CASE("acceptance 21: a change before the start time schedules no triggered update") {
    Topology t;
    disable_sim_efficiency(t.net());
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), rip_cfg(2));
    t.add_host("H1", plain_host({"10.0.1.2/24"}));
    auto hooks = std::make_shared<PeerHooks>();
    hooks->iface = 0;
    hooks->src = "10.0.2.2";
    PeerSend p;
    p.at = 3.0;  // before R1's start time of 7.0
    p.dest = "10.0.2.255";
    RteUpdate u;
    u.dest_net_addr = a4("172.16.0.0");
    u.dest_net_smask = a4("255.255.0.0");
    u.metric = 1;
    p.updates = {u};
    hooks->sends.push_back(p);
    t.add_peer("P", rip_router({"10.0.2.2/24"}), hooks);
    t.connect("R1", 0, "H1", 0, SimTime{});
    t.connect("R1", 1, "P", 0, SimTime{});
    REQUIRE(t.run(sec(20)).has_value());
    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->triggered_updates_scheduled == 0);
    REQUIRE_FALSE(s->sent.empty());
    // The first message is the regular update at exactly 7.0, and it carries the whole table.
    CHECK(s->sent.front().time == sec(7.0));
    CHECK(s->sent.front().update_code == RIPC_REGULAR_ROUTE_UPDATE);
    CHECK(s->sent.front().updates.size() == 3);  // two connected plus the learned 172.16.0.0
}

TEST_CASE("acceptance 64: simulation efficiency stops the update chain at the stop time") {
    Topology t;
    t.net().set_sim_attr(kSimAttrStopTime, process::AttrValue{100.0});
    build_s1(t);
    REQUIRE(t.run(sec(300)).has_value());
    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->sim_eff_mode == SimEffMode::Enabled);
    const auto times = regular_times(*s, 1);
    REQUIRE(times.size() == 4);
    CHECK(times[0] == sec(7.0));
    CHECK(times[1] == sec(37.0));
    CHECK(times[2] == sec(67.0));
    CHECK(times[3] == sec(97.0));
    CHECK(s->route_timeouts == 0);
    CHECK(s->count_logs(LogSite::Timeouts) == 0);
    CHECK(s->count_logs(LogSite::Performance) == 1);
}

TEST_CASE("acceptance 65: an update interval above the stop time raises it to 2 x interval + 5") {
    Topology t;
    t.net().set_sim_attr(kSimAttrStopTime, process::AttrValue{100.0});
    RipConfig c = rip_cfg(2);
    c.processes.front().timers.update_interval = 200.0;
    build_s1(t, c, c);
    REQUIRE(t.run(sec(10)).has_value());
    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->update_stop_time == 405.0);
    CHECK(s->count_logs(LogSite::AttributeSettings) == 1);
}
