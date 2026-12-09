// Determinism: the same seed must give bit-identical results for any partition count and any
// thread count, and the one random draw of the routing core must come from the calling process's
// own stream (spec 9.4; acceptance tests 68 and 69).
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "dvnet.hpp"
#include "rtefix.hpp"

using namespace netlab::rtesupport;
using namespace netlab::rtesupport::testing;

namespace {

std::string run_scenario(std::uint32_t partitions, std::uint32_t threads) {
    NetworkConfig cfg;
    cfg.seed = 20261209;
    cfg.partitions = partitions;
    cfg.threads = threads;
    cfg.end_lookahead = netlab::SimTime::from_seconds(0.01);
    DvScenario s(20, netlab::SimTime::from_seconds(0.001), cfg, /*with_second_protocol=*/true);
    s.run(5.0);
    return s.digest();
}

}  // namespace

TEST_CASE("acceptance 68: 20 nodes, two protocols and redistribution both ways are deterministic") {
    const std::string reference = run_scenario(1, 1);
    REQUIRE_FALSE(reference.empty());
    // Every node learned every other node's LAN, so the digest is substantial.
    REQUIRE(reference.find("node 19") != std::string::npos);
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> configs = {
        {1, 1}, {2, 1}, {4, 1}, {1, 2}, {1, 4}, {1, 8}, {2, 2}, {2, 4}, {4, 4}, {4, 8},
    };
    for (const auto& [partitions, threads] : configs) {
        const std::string other = run_scenario(partitions, threads);
        INFO("partitions=" << partitions << " threads=" << threads);
        REQUIRE(other == reference);
    }
}

TEST_CASE("acceptance 69: the next-hop draw comes from the calling process's own stream") {
    auto two_hop_table = []() {
        auto f = std::make_unique<Fixture>();
        f->add_local(0, "10.0.0.0", 24);
        f->add_local(1, "10.0.1.0", 24);
        f->table().set_usage_threshold(-1);
        const Prefix p = p4("172.16.0.0", 16);
        REQUIRE(f->install(p, h4("10.0.0.1"), RouteProto::Rip, 120, 1).outcome == AddOutcome::Created);
        REQUIRE(f->install(p, h4("10.0.1.1"), RouteProto::Rip, 120, 1).outcome == AddOutcome::HopAdded);
        return f;
    };
    // One "forwarding process" draws from its own stream; another node's draws are interleaved
    // between them and must not shift the sequence.
    auto sequence_alone = [&two_hop_table]() {
        auto f = two_hop_table();
        netlab::rng::Rng mine(77, 1, 0);
        auto u = Fixture::from_rng(mine);
        std::string seq;
        for (int i = 0; i < 200; ++i) {
            const auto r = f->table().lookup(h4("172.16.5.5"), u);
            REQUIRE(r.found);
            seq += r.next_hop == h4("10.0.0.1") ? 'a' : 'b';
        }
        return seq;
    };
    auto sequence_interleaved = [&two_hop_table]() {
        auto f = two_hop_table();
        auto other = two_hop_table();
        netlab::rng::Rng mine(77, 1, 0);
        netlab::rng::Rng theirs(77, 2, 0);
        auto u = Fixture::from_rng(mine);
        auto v = Fixture::from_rng(theirs);
        std::string seq;
        for (int i = 0; i < 200; ++i) {
            // The other node forwards a varying number of packets first.
            for (int k = 0; k <= i % 3; ++k) (void)other->table().lookup(h4("172.16.5.5"), v);
            const auto r = f->table().lookup(h4("172.16.5.5"), u);
            REQUIRE(r.found);
            seq += r.next_hop == h4("10.0.0.1") ? 'a' : 'b';
        }
        return seq;
    };
    const std::string alone = sequence_alone();
    REQUIRE(alone.size() == 200);
    REQUIRE(sequence_interleaved() == alone);
    // And the sequence is a pure function of the stream, so repeating it reproduces it.
    REQUIRE(sequence_alone() == alone);
}

TEST_CASE("the table's own iteration order is a pure function of its contents") {
    // Inserting the same prefixes in two different orders must give the same entry order, which
    // is what makes the digest above stable.
    auto build = [](bool reverse) {
        auto f = std::make_unique<Fixture>();
        f->add_local(0, "10.0.0.0", 24);
        std::vector<Prefix> prefixes;
        netlab::rng::Rng r(5, 1, 0);
        for (int i = 0; i < 200; ++i) {
            const auto len = static_cast<unsigned>(r.uniform_int(8, 32));
            prefixes.push_back(
                Prefix::v4(Ipv4Prefix{Ipv4Address{static_cast<std::uint32_t>(r.uniform_int(0, 0xFFFFFFFF))}, len}));
        }
        if (reverse) std::reverse(prefixes.begin(), prefixes.end());
        for (const Prefix& p : prefixes) {
            AddRequest req;
            req.prefix = p;
            req.next_hop = h4("10.0.0.9");
            req.port = PortInfo{0, 0};
            req.proto = routeproc_id(RouteProto::Ospf);
            req.admin_distance = 110;
            (void)f->table().add(req);
        }
        std::string out;
        for (const RouteEntry* e : f->table().entries()) out += e->dest_prefix.to_string() + ";";
        return out;
    };
    REQUIRE(build(false) == build(true));
}
