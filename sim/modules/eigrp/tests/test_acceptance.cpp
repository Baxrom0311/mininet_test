// Convergence on real topologies, with hand-computed routing tables and hand-computed
// convergence times (sim/docs/spec-eigrp.md acceptance tests 21.5, 21.13, 21.40, 21.42).
#include <algorithm>
#include <map>
#include <queue>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "eigrpnet.hpp"

using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

namespace {

// The metric of a destination network `hops` links away over 10 Mbit/s links: the inverse
// bandwidth stays 1000 and the delay accumulates 100 units per interface traversed, including
// the one the network itself hangs off.
constexpr double metric_for_hops(int hops) { return (1000.0 + 100.0 * (hops + 1)) * 256.0; }

// Auto summary is switched off in these topologies: with 10.x LANs and 172.16.x links the node
// sits on a class boundary, and the summaries would replace the component advertisements, which
// is tested on its own in test_summary.cpp.
NodeConfig chain_config() {
    NodeConfig cfg = no_sim_efficiency();
    AsConfig as;
    as.process_id = 100;
    as.auto_summary = false;
    cfg.processes.push_back(as);
    return cfg;
}

std::string lan(int i) { return "10." + std::to_string(i) + ".0.1"; }
Ipv4Prefix lan_prefix(int i) {
    return Ipv4Prefix::parse("10." + std::to_string(i) + ".0.0/24").value();
}
std::string link_addr(int link, int which) {
    return "172.16." + std::to_string(link) + "." + std::to_string(which);
}

// A line of `n` routers. Node i has IF0 = its LAN, IF1 = towards i-1, IF2 (or IF1 on node 0) =
// towards i+1.
struct Chain {
    Topology topo;
    int n;
    explicit Chain(int count, netlab::process::NetworkConfig cfg = {}, SimTime delay = SimTime::from_ms(1))
        : topo(cfg), n(count) {
        for (int i = 0; i < n; ++i) {
            std::vector<NetIface> ifaces{nif(lan(i))};
            if (i > 0) ifaces.push_back(nif(link_addr(i - 1, 2)));
            if (i + 1 < n) ifaces.push_back(nif(link_addr(i, 1)));
            topo.add("R" + std::to_string(i), ifaces, 100, chain_config());
        }
        for (int i = 0; i + 1 < n; ++i) {
            topo.connect("R" + std::to_string(i), up_index(i), "R" + std::to_string(i + 1), 1, delay);
        }
    }
    static std::int32_t up_index(int i) { return i == 0 ? 1 : 2; }
    std::string name(int i) const { return "R" + std::to_string(i); }
};

}  // namespace

TEST_CASE("21.5 a three-router chain converges with the hand-computed metrics",
          "[eigrp][acceptance]") {
    Chain c(3);
    REQUIRE(c.topo.run(sec(10)).has_value());
    // R2's LAN is R0's two hops away, R1's one hop away; R0's own LAN is connected.
    for (int i = 0; i < 3; ++i) {
        AsEngine* e = c.topo.engine(c.name(i));
        REQUIRE(e != nullptr);
        for (int j = 0; j < 3; ++j) {
            const Destination* d = nullptr;
            for (const Destination& x : e->topology().dests()) {
                if (x.prefix == lan_prefix(j)) d = &x;
            }
            REQUIRE(d != nullptr);
            const int hops = std::abs(i - j);
            INFO("node " << i << " destination " << j);
            CHECK(d->best_cost == metric_for_hops(hops));
            CHECK(d->fd == metric_for_hops(hops));
            CHECK(d->status == DestStatus::Passive);
            REQUIRE_FALSE(d->routes.empty());
            CHECK(d->routes.front().m.bandwidth == 1000.0);
            CHECK(d->routes.front().m.delay == 100.0 * (hops + 1));
            CHECK(d->routes.front().hopcount == hops);
            if (hops == 0) {
                CHECK(d->routes.front().connected);
            } else {
                // The reported distance is the neighbour's own cost, one hop closer.
                CHECK(d->routes.front().advertised_cost == metric_for_hops(hops - 1));
            }
        }
    }
    // R1's entry for R2's LAN, spelled out as the spec does.
    AsEngine* r1 = c.topo.engine("R1");
    const Destination* lan2 = nullptr;
    for (const Destination& x : r1->topology().dests()) {
        if (x.prefix == lan_prefix(2)) lan2 = &x;
    }
    REQUIRE(lan2 != nullptr);
    CHECK(lan2->best_cost == 307200.0);
    CHECK(lan2->routes.front().advertised_cost == 281600.0);
    CHECK(lan2->routes.front().m.delay == 200.0);
    // R0's entry for R2's LAN.
    AsEngine* r0 = c.topo.engine("R0");
    const Destination* far = nullptr;
    for (const Destination& x : r0->topology().dests()) {
        if (x.prefix == lan_prefix(2)) far = &x;
    }
    REQUIRE(far != nullptr);
    CHECK(far->best_cost == 332800.0);
    CHECK(far->routes.front().advertised_cost == 307200.0);
    CHECK(far->routes.front().m.delay == 300.0);
    CHECK(far->routes.front().hopcount == 2);
}

TEST_CASE("the chain's convergence times are the hand-computed ones", "[eigrp][acceptance]") {
    // Every node starts at 5 s plus a jitter below 1e-5 s and multicasts its first Hello then.
    // A Hello reaching a neighbour creates the adjacency, and the neighbour answers in the same
    // event with a unicast Hello and a full Update, so a node has its neighbour's LAN one link
    // delay after that Hello: at 5 s + 2 delays. Each further hop costs one more delay, because
    // the triggered Update leaves in the same event as the Update that caused it.
    const SimTime delay = SimTime::from_ms(1);
    Chain c(4, {}, delay);
    REQUIRE(c.topo.run(sec(10)).has_value());
    for (int i = 0; i < c.n; ++i) {
        const netlab::ip::ModuleData* d = c.topo.ip_data(c.name(i));
        REQUIRE(d != nullptr);
        for (int j = 0; j < c.n; ++j) {
            if (i == j) continue;
            const netlab::ip::RouteEntry* e = d->fib.find(lan_prefix(j));
            INFO("node " << i << " destination " << j);
            REQUIRE(e != nullptr);
            const int hops = std::abs(i - j);
            const double expect = 5.0 + static_cast<double>(hops + 1) * delay.seconds();
            CHECK(e->insert_time.seconds() >= expect);
            CHECK(e->insert_time.seconds() <= expect + kStartTimeJitter);
            CHECK(e->hops.front().metric == metric_for_hops(hops));
        }
    }
    // The whole four-node chain has converged by 5 s + 4 delays.
    const netlab::ip::ModuleData* d0 = c.topo.ip_data("R0");
    CHECK(d0->fib.last_update().seconds() <= 5.0 + 4.0 * delay.seconds() + kStartTimeJitter);
}

TEST_CASE("21.13 the query/reply cycle on a real topology", "[eigrp][acceptance]") {
    // R0 reaches R3's LAN only through R1; R1 has two other neighbours (R2 and R4) that know
    // nothing about it, so losing the link R1-R3 drives R1 active and it queries both.
    Topology topo;
    topo.add("R0", {nif("10.0.0.1"), nif(link_addr(0, 1))}, 100, chain_config());
    topo.add("R1", {nif("10.1.0.1"), nif(link_addr(0, 2)), nif(link_addr(1, 1)), nif(link_addr(2, 1)),
                    nif(link_addr(3, 1))},
             100, chain_config());
    topo.add("R2", {nif("10.2.0.1"), nif(link_addr(1, 2))}, 100, chain_config());
    topo.add("R3", {nif("10.3.0.1"), nif(link_addr(2, 2))}, 100, chain_config());
    topo.add("R4", {nif("10.4.0.1"), nif(link_addr(3, 2))}, 100, chain_config());
    topo.connect("R0", 1, "R1", 1, SimTime::from_ms(1));
    topo.connect("R1", 2, "R2", 1, SimTime::from_ms(1));
    topo.connect("R1", 3, "R3", 1, SimTime::from_ms(1));
    topo.connect("R1", 4, "R4", 1, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(30), false).has_value());

    AsEngine* r1 = topo.engine("R1");
    REQUIRE(r1 != nullptr);
    CHECK(r1->interfaces().neighbour_count() == 4);
    const auto queries_before = r1->queries_sent();
    const netlab::ip::ModuleData* ip1 = topo.ip_data("R1");
    REQUIRE(ip1->fib.find(lan_prefix(3)) != nullptr);

    // The link R1-R3 fails.
    topo.fail_link("R1", 3, "R3", 1, sec(31));
    REQUIRE(topo.run(sec(60)).has_value());

    // R1 queried its three remaining neighbours for R3's LAN and the connected network behind
    // the failed link, and every one of them answered, so it is passive again.
    CHECK(r1->queries_sent() > queries_before);
    for (const Destination& d : r1->topology().dests()) {
        INFO(d.prefix.to_string());
        CHECK(d.status == DestStatus::Passive);
        CHECK(d.query_count == 0);
    }
    // R3's LAN is unreachable everywhere now.
    for (const std::string& name : {std::string("R0"), std::string("R1"), std::string("R2"),
                                    std::string("R4")}) {
        const netlab::ip::ModuleData* d = topo.ip_data(name);
        REQUIRE(d != nullptr);
        INFO(name);
        CHECK(d->fib.find(lan_prefix(3)) == nullptr);
    }
    AsEngine* r3 = topo.engine("R3");
    REQUIRE(r3 != nullptr);
    CHECK(r3->interfaces().at(1).neighbours.empty());
}

TEST_CASE("21.40 the convergence statistic is triggered where the spec says",
          "[eigrp][acceptance]") {
    Topology topo;
    topo.add("A", {nif("10.0.0.1")}, 100, chain_config());
    topo.add("B", {nif("10.0.0.2")}, 100, chain_config());
    topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(30), false).has_value());
    ModuleMemory* mm = topo.memory("A");
    REQUIRE(mm != nullptr);
    // Discovering the neighbour triggers it once, and so does every send of triggered updates
    // or queries. Nothing else does, so with one neighbour and no further change the count is
    // small and bounded.
    CHECK(mm->convergence_events >= 1);
    CHECK(mm->convergence_events <= 4);
    // Those triggers collapse into convergence CYCLES, which is the whole point of the shared
    // package (finding R1): discovery's several signals fall within tau of each other, so they are
    // one disturbance and not four. Two activity samples per cycle, one duration sample per cycle.
    const auto activity = topo.stat("A", stat_name::router_conv_activity);
    REQUIRE(mm->convergence.cycles >= 1);
    CHECK(mm->convergence.cycles <= mm->convergence_events);
    CHECK(activity.size() == 2 * mm->convergence.cycles);
    CHECK(topo.stat("A", stat_name::router_conv_duration).size() == mm->convergence.cycles);
    // The periodic Hellos that follow change nothing and trigger nothing.
    const std::size_t before = mm->convergence_events;
    const std::uint64_t cycles_before = mm->convergence.cycles;
    REQUIRE(topo.run(sec(60)).has_value());
    CHECK(mm->convergence_events == before);
    CHECK(mm->convergence.cycles == cycles_before);  // and no new cycle either
    CHECK(mm->convergence.idle());                   // the last one closed and nothing reopened it
}

TEST_CASE("21.42 a six-router mesh matches the analytic metric", "[eigrp][acceptance]") {
    // A ring of six routers with two chords, every link 10 Mbit/s. Node i has IF0 = its LAN and
    // one interface per incident link, in the order the links are declared.
    const std::vector<std::pair<int, int>> links = {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5},
                                                    {5, 0}, {0, 3}, {1, 4}};
    const int n = 6;
    std::vector<std::vector<int>> incident(static_cast<std::size_t>(n));
    for (std::size_t k = 0; k < links.size(); ++k) {
        incident[static_cast<std::size_t>(links[k].first)].push_back(static_cast<int>(k));
        incident[static_cast<std::size_t>(links[k].second)].push_back(static_cast<int>(k));
    }
    Topology topo;
    for (int i = 0; i < n; ++i) {
        std::vector<NetIface> ifaces{nif(lan(i))};
        for (const int k : incident[static_cast<std::size_t>(i)]) {
            ifaces.push_back(nif(link_addr(k, links[static_cast<std::size_t>(k)].first == i ? 1 : 2)));
        }
        topo.add("R" + std::to_string(i), ifaces, 100, chain_config());
    }
    auto iface_of = [&](int node, int link) {
        const auto& inc = incident[static_cast<std::size_t>(node)];
        const auto it = std::find(inc.begin(), inc.end(), link);
        return static_cast<std::int32_t>(it - inc.begin()) + 1;  // IF0 is the LAN
    };
    for (std::size_t k = 0; k < links.size(); ++k) {
        const auto [a, b] = links[k];
        topo.connect("R" + std::to_string(a), iface_of(a, static_cast<int>(k)),
                     "R" + std::to_string(b), iface_of(b, static_cast<int>(k)), SimTime::from_ms(1));
    }
    REQUIRE(topo.run(sec(30)).has_value());

    // Breadth-first search over the link graph: every link costs the same, so the shortest path
    // in hops is the cheapest path in metric (the metric is monotone in the accumulated delay).
    std::vector<std::vector<int>> dist(static_cast<std::size_t>(n),
                                       std::vector<int>(static_cast<std::size_t>(n), -1));
    for (int s = 0; s < n; ++s) {
        std::queue<int> q;
        dist[static_cast<std::size_t>(s)][static_cast<std::size_t>(s)] = 0;
        q.push(s);
        while (!q.empty()) {
            const int u = q.front();
            q.pop();
            for (const int k : incident[static_cast<std::size_t>(u)]) {
                const auto [a, b] = links[static_cast<std::size_t>(k)];
                const int v = a == u ? b : a;
                if (dist[static_cast<std::size_t>(s)][static_cast<std::size_t>(v)] >= 0) continue;
                dist[static_cast<std::size_t>(s)][static_cast<std::size_t>(v)] =
                    dist[static_cast<std::size_t>(s)][static_cast<std::size_t>(u)] + 1;
                q.push(v);
            }
        }
    }
    for (int i = 0; i < n; ++i) {
        const netlab::ip::ModuleData* d = topo.ip_data("R" + std::to_string(i));
        REQUIRE(d != nullptr);
        for (int j = 0; j < n; ++j) {
            if (i == j) continue;
            const netlab::ip::RouteEntry* e = d->fib.find(lan_prefix(j));
            INFO("node " << i << " destination " << j << " hops "
                         << dist[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)]);
            REQUIRE(e != nullptr);
            const int hops = dist[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)];
            CHECK(e->hops.front().metric == metric_for_hops(hops));
            // With variance 1 only the equal-cost paths are installed, and every one of them
            // carries the same metric.
            for (const netlab::ip::NextHop& h : e->hops) CHECK(h.metric == metric_for_hops(hops));
        }
    }
}

TEST_CASE("a failure and a recovery leave the mesh with the analytic metrics again",
          "[eigrp][acceptance]") {
    // R0 - R1 - R2 with a direct R0 - R2 link: losing R0-R2 costs one hop, getting it back
    // restores the original metric.
    Topology topo;
    topo.add("R0", {nif("10.0.0.1"), nif(link_addr(0, 1)), nif(link_addr(2, 1))}, 100, chain_config());
    topo.add("R1", {nif("10.1.0.1"), nif(link_addr(0, 2)), nif(link_addr(1, 1))}, 100, chain_config());
    topo.add("R2", {nif("10.2.0.1"), nif(link_addr(1, 2)), nif(link_addr(2, 2))}, 100, chain_config());
    topo.connect("R0", 1, "R1", 1, SimTime::from_ms(1));
    topo.connect("R1", 2, "R2", 1, SimTime::from_ms(1));
    topo.connect("R0", 2, "R2", 2, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(30), false).has_value());
    const netlab::ip::ModuleData* d0 = topo.ip_data("R0");
    REQUIRE(d0 != nullptr);
    REQUIRE(d0->fib.find(lan_prefix(2)) != nullptr);
    CHECK(d0->fib.find(lan_prefix(2))->hops.front().metric == metric_for_hops(1));

    topo.fail_link("R0", 2, "R2", 2, sec(31));
    REQUIRE(topo.run(sec(80), false).has_value());
    REQUIRE(d0->fib.find(lan_prefix(2)) != nullptr);
    CHECK(d0->fib.find(lan_prefix(2))->hops.front().metric == metric_for_hops(2));
    for (const Destination& d : topo.engine("R0")->topology().dests()) {
        INFO(d.prefix.to_string());
        CHECK(d.status == DestStatus::Passive);
    }

    topo.recover_link("R0", 2, "R2", 2, sec(81));
    REQUIRE(topo.run(sec(140)).has_value());
    REQUIRE(d0->fib.find(lan_prefix(2)) != nullptr);
    CHECK(d0->fib.find(lan_prefix(2))->hops.front().metric == metric_for_hops(1));
    const netlab::ip::ModuleData* d2 = topo.ip_data("R2");
    REQUIRE(d2->fib.find(lan_prefix(0)) != nullptr);
    CHECK(d2->fib.find(lan_prefix(0))->hops.front().metric == metric_for_hops(1));
}
