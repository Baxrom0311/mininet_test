// DUAL: the feasibility condition, local computation, the active/passive machine, queries and
// replies, variance and the traffic share (sim/docs/spec-eigrp.md sections 8, 9, 10;
// acceptance tests 21.11-21.19).
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "eigrpfix.hpp"

using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

namespace {

// The cost this router computes for a TLV that arrived over a 10 Mbit/s interface: the inverse
// bandwidth is max(tlv, 1000) and the delay is tlv + 100.
double cost_over_10m(double tlv_delay, double tlv_bandwidth = 1000.0) {
    return (std::max(tlv_bandwidth, 1000.0) + tlv_delay + 100.0) * 256.0;
}

// Three routers A, B and C, each on its own 10 Mbit/s interface of our router.
Fixture three_neighbours(AsConfig cfg = {}, Deviations dev = {}) {
    cfg.auto_summary = false;  // keep the destinations explicit
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0),
               iface(2, "10.0.2.1", 24, 10'000'000.0)},
              std::move(cfg), dev};
    f.start();
    f.discover(0, "10.0.0.2");  // A
    f.discover(1, "10.0.1.2");  // B
    f.discover(2, "10.0.2.2");  // C
    f.host.clear_sent();
    return f;
}

}  // namespace

TEST_CASE("21.11 the feasibility condition accepts and rejects", "[eigrp][dual][acceptance]") {
    Fixture f = three_neighbours();
    // A advertises the destination; the first route sets FD with no feasibility test at all.
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 100000.0, 300.0)});
    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    const double fd = cost_over_10m(300.0);
    REQUIRE(d->fd == fd);
    REQUIRE(d->best_cost == fd);
    REQUIRE(d->routes.size() == 1);
    REQUIRE(d->successor_count == 1);

    SECTION("a reported distance equal to the feasible distance is rejected") {
        f.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", fd, 300.0)});
        const Destination* after = f.dest("172.16.5.0/24");
        REQUIRE(after != nullptr);
        CHECK(after->routes.size() == 1);
        CHECK(after->successor_count == 1);
    }
    SECTION("a reported distance one below it is accepted as a feasible successor") {
        // Its own computed cost is worse than the successor's, so with variance 1 it is not a
        // successor and never reaches the FIB.
        f.receive(Opcode::Update, 1, "10.0.1.2",
                  {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", fd - 1.0, 500.0)});
        const Destination* after = f.dest("172.16.5.0/24");
        REQUIRE(after != nullptr);
        REQUIRE(after->routes.size() == 2);
        CHECK(after->successor_count == 1);
        CHECK(after->routes[1].advertised_cost == fd - 1.0);
        CHECK(after->routes[1].cost == cost_over_10m(500.0));
        CHECK(f.host.fib_count(prefix("172.16.5.0/24")) == 1);
    }
    SECTION("the reference keeps a tie at the pruning sites, which the flag reproduces") {
        Deviations dev;
        dev.opnet_tie_feasibility = true;
        Fixture g = three_neighbours(AsConfig{}, dev);
        g.receive(Opcode::Update, 0, "10.0.0.2",
                  {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 100000.0, 300.0)});
        // Acceptance still rejects RD == FD: only the two pruning sites differ (19.3).
        g.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", fd, 300.0)});
        CHECK(g.dest("172.16.5.0/24")->routes.size() == 1);
    }
}

TEST_CASE("21.12 local computation sends no query", "[eigrp][dual][acceptance]") {
    Fixture f = three_neighbours();
    const double fd = cost_over_10m(300.0);
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 100000.0, 300.0)});
    f.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", fd - 1.0, 500.0)});
    REQUIRE(f.dest("172.16.5.0/24")->routes.size() == 2);
    f.host.clear_sent();

    // A is lost (its hold timer expires): the feasible successor through B takes over locally.
    // Spec correction: the test says "fail the link to A", but a *link* failure additionally
    // drives that interface's own connected network active (spec 13.3), so the zero-query
    // assertion only holds for the loss of a neighbour. The link-failure variant is asserted
    // below.
    f.expire_neighbour(0, "10.0.0.2");
    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->status == DestStatus::Passive);
    CHECK(d->routes.size() == 1);
    CHECK(d->routes.front().successor_addr == addr("10.0.1.2"));
    CHECK(d->best_cost == cost_over_10m(500.0));
    CHECK(f.host.count(Opcode::Query) == 0);
    // One triggered Update per remaining neighbour (B and C).
    CHECK(f.host.count(Opcode::Update) == 2);
    // The FIB now points at B.
    REQUIRE(f.host.fib_count(prefix("172.16.5.0/24")) == 1);
    CHECK(f.host.table.at(prefix("172.16.5.0/24")).front().next_hop == addr("10.0.1.2"));
}

TEST_CASE("a link failure also drives that interface's connected network active",
          "[eigrp][dual][acceptance]") {
    // The other half of 21.12: the destination with a feasible successor is still resolved
    // locally, but the connected network behind the failed link goes active and is queried,
    // because a LAN may still be reachable through another router (spec 13.3).
    Fixture f = three_neighbours();
    const double fd = cost_over_10m(300.0);
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 100000.0, 300.0)});
    f.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", fd - 1.0, 500.0)});
    f.host.clear_sent();

    f.eng->link_fail_rec(EventType::LinkFail, 0);
    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->status == DestStatus::Passive);  // resolved locally, as in 21.12
    const Destination* conn = f.dest("10.0.0.0/24");
    REQUIRE(conn != nullptr);
    CHECK(conn->status == DestStatus::Active);
    CHECK(conn->query_count == 2);
    // One Query per remaining neighbour, and it carries only the connected network.
    REQUIRE(f.host.count(Opcode::Query) == 2);
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode != Opcode::Query) continue;
        REQUIRE(m.tlvs.size() == 1);
        CHECK(m.tlvs.front().destination == addr("10.0.0.0"));
    }
}

TEST_CASE("21.13 going active, the query/reply cycle", "[eigrp][dual][acceptance]") {
    Fixture f = three_neighbours();
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 100000.0, 300.0)});
    REQUIRE(f.dest("172.16.5.0/24")->routes.size() == 1);
    f.host.clear_sent();

    f.eng->link_fail_rec(EventType::LinkFail, 0);
    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->status == DestStatus::Active);
    CHECK(d->query_count == 2);
    CHECK(d->fd == kInfiniteMetric);
    // Exactly two Queries, one to B and one to C, each unicast.
    REQUIRE(f.host.count(Opcode::Query) == 2);
    std::vector<Ipv4Address> queried;
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode == Opcode::Query) queried.push_back(m.dest_addr);
    }
    CHECK(queried == std::vector<Ipv4Address>{addr("10.0.1.2"), addr("10.0.2.2")});
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode == Opcode::Query) CHECK_FALSE(m.multicast);
    }
    f.host.clear_sent();

    // B replies with a usable route, C with one that is worse.
    f.receive(Opcode::Reply, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", 50000.0, 400.0)});
    CHECK(f.dest("172.16.5.0/24")->status == DestStatus::Active);
    CHECK(f.dest("172.16.5.0/24")->query_count == 1);
    f.receive(Opcode::Reply, 2, "10.0.2.2", {Fixture::tlv("172.16.5.0", 24, "10.0.2.2", 60000.0, 900.0)});

    const Destination* after = f.dest("172.16.5.0/24");
    REQUIRE(after != nullptr);
    CHECK(after->status == DestStatus::Passive);
    CHECK(after->query_count == 0);
    // The cheapest reply became the successor and the new feasible distance.
    CHECK(after->routes.front().successor_addr == addr("10.0.1.2"));
    CHECK(after->fd == cost_over_10m(400.0));
    CHECK(after->best_cost == cost_over_10m(400.0));
    // Exactly two triggered Updates, one per remaining neighbour.
    CHECK(f.host.count(Opcode::Update) == 2);
}

TEST_CASE("21.14 stuck in active, with no timer", "[eigrp][dual][acceptance]") {
    Fixture f = three_neighbours();
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 100000.0, 300.0)});
    const double stale_cost = f.dest("172.16.5.0/24")->routes.front().cost;
    f.eng->link_fail_rec(EventType::LinkFail, 0);
    f.host.clear_sent();
    // Only B replies; C never does and never fails.
    f.receive(Opcode::Reply, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", 50000.0, 400.0)});

    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->status == DestStatus::Active);
    CHECK(d->query_count == 1);
    // The FIB still points at the stale next hop with the stale (now infinite) metric: going
    // active updates the entry in place rather than withdrawing it (19.5).
    REQUIRE(f.host.fib_count(prefix("172.16.5.0/24")) == 1);
    const FibCall& entry = f.host.table.at(prefix("172.16.5.0/24")).front();
    CHECK(entry.next_hop == addr("10.0.0.2"));
    CHECK(entry.metric == kInfiniteMetric);
    CHECK(stale_cost < kInfiniteMetric);
    // No SIA timer was armed and no log entry was written: that is the reference's behaviour.
    for (const FakeTimer& t : f.host.timers) CHECK_FALSE(AsEngine::is_sia_code(t.code));
    CHECK(f.host.logs.empty());
}

TEST_CASE("21.15 an SIA resolved by a failure", "[eigrp][dual][acceptance]") {
    Fixture f = three_neighbours();
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 100000.0, 300.0)});
    f.eng->link_fail_rec(EventType::LinkFail, 0);
    // Nobody replies, then the link to B fails and the link to C fails too.
    f.host.clear_sent();
    f.eng->link_fail_rec(EventType::LinkFail, 1);
    const Destination* mid = f.dest("172.16.5.0/24");
    REQUIRE(mid != nullptr);
    CHECK(mid->status == DestStatus::Active);
    CHECK(mid->query_count == 1);
    f.eng->link_fail_rec(EventType::LinkFail, 2);

    // Every awaited reply has been synthesised as infinite, so DUAL completed and the
    // destination has no route left: it is deleted and advertised as unreachable.
    CHECK(f.dest("172.16.5.0/24") == nullptr);
    CHECK(f.host.table.find(prefix("172.16.5.0/24")) == f.host.table.end());
}

TEST_CASE("21.15b the optional SIA timer completes DUAL on its own", "[eigrp][dual]") {
    Deviations dev;
    dev.sia_timer = true;
    dev.active_time = 60;
    Fixture f = three_neighbours(AsConfig{}, dev);
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 100000.0, 300.0)});
    f.eng->link_fail_rec(EventType::LinkFail, 0);
    REQUIRE(f.dest("172.16.5.0/24")->status == DestStatus::Active);
    // A timer was armed for this destination (the connected network behind the failed link went
    // active too and has its own). It is copied out, because receiving grows the timer vector.
    const auto code = f.eng->sia_code_of(f.dest("172.16.5.0/24")->id);
    REQUIRE(code.has_value());
    CHECK(AsEngine::is_sia_code(*code));
    CHECK_FALSE(AsEngine::is_rtp_code(*code));
    const int want = *code;
    std::optional<FakeTimer> sia;
    for (const FakeTimer& t : f.host.timers) {
        if (t.code == want && !t.cancelled) sia = t;
    }
    REQUIRE(sia.has_value());
    CHECK(sia->at.seconds() == 60.0);
    // B replies, C does not; the timer then gives up on C.
    f.receive(Opcode::Reply, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", 50000.0, 400.0)});
    f.host.fire(sia->id);
    f.eng->sia_timeout(sia->code);
    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->status == DestStatus::Passive);
    CHECK(d->query_count == 0);
    CHECK(d->routes.front().successor_addr == addr("10.0.1.2"));
    CHECK_FALSE(f.host.logs.empty());
}

TEST_CASE("21.16 a query for an unknown prefix is answered with infinity",
          "[eigrp][dual][acceptance]") {
    Fixture f = three_neighbours();
    f.receive(Opcode::Query, 0, "10.0.0.2", {Fixture::tlv("192.168.77.0", 24, "10.0.0.2", 1000.0, 10.0)});
    REQUIRE(f.host.count(Opcode::Reply) == 1);
    const OutMessage* reply = nullptr;
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode == Opcode::Reply) reply = &m;
    }
    REQUIRE(reply != nullptr);
    REQUIRE(reply->tlvs.size() == 1);
    const RouteTlv& t = reply->tlvs.front();
    CHECK(t.cost == 4294967295.0);
    CHECK(t.m.load == 256.0);
    CHECK(t.m.reliability == 0.0);
    CHECK(t.m.delay == 0.0);
    CHECK(t.m.bandwidth == 0.0);
    CHECK(t.m.mtu == 0.0);
    CHECK(t.hopcount == 0);
    CHECK(t.next_hop == addr("10.0.0.1"));
    CHECK(t.destination == addr("192.168.77.0"));
    CHECK(t.prefix_length == 24);
    CHECK(reply->dest_addr == addr("10.0.0.2"));
}

TEST_CASE("21.17 a query while already active is answered from the stale information",
          "[eigrp][dual][acceptance]") {
    Fixture f = three_neighbours();
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 100000.0, 300.0)});
    f.eng->link_fail_rec(EventType::LinkFail, 0);
    REQUIRE(f.dest("172.16.5.0/24")->query_count == 2);
    f.host.clear_sent();

    // B queries the same destination before the replies arrive.
    f.receive(Opcode::Query, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", 1000.0, 10.0)});
    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->status == DestStatus::Active);
    CHECK(d->query_count == 2);  // unchanged
    // It is answered immediately, with our current (stale) information.
    REQUIRE(f.host.count(Opcode::Reply) == 1);
    CHECK(f.host.count(Opcode::Query) == 0);
}

TEST_CASE("21.18 variance 1 versus 2", "[eigrp][dual][acceptance]") {
    // Two routes to the same destination with costs 281600 and 332800: the second is within
    // twice the first but not within once.
    auto build = [](int variance) {
        AsConfig cfg;
        cfg.variance = variance;
        Fixture f = three_neighbours(cfg);
        // Reported distances well below the feasible distance so both are feasible.
        f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 1000.0, 0.0)});
        f.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", 1000.0, 100.0)});
        return f;
    };
    const double best = cost_over_10m(0.0);    // (1000 + 100) * 256 = 281600
    const double second = cost_over_10m(100.0);  // (1000 + 200) * 256 = 307200
    REQUIRE(best == 281600.0);
    REQUIRE(second == 307200.0);

    SECTION("variance 1 installs one next hop") {
        Fixture f = build(1);
        const Destination* d = f.dest("172.16.5.0/24");
        REQUIRE(d != nullptr);
        CHECK(d->routes.size() == 2);
        CHECK(d->successor_count == 1);
        CHECK(f.host.fib_count(prefix("172.16.5.0/24")) == 1);
    }
    SECTION("variance 2 installs both, each with its own metric") {
        Fixture f = build(2);
        const Destination* d = f.dest("172.16.5.0/24");
        REQUIRE(d != nullptr);
        CHECK(d->routes.size() == 2);
        CHECK(d->successor_count == 2);
        REQUIRE(f.host.fib_count(prefix("172.16.5.0/24")) == 2);
        const auto& hops = f.host.table.at(prefix("172.16.5.0/24"));
        CHECK(hops[0].metric == best);
        CHECK(hops[1].metric == second);
    }
}

TEST_CASE("21.19 traffic share Minimum versus Balanced", "[eigrp][dual][acceptance]") {
    auto build = [](TrafficShare share) {
        AsConfig cfg;
        cfg.variance = 2;
        cfg.traffic_share = share;
        Fixture f = three_neighbours(cfg);
        f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 1000.0, 0.0)});
        f.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", 1000.0, 100.0)});
        return f;
    };
    SECTION("Balanced installs every successor") {
        Fixture f = build(TrafficShare::Balanced);
        CHECK(f.dest("172.16.5.0/24")->successor_count == 2);
        CHECK(f.host.fib_count(prefix("172.16.5.0/24")) == 2);
    }
    SECTION("Minimum installs only the best-cost routes, the route table keeps both") {
        Fixture f = build(TrafficShare::Minimum);
        const Destination* d = f.dest("172.16.5.0/24");
        REQUIRE(d != nullptr);
        CHECK(d->successor_count == 2);
        REQUIRE(f.host.fib_count(prefix("172.16.5.0/24")) == 1);
        CHECK(f.host.table.at(prefix("172.16.5.0/24")).front().metric == cost_over_10m(0.0));
    }
}

TEST_CASE("an update reporting a distance at or above FD is ignored, not acted on",
          "[eigrp][dual]") {
    // spec 8.3: an update whose reported distance is finite but not below the feasible distance
    // is discarded before DUAL is reached, so only an *infinite* report from the sole successor
    // can drive a destination active from an Update. A Query has no such guard (spec 9.3).
    Fixture f = three_neighbours();
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 100000.0, 300.0)});
    const Destination* before = f.dest("172.16.5.0/24");
    REQUIRE(before != nullptr);
    const double fd = before->fd;
    const double cost = before->routes.front().cost;
    f.host.clear_sent();
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", fd, 900.0)});
    const Destination* after = f.dest("172.16.5.0/24");
    REQUIRE(after != nullptr);
    CHECK(after->status == DestStatus::Passive);
    CHECK(after->routes.front().cost == cost);
    CHECK(f.host.sent.empty());
}

TEST_CASE("an update from the old successor while active survives without a reply",
          "[eigrp][dual]") {
    // The work-around for the absent reliable transport (spec 6.5): the information is inserted
    // into the reply list in cost order and `query_count` is untouched.
    Fixture f = three_neighbours();
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 100000.0, 300.0)});
    // Drive it active by an unreachable report from the sole successor.
    RouteTlv dead = Fixture::tlv("172.16.5.0", 24, "10.0.0.2", kInfiniteMetric, 0.0);
    dead.m.load = kLoadInfinite;
    f.receive(Opcode::Update, 0, "10.0.0.2", {dead});
    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    REQUIRE(d->status == DestStatus::Active);
    const int before = d->query_count;
    const std::size_t routes = d->routes.size();
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 10.0, 50.0)});
    const Destination* after = f.dest("172.16.5.0/24");
    REQUIRE(after != nullptr);
    CHECK(after->query_count == before);
    CHECK(after->routes.size() == routes + 1);
    CHECK(after->status == DestStatus::Active);
}

TEST_CASE("the successor set is always a cost-ordered prefix of the route list", "[eigrp][dual]") {
    AsConfig cfg;
    cfg.variance = 3;
    Fixture f = three_neighbours(cfg);
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 1000.0, 200.0)});
    f.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", 1000.0, 0.0)});
    f.receive(Opcode::Update, 2, "10.0.2.2", {Fixture::tlv("172.16.5.0", 24, "10.0.2.2", 1000.0, 100.0)});
    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    REQUIRE(d->routes.size() == 3);
    for (std::size_t i = 1; i < d->routes.size(); ++i) {
        CHECK(d->routes[i - 1].cost <= d->routes[i].cost);
    }
    CHECK(d->routes.front().successor_addr == addr("10.0.1.2"));
    CHECK(d->best_cost == cost_over_10m(0.0));
    // Everything within three times the best cost is a successor.
    CHECK(d->successor_count == 3);
    CHECK(f.host.fib_count(prefix("172.16.5.0/24")) == 3);
}

TEST_CASE("a route whose cost rises leaves the successor set", "[eigrp][dual]") {
    AsConfig cfg;
    cfg.variance = 1;
    Fixture f = three_neighbours(cfg);
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 1000.0, 0.0)});
    f.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", 1000.0, 0.0)});
    REQUIRE(f.dest("172.16.5.0/24")->successor_count == 2);
    REQUIRE(f.host.fib_count(prefix("172.16.5.0/24")) == 2);
    // The second route's cost rises above the best: it is still feasible, so it stays stored but
    // stops being a successor.
    f.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", 1000.0, 300.0)});
    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->routes.size() == 2);
    CHECK(d->successor_count == 1);
    CHECK(f.host.fib_count(prefix("172.16.5.0/24")) == 1);
}

TEST_CASE("an infinite update withdraws the only route and deletes the destination",
          "[eigrp][dual]") {
    Fixture f = three_neighbours();
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 1000.0, 0.0)});
    REQUIRE(f.dest("172.16.5.0/24") != nullptr);
    f.host.clear_sent();
    // An unreachable report from the sole successor drives DUAL; with other neighbours present
    // the destination goes active and is queried.
    RouteTlv dead = Fixture::tlv("172.16.5.0", 24, "10.0.0.2", kInfiniteMetric, 0.0);
    dead.m.load = kLoadInfinite;
    f.receive(Opcode::Update, 0, "10.0.0.2", {dead});
    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->status == DestStatus::Active);
    CHECK(f.host.count(Opcode::Query) == 2);
    // Both neighbours answer with infinity: nothing is left, so the destination goes.
    RouteTlv unreach = Fixture::tlv("172.16.5.0", 24, "10.0.1.2", kInfiniteMetric, 0.0);
    unreach.m.load = kLoadInfinite;
    f.receive(Opcode::Reply, 1, "10.0.1.2", {unreach});
    RouteTlv unreach2 = Fixture::tlv("172.16.5.0", 24, "10.0.2.2", kInfiniteMetric, 0.0);
    unreach2.m.load = kLoadInfinite;
    f.receive(Opcode::Reply, 2, "10.0.2.2", {unreach2});
    CHECK(f.dest("172.16.5.0/24") == nullptr);
    CHECK(f.host.table.find(prefix("172.16.5.0/24")) == f.host.table.end());
}

TEST_CASE("19.10 the SIA timer's interrupt code is a slot, not the destination id",
          "[eigrp][dual][timers]") {
    // Destination ids count every destination ever created and are never reused, so a code
    // derived from one leaves the SIA range on a flapping network -- after which the interrupt is
    // dispatched as an RTP retransmission, which drops it, and nothing resolves a destination
    // stuck in active. The code is a slot taken from the live timers instead.
    CHECK(AsEngine::is_sia_code(AsEngine::kSiaCodeBase));
    CHECK(AsEngine::is_sia_code(AsEngine::kRtpCodeBase - 1));
    CHECK_FALSE(AsEngine::is_sia_code(AsEngine::kRtpCodeBase));
    CHECK_FALSE(AsEngine::is_rtp_code(AsEngine::kRtpCodeBase - 1));
    CHECK(AsEngine::is_rtp_code(AsEngine::kRtpCodeBase));
    CHECK_FALSE(AsEngine::is_sia_code(0));
    CHECK_FALSE(AsEngine::is_rtp_code(0));

    Deviations dev;
    dev.sia_timer = true;
    dev.active_time = 60;
    Fixture f = three_neighbours(AsConfig{}, dev);

    // Churn the table: every round learns ten destinations and the node failure deletes them, so
    // the id counter runs well past the number of destinations that are ever live at once.
    for (int round = 0; round < 30; ++round) {
        std::vector<RouteTlv> tlvs;
        for (int i = 0; i < 10; ++i) {
            tlvs.push_back(Fixture::tlv(std::format("172.20.{}.0", i), 24, "10.0.0.2", 0, 300, 1000, 1));
        }
        f.receive(Opcode::Update, 0, "10.0.0.2", tlvs);
        f.eng->down_node_process();
        f.eng->node_recover({});
        f.discover(0, "10.0.0.2");
        f.discover(1, "10.0.1.2");
        f.discover(2, "10.0.2.2");
    }
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.5.0", 24, "10.0.0.2", 0, 300, 1000, 1)});
    const Destination* d = f.dest("172.16.5.0/24");
    REQUIRE(d != nullptr);
    REQUIRE(d->id > 300);  // the ids really did run away from the live count
    f.eng->link_fail_rec(EventType::LinkFail, 0);
    REQUIRE(f.dest("172.16.5.0/24")->status == DestStatus::Active);

    const auto code = f.eng->sia_code_of(f.dest("172.16.5.0/24")->id);
    REQUIRE(code.has_value());
    CHECK(AsEngine::is_sia_code(*code));
    // A slot, so it stays next to the base however many destinations have come and gone. With the
    // code derived from the id this would be kSiaCodeBase + 300-odd and climbing.
    CHECK(*code - AsEngine::kSiaCodeBase < 8);

    SECTION("the slot goes back when DUAL completes") {
        const int before = *code;
        // Every awaited reply arrives, so DUAL completes and the timer is disarmed.
        f.receive(Opcode::Reply, 1, "10.0.1.2",
                  {Fixture::tlv("172.16.5.0", 24, "10.0.1.2", 0, 400, 1000, 1)});
        f.receive(Opcode::Reply, 2, "10.0.2.2",
                  {Fixture::tlv("172.16.5.0", 24, "10.0.2.2", 0, 500, 1000, 1)});
        const Destination* done = f.dest("172.16.5.0/24");
        REQUIRE(done != nullptr);
        REQUIRE(done->status == DestStatus::Passive);
        CHECK_FALSE(f.eng->sia_code_of(done->id).has_value());
        // The next destination to go active takes the slot that was given back.
        f.receive(Opcode::Update, 1, "10.0.1.2",
                  {Fixture::tlv("172.17.9.0", 24, "10.0.1.2", 0, 300, 1000, 1)});
        f.eng->link_fail_rec(EventType::LinkFail, 1);
        const Destination* next = f.dest("172.17.9.0/24");
        REQUIRE(next != nullptr);
        REQUIRE(next->status == DestStatus::Active);
        CHECK(f.eng->sia_code_of(next->id) == before);
    }
}
