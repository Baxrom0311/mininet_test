#include "netlab/netmodel/partition.hpp"

#include <algorithm>
#include <numeric>

namespace netlab::netmodel {

namespace {
struct UnionFind {
    std::vector<std::uint32_t> parent;
    explicit UnionFind(std::size_t n) : parent(n) { std::iota(parent.begin(), parent.end(), 0u); }
    std::uint32_t find(std::uint32_t x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    }
    bool unite(std::uint32_t a, std::uint32_t b) {
        a = find(a);
        b = find(b);
        if (a == b) return false;
        if (a < b) parent[b] = a; else parent[a] = b;  // root = lowest index: deterministic numbering
        return true;
    }
};
}  // namespace

std::vector<kernel::PartitionId> partition_nodes(std::size_t node_count, std::span<const PartitionConstraint> constraints,
                                                 std::uint32_t partitions) {
    const auto n = static_cast<std::uint32_t>(node_count);
    UnionFind uf(n);
    std::size_t groups = n;
    std::vector<PartitionConstraint> edges;
    for (const auto& c : constraints) {
        if (c.a >= n || c.b >= n || c.a == c.b) continue;
        if (c.min_delay.ps() <= 0) {
            if (uf.unite(c.a, c.b)) --groups;
        } else {
            edges.push_back(c);
        }
    }
    const std::size_t target = std::max<std::uint32_t>(partitions, 1);
    // Kruskal by increasing delay, ties by (min index, max index).
    std::sort(edges.begin(), edges.end(), [](const PartitionConstraint& x, const PartitionConstraint& y) {
        if (x.min_delay != y.min_delay) return x.min_delay < y.min_delay;
        const auto xa = std::min(x.a, x.b), xb = std::max(x.a, x.b);
        const auto ya = std::min(y.a, y.b), yb = std::max(y.a, y.b);
        return std::tie(xa, xb) < std::tie(ya, yb);
    });
    for (const auto& e : edges) {
        if (groups <= target) break;
        if (uf.unite(e.a, e.b)) --groups;
    }
    // Still too many groups (disconnected components): merge smallest-index roots pairwise.
    if (groups > target) {
        std::vector<std::uint32_t> roots;
        for (std::uint32_t i = 0; i < n; ++i)
            if (uf.find(i) == i) roots.push_back(i);
        // Round robin: root k joins root (k % target).
        for (std::size_t k = target; k < roots.size(); ++k) uf.unite(roots[k % target], roots[k]);
    }
    // Number groups by lowest node index.
    std::vector<kernel::PartitionId> out(n, 0);
    std::vector<std::uint32_t> root_to_id(n, kNone);
    std::uint32_t next = 0;
    for (std::uint32_t i = 0; i < n; ++i) {
        const auto r = uf.find(i);
        if (root_to_id[r] == kNone) root_to_id[r] = next++;
        out[i] = root_to_id[r];
    }
    return out;
}

SimTime min_cross_lookahead(std::span<const PartitionConstraint> constraints, std::span<const kernel::PartitionId> assignment) {
    SimTime best = SimTime::max();
    for (const auto& c : constraints) {
        if (c.a >= assignment.size() || c.b >= assignment.size()) continue;
        if (assignment[c.a] != assignment[c.b] && c.min_delay < best) best = c.min_delay;
    }
    return best;
}

}  // namespace netlab::netmodel
