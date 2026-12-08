#include "netlab/netmodel/partition.hpp"

#include <algorithm>
#include <deque>
#include <numeric>

namespace netlab::netmodel {

namespace {
std::uint32_t find_root(std::vector<std::uint32_t>& parent, std::uint32_t x) {
    while (parent[x] != x) {
        parent[x] = parent[parent[x]];
        x = parent[x];
    }
    return x;
}
}  // namespace

std::vector<kernel::PartitionId> assign_partitions(const PartitionGraph& g, std::uint32_t partitions) {
    const std::uint32_t n = g.nodes;
    std::vector<kernel::PartitionId> out(n, 0);
    if (n == 0 || partitions <= 1) return out;

    // union-find over zero-lookahead constraints
    std::vector<std::uint32_t> parent(n);
    std::iota(parent.begin(), parent.end(), 0u);
    for (const auto& [a, b] : g.zero_lookahead) {
        if (a >= n || b >= n) continue;
        const auto ra = find_root(parent, a), rb = find_root(parent, b);
        if (ra != rb) parent[std::max(ra, rb)] = std::min(ra, rb);
    }
    std::vector<std::uint32_t> comp(n);
    std::vector<std::uint32_t> comp_size(n, 0);
    for (std::uint32_t i = 0; i < n; ++i) {
        comp[i] = find_root(parent, i);
        ++comp_size[comp[i]];
    }

    // BFS order over the link graph
    std::vector<std::vector<std::uint32_t>> adj(n);
    for (const auto& [a, b] : g.edges) {
        if (a >= n || b >= n) continue;
        adj[a].push_back(b);
        adj[b].push_back(a);
    }
    for (auto& v : adj) std::sort(v.begin(), v.end());
    std::vector<bool> visited(n, false);
    std::vector<std::uint32_t> order;
    order.reserve(n);
    for (std::uint32_t s = 0; s < n; ++s) {
        if (visited[s]) continue;
        std::deque<std::uint32_t> q{s};
        visited[s] = true;
        while (!q.empty()) {
            const auto u = q.front();
            q.pop_front();
            order.push_back(u);
            for (auto v : adj[u])
                if (!visited[v]) {
                    visited[v] = true;
                    q.push_back(v);
                }
        }
    }

    // greedy: each component (in order of first appearance) to the least-loaded partition
    std::vector<std::uint32_t> load(partitions, 0);
    std::vector<std::int64_t> comp_part(n, -1);
    for (auto u : order) {
        const auto c = comp[u];
        if (comp_part[c] < 0) {
            std::uint32_t best = 0;
            for (std::uint32_t p = 1; p < partitions; ++p)
                if (load[p] < load[best]) best = p;
            comp_part[c] = best;
            load[best] += comp_size[c];
        }
        out[u] = static_cast<kernel::PartitionId>(comp_part[c]);
    }
    return out;
}

}  // namespace netlab::netmodel
