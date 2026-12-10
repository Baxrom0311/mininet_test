#pragma once
// The directed graph and the Dijkstra package the SPF calculation runs on
// (spec-ospf.md sections 9.3 - 9.5, and the deterministic choices of 17.4 and 19.1).
//
// The reference model uses the kernel's generic `prg_graph` / `prg_djk` packages; this is our
// own, with the three properties the model depends on:
//
//  * vertices and edges are kept in insertion order and are addressed by index, never by
//    pointer, so nothing about a result can depend on an address or on a hash;
//  * a "consider" hook filters edges exactly as RFC 2328 section 16.1's bidirectionality check
//    does (spec 9.5);
//  * every destination carries a *vector* of equal-cost first-hop edges, which is where
//    equal-cost multipath comes from. The tie order inside that vector is edge insertion order.
//    The reference package's own order could not be determined from the sources (spec 19.1
//    item 1), so this is a documented choice and the test asserts it.
//
// Weights come from router-LSA link costs, which are integers stored as doubles, so the path
// sums are exact and the equal-cost comparison is an exact `==`.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <utility>
#include <optional>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/ospf/constants.hpp"

namespace netlab::ospf {

using netaddr::Ipv4Address;

inline constexpr std::size_t kNoVertex = static_cast<std::size_t>(-1);

// A vertex is keyed by (node type, the LSA's Link State ID) -- exactly the reference model's
// hash key (spec 9.3).
struct VertexKey {
    NodeType type = NodeType::Router;
    Ipv4Address link_state_id{};
    friend auto operator<=>(const VertexKey& a, const VertexKey& b) {
        if (a.type != b.type) return static_cast<std::uint8_t>(a.type) <=> static_cast<std::uint8_t>(b.type);
        return a.link_state_id <=> b.link_state_id;
    }
    friend bool operator==(const VertexKey& a, const VertexKey& b) {
        return a.type == b.type && a.link_state_id == b.link_state_id;
    }
};

class Graph {
public:
    struct Vertex {
        VertexKey key{};
        std::int64_t client = -1;  // index into the caller's own table (an LSA, say)
    };
    struct Edge {
        std::size_t from = kNoVertex;
        std::size_t to = kNoVertex;
        std::int64_t client = -1;  // index of the router-LSA link entry that made this edge
        double weight = 0;
    };

    // Adds a vertex, or returns the existing one's index. `created` says which happened.
    std::size_t add_vertex(VertexKey key, std::int64_t client, bool* created = nullptr);
    std::optional<std::size_t> find_vertex(const VertexKey& key) const;
    // One simplex edge. Parallel edges are allowed (the reference model creates them).
    std::size_t add_edge(std::size_t from, std::size_t to, std::int64_t client, double weight);
    bool edge_exists(std::size_t from, std::size_t to) const;

    // True when a simplex edge from `from` to `to` exists. Answered from an ordered index built
    // in `add_edge`, because the bidirectionality hook asks it once per edge and a transit
    // network expands into a full mesh: the linear scan this replaces made the one usability
    // pass of every SPF run O(E^2), which is 75x slower than needed on a large transit LAN.
    std::size_t vertex_count() const { return vertices_.size(); }
    std::size_t edge_count() const { return edges_.size(); }
    const Vertex& vertex(std::size_t i) const { return vertices_[i]; }
    const Edge& edge(std::size_t i) const { return edges_[i]; }
    const std::vector<Vertex>& vertices() const { return vertices_; }
    const std::vector<Edge>& edges() const { return edges_; }
    void set_edge_weight(std::size_t i, double w) { edges_[i].weight = w; }

private:
    std::vector<Vertex> vertices_;
    std::vector<Edge> edges_;
    std::map<VertexKey, std::size_t> index_;  // ordered: only ever a lookup, never iterated
    // The edge keys, likewise ordered and likewise never iterated. Parallel edges collapse to
    // one key, which is all `edge_exists` asks about; `edges_` keeps every one of them, in
    // insertion order, because the equal-cost first-hop order depends on it.
    std::set<std::pair<std::size_t, std::size_t>> edge_keys_;
};

// The "consider" hook of spec 9.5: may this edge be used at all?
using ConsiderProc = std::function<bool(const Graph&, const Graph::Edge&)>;

// The bidirectionality check the reference model registers: a router -> router edge is usable
// only when the reverse edge exists; an edge out of a non-router vertex is never usable; an edge
// into a stub or transit network needs no reverse edge.
bool ospf_consider(const Graph& g, const Graph::Edge& e);

struct ShortestPaths {
    static constexpr double kUnreachable = -1.0;
    std::vector<double> cost;                       // kUnreachable when not reachable
    std::vector<std::vector<std::size_t>> first_hops;  // edge indices, insertion order
    std::size_t root = kNoVertex;

    bool reachable(std::size_t v) const { return v < cost.size() && cost[v] != kUnreachable; }
    double path_cost(std::size_t v) const { return v < cost.size() ? cost[v] : kUnreachable; }
    const std::vector<std::size_t>& next_hops(std::size_t v) const { return first_hops[v]; }
};

// Single-source shortest paths with the consider hook and equal-cost first-hop collection.
ShortestPaths single_source_compute(const Graph& g, std::size_t root, const ConsiderProc& consider);

}  // namespace netlab::ospf
