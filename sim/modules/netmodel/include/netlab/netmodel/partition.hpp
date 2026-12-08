#pragma once
// Deterministic partitioner: zero-delay constraints first, then Kruskal-style merging by
// increasing link delay until `partitions` groups remain.
#include <cstdint>
#include <span>
#include <vector>

#include "netlab/kernel/event.hpp"
#include "netlab/netmodel/network.hpp"

namespace netlab::netmodel {

// Returns node -> partition (0..k-1, k <= partitions) for the given constraints and node count.
// Groups are numbered by their lowest node index. Nodes without constraints are singletons until
// merged to reach the requested count (singletons merge last, by index).
std::vector<kernel::PartitionId> partition_nodes(std::size_t node_count, std::span<const PartitionConstraint> constraints,
                                                 std::uint32_t partitions);

inline std::vector<kernel::PartitionId> partition_network(const Network& net, std::uint32_t partitions) {
    return partition_nodes(net.node_count(), net.partition_constraints(), partitions);
}

// Smallest lookahead between different partitions under `assignment` (SimTime::max() if none).
SimTime min_cross_lookahead(std::span<const PartitionConstraint> constraints, std::span<const kernel::PartitionId> assignment);

}  // namespace netlab::netmodel
