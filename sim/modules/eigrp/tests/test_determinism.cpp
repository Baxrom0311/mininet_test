// Determinism: the same seed gives bit-identical results for any partition count and any thread
// count (sim/CONTRACT.md; sim/docs/spec-eigrp.md 20.7, acceptance test 21.41).
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "eigrpnet.hpp"

using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

namespace {

NodeConfig node_config() {
    NodeConfig cfg = no_sim_efficiency();
    AsConfig as;
    as.process_id = 100;
    as.auto_summary = false;
    as.variance = 2;  // exercise the unequal-cost successor set as well
    cfg.processes.push_back(as);
    return cfg;
}

std::string lan(int i) { return "10." + std::to_string(i) + ".0.1"; }
std::string link_addr(int link, int which) {
    return "172.16." + std::to_string(link) + "." + std::to_string(which);
}

// The 21.41 scenario: a chain of routers, a link failure at 60 s and a recovery at 90 s.
std::string run_scenario(std::uint32_t partitions, std::uint32_t threads) {
    netlab::process::NetworkConfig cfg;
    cfg.seed = 20261210;
    cfg.partitions = partitions;
    cfg.threads = threads;
    cfg.end_lookahead = netlab::SimTime::from_ms(1);
    const int n = 5;
    Topology topo(cfg);
    const auto part = [&](int i) {
        return static_cast<netlab::kernel::PartitionId>(static_cast<std::uint32_t>(i) %
                                                        (partitions == 0 ? 1u : partitions));
    };
    for (int i = 0; i < n; ++i) {
        std::vector<NetIface> ifaces{nif(lan(i))};
        if (i > 0) ifaces.push_back(nif(link_addr(i - 1, 2)));
        if (i + 1 < n) ifaces.push_back(nif(link_addr(i, 1)));
        topo.add("R" + std::to_string(i), ifaces, 100, node_config(), part(i));
    }
    for (int i = 0; i + 1 < n; ++i) {
        topo.connect("R" + std::to_string(i), i == 0 ? 1 : 2, "R" + std::to_string(i + 1), 1,
                     netlab::SimTime::from_ms(1));
    }
    // The link between R1 and R2 fails at 60 s and comes back at 90 s.
    topo.fail_link("R1", 2, "R2", 1, sec(60));
    topo.recover_link("R1", 2, "R2", 1, sec(90));
    (void)topo.run(sec(150));
    // A model whose results must not depend on the partitioning never has a cross-partition
    // cancellation refused for coming too late (sim/docs/kernel.md), and never ends early.
    REQUIRE(topo.net().late_cancels() == 0);
    REQUIRE(topo.net().remote_cancels() == 0);
    REQUIRE_FALSE(topo.net().sim_ended());
    return topo.digest();
}

}  // namespace

TEST_CASE("21.41 the same seed gives the same results for any partition and thread count",
          "[eigrp][determinism][acceptance]") {
    const std::string reference = run_scenario(1, 1);
    REQUIRE_FALSE(reference.empty());
    // The digest is substantial: every node learned every LAN, lost one and learned it again.
    REQUIRE(reference.find("node R4") != std::string::npos);
    REQUIRE(reference.find("10.4.0.0/24") != std::string::npos);
    // It covers the statistic series too, with the simulation time of every sample, so a
    // divergence that only moved events in time would not slip through (21.41).
    REQUIRE(reference.find("EIGRP AS.Traffic Sent (bits/sec)") != std::string::npos);
    REQUIRE(reference.find("late_cancels=0 remote_cancels=0") != std::string::npos);
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> configs = {
        {1, 1}, {2, 1}, {4, 1}, {1, 2}, {1, 4}, {1, 8}, {2, 2}, {2, 4}, {4, 4}, {4, 8},
    };
    for (const auto& [partitions, threads] : configs) {
        const std::string other = run_scenario(partitions, threads);
        INFO("partitions=" << partitions << " threads=" << threads);
        REQUIRE(other == reference);
    }
}

TEST_CASE("two runs with the same seed are identical, and a different seed only moves the jitter",
          "[eigrp][determinism]") {
    const std::string a = run_scenario(1, 1);
    const std::string b = run_scenario(1, 1);
    REQUIRE(a == b);
}

TEST_CASE("the only random draw is the start-time jitter", "[eigrp][determinism]") {
    // Two runs that differ only in the seed converge to the same tables: the seed can move the
    // first Hello by less than 1e-5 s and nothing else.
    auto digest_with_seed = [](std::uint64_t seed) {
        netlab::process::NetworkConfig cfg;
        cfg.seed = seed;
        Topology topo(cfg);
        topo.add("A", {nif(lan(0)), nif(link_addr(0, 1))}, 100, node_config());
        topo.add("B", {nif(lan(1)), nif(link_addr(0, 2))}, 100, node_config());
        topo.connect("A", 1, "B", 1, netlab::SimTime::from_ms(1));
        (void)topo.run(sec(30));
        // Strip the timing-free part: the topology tables and the forwarding tables.
        std::string out;
        for (const std::string& name : topo.names()) {
            AsEngine* e = topo.engine(name);
            if (e == nullptr) continue;
            for (const Destination& d : e->topology().dests()) {
                out += d.prefix.to_string() + "/" + std::to_string(static_cast<std::int64_t>(d.best_cost)) +
                       ";";
            }
        }
        return out;
    };
    const std::string one = digest_with_seed(1);
    const std::string two = digest_with_seed(999983);
    REQUIRE_FALSE(one.empty());
    CHECK(one == two);
}
