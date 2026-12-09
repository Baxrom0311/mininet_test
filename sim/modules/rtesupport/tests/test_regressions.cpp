// Regression tests for the defects the wave-4 reviewers of this module found. Each case is named
// after the finding it reproduces and would fail on the code as it stood before the fix.
#include <catch2/catch_test_macros.hpp>

#include "netlab/rtesupport/otable.hpp"
#include "rtefix.hpp"

namespace netlab::rtesupport::testing {

TEST_CASE("regression: a default network's resolver is withdrawn while a covering route remains") {
    // The candidate borrows the resolver's next-hop list by pointer. When the resolver leaves the
    // tree the candidate must lose that pointer, even though the network address is still
    // covered by a less specific route -- otherwise every later lookup through the gateway of
    // last resort reads freed memory.
    Fixture f;
    f.add_local(1, "192.168.1.0", 24);
    REQUIRE(f.install(p4("10.0.0.0", 8), h4("192.168.1.2"), RouteProto::Ospf, 110).ok);
    REQUIRE(f.install(p4("10.0.0.0", 16), h4("192.168.1.3"), RouteProto::Rip, 120).ok);
    REQUIRE(f.table().default_network_add(a4("10.0.0.0")));
    REQUIRE(f.table().resolved_default_routes().size() == 1);
    REQUIRE(f.table().gateway_of_last_resort() != nullptr);

    REQUIRE(f.table().route_delete(p4("10.0.0.0", 8), routeproc_id(RouteProto::Ospf)));

    // The candidate is back on the unresolved list and is no longer the gateway of last resort.
    CHECK(f.table().resolved_default_routes().empty());
    CHECK(f.table().unresolved_default_routes().size() == 1);
    CHECK(f.table().gateway_of_last_resort() == nullptr);
    CHECK(f.table().unresolved_default_routes().front()->hops().empty());

    // A tree miss must now simply fail instead of dereferencing the freed resolver.
    const LookupResult r = f.table().lookup(h4("99.99.99.99"), Fixture::fixed(0.5));
    CHECK_FALSE(r.found);
}

TEST_CASE("regression: the exported gateway block and the candidate-default marker") {
    Fixture f;
    f.add_local(0, "10.0.0.0", 8);

    SECTION("no gateway of last resort: a blank row and the gateway row, no legend") {
        REQUIRE(f.install(p4("192.0.2.0", 24), h4("10.0.0.9"), RouteProto::Ospf, 110, 3).ok);
        const OtTable t = export_forwarding_table(f.table(), Family::Ipv4, 1.0, nullptr);
        REQUIRE(t.rows.size() == 3);  // one route row + the two-row gateway block
        for (const std::string& c : t.rows[1].cells) CHECK(c.empty());
        CHECK(t.rows[2].cells[0] == "Gateway of last resort is");
        CHECK(t.rows[2].cells[1] == "not set");
    }

    SECTION("a default network's resolver is exported with a trailing star") {
        REQUIRE(f.install(p4("10.0.0.0", 8), h4("10.0.0.9"), RouteProto::Rip, 120, 4).ok);
        REQUIRE(f.table().default_network_add(a4("10.0.0.0")));
        REQUIRE(f.table().gateway_of_last_resort() != nullptr);
        const OtTable t = export_forwarding_table(f.table(), Family::Ipv4, 1.0, nullptr);
        REQUIRE(t.rows.size() == 4);  // one route row + the three-row gateway block
        CHECK(t.rows[0].cells[0] == "10.0.0.0/8*");
        CHECK(t.rows.back().cells[0] == kOtCandidateDefaultLegend);
        // The marker survives the round trip back into a table.
        Fixture g;
        g.add_local(0, "10.0.0.0", 8);
        const ImportResult res = import_forwarding_table(g.table(), t, nullptr);
        CHECK(res.rows_added == 1);
        CHECK(g.table().find(p4("10.0.0.0", 8)) != nullptr);
    }

    SECTION("the metric sentinel, the insertion-time format and the LSP columns") {
        f.set_time(2.5);
        AddRequest req;
        req.prefix = p4("198.51.100.0", 24);
        req.next_hop = h4("10.0.0.7");
        req.port = PortInfo{0, 0};
        req.metric = -1;  // the `Infinite` sentinel
        req.proto = routeproc_id(RouteProto::Static);
        req.admin_distance = 1;
        REQUIRE(f.table().add(req).ok);
        AddRequest lsp;
        lsp.prefix = p4("203.0.113.0", 24);
        lsp.port = PortInfo{kIfaceLsp, 3};
        lsp.metric = 7;
        lsp.proto = routeproc_id(RouteProto::Static);
        lsp.admin_distance = 1;
        lsp.opt.indirect_next_hop = true;
        REQUIRE(f.table().add(lsp).ok);
        const OtTable t = export_forwarding_table(f.table(), Family::Ipv4, 3.0, nullptr);
        const OtRow* inf = nullptr;
        const OtRow* lsp_row = nullptr;
        for (const OtRow& r : t.rows) {
            if (r.cells[0].rfind("198.51.100.0", 0) == 0) inf = &r;
            if (r.cells[0].rfind("203.0.113.0", 0) == 0) lsp_row = &r;
        }
        REQUIRE(inf != nullptr);
        CHECK(inf->cells[3] == "Infinite");
        CHECK(inf->cells[8] == "2.500");  // three decimals, not six
        CHECK(inf->cells[7] == "N/A");    // the LSP column of a non-LSP hop
        REQUIRE(lsp_row != nullptr);
        CHECK(lsp_row->cells[4] == "LSP");
        CHECK(lsp_row->cells[6] == "N/A");  // the interface column of an LSP hop
        CHECK(lsp_row->cells[7] == "LSP3");
    }
}

TEST_CASE("regression: an in-place update naming a next hop the entry does not hold") {
    // The real model collapses the hop list down to the named old hop and, when that hop is
    // absent, empties the list and only raises a recoverable error -- leaving an empty entry in
    // the tree that wins longest-prefix match and blackholes the whole prefix (deviation 22.22).
    auto build = [](bool fixed) {
        Fixture f;
        f.add_local(1, "10.0.0.0", 24);
        f.table().deviations().fix_empty_update_hop_list = fixed;
        REQUIRE(f.install(p4("172.16.0.0", 12), h4("10.0.0.2"), RouteProto::Rip, 120, 2).ok);
        REQUIRE(f.install(p4("172.16.5.0", 24), h4("10.0.0.3"), RouteProto::Ospf, 110, 1).ok);
        return f;
    };

    SECTION("fixed: the entry keeps its next hop and the covering route still answers") {
        Fixture f = build(true);
        f.clear_records();
        CHECK_FALSE(f.table().entry_update(p4("172.16.5.0", 24), h4("10.0.0.99"),
                                           routeproc_id(RouteProto::Ospf), h4("10.0.0.4"),
                                           PortInfo{1, 0}, 5, nullptr));
        CHECK(f.errors().size() == 1);
        const RouteEntry* e = f.table().find(p4("172.16.5.0", 24));
        REQUIRE(e != nullptr);
        CHECK(e->next_hop_list.size() == 1);
        CHECK(e->next_hop_list.front().next_hop == h4("10.0.0.3"));
        const LookupResult r = f.table().lookup(h4("172.16.5.7"), Fixture::fixed(0.0));
        CHECK(r.found);
        CHECK(r.next_hop == h4("10.0.0.3"));
    }

    SECTION("flag off: the real model's empty entry, which blackholes the prefix") {
        Fixture f = build(false);
        CHECK_FALSE(f.table().entry_update(p4("172.16.5.0", 24), h4("10.0.0.99"),
                                           routeproc_id(RouteProto::Ospf), h4("10.0.0.4"),
                                           PortInfo{1, 0}, 5, nullptr));
        const RouteEntry* e = f.table().find(p4("172.16.5.0", 24));
        REQUIRE(e != nullptr);
        CHECK(e->next_hop_list.empty());
        CHECK_FALSE(f.table().lookup(h4("172.16.5.7"), Fixture::fixed(0.0)).found);
    }
}

}  // namespace netlab::rtesupport::testing
