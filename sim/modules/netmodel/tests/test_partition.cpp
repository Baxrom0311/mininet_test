#include <catch2/catch_test_macros.hpp>

#include "netlab/netmodel/partition.hpp"

using namespace netlab;
using namespace netlab::netmodel;

TEST_CASE("partitioner honours zero-delay constraints and merges by increasing delay", "[partition]") {
    // 0-1 zero delay, 1-2 1ms, 2-3 5ms, 3-4 2ms, 4-5 zero
    std::vector<PartitionConstraint> c = {
        {0, 1, SimTime{}}, {1, 2, SimTime::from_ms(1)}, {2, 3, SimTime::from_ms(5)}, {3, 4, SimTime::from_ms(2)}, {4, 5, SimTime{}},
    };
    auto p6 = partition_nodes(6, c, 6);
    REQUIRE(p6 == std::vector<kernel::PartitionId>{0, 0, 1, 2, 3, 3});
    auto p3 = partition_nodes(6, c, 3);
    // merge 1-2 (1ms) first: {0,1,2},{3},{4,5}
    REQUIRE(p3 == std::vector<kernel::PartitionId>{0, 0, 0, 1, 2, 2});
    auto p2 = partition_nodes(6, c, 2);
    // then 3-4 (2ms): {0,1,2},{3,4,5}
    REQUIRE(p2 == std::vector<kernel::PartitionId>{0, 0, 0, 1, 1, 1});
    REQUIRE(min_cross_lookahead(c, p2) == SimTime::from_ms(5));
    auto p1 = partition_nodes(6, c, 1);
    REQUIRE(p1 == std::vector<kernel::PartitionId>(6, 0));
    REQUIRE(min_cross_lookahead(c, p1) == SimTime::max());
}

TEST_CASE("partitioner is independent of constraint order and handles disconnected nodes", "[partition]") {
    std::vector<PartitionConstraint> c = {{3, 2, SimTime::from_ms(2)}, {0, 1, SimTime::from_ms(1)}};
    auto a = partition_nodes(6, c, 2);
    std::vector<PartitionConstraint> rev(c.rbegin(), c.rend());
    auto b = partition_nodes(6, rev, 2);
    REQUIRE(a == b);
    for (auto id : a) REQUIRE(id < 2);
    // Groups numbered by lowest node index.
    REQUIRE(a[0] == 0);
    auto many = partition_nodes(4, {}, 8);
    REQUIRE(many == std::vector<kernel::PartitionId>{0, 1, 2, 3});
    // invalid constraints are ignored
    std::vector<PartitionConstraint> bad = {{0, 0, SimTime{}}, {0, 99, SimTime{}}};
    REQUIRE(partition_nodes(2, bad, 2) == std::vector<kernel::PartitionId>{0, 1});
}
