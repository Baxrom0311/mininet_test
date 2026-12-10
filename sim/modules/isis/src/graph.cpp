#include "netlab/isis/graph.hpp"

#include <algorithm>
#include <deque>
#include <ranges>

namespace netlab::isis::graph {

const std::vector<PathPrefix> Spf::kEmpty{};

namespace {

std::string id_key(const Id& id) {
    return std::string(reinterpret_cast<const char*>(id.data()), id.len());
}

}  // namespace

std::size_t Graph::add_is(const Id& lsp_id, const void* state) {
    Vertex v;
    v.kind = NodeKind::Is;
    v.id = lsp_id;
    v.state = state;
    v_.push_back(v);
    out_.emplace_back();
    // An empty id stays out of the index: `Id::compare` answers `kIncomparable` for it, so such
    // a vertex never matched the scan either, and as a map key "" would be a prefix of
    // everything. `emplace` keeps the first vertex with a given id, which is the one the scan
    // returned.
    if (!lsp_id.empty()) is_index_.emplace(id_key(lsp_id), v_.size() - 1);
    return v_.size() - 1;
}

std::size_t Graph::add_es(const netaddr::Ipv4Prefix& prefix, const void* state) {
    Vertex v;
    v.kind = NodeKind::Es;
    v.prefix = prefix;
    v.state = state;
    v_.push_back(v);
    out_.emplace_back();
    es_index_.emplace(std::pair{prefix.network().value(), prefix.length()}, v_.size() - 1);
    return v_.size() - 1;
}

std::size_t Graph::find_is(const Id& lsp_id) const {
    // A prefix comparison over the shorter of two ids makes an EMPTY id equal to everything, so
    // an empty needle would match the first vertex. OPNET never builds one; we refuse it.
    if (lsp_id.empty()) return kNoVertex;
    // The model's comparison is `Id::compare(vertex_id, needle, kDefaultIdLen) == 0`: the two
    // agree over min(len(vertex_id), len(needle)) bytes. The matching keys are therefore the
    // ones that START WITH the needle (a contiguous range of the ordered index) together with
    // the at most len(needle)-1 keys that are proper PREFIXES of it, and the answer is the
    // lowest vertex among them -- which is what the scan over the vertex vector returned.
    const std::string needle = id_key(lsp_id);
    std::size_t best = kNoVertex;
    for (std::size_t l = 1; l < needle.size(); ++l) {
        const auto it = is_index_.find(needle.substr(0, l));
        if (it != is_index_.end() && it->second < best) best = it->second;
    }
    for (auto it = is_index_.lower_bound(needle); it != is_index_.end(); ++it) {
        if (it->first.compare(0, needle.size(), needle) != 0) break;
        if (it->second < best) best = it->second;
    }
    return best;
}

std::size_t Graph::find_es(const netaddr::Ipv4Prefix& prefix) const {
    const auto it = es_index_.find(std::pair{prefix.network().value(), prefix.length()});
    return it == es_index_.end() ? kNoVertex : it->second;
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

    // Pass 1: the distances, by Dijkstra over a settled set, with a binary heap of
    // (distance, vertex) and lazy deletion. The heap's order is distance first and then vertex
    // index, which is exactly what the scan over all vertices picked (it kept the lowest index
    // on a tie), so the sequence of settled vertices -- and therefore `dist_` -- is unchanged;
    // only the O(V^2) selection is gone (spec 21.7).
    std::vector<bool> settled(n, false);
    using HeapItem = std::pair<std::uint64_t, std::size_t>;
    std::vector<HeapItem> heap;
    const auto worse = [](const HeapItem& a, const HeapItem& b) { return a > b; };  // a min-heap
    heap.push_back(HeapItem{0, root});
    while (!heap.empty()) {
        std::ranges::pop_heap(heap, worse);
        const std::size_t best = heap.back().second;
        const std::uint64_t at = heap.back().first;
        heap.pop_back();
        if (settled[best] || at != dist_[best]) continue;  // a stale entry
        settled[best] = true;
        for (const std::size_t ei : g.out_[best]) {
            const Edge& e = g.edge(ei);
            if (g.consider_proc() && !g.consider_proc()(e)) continue;
            const std::uint64_t cand = dist_[best] + e.weight;
            if (cand < dist_[e.to]) {
                dist_[e.to] = cand;
                heap.push_back(HeapItem{cand, e.to});
                std::ranges::push_heap(heap, worse);
            }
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
