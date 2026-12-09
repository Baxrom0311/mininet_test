#include "netlab/ospf/graph.hpp"

#include <algorithm>
#include <queue>
#include <utility>

namespace netlab::ospf {

std::size_t Graph::add_vertex(VertexKey key, std::int64_t client, bool* created) {
    const auto it = index_.find(key);
    if (it != index_.end()) {
        if (created != nullptr) *created = false;
        return it->second;
    }
    const std::size_t i = vertices_.size();
    vertices_.push_back(Vertex{key, client});
    index_.emplace(key, i);
    if (created != nullptr) *created = true;
    return i;
}

std::optional<std::size_t> Graph::find_vertex(const VertexKey& key) const {
    const auto it = index_.find(key);
    if (it == index_.end()) return std::nullopt;
    return it->second;
}

std::size_t Graph::add_edge(std::size_t from, std::size_t to, std::int64_t client, double weight) {
    const std::size_t i = edges_.size();
    edges_.push_back(Edge{from, to, client, weight});
    return i;
}

bool Graph::edge_exists(std::size_t from, std::size_t to) const {
    return std::any_of(edges_.begin(), edges_.end(),
                       [from, to](const Edge& e) { return e.from == from && e.to == to; });
}

bool ospf_consider(const Graph& g, const Graph::Edge& e) {
    if (e.from >= g.vertex_count() || e.to >= g.vertex_count()) return false;
    if (g.vertex(e.from).key.type != NodeType::Router) return false;  // cannot route through a network
    if (g.vertex(e.to).key.type != NodeType::Router) return true;     // a network needs no reverse edge
    return g.edge_exists(e.to, e.from);
}

ShortestPaths single_source_compute(const Graph& g, std::size_t root, const ConsiderProc& consider) {
    const std::size_t n = g.vertex_count();
    ShortestPaths sp;
    sp.root = root;
    sp.cost.assign(n, ShortestPaths::kUnreachable);
    sp.first_hops.assign(n, {});
    if (root >= n) return sp;

    // One pass over the edges decides usability, so the hook is called exactly once per edge and
    // its result cannot depend on the search order.
    std::vector<bool> usable(g.edge_count(), false);
    std::vector<std::vector<std::size_t>> out_edges(n);
    std::vector<std::vector<std::size_t>> in_edges(n);
    for (std::size_t i = 0; i < g.edge_count(); ++i) {
        const Graph::Edge& e = g.edge(i);
        if (e.from >= n || e.to >= n) continue;
        if (!consider || !consider(g, e)) continue;
        usable[i] = true;
        out_edges[e.from].push_back(i);
        in_edges[e.to].push_back(i);
    }

    // ---- phase 1: the costs. Tie-break by vertex index, so the order is a pure function of the
    // graph's insertion order.
    using Item = std::pair<double, std::size_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> pq;
    std::vector<bool> settled(n, false);
    sp.cost[root] = 0.0;
    pq.emplace(0.0, root);
    while (!pq.empty()) {
        const auto [c, u] = pq.top();
        pq.pop();
        if (settled[u]) continue;
        settled[u] = true;
        for (const std::size_t ei : out_edges[u]) {
            const Graph::Edge& e = g.edge(ei);
            const double nc = c + e.weight;
            if (sp.cost[e.to] == ShortestPaths::kUnreachable || nc < sp.cost[e.to]) {
                sp.cost[e.to] = nc;
                pq.emplace(nc, e.to);
            }
        }
    }

    // ---- phase 2: the equal-cost first-hop edges. Vertices are visited in non-decreasing
    // (cost, index) order; a zero-weight edge between two equally-costed vertices can need a
    // second pass, so the pass repeats until nothing changes (bounded by the vertex count).
    std::vector<std::size_t> order;
    order.reserve(n);
    for (std::size_t v = 0; v < n; ++v) {
        if (sp.cost[v] != ShortestPaths::kUnreachable) order.push_back(v);
    }
    std::stable_sort(order.begin(), order.end(), [&sp](std::size_t a, std::size_t b) { return sp.cost[a] < sp.cost[b]; });

    for (std::size_t round = 0; round <= n; ++round) {
        bool changed = false;
        for (const std::size_t v : order) {
            if (v == root) continue;
            std::vector<std::size_t> hops;
            for (const std::size_t ei : in_edges[v]) {
                const Graph::Edge& e = g.edge(ei);
                if (sp.cost[e.from] == ShortestPaths::kUnreachable) continue;
                if (sp.cost[e.from] + e.weight != sp.cost[v]) continue;
                if (e.from == root) {
                    if (std::find(hops.begin(), hops.end(), ei) == hops.end()) hops.push_back(ei);
                    continue;
                }
                for (const std::size_t h : sp.first_hops[e.from]) {
                    if (std::find(hops.begin(), hops.end(), h) == hops.end()) hops.push_back(h);
                }
            }
            if (hops != sp.first_hops[v]) {
                sp.first_hops[v] = std::move(hops);
                changed = true;
            }
        }
        if (!changed) break;
    }
    // A vertex the search reached but for which no first hop survived is not usable as a
    // destination; the reference model's `next_hops` vector is empty in exactly that case and
    // the route pass skips it, so the cost is left alone.
    return sp;
}

}  // namespace netlab::ospf
