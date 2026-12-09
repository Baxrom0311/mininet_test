#include "netlab/isis/graph.hpp"

#include <algorithm>
#include <deque>

namespace netlab::isis::graph {

const std::vector<PathPrefix> Spf::kEmpty{};

std::size_t Graph::add_is(const Id& lsp_id, const void* state) {
    Vertex v;
    v.kind = NodeKind::Is;
    v.id = lsp_id;
    v.state = state;
    v_.push_back(v);
    out_.emplace_back();
    return v_.size() - 1;
}

std::size_t Graph::add_es(const netaddr::Ipv4Prefix& prefix, const void* state) {
    Vertex v;
    v.kind = NodeKind::Es;
    v.prefix = prefix;
    v.state = state;
    v_.push_back(v);
    out_.emplace_back();
    return v_.size() - 1;
}

std::size_t Graph::find_is(const Id& lsp_id) const {
    // A prefix comparison over the shorter of two ids makes an EMPTY id equal to everything, so
    // an empty needle would match the first vertex. OPNET never builds one; we refuse it.
    if (lsp_id.empty()) return kNoVertex;
    for (std::size_t i = 0; i < v_.size(); ++i) {
        if (v_[i].kind != NodeKind::Is) continue;
        if (Id::compare(v_[i].id, lsp_id, kDefaultIdLen) == 0) return i;
    }
    return kNoVertex;
}

std::size_t Graph::find_es(const netaddr::Ipv4Prefix& prefix) const {
    for (std::size_t i = 0; i < v_.size(); ++i) {
        if (v_[i].kind != NodeKind::Es) continue;
        if (v_[i].prefix == prefix) return i;
    }
    return kNoVertex;
}

std::size_t Graph::add_edge(std::size_t from, std::size_t to, std::uint32_t weight, const void* state) {
    Edge e;
    e.from = from;
    e.to = to;
    e.weight = weight;
    e.state = state;
    e_.push_back(e);
    if (from < out_.size()) out_[from].push_back(e_.size() - 1);
    return e_.size() - 1;
}

void Spf::compute(const Graph& g, std::size_t root) {
    root_ = root;
    const std::size_t n = g.vertex_count();
    dist_.assign(n, kUnreachable);
    pfx_.assign(n, {});
    if (root >= n) return;
    dist_[root] = 0;

    // Pass 1: the distances, by Dijkstra over a settled set. Ties are broken by vertex index,
    // which makes the order of the relaxations a pure function of the graph.
    std::vector<bool> settled(n, false);
    for (std::size_t step = 0; step < n; ++step) {
        std::size_t best = kNoVertex;
        for (std::size_t v = 0; v < n; ++v) {
            if (settled[v] || dist_[v] == kUnreachable) continue;
            if (best == kNoVertex || dist_[v] < dist_[best]) best = v;
        }
        if (best == kNoVertex) break;
        settled[best] = true;
        for (const std::size_t ei : g.out_[best]) {
            const Edge& e = g.edge(ei);
            if (g.consider_proc() && !g.consider_proc()(e)) continue;
            const std::uint64_t cand = dist_[best] + e.weight;
            if (cand < dist_[e.to]) dist_[e.to] = cand;
        }
    }

    // Pass 2: the shortest-path prefixes, as a monotone fixpoint over a worklist. A zero-weight
    // edge (a pseudonode's entries all have metric 0) can relax between two vertices at the same
    // distance in either index order, so a single topological sweep is not enough; the sets only
    // grow, so the worklist terminates.
    std::deque<std::size_t> work;
    std::vector<bool> queued(n, false);
    work.push_back(root);
    queued[root] = true;
    while (!work.empty()) {
        const std::size_t u = work.front();
        work.pop_front();
        queued[u] = false;
        for (const std::size_t ei : g.out_[u]) {
            const Edge& e = g.edge(ei);
            if (g.consider_proc() && !g.consider_proc()(e)) continue;
            if (dist_[u] == kUnreachable) continue;
            if (dist_[u] + e.weight != dist_[e.to]) continue;  // not on a shortest path
            std::vector<PathPrefix> add;
            if (u == root_) {
                add.push_back(PathPrefix{ei, kNoVertex});
            } else {
                for (const PathPrefix& p : pfx_[u]) {
                    // A prefix with no second edge means the path to `u` is a single edge, so
                    // this edge becomes the second one; otherwise the first two edges are fixed.
                    add.push_back(p.second == kNoVertex ? PathPrefix{p.first, ei} : p);
                }
            }
            bool changed = false;
            for (const PathPrefix& p : add) {
                auto& dst = pfx_[e.to];
                const auto it = std::lower_bound(dst.begin(), dst.end(), p);
                if (it == dst.end() || !(*it == p)) {
                    dst.insert(it, p);
                    changed = true;
                }
            }
            if (changed && !queued[e.to]) {
                queued[e.to] = true;
                work.push_back(e.to);
            }
        }
    }
}

std::vector<std::size_t> Spf::next_hops(std::size_t v) const {
    std::vector<std::size_t> out;
    if (v >= pfx_.size()) return out;
    for (const PathPrefix& p : pfx_[v]) {
        if (out.empty() || out.back() != p.first) out.push_back(p.first);
    }
    // `prefixes` is sorted by (first, second), so the firsts come out ascending and distinct.
    return out;
}

const std::vector<PathPrefix>& Spf::prefixes(std::size_t v) const {
    if (v >= pfx_.size()) return kEmpty;
    return pfx_[v];
}

std::vector<std::size_t> Spf::second_edges(std::size_t v, std::size_t first_edge) const {
    std::vector<std::size_t> out;
    if (v >= pfx_.size()) return out;
    for (const PathPrefix& p : pfx_[v]) {
        if (p.first == first_edge && p.second != kNoVertex) out.push_back(p.second);
    }
    return out;
}

}  // namespace netlab::isis::graph
