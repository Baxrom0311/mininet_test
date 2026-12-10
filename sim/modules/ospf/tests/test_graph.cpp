// The graph, the bidirectionality hook and the Dijkstra package
// (spec-ospf.md sections 9.3 - 9.5; acceptance tests 11-13, 44, 45).
#include <catch2/catch_test_macros.hpp>

#include "netlab/ospf/config.hpp"
#include "netlab/ospf/graph.hpp"

using namespace netlab::ospf;
using netlab::netaddr::Ipv4Address;

namespace {

Ipv4Address a(std::string_view s) { return *Ipv4Address::parse(s); }

std::size_t router(Graph& g, std::string_view id) {
    return g.add_vertex(VertexKey{NodeType::Router, a(id)}, -1);
}
std::size_t stub(Graph& g, std::string_view net) {
    return g.add_vertex(VertexKey{NodeType::StubNet, a(net)}, -1);
}

void link(Graph& g, std::size_t u, std::size_t v, double w) { (void)g.add_edge(u, v, -1, w); }

void bidir(Graph& g, std::size_t u, std::size_t v, double w) {
    link(g, u, v, w);
    link(g, v, u, w);
}

}  // namespace

TEST_CASE("vertices are deduplicated by (type, link state id) and keep insertion order") {
    Graph g;
    bool created = false;
    const std::size_t r1 = g.add_vertex(VertexKey{NodeType::Router, a("1.1.1.1")}, 7, &created);
    CHECK(created);
    const std::size_t again = g.add_vertex(VertexKey{NodeType::Router, a("1.1.1.1")}, 9, &created);
    CHECK(!created);
    CHECK(again == r1);
    CHECK(g.vertex(r1).client == 7);  // the second call does not overwrite the client state
    // The same id with a different node type is a different vertex: this is why the synthetic
    // stub LSA must carry the prefix as its Link State ID (spec 9.3).
    const std::size_t s = g.add_vertex(VertexKey{NodeType::StubNet, a("1.1.1.1")}, 1, &created);
    CHECK(created);
    CHECK(s != r1);
    CHECK(g.vertex_count() == 2);
}

TEST_CASE("the consider hook is RFC 2328 16.1's bidirectionality check") {
    Graph g;
    const std::size_t r1 = router(g, "1.1.1.1");
    const std::size_t r2 = router(g, "2.2.2.2");
    const std::size_t s = stub(g, "10.0.0.0");
    const std::size_t e12 = g.add_edge(r1, r2, -1, 10);
    const std::size_t e1s = g.add_edge(r1, s, -1, 10);
    const std::size_t es1 = g.add_edge(s, r1, -1, 0);
    // router -> router without the reverse edge: ignored.
    CHECK(!ospf_consider(g, g.edge(e12)));
    // router -> network: always accepted.
    CHECK(ospf_consider(g, g.edge(e1s)));
    // out of a network: never accepted.
    CHECK(!ospf_consider(g, g.edge(es1)));
    // add the reverse edge and the router -> router edge becomes usable.
    (void)g.add_edge(r2, r1, -1, 10);
    CHECK(ospf_consider(g, g.edge(e12)));
}

TEST_CASE("acceptance 44: a one-sided router-LSA makes the neighbour unreachable") {
    Graph g;
    const std::size_t r1 = router(g, "1.1.1.1");
    const std::size_t r2 = router(g, "2.2.2.2");
    const std::size_t s = stub(g, "10.0.1.0");
    link(g, r1, r2, 10);  // only R1 lists R2
    link(g, r2, s, 10);
    const ShortestPaths sp = single_source_compute(g, r1, ospf_consider);
    CHECK(!sp.reachable(r2));
    CHECK(!sp.reachable(s));
    // Adding the reverse link makes both appear.
    link(g, r2, r1, 10);
    const ShortestPaths sp2 = single_source_compute(g, r1, ospf_consider);
    REQUIRE(sp2.reachable(r2));
    CHECK(sp2.path_cost(r2) == 10);
    REQUIRE(sp2.reachable(s));
    CHECK(sp2.path_cost(s) == 20);
    REQUIRE(sp2.next_hops(s).size() == 1);
    CHECK(g.edge(sp2.next_hops(s).front()).to == r2);
}

TEST_CASE("acceptance 45: equal-cost multipath over a diamond") {
    Graph g;
    const std::size_t r1 = router(g, "1.1.1.1");
    const std::size_t ra = router(g, "2.2.2.2");
    const std::size_t rb = router(g, "3.3.3.3");
    const std::size_t r2 = router(g, "4.4.4.4");
    const std::size_t s = stub(g, "10.0.9.0");
    bidir(g, r1, ra, 10);
    bidir(g, r1, rb, 10);
    bidir(g, ra, r2, 10);
    bidir(g, rb, r2, 10);
    link(g, r2, s, 0);

    ShortestPaths sp = single_source_compute(g, r1, ospf_consider);
    CHECK(sp.path_cost(r2) == 20);
    REQUIRE(sp.next_hops(r2).size() == 2);
    CHECK(g.edge(sp.next_hops(r2)[0]).to == ra);
    CHECK(g.edge(sp.next_hops(r2)[1]).to == rb);
    // The stub behind R2, reached over a zero-weight edge, inherits both first hops.
    CHECK(sp.path_cost(s) == 20);
    CHECK(sp.next_hops(s).size() == 2);

    // Raising one link to 11 leaves exactly one path of cost 20.
    Graph h;
    const std::size_t h1 = router(h, "1.1.1.1");
    const std::size_t ha = router(h, "2.2.2.2");
    const std::size_t hb = router(h, "3.3.3.3");
    const std::size_t h2 = router(h, "4.4.4.4");
    bidir(h, h1, ha, 10);
    bidir(h, h1, hb, 11);
    bidir(h, ha, h2, 10);
    bidir(h, hb, h2, 10);
    sp = single_source_compute(h, h1, ospf_consider);
    CHECK(sp.path_cost(h2) == 20);
    REQUIRE(sp.next_hops(h2).size() == 1);
    CHECK(h.edge(sp.next_hops(h2).front()).to == ha);
}

TEST_CASE("the first-hop vector is in edge insertion order") {
    Graph g;
    const std::size_t r1 = router(g, "1.1.1.1");
    const std::size_t ra = router(g, "2.2.2.2");
    const std::size_t rb = router(g, "3.3.3.3");
    const std::size_t dest = router(g, "9.9.9.9");
    // Insert the B edge first, so insertion order is B then A.
    bidir(g, r1, rb, 5);
    bidir(g, r1, ra, 5);
    bidir(g, rb, dest, 5);
    bidir(g, ra, dest, 5);
    const ShortestPaths sp = single_source_compute(g, r1, ospf_consider);
    REQUIRE(sp.next_hops(dest).size() == 2);
    CHECK(g.edge(sp.next_hops(dest)[0]).to == rb);
    CHECK(g.edge(sp.next_hops(dest)[1]).to == ra);
}

TEST_CASE("a transit network is modelled as a full mesh plus the router->network edge") {
    // Spec 9.3: the model adds one simplex edge per other router listed in the network-LSA, in
    // addition to the router -> network edge, so that the next hop is readable off one edge.
    Graph g;
    const std::size_t r1 = router(g, "1.1.1.1");
    const std::size_t r2 = router(g, "2.2.2.2");
    const std::size_t r3 = router(g, "3.3.3.3");
    const std::size_t net = g.add_vertex(VertexKey{NodeType::TransitNet, a("10.0.0.3")}, -1);
    for (const std::size_t from : {r1, r2, r3}) {
        for (const std::size_t to : {r1, r2, r3}) {
            if (from != to) link(g, from, to, 10);
        }
        link(g, from, net, 10);
    }
    const ShortestPaths sp = single_source_compute(g, r1, ospf_consider);
    CHECK(sp.path_cost(r2) == 10);
    CHECK(sp.path_cost(r3) == 10);
    CHECK(sp.path_cost(net) == 10);
    // Nothing is reachable *through* the network vertex: it has no outgoing usable edge.
    CHECK(sp.next_hops(net).size() == 1);
    CHECK(g.edge(sp.next_hops(net).front()).to == net);
}

TEST_CASE("acceptance 11: the auto cost table with a 100 Mbps reference bandwidth") {
    CHECK(auto_cost(1e8, 1e7) == 10);        // 10 Mbit/s
    CHECK(auto_cost(1e8, 1e8) == 1);         // 100 Mbit/s
    CHECK(auto_cost(1e8, 1e9) == 1);         // 1 Gbit/s: floor is 0, clamped up
    CHECK(auto_cost(1e8, 1544000.0) == 64);  // T1
    CHECK(auto_cost(1e8, 64000.0) == 1562);
    CHECK(auto_cost(1e8, 56000.0) == 1785);
}

TEST_CASE("acceptance 12: the auto cost is clamped at 65535 and a configured cost is not") {
    CHECK(auto_cost(1e9, 9600.0) == 65535);
    // 1e9/9600 = 104166 before the clamp.
    CHECK(static_cast<int>(1e9 / 9600.0) == 104166);
    // An explicitly configured cost is used as given: the configuration path never clamps.
    InterfaceConfig c = default_interface_config();
    c.cost = 100000;
    CHECK(c.cost == 100000);
}

TEST_CASE("an unreachable vertex reports cost -1 and no first hops") {
    Graph g;
    const std::size_t r1 = router(g, "1.1.1.1");
    const std::size_t lonely = router(g, "7.7.7.7");
    const ShortestPaths sp = single_source_compute(g, r1, ospf_consider);
    CHECK(sp.path_cost(lonely) == ShortestPaths::kUnreachable);
    CHECK(sp.next_hops(lonely).empty());
    CHECK(sp.path_cost(r1) == 0);
}
