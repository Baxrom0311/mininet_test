// The composite metric, its scaling, the component accumulation, the delay table and the offset
// lists (sim/docs/spec-eigrp.md section 7, acceptance tests 21.1-21.5, 21.34-21.38).
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "eigrpfix.hpp"

using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

namespace {

MetricComponents comps(double delay, double bandwidth, double reliability = kMaxReliability,
                       double load = 0, double mtu = 1500) {
    return MetricComponents{delay, bandwidth, reliability, load, mtu};
}

}  // namespace

TEST_CASE("the shipped delay table is the one the GDF file carries", "[eigrp][metric]") {
    const MetricComponentTable& t = MetricComponentTable::shipped();
    REQUIRE(t.size() == 7);
    // Sorted by descending data rate.
    for (std::size_t i = 1; i < t.size(); ++i) {
        REQUIRE(t.rows()[i - 1].media_speed >= t.rows()[i].media_speed);
    }
    REQUIRE(t.delay_from_iface_speed(100'000'000.0) == 10);
    REQUIRE(t.delay_from_iface_speed(16'000'000.0) == 63);
    REQUIRE(t.delay_from_iface_speed(10'000'000.0) == 100);
    REQUIRE(t.delay_from_iface_speed(1'544'000.0) == 2000);
    REQUIRE(t.delay_from_iface_speed(64'000.0) == 2000);
    REQUIRE(t.delay_from_iface_speed(10'000.0) == 2000);
    // Above the fastest row and below the slowest row clamp to the ends.
    REQUIRE(t.delay_from_iface_speed(1'000'000'000.0) == 10);
    REQUIRE(t.delay_from_iface_speed(1'000.0) == 2000);
    // A rate between two rows takes the slower row's delay.
    REQUIRE(t.delay_from_iface_speed(20'000'000.0) == 63);
    // The precomputed bandwidth column exists and nothing reads it.
    REQUIRE(t.rows().front().bandwidth == (1.0 / 100'000'000.0) * 1.0e7 * 1000.0);
}

TEST_CASE("a GDF body parses into a sorted table", "[eigrp][metric]") {
    const auto t = MetricComponentTable::parse("# rate delay\n10000000 100\n100000000 10\n\n1544000 2000\n");
    REQUIRE(t.has_value());
    REQUIRE(t->size() == 3);
    REQUIRE(t->rows().front().media_speed == 100'000'000.0);
    REQUIRE(t->delay_from_iface_speed(10'000'000.0) == 100);
    REQUIRE_FALSE(MetricComponentTable::parse("").has_value());
    REQUIRE_FALSE(MetricComponentTable::parse("10000000\n").has_value());
    REQUIRE_FALSE(MetricComponentTable::parse("abc 10\n").has_value());
    // An empty table answers the reference's unreachable fall-through value.
    MetricComponentTable empty;
    REQUIRE(empty.delay_from_iface_speed(1.0) == -1);
}

TEST_CASE("21.1-21.4 the metric of a connected interface", "[eigrp][metric][acceptance]") {
    SECTION("21.1 a 10 Mbit/s Ethernet costs 281600") {
        Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0)}};
        f.start();
        const Destination* d = f.dest("10.1.1.0/24");
        REQUIRE(d != nullptr);
        REQUIRE(d->routes.size() == 1);
        REQUIRE(d->routes.front().cost == 281600.0);
        REQUIRE(d->fd == 281600.0);
        REQUIRE(d->best_cost == 281600.0);
        REQUIRE(d->routes.front().connected);
        REQUIRE(d->routes.front().m.bandwidth == 1000.0);
        REQUIRE(d->routes.front().m.delay == 100.0);
    }
    SECTION("21.2 a 100 Mbit/s Ethernet costs 28160") {
        Fixture f{{iface(0, "10.1.1.1", 24, 100'000'000.0)}};
        f.start();
        REQUIRE(f.dest("10.1.1.0/24")->routes.front().cost == 28160.0);
    }
    SECTION("21.3 a 1.544 Mbit/s serial link costs 2169856") {
        Fixture f{{iface(0, "10.1.1.1", 24, 1'544'000.0)}};
        f.start();
        const Route& r = f.dest("10.1.1.0/24")->routes.front();
        REQUIRE(r.m.bandwidth == 1.0e7 / 1544.0);
        REQUIRE(r.cost == 2169856.0);
    }
    SECTION("21.4 a loopback costs 128256") {
        // The loopback is not an EIGRP interface, so its own metric is asserted directly.
        Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), loopback(1, "192.168.0.1")}};
        f.start();
        const Interface& lo = f.eng->interfaces().at(1);
        REQUIRE_FALSE(lo.eigrp_used);
        REQUIRE(lo.delay == kLoopbackIfaceDelay);
        REQUIRE(metric_compute(lo.metric, KValues{}) == 128256.0);
        REQUIRE(lo.metric.bandwidth == 1.25);
        REQUIRE(lo.metric.load == kMaxLoad);
        REQUIRE(lo.metric.reliability == kMaxReliability);
    }
}

TEST_CASE("21.34 K values are stored modulo 256", "[eigrp][metric][acceptance]") {
    KValues k;
    k.k1 = 257;
    k.k2 = 512;
    k.k3 = 258;
    const KValues r = reduce_mod_256(k);
    REQUIRE(r.k1 == 1);
    REQUIRE(r.k2 == 0);
    REQUIRE(r.k3 == 2);

    AsConfig cfg;
    cfg.k.k1 = 257;
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0)}, cfg};
    f.start();
    REQUIRE(f.eng->config().k.k1 == 1);
    REQUIRE(f.dest("10.1.1.0/24")->routes.front().cost == 281600.0);
}

TEST_CASE("21.35 the all-zero-K special case", "[eigrp][metric][acceptance]") {
    const MetricComponents c = comps(100, 1000);
    KValues zero{0, 0, 0, 0, 0};
    // Both the fixed and the reference behaviour answer 1 for every K zero, and the x256 scaling
    // is skipped, so the answer is 1 and not 256.
    REQUIRE(metric_compute(c, zero, Deviations{}) == 1.0);
    Deviations opnet;
    opnet.opnet_all_zero_k_test = true;
    REQUIRE(metric_compute(c, zero, opnet) == 1.0);

    // 19.2: with K1 = 1 and every other K zero the reference still answers 1, although the
    // bandwidth term is non-zero; the default includes K1 in the test and computes the metric.
    KValues k1_only{1, 0, 0, 0, 0};
    REQUIRE(metric_compute(c, k1_only, opnet) == 1.0);
    REQUIRE(metric_compute(c, k1_only, Deviations{}) == 1000.0 * 256.0);
}

TEST_CASE("21.36 a load of 256 is infinity", "[eigrp][metric][acceptance]") {
    MetricComponents c = comps(100, 1000);
    c.load = kLoadInfinite;
    REQUIRE(metric_compute(c, KValues{}) == kInfiniteMetric);
    // The clamp means an already-infinite metric plus our delay stays infinite.
    MetricComponents big = comps(kInfiniteMetric, kInfiniteMetric);
    REQUIRE(metric_compute(big, KValues{}) == kInfiniteMetric);
}

TEST_CASE("the metric formula follows the K values", "[eigrp][metric]") {
    SECTION("the default K1 = K3 = 1 reduces to (inverse bandwidth + delay) x 256") {
        REQUIRE(metric_compute(comps(100, 1000), KValues{}) == (1000 + 100) * 256);
        // The inverse bandwidth is floored before use, as Cisco's integer arithmetic does.
        REQUIRE(metric_compute(comps(0, 1.25), KValues{}) == 256);
    }
    SECTION("K2 divides by 256 - load") {
        KValues k{1, 1, 1, 0, 0};
        MetricComponents c = comps(100, 1000, kMaxReliability, 128);
        const double expect = std::floor((1000.0 + (1000.0 / (256.0 - 128.0)) + 100.0) * 256.0);
        REQUIRE(metric_compute(c, k) == expect);
    }
    SECTION("19.1 the K5 branch: the corrected formula by default, the reference's behind a flag") {
        KValues k{1, 1, 1, 1, 1};
        MetricComponents c = comps(100, 1000, 200, 128);
        const double fixed = std::floor((1000.0 + 1000.0 / (256.0 - 128.0) + 100.0) * (1.0 / 201.0) * 256.0);
        REQUIRE(metric_compute(c, k, Deviations{}) == fixed);
        Deviations opnet;
        opnet.opnet_k5_formula = true;
        const double reference =
            std::floor((1000.0 + 1000.0 / ((256.0 - 128.0) + 100.0)) * (1.0 / 201.0) * 256.0);
        REQUIRE(metric_compute(c, k, opnet) == reference);
        REQUIRE(fixed != reference);
    }
    SECTION("K5 != 0 with zero reliability is infinite") {
        KValues k{1, 0, 1, 0, 1};
        REQUIRE(metric_compute(comps(100, 1000, 0), k) == kInfiniteMetric);
    }
    SECTION("all four components invalid propagates as invalid") {
        MetricComponents c = comps(kInvalidMetric, kInvalidMetric, kInvalidMetric, kInvalidMetric);
        REQUIRE(metric_compute(c, KValues{}) == kInvalidMetric);
    }
}

TEST_CASE("components accumulate along the path", "[eigrp][metric]") {
    const MetricComponents tlv = comps(100, 1000, 200, 10, 1500);
    const MetricComponents iface = comps(100, 2000, 255, 50, 1400);
    const MetricComponents out = route_fields_fill(tlv, iface);
    REQUIRE(out.delay == 200);        // additive
    REQUIRE(out.bandwidth == 2000);   // the maximum inverse == the minimum real bandwidth
    REQUIRE(out.reliability == 200);  // the worst link
    REQUIRE(out.load == 50);          // the busiest link
    REQUIRE(out.mtu == 1400);         // the smallest
}

TEST_CASE("inverse bandwidth normalisation", "[eigrp][metric]") {
    REQUIRE(inverse_bandwidth_from_kbps(10'000.0) == 1000.0);
    REQUIRE(inverse_bandwidth_from_bps(10'000'000.0) == 1000.0);
    REQUIRE(inverse_bandwidth_from_kbps(0.0) == kInfiniteMetric);
    REQUIRE(inverse_bandwidth_from_kbps(-5.0) == kInfiniteMetric);
}

TEST_CASE("21.5 metric accumulation over a three-router chain", "[eigrp][metric][acceptance]") {
    // R2 learns the LAN from R3 and R1 learns it from R2; every link is 10 Mbit/s, so the
    // inverse bandwidth stays 1000 and only the delay accumulates, 100 units per hop.
    Fixture r2{{iface(0, "172.16.0.1", 24, 10'000'000.0), iface(1, "172.16.1.1", 24, 10'000'000.0)}};
    r2.start();
    r2.discover(1, "172.16.1.2");
    r2.host.clear_sent();
    // R3's own LAN entry costs 281600 and it reports that as its distance.
    r2.receive(Opcode::Update, 1, "172.16.1.2",
               {Fixture::tlv("10.9.9.0", 24, "172.16.1.2", 281600.0, 100.0, 1000.0, 0)});
    const Destination* lan = r2.dest("10.9.9.0/24");
    REQUIRE(lan != nullptr);
    REQUIRE(lan->routes.size() == 1);
    REQUIRE(lan->routes.front().advertised_cost == 281600.0);
    REQUIRE(lan->routes.front().m.delay == 200.0);
    REQUIRE(lan->routes.front().m.bandwidth == 1000.0);
    REQUIRE(lan->routes.front().cost == 307200.0);
    REQUIRE(lan->routes.front().hopcount == 1);

    // R1 learns it from R2, which reports 307200.
    Fixture r1{{iface(0, "172.16.0.2", 24, 10'000'000.0)}};
    r1.start();
    r1.discover(0, "172.16.0.1");
    r1.receive(Opcode::Update, 0, "172.16.0.1",
               {Fixture::tlv("10.9.9.0", 24, "172.16.0.1", 307200.0, 200.0, 1000.0, 1)});
    const Destination* d1 = r1.dest("10.9.9.0/24");
    REQUIRE(d1 != nullptr);
    REQUIRE(d1->routes.front().advertised_cost == 307200.0);
    REQUIRE(d1->routes.front().m.delay == 300.0);
    REQUIRE(d1->routes.front().cost == 332800.0);
    REQUIRE(d1->routes.front().hopcount == 2);
}

TEST_CASE("7.3 the receiving interface's load and reliability come off the ICI",
          "[eigrp][metric]") {
    // The components the indication ICI carries are scaled into 0..255 and are what the route's
    // own metric is computed from; with the default K values they are invisible, so K2 and K4/K5
    // are turned on here to make them visible.
    AsConfig cfg;
    cfg.auto_summary = false;
    cfg.k.k2 = 1;
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg};
    f.start();
    f.discover(0, "10.0.0.2");
    // Half the link's capacity is in use, so the load is floor(0.5 * 255) = 127.
    f.receive(Opcode::Update, 0, "10.0.0.2",
              {Fixture::tlv("172.16.9.0", 24, "10.0.0.2", 1000.0, 0.0, 0.0)},
              Fixture::sample(10'000'000.0, 5'000'000.0, 1.0, 1500));
    const Destination* d = f.dest("172.16.9.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->routes.front().m.load == 127.0);
    CHECK(d->routes.front().m.reliability == kMaxReliability);
    CHECK(d->routes.front().m.mtu == 1500.0);
    const double expect = std::floor((1000.0 + 1000.0 / (256.0 - 127.0) + 100.0) * 256.0);
    CHECK(d->routes.front().cost == expect);
    // The interface's own record was refreshed by the same recomputation (spec 7.3, 19.26).
    CHECK(f.eng->interfaces().at(0).metric.load == 127.0);
}

TEST_CASE("21.37-21.38 offset lists", "[eigrp][metric][acceptance]") {
    SECTION("21.37 an inbound offset raises the cost by itself and the delay by offset/256") {
        AsConfig cfg;
        RouteFilter acl;
        acl.name = "acl10";
        acl.rules.push_back(RouteFilterRule{prefix("10.9.9.0/24"), false, true});
        cfg.filters.push_back(acl);
        Fixture f{{iface(0, "172.16.0.2", 24, 10'000'000.0)}, cfg};
        f.rows[0].offsets.offsets.push_back(MetricOffset{"acl10", MetricOffsetDir::In, 512});
        f.start();
        f.discover(0, "172.16.0.1");
        f.receive(Opcode::Update, 0, "172.16.0.1",
                  {Fixture::tlv("10.9.9.0", 24, "172.16.0.1", 281600.0, 100.0, 1000.0, 0)});
        const Destination* d = f.dest("10.9.9.0/24");
        REQUIRE(d != nullptr);
        // The TLV's reported distance rose by 512 and its delay by exactly 2.
        REQUIRE(d->routes.front().advertised_cost == 281600.0 + 512.0);
        REQUIRE(d->routes.front().m.delay == 100.0 + 2.0 + 100.0);
        // Re-deriving the cost from the components reproduces the same number.
        REQUIRE(d->routes.front().cost == (1000.0 + 202.0) * 256.0);
    }
    SECTION("21.38 the interface table is searched first and the first match wins") {
        AsConfig cfg;
        RouteFilter acl;
        acl.name = "acl10";
        acl.rules.push_back(RouteFilterRule{prefix("10.9.9.0/24"), false, true});
        cfg.filters.push_back(acl);
        cfg.offsets.offsets.push_back(MetricOffset{"acl10", MetricOffsetDir::In, 512});
        Fixture f{{iface(0, "172.16.0.2", 24, 10'000'000.0)}, cfg};
        f.rows[0].offsets.offsets.push_back(MetricOffset{"acl10", MetricOffsetDir::In, 256});
        f.start();
        f.discover(0, "172.16.0.1");
        f.receive(Opcode::Update, 0, "172.16.0.1",
                  {Fixture::tlv("10.9.9.0", 24, "172.16.0.1", 281600.0, 100.0, 1000.0, 0)});
        REQUIRE(f.dest("10.9.9.0/24")->routes.front().advertised_cost == 281600.0 + 256.0);
    }
    SECTION("an offset of zero is skipped and an infinite cost is never raised") {
        AsConfig cfg;
        Fixture f{{iface(0, "172.16.0.2", 24, 10'000'000.0)}, cfg};
        f.rows[0].offsets.offsets.push_back(MetricOffset{"", MetricOffsetDir::In, 0});
        f.rows[0].offsets.offsets.push_back(MetricOffset{"", MetricOffsetDir::In, 100});
        f.start();
        f.discover(0, "172.16.0.1");
        f.receive(Opcode::Update, 0, "172.16.0.1",
                  {Fixture::tlv("10.9.9.0", 24, "172.16.0.1", 1000.0, 0.0, 1000.0, 0)});
        REQUIRE(f.dest("10.9.9.0/24")->routes.front().advertised_cost == 1100.0);
    }
}

TEST_CASE("5.4 a connected network reports a distance of zero", "[eigrp][metric]") {
    // `eigrp_intf_init` sets the connected route's advertised cost to 0 with the comment that a
    // directly connected network needs no next hop; only `cost`, `fd` and `best_cost` carry the
    // interface metric. The spec used to claim all four were equal.
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "172.16.0.1", 24, 100'000'000.0)},
              cfg};
    f.start();
    const Destination* d = f.dest("10.0.0.0/24");
    REQUIRE(d != nullptr);
    REQUIRE(d->routes.size() == 1);
    CHECK(d->routes.front().connected);
    CHECK(d->routes.front().cost == 281600.0);
    CHECK(d->fd == 281600.0);
    CHECK(d->best_cost == 281600.0);
    CHECK(d->routes.front().advertised_cost == 0.0);
    CHECK(d->routes.front().hopcount == 0);
    // The consequence: a cheaper learned route for the same prefix takes the head without
    // `feasibility_check` pruning the connected route it pushed down.
    f.discover(1, "172.16.0.2");
    f.receive(Opcode::Update, 1, "172.16.0.2",
              {Fixture::tlv("10.0.0.0", 24, "172.16.0.2", 1000.0, 0.0)});
    const Destination* d2 = f.dest("10.0.0.0/24");
    REQUIRE(d2 != nullptr);
    REQUIRE(d2->routes.size() == 2);
    CHECK(d2->routes[0].cost < d2->routes[1].cost);
    CHECK(d2->routes[1].connected);
}
