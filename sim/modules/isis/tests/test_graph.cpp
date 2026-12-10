// The graph and shortest-path package (spec-isis.md section 14.1, 21.7 item 1): simplex edges,
// equal-cost next hops and the (first edge, second edge) prefixes the pseudonode resolution of
// spec 14.2 needs.
#include <catch2/catch_test_macros.hpp>

#include "netlab/isis/graph.hpp"

using namespace netlab::isis;
using namespace netlab::isis::graph;
namespace netaddr = netlab::netaddr;

namespace {
Id id(std::string_view hex) { return *Id::from_hex(hex); }
netaddr::Ipv4Prefix p4(std::string_view s) { return *netaddr::Ipv4Prefix::parse(s); }
}  // namespace

TEST_CASE("an IS vertex is found by a prefix comparison of the LSP id") {
    Graph g;
    const Id sys = id("111111111111");
    const std::size_t v = g.add_is(Id::lsp_id(sys, 3, 0), nullptr);
    // A 7-byte LAN id finds the 8-byte pseudonode LSP id it is a prefix of (spec 3.1, 14.1).
    CHECK(g.find_is(Id::lan_id(sys, 3)) == v);
    CHECK(g.find_is(Id::lsp_id(sys, 3, 0)) == v);
    CHECK(g.find_is(Id::lan_id(sys, 4)) == kNoVertex);
    CHECK(g.find_es(p4("10.0.0.0/24")) == kNoVertex);
    const std::size_t e = g.add_es(p4("10.0.0.0/24"), nullptr);
    CHECK(g.find_es(p4("10.0.0.0/24")) == e);
    CHECK(g.vertex(e).kind == NodeKind::Es);
    CHECK(g.vertex_count() == 2);
}

TEST_CASE("edges are simplex: a link is usable only in the advertised direction") {
    Graph g;
    const std::size_t a = g.add_is(id("0101"), nullptr);
    const std::size_t b = g.add_is(id("0202"), nullptr);
    g.add_edge(a, b, 10, nullptr);
    Spf spf;
    spf.compute(g, a);
    CHECK(spf.cost(b) == 10);
    spf.compute(g, b);
    CHECK(spf.cost(a) == kUnreachable);
    CHECK(!spf.reachable(a));
}

TEST_CASE("a chain's costs add up and the next hop is the first edge") {
    Graph g;
    std::vector<std::size_t> v;
    for (int i = 0; i < 5; ++i) v.push_back(g.add_is(*Id::from_hex(std::string("010") + char('0' + i)), nullptr));
    std::vector<std::size_t> e;
    for (int i = 0; i + 1 < 5; ++i) e.push_back(g.add_edge(v[static_cast<std::size_t>(i)],
                                                           v[static_cast<std::size_t>(i) + 1], 10, nullptr));
    Spf spf;
    spf.compute(g, v[0]);
    CHECK(spf.cost(v[4]) == 40);
    const auto hops = spf.next_hops(v[4]);
    REQUIRE(hops.size() == 1);
    CHECK(hops.front() == e[0]);
    // The second edge of the shortest path, which is what the pseudonode resolution needs.
    const auto seconds = spf.second_edges(v[4], e[0]);
    REQUIRE(seconds.size() == 1);
    CHECK(seconds.front() == e[1]);
    // A one-edge path has no second edge.
    CHECK(spf.second_edges(v[1], e[0]).empty());
    CHECK(spf.prefixes(v[1]).size() == 1);
    CHECK(spf.prefixes(v[1]).front().second == kNoVertex);
}

TEST_CASE("equal-cost paths all survive as next hops, in ascending edge order") {
    Graph g;
    const std::size_t root = g.add_is(id("0100"), nullptr);
    const std::size_t left = g.add_is(id("0101"), nullptr);
    const std::size_t right = g.add_is(id("0102"), nullptr);
    const std::size_t dest = g.add_es(p4("10.9.0.0/24"), nullptr);
    const std::size_t e_left = g.add_edge(root, left, 10, nullptr);
    const std::size_t e_right = g.add_edge(root, right, 10, nullptr);
    const std::size_t e_ld = g.add_edge(left, dest, 5, nullptr);
    const std::size_t e_rd = g.add_edge(right, dest, 5, nullptr);
    Spf spf;
    spf.compute(g, root);
    CHECK(spf.cost(dest) == 15);
    const auto hops = spf.next_hops(dest);
    REQUIRE(hops.size() == 2);
    CHECK(hops[0] == e_left);
    CHECK(hops[1] == e_right);
    CHECK(spf.second_edges(dest, e_left) == std::vector<std::size_t>{e_ld});
    CHECK(spf.second_edges(dest, e_right) == std::vector<std::size_t>{e_rd});
    // Make the right path more expensive: only the left one survives.
    Graph g2;
    const std::size_t r2 = g2.add_is(id("0100"), nullptr);
    const std::size_t l2 = g2.add_is(id("0101"), nullptr);
    const std::size_t rr2 = g2.add_is(id("0102"), nullptr);
    const std::size_t d2 = g2.add_es(p4("10.9.0.0/24"), nullptr);
    const std::size_t el2 = g2.add_edge(r2, l2, 10, nullptr);
    g2.add_edge(r2, rr2, 11, nullptr);
    g2.add_edge(l2, d2, 5, nullptr);
    g2.add_edge(rr2, d2, 5, nullptr);
    Spf spf2;
    spf2.compute(g2, r2);
    CHECK(spf2.cost(d2) == 15);
    CHECK(spf2.next_hops(d2) == std::vector<std::size_t>{el2});
}

TEST_CASE("a zero-weight edge between two equally distant vertices still merges the prefixes") {
    // The pseudonode case of spec 8.2: router -> pseudonode costs the interface metric, and
    // every pseudonode -> router edge costs 0, so two vertices can sit at the same distance
    // with a zero-weight edge between them in either index order.
    Graph g;
    const std::size_t root = g.add_is(id("0100"), nullptr);
    const std::size_t b = g.add_is(id("0102"), nullptr);          // the far router, added FIRST
    const std::size_t psn = g.add_is(id("010200"), nullptr);      // the pseudonode
    const std::size_t dest = g.add_es(p4("10.2.0.0/24"), nullptr);
    const std::size_t e_psn = g.add_edge(root, psn, 10, nullptr);  // our metric to the LAN
    const std::size_t e_b = g.add_edge(psn, b, 0, nullptr);        // the pseudonode's zero metric
    g.add_edge(b, dest, 10, nullptr);
    Spf spf;
    spf.compute(g, root);
    CHECK(spf.cost(psn) == 10);
    CHECK(spf.cost(b) == 10);
    CHECK(spf.cost(dest) == 20);  // 10 + 0 + 10, which is T-13's number
    CHECK(spf.next_hops(dest) == std::vector<std::size_t>{e_psn});
    CHECK(spf.second_edges(dest, e_psn) == std::vector<std::size_t>{e_b});
}

TEST_CASE("two equal-cost routers behind one pseudonode yield two second edges") {
    Graph g;
    const std::size_t root = g.add_is(id("0100"), nullptr);
    const std::size_t psn = g.add_is(id("010000"), nullptr);
    const std::size_t b = g.add_is(id("0102"), nullptr);
    const std::size_t c = g.add_is(id("0103"), nullptr);
    const std::size_t dest = g.add_es(p4("10.9.0.0/24"), nullptr);
    const std::size_t e_psn = g.add_edge(root, psn, 10, nullptr);
    const std::size_t e_b = g.add_edge(psn, b, 0, nullptr);
    const std::size_t e_c = g.add_edge(psn, c, 0, nullptr);
    g.add_edge(b, dest, 7, nullptr);
    g.add_edge(c, dest, 7, nullptr);
    Spf spf;
    spf.compute(g, root);
    CHECK(spf.cost(dest) == 17);
    CHECK(spf.next_hops(dest) == std::vector<std::size_t>{e_psn});
    CHECK(spf.second_edges(dest, e_psn) == std::vector<std::size_t>{e_b, e_c});
}

TEST_CASE("the consider callback can veto an edge") {
    Graph g;
    const std::size_t a = g.add_is(id("0101"), nullptr);
    const std::size_t b = g.add_is(id("0202"), nullptr);
    const std::size_t c = g.add_is(id("0303"), nullptr);
    g.add_edge(a, b, 1, nullptr);
    const std::size_t slow = g.add_edge(a, c, 50, nullptr);
    g.add_edge(b, c, 1, nullptr);
    Spf spf;
    spf.compute(g, a);
    CHECK(spf.cost(c) == 2);
    // Veto every edge into `b`, so the only path left to `c` is the slow direct one.
    g.set_consider_proc([b](const Edge& e) { return e.to != b; });
    Spf spf2;
    spf2.compute(g, a);
    CHECK(spf2.cost(c) == 50);
    CHECK(spf2.next_hops(c) == std::vector<std::size_t>{slow});
}

TEST_CASE("the computation is a pure function of the graph, whatever the insertion order") {
    const auto build = [](bool reversed) {
        Graph g;
        const std::size_t root = g.add_is(id("0100"), nullptr);
        std::vector<std::size_t> mid;
        for (int i = 0; i < 6; ++i) {
            const int k = reversed ? 5 - i : i;
            mid.push_back(g.add_is(*Id::from_hex(std::string("020") + char('0' + k)), nullptr));
        }
        const std::size_t dest = g.add_es(p4("10.5.0.0/24"), nullptr);
        for (const std::size_t m : mid) {
            g.add_edge(root, m, 10, nullptr);
            g.add_edge(m, dest, 10, nullptr);
        }
        Spf spf;
        spf.compute(g, root);
        return std::make_pair(spf.cost(dest), spf.next_hops(dest).size());
    };
    CHECK(build(false) == build(true));
    CHECK(build(false).first == 20);
    CHECK(build(false).second == 6);
}

TEST_CASE("the IS lookup returns the lowest vertex among every prefix match") {
    // The index behind `find_is` must answer exactly what a scan over the vertex vector answered:
    // the FIRST vertex whose id matches the needle over the shorter of the two lengths. Several
    // vertices can match at once -- the vertex vector is in LSP-id order, which is not the order
    // the lookup walks -- so the equivalence is pinned here rather than assumed.
    const Id sys = id("111111111111");
    SECTION("two vertices sharing a 7-byte prefix: the lower index wins") {
        Graph g;
        const std::size_t first = g.add_is(Id::lsp_id(sys, 3, 0), nullptr);
        const std::size_t second = g.add_is(Id::lsp_id(sys, 3, 1), nullptr);
        CHECK(second == first + 1);
        CHECK(g.find_is(Id::lan_id(sys, 3)) == first);
        // The full ids still find their own vertex.
        CHECK(g.find_is(Id::lsp_id(sys, 3, 0)) == first);
        CHECK(g.find_is(Id::lsp_id(sys, 3, 1)) == second);
    }
    SECTION("insertion order decides, not byte order") {
        Graph g;
        const std::size_t high = g.add_is(Id::lsp_id(sys, 3, 7), nullptr);
        (void)g.add_is(Id::lsp_id(sys, 3, 1), nullptr);
        CHECK(g.find_is(Id::lan_id(sys, 3)) == high);
    }
    SECTION("a vertex whose id is shorter than the needle matches as a prefix too") {
        Graph g;
        const std::size_t shortv = g.add_is(Id::lan_id(sys, 3), nullptr);
        (void)g.add_is(Id::lsp_id(sys, 3, 0), nullptr);
        CHECK(g.find_is(Id::lsp_id(sys, 3, 0)) == shortv);
    }
    SECTION("an empty id neither matches nor is matched") {
        Graph g;
        (void)g.add_is(Id{}, nullptr);
        const std::size_t real = g.add_is(Id::lsp_id(sys, 0, 0), nullptr);
        CHECK(g.find_is(Id{}) == kNoVertex);
        CHECK(g.find_is(Id::lsp_id(sys, 0, 0)) == real);
        CHECK(g.find_is(Id::lan_id(sys, 0)) == real);
    }
    SECTION("the ES lookup also returns the lowest vertex, and distinguishes the length") {
        Graph g;
        const std::size_t a = g.add_es(p4("10.0.0.0/24"), nullptr);
        const std::size_t b = g.add_es(p4("10.0.0.0/16"), nullptr);
        const std::size_t again = g.add_es(p4("10.0.0.0/24"), nullptr);
        CHECK(again == b + 1);
        CHECK(g.find_es(p4("10.0.0.0/24")) == a);
        CHECK(g.find_es(p4("10.0.0.0/16")) == b);
        CHECK(g.find_es(p4("10.0.1.0/24")) == kNoVertex);
    }
}
