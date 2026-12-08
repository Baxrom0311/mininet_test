#include <catch2/catch_test_macros.hpp>

#include "netlab/netmodel/partition.hpp"

using namespace netlab::netmodel;

TEST_CASE("assign_partitions: zero-lookahead pairs share a partition, loads balance, result is deterministic") {
    PartitionGraph g;
    g.nodes = 10;
    for (std::uint32_t i = 0; i + 1 < 10; ++i) g.edges.emplace_back(i, i + 1);
    g.zero_lookahead = {{2, 3}, {3, 4}, {8, 9}};
    auto a = assign_partitions(g, 3);
    REQUIRE(a.size() == 10);
    CHECK(a[2] == a[3]);
    CHECK(a[3] == a[4]);
    CHECK(a[8] == a[9]);
    std::vector<int> load(3, 0);
    for (auto p : a) {
        REQUIRE(p < 3);
        load[p]++;
    }
    for (int l : load) CHECK(l >= 2);
    CHECK(assign_partitions(g, 3) == a);
    CHECK(a[0] == 0);  // BFS starts at node 0, first component goes to partition 0
}

TEST_CASE("assign_partitions: one partition or no nodes") {
    PartitionGraph g;
    g.nodes = 4;
    CHECK(assign_partitions(g, 1) == std::vector<netlab::kernel::PartitionId>(4, 0));
    CHECK(assign_partitions(PartitionGraph{}, 4).empty());
    auto a = assign_partitions(g, 8);  // isolated nodes spread one per partition
    CHECK(a == std::vector<netlab::kernel::PartitionId>{0, 1, 2, 3});
}

TEST_CASE("assign_partitions: a fully zero-lookahead graph collapses into one partition") {
    PartitionGraph g;
    g.nodes = 5;
    for (std::uint32_t i = 0; i + 1 < 5; ++i) g.zero_lookahead.emplace_back(i, i + 1);
    auto a = assign_partitions(g, 4);
    for (auto p : a) CHECK(p == 0);
}
