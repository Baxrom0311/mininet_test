#pragma once
// Deterministic node-to-partition assignment (sim/docs/netmodel.md section 6).
#include <cstdint>
#include <utility>
#include <vector>

#include "netlab/kernel/event.hpp"

namespace netlab::netmodel {

struct PartitionGraph {
    std::uint32_t nodes = 0;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;           // links (any delay)
    std::vector<std::pair<std::uint32_t, std::uint32_t>> zero_lookahead;  // must share a partition
};

// Union-find over zero-lookahead pairs; components ordered by a BFS over `edges` from node 0 (then
// the lowest unvisited node); each component goes to the least-loaded partition (ties: lowest index).
std::vector<kernel::PartitionId> assign_partitions(const PartitionGraph& g, std::uint32_t partitions);

}  // namespace netlab::netmodel
