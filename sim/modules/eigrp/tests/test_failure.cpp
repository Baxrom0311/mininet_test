// Failure and recovery (sim/docs/spec-eigrp.md section 13; acceptance tests 21.8, 21.30-21.32).
#include <catch2/catch_test_macros.hpp>

#include "eigrpfix.hpp"
#include "eigrpnet.hpp"

using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

TEST_CASE("21.8 the hold timer expires exactly one hold time after the last Hello",
          "[eigrp][failure][acceptance]") {
    Topology topo;
    topo.add("A", {nif("10.0.0.1"), nif("10.1.0.1")}, 100, no_sim_efficiency());
    topo.add("B", {nif("10.0.0.2"), nif("10.2.0.1")}, 100, no_sim_efficiency());
    topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
    // B's interface towards A fails at 60 s, so no Hello of B's reaches A after that.
    topo.fail_iface("B", 0, sec(60));
    REQUIRE(topo.run(sec(100)).has_value());

    AsEngine* ea = topo.engine("A");
    REQUIRE(ea != nullptr);
    // A has lost the neighbour and the route to B's far network.
    CHECK(ea->interfaces().at(0).neighbours.empty());
    bool has_far = false;
    for (const Destination& d : ea->topology().dests()) {
        if (d.prefix == Ipv4Prefix::parse("10.2.0.0/24").value() && !d.routes.empty()) has_far = true;
    }
    CHECK_FALSE(has_far);
    const netlab::ip::ModuleData* ipd = topo.ip_data("A");
    REQUIRE(ipd != nullptr);
    CHECK(ipd->fib.find(Ipv4Prefix::parse("10.2.0.0/24").value()) == nullptr);

    // The declaration happened one hold time (15 s) after the last Hello that got through. The
    // last Hello B sent before the failure left at 60 s - epsilon, i.e. at 55 s + jitter, so the
    // neighbour went down between 70 s and 75 s + jitter.
    const auto table_size = topo.stat("A", stat_name::as_table_size, 0);
    REQUIRE_FALSE(table_size.empty());
    const SimTime down = table_size.back().time;
    CHECK(down.seconds() >= 70.0);
    CHECK(down.seconds() <= 75.0 + kStartTimeJitter);
}

TEST_CASE("21.30 node failure clears everything but the summaries",
          "[eigrp][failure][acceptance]") {
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), iface(1, "172.16.1.1", 24, 10'000'000.0)}};
    f.start();
    f.discover(0, "10.1.1.2");
    f.discover(1, "172.16.1.2");
    // Three learned destinations on top of the two connected networks and the two summaries.
    f.receive(Opcode::Update, 1, "172.16.1.2",
              {Fixture::tlv("192.168.1.0", 24, "172.16.1.2", 1000.0, 0.0),
               Fixture::tlv("192.168.2.0", 24, "172.16.1.2", 1000.0, 0.0),
               Fixture::tlv("192.168.3.0", 24, "172.16.1.2", 1000.0, 0.0)});
    REQUIRE(f.eng->topology().num_destinations() == 7);
    f.host.clear_sent();

    f.eng->down_node_process();
    // Only the two summaries survive, with empty route lists.
    CHECK(f.eng->topology().num_destinations() == 2);
    for (const Destination& d : f.eng->topology().dests()) {
        CHECK(d.summary());
        CHECK(d.components.empty());
        CHECK(d.best_cost == kInfiniteMetric);
        CHECK(d.fd == kInfiniteMetric);
    }
    // No neighbour anywhere, and no packet sent.
    CHECK(f.eng->interfaces().neighbour_count() == 0);
    CHECK(f.host.sent.empty());
    // Every EIGRP-owned FIB entry is gone except the summaries' own discard routes, which the
    // reference leaves in place because the summary destinations survive.
    for (const auto& [p, hops] : f.host.table) {
        CHECK((p == prefix("10.0.0.0/8") || p == prefix("172.16.0.0/16")));
    }
    // The periodic Hello chain is cancelled, so a failed node stays silent.
    CHECK_FALSE(f.host.next_timer().has_value());
}

TEST_CASE("21.31 node recovery restarts cleanly", "[eigrp][failure][acceptance]") {
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), iface(1, "172.16.1.1", 24, 10'000'000.0)}};
    f.start();
    f.discover(0, "10.1.1.2");
    f.receive(Opcode::Update, 0, "10.1.1.2", {Fixture::tlv("192.168.1.0", 24, "10.1.1.2", 1000.0, 0.0)});
    f.eng->down_node_process();
    f.host.clear_sent();

    f.eng->node_recover({});
    // One Hello on each EIGRP interface, immediately.
    REQUIRE(f.host.count(Opcode::Hello) == 2);
    for (const OutMessage& m : f.host.sent) {
        CHECK(m.opcode == Opcode::Hello);
        CHECK(m.multicast);
    }
    // Both connected networks are back with the metric of 21.1, and the summaries are rebuilt.
    const Destination* c1 = f.dest("10.1.1.0/24");
    const Destination* c2 = f.dest("172.16.1.0/24");
    REQUIRE(c1 != nullptr);
    REQUIRE(c2 != nullptr);
    CHECK(c1->routes.front().cost == 281600.0);
    CHECK(c2->routes.front().cost == 281600.0);
    CHECK(c1->summary_status == SummaryRole::SummarizedAddr);
    const Destination* s = f.summary("10.0.0.0/8");
    REQUIRE(s != nullptr);
    REQUIRE(s->components.size() == 1);
    CHECK(s->best_cost == 281600.0);
    // The destination learned before the failure is gone; the tables are sorted.
    CHECK(f.dest("192.168.1.0/24") == nullptr);
    const auto& dests = f.eng->topology().dests();
    for (std::size_t i = 1; i < dests.size(); ++i) {
        CHECK_FALSE(TopologyTable::before(dests[i], dests[i - 1]));
    }
}

TEST_CASE("21.32 link recovery sends one Hello", "[eigrp][failure][acceptance]") {
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0)}};
    f.start();
    f.eng->first_hello_send();
    f.discover(0, "10.0.0.2");
    f.discover(1, "10.0.1.2");
    f.host.clear_sent();

    SECTION("with a finite stop time the periodic grid is kept") {
        // The guard is (no stop time) || (schedule_next && next < stop_time), so with a stop
        // time configured the recovery Hello does not re-arm the chain.
        f.eng->set_stop_time(SimTime::from_seconds(365.0));
        f.eng->link_fail_rec(EventType::LinkFail, 0);
        f.host.clear_sent();
        const std::size_t timers_before = f.host.timers.size();
        f.eng->link_fail_rec(EventType::LinkRec, 0);
        CHECK(f.host.count(Opcode::Hello) == 1);
        // No new hello timer was scheduled for interface 0.
        std::size_t new_hello_timers = 0;
        for (std::size_t i = timers_before; i < f.host.timers.size(); ++i) {
            if (f.host.timers[i].code == 0) ++new_hello_timers;
        }
        CHECK(new_hello_timers == 0);
    }
    SECTION("with simulation efficiency disabled the reference re-arms the chain") {
        // Spec correction to 21.32: section 6.2's guard, verified in the reference, re-arms the
        // chain whenever there is no stop time at all, `schedule_next` or not. The acceptance
        // test's preamble disables simulation efficiency, so this is the case it actually runs.
        f.eng->set_stop_time(std::nullopt);
        f.eng->link_fail_rec(EventType::LinkFail, 0);
        f.host.clear_sent();
        const std::size_t timers_before = f.host.timers.size();
        f.eng->link_fail_rec(EventType::LinkRec, 0);
        CHECK(f.host.count(Opcode::Hello) == 1);
        std::size_t new_hello_timers = 0;
        for (std::size_t i = timers_before; i < f.host.timers.size(); ++i) {
            if (f.host.timers[i].code == 0) ++new_hello_timers;
        }
        CHECK(new_hello_timers == 1);
    }
}

TEST_CASE("link recovery reinstalls the connected network", "[eigrp][failure]") {
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0)}};
    f.start();
    f.discover(1, "10.0.1.2");
    f.eng->link_fail_rec(EventType::LinkFail, 0);
    const Destination* down = f.dest("10.0.0.0/24");
    REQUIRE(down != nullptr);
    CHECK(down->status == DestStatus::Active);
    CHECK(down->best_cost == kInfiniteMetric);
    f.host.clear_sent();

    f.eng->link_fail_rec(EventType::LinkRec, 0);
    const Destination* up = f.dest("10.0.0.0/24");
    REQUIRE(up != nullptr);
    CHECK(up->best_cost == 281600.0);
    CHECK(up->routes.front().connected);
    CHECK(up->routes.front().cost == 281600.0);
    // The FIB entry carries the recomputed cost, not the reference's literal zero (19.18).
    REQUIRE(f.host.fib_count(prefix("10.0.0.0/24")) >= 1);
    bool saw_real_metric = false;
    for (const FibCall& c : f.host.fib_calls) {
        if (c.prefix == prefix("10.0.0.0/24") && c.metric == 281600.0) saw_real_metric = true;
    }
    CHECK(saw_real_metric);

    // With the reference's behaviour the metric is 0.
    Deviations dev;
    dev.opnet_recovery_metric_zero = true;
    Fixture g{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0)},
              AsConfig{}, dev};
    g.start();
    g.discover(1, "10.0.1.2");
    g.eng->link_fail_rec(EventType::LinkFail, 0);
    g.host.fib_calls.clear();
    g.eng->link_fail_rec(EventType::LinkRec, 0);
    bool saw_zero = false;
    for (const FibCall& c : g.host.fib_calls) {
        if (c.prefix == prefix("10.0.0.0/24") && c.metric == 0.0 && !c.null0) saw_zero = true;
    }
    CHECK(saw_zero);
}

TEST_CASE("a neighbour loss with no other neighbour completes DUAL immediately",
          "[eigrp][failure]") {
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}};
    f.start();
    f.discover(0, "10.0.0.2");
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.9.0", 24, "10.0.0.2", 1000.0, 0.0)});
    REQUIRE(f.dest("172.16.9.0/24") != nullptr);
    f.host.clear_sent();
    // The only neighbour is gone, so there is nobody to query: DUAL completes at once and the
    // destination is deleted without ever going active.
    f.expire_neighbour(0, "10.0.0.2");
    CHECK(f.dest("172.16.9.0/24") == nullptr);
    CHECK(f.host.count(Opcode::Query) == 0);
    CHECK(f.host.table.find(prefix("172.16.9.0/24")) == f.host.table.end());
}

TEST_CASE("a failure resolves an active destination through stuck-in-active",
          "[eigrp][failure]") {
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0),
               iface(2, "10.0.2.1", 24, 10'000'000.0)}};
    f.start();
    f.discover(0, "10.0.0.2");
    f.discover(1, "10.0.1.2");
    f.discover(2, "10.0.2.2");
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.9.0", 24, "10.0.0.2", 1000.0, 0.0)});
    f.expire_neighbour(0, "10.0.0.2");
    REQUIRE(f.dest("172.16.9.0/24")->status == DestStatus::Active);
    REQUIRE(f.dest("172.16.9.0/24")->query_count == 2);

    // B replies, then C is lost: its synthetic infinite reply brings the count to zero.
    f.receive(Opcode::Reply, 1, "10.0.1.2", {Fixture::tlv("172.16.9.0", 24, "10.0.1.2", 500.0, 0.0)});
    CHECK(f.dest("172.16.9.0/24")->query_count == 1);
    f.expire_neighbour(2, "10.0.2.2");
    const Destination* d = f.dest("172.16.9.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->status == DestStatus::Passive);
    CHECK(d->query_count == 0);
    CHECK(d->routes.front().successor_addr == addr("10.0.1.2"));
}

TEST_CASE("a neighbour that had already replied has its reply rewritten as infinite",
          "[eigrp][failure]") {
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0),
               iface(2, "10.0.2.1", 24, 10'000'000.0)}};
    f.start();
    f.discover(0, "10.0.0.2");
    f.discover(1, "10.0.1.2");
    f.discover(2, "10.0.2.2");
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.9.0", 24, "10.0.0.2", 1000.0, 0.0)});
    f.expire_neighbour(0, "10.0.0.2");
    f.receive(Opcode::Reply, 1, "10.0.1.2", {Fixture::tlv("172.16.9.0", 24, "10.0.1.2", 500.0, 0.0)});
    REQUIRE(f.dest("172.16.9.0/24")->query_count == 1);
    const std::size_t routes = f.dest("172.16.9.0/24")->routes.size();
    // B, which had replied, now goes down: its reply becomes infinite and moves to the tail,
    // and the query count is untouched.
    f.expire_neighbour(1, "10.0.1.2");
    const Destination* d = f.dest("172.16.9.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->query_count == 1);
    CHECK(d->routes.size() == routes);
    CHECK(d->routes.back().cost == kInfiniteMetric);
    CHECK(d->routes.back().successor_addr == addr("10.0.1.2"));
    CHECK(d->status == DestStatus::Active);
}

TEST_CASE("a link failure on an interface outside this AS is ignored, not fatal",
          "[eigrp][failure]") {
    // IF1 carries no EIGRP routing-protocol bit, so `eigrp_used` is false and there is no
    // connected destination for its network (spec 5.4). Failing its link used to reach
    // `down_interface_process`'s "no topology entry" internal error, which is `op_sim_end`:
    // the run was cut short at that instant and `run_until` still reported success.
    Topology topo;
    NetIface plain = nif("172.16.1.1");
    plain.runs_eigrp = false;
    topo.add("R0", {nif("10.0.0.1"), plain}, 100, no_sim_efficiency());
    topo.add("R1", {nif("10.0.0.2"), nif("10.2.0.1")}, 100, no_sim_efficiency());
    topo.connect("R0", 0, "R1", 0, SimTime::from_ms(1));
    topo.fail_iface("R0", 1, sec(31));
    REQUIRE(topo.run(sec(60)).has_value());
    CHECK_FALSE(topo.net().sim_ended());

    AsEngine* e = topo.engine("R0");
    REQUIRE(e != nullptr);
    CHECK_FALSE(e->interfaces().at(1).eigrp_used);
    CHECK(e->topology().find(Ipv4Prefix::parse("172.16.1.0/24").value(), DestType::Explicit) ==
          std::nullopt);
    // Everything after 31 s still ran: the adjacency on IF0 is up and R1's far network is known.
    CHECK(e->interfaces().at(0).neighbours.size() == 1);
    const auto far = e->topology().find(Ipv4Prefix::parse("10.2.0.0/24").value(), DestType::Explicit);
    REQUIRE(far.has_value());
    CHECK_FALSE(e->topology().at(*far).routes.empty());
}

TEST_CASE("an interface whose AS(es) row names another AS is ignored by a link failure",
          "[eigrp][failure]") {
    // The same path reached through the supported `AS(es)` attribute of spec 16.2 instead of
    // through IP's routing-protocol bits.
    Topology topo;
    NetIface other = nif("172.16.1.1");
    other.ases = {999};
    topo.add("R0", {nif("10.0.0.1"), other}, 100, no_sim_efficiency());
    topo.add("R1", {nif("10.0.0.2"), nif("10.2.0.1")}, 100, no_sim_efficiency());
    topo.connect("R0", 0, "R1", 0, SimTime::from_ms(1));
    topo.fail_iface("R0", 1, sec(31));
    REQUIRE(topo.run(sec(60)).has_value());
    CHECK_FALSE(topo.net().sim_ended());
    AsEngine* e = topo.engine("R0");
    REQUIRE(e != nullptr);
    CHECK_FALSE(e->interfaces().at(1).eigrp_used);
    CHECK(e->interfaces().at(0).neighbours.size() == 1);
}
