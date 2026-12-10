#pragma once
// The graph and shortest-path package the SPF runs on (spec-isis.md section 14.1 and 21.7 item 1).
//
// OPNET's IS-IS builds a `PrgT_Graph` and calls the kernel's Dijkstra package
// (`prg_djk_single_source_compute`, `prg_djk_next_hops_get`, `prg_djk_path_cost_get`). We
// implement an equivalent package here rather than in `core`, so that the wave-4 protocol
// modules stay independent of one another; `sim/docs/isis.md` records the deviation and the
// intention to lift it into `core` when OSPF and EIGRP land.
//
// Two properties are load-bearing:
//
//  * **Simplex edges.** Every edge is one-way and anchored at the LSP that advertised it, so a
//    one-way adjacency produces a one-way edge and a link is only usable in the direction in
//    which it was advertised (spec 14.1).
//  * **Determinism.** Vertices and edges are held in insertion order, the relaxation is run
//    over a worklist in (distance, vertex index) order, and every equal-cost next-hop set is
//    returned in ascending edge index. Nothing iterates a hash container or compares a pointer.
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "netlab/isis/id.hpp"
#include "netlab/netaddr/ipv4.hpp"

namespace netlab::isis::graph {

// The two vertex kinds of spec 14.1: a router or pseudonode (keyed by LSP id) and an IP prefix.
enum class NodeKind : std::uint8_t { Is = 0, Es = 1 };

inline constexpr std::size_t kNoVertex = static_cast<std::size_t>(-1);
inline constexpr std::uint64_t kUnreachable = std::numeric_limits<std::uint64_t>::max();

struct Vertex {
    NodeKind kind = NodeKind::Is;
    Id id{};                           // IS: the LSP id
    netaddr::Ipv4Prefix prefix{};      // ES: the destination prefix
    const void* state = nullptr;       // IS: the LSP; ES: the reachability entry
};

struct Edge {
    std::size_t from = kNoVertex;
    std::size_t to = kNoVertex;
    std::uint32_t weight = 0;
    const void* state = nullptr;  // the neighbour or reachability entry that produced the edge
};

// One shortest-path prefix: the first edge of the path and, when the path is longer than one
// edge, its second edge. That pair is everything `isis_system_nh_psn_resolve` needs (spec 14.2).
struct PathPrefix {
    std::size_t first = kNoVertex;
    std::size_t second = kNoVertex;  // kNoVertex when the path is a single edge
    friend bool operator==(const PathPrefix&, const PathPrefix&) = default;
    friend bool operator<(const PathPrefix& a, const PathPrefix& b) {
        if (a.first != b.first) return a.first < b.first;
        return a.second < b.second;
    }
};

class Graph {
public:
    // A vetoing "consider" callback, the equivalent of the Dijkstra package's consider
    // procedure (spec 14.1): returning false rejects a candidate shorter path over that edge.
    // IS-IS registers one whose behaviour we could not verify, so ours defaults to accepting
    // everything; the hook exists so the structure matches and so that an overload-bit
    // implementation has somewhere to go.
    using ConsiderProc = std::function<bool(const Edge&)>;

    std::size_t add_is(const Id& lsp_id, const void* state);
    std::size_t add_es(const netaddr::Ipv4Prefix& prefix, const void* state);
    // Looks an IS vertex up by LSP id with the model's PREFIX comparison (spec 3.1), which is
    // what lets a 7-byte LAN id find the 8-byte pseudonode LSP id.
    std::size_t find_is(const Id& lsp_id) const;
    std::size_t find_es(const netaddr::Ipv4Prefix& prefix) const;
    std::size_t add_edge(std::size_t from, std::size_t to, std::uint32_t weight, const void* state);

    std::size_t vertex_count() const { return v_.size(); }
    std::size_t edge_count() const { return e_.size(); }
    const Vertex& vertex(std::size_t i) const { return v_[i]; }
    const Edge& edge(std::size_t i) const { return e_[i]; }
    const std::vector<Vertex>& vertices() const { return v_; }
    const std::vector<Edge>& edges() const { return e_; }
    void set_consider_proc(ConsiderProc p) { consider_ = std::move(p); }
    const ConsiderProc& consider_proc() const { return consider_; }

private:
    std::vector<Vertex> v_;
    std::vector<Edge> e_;
    std::vector<std::vector<std::size_t>> out_;  // outgoing edge indices, insertion order
    // Two ordered indices over the same vectors, so that the two lookups the rebuild performs
    // once per advertised neighbour and once per advertised prefix are not O(V) scans. They
    // change no observable order: the vectors, the insertion order, the equal-cost edge order
    // and every tie-break stay exactly as they were, and each index maps a key to the LOWEST
    // vertex that carries it, which is the vertex the old scan returned (spec 21.7).
    std::map<std::string, std::size_t> is_index_;                          // LSP id bytes
    std::map<std::pair<std::uint32_t, unsigned>, std::size_t> es_index_;  // (network, length)
    ConsiderProc consider_{};
    friend class Spf;
};

// A single-source shortest-path computation over one graph.
class Spf {
public:
    void compute(const Graph& g, std::size_t root);

    std::size_t root() const { return root_; }
    bool reachable(std::size_t v) const { return v < dist_.size() && dist_[v] != kUnreachable; }
    std::uint64_t cost(std::size_t v) const { return v < dist_.size() ? dist_[v] : kUnreachable; }
    // The equal-cost first edges of every shortest path to `v`, in ascending edge index.
    std::vector<std::size_t> next_hops(std::size_t v) const;
    // The shortest-path prefixes of `v`: (first edge, second edge) pairs, sorted.
    const std::vector<PathPrefix>& prefixes(std::size_t v) const;
    // The second edges of the shortest paths to `v` whose first edge is `first_edge`.
    std::vector<std::size_t> second_edges(std::size_t v, std::size_t first_edge) const;

private:
    std::size_t root_ = kNoVertex;
    std::vector<std::uint64_t> dist_;
    std::vector<std::vector<PathPrefix>> pfx_;
    static const std::vector<PathPrefix> kEmpty;
};

}  // namespace netlab::isis::graph
