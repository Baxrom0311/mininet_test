// Regression tests for the defects the wave-4 reviewers of this module found. Each case is named
// after the finding it reproduces and would fail on the code as it stood before the fix.
#include <array>

#include <catch2/catch_test_macros.hpp>

#include "netlab/rng/generator.hpp"

#include "netlab/rtesupport/connected.hpp"
#include "netlab/rtesupport/policy.hpp"
#include "netlab/rtesupport/redist_config.hpp"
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

TEST_CASE("regression: every failed-promotion exit honours fix_failed_promotion") {
    // `rte_list_entry_delete` has three ways to leave the entry poisoned. The fix used to be
    // applied to only the first, so with the production default a withdrawn route kept
    // forwarding over its stale hops, invisibly to the statistics and to redistribution.
    const Prefix p = p4("172.16.0.0", 16);

    SECTION("the classful form without a fast address") {
        Fixture f;
        f.add_local(0, "10.0.0.0", 24);
        f.add_local(1, "10.0.1.0", 24);
        REQUIRE(f.table().deviations().fix_failed_promotion);
        f.table().set_fast_address_converter(
            [](netaddr::Ipv4Address) { return std::optional<std::int32_t>{}; });
        RouteInfo info;  // registered, so the first exit is not the one taken
        info.install_proc = [](std::int32_t, void*, CommonRouteTable&, netaddr::Ipv4Address,
                               netaddr::Ipv4Address) { return true; };
        f.table().set_route_info(routeproc_id(RouteProto::Rip), info);
        f.add_process(RouteProto::Ospf, 0, 1);
        f.add_matrix(RouteProto::Ospf, RouteProto::Ospf, 1, 0, 0);  // refused: same protocol
        f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
        REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Ospf, 110).outcome == AddOutcome::Created);
        REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Rip, 120).outcome == AddOutcome::Backed);
        f.clear_records();
        REQUIRE(f.table().route_delete(p, routeproc_id(RouteProto::Ospf)));
        CHECK(f.table().find(p) == nullptr);
        CHECK(f.table().num_entries() == 0);
        CHECK(f.count(TableStat::RouteDeletions) == 1);
        CHECK_FALSE(f.table().lookup(h4("172.16.1.1"), Fixture::fixed(0.0)).found);
    }

    SECTION("a prefix-form install procedure that re-adds nothing") {
        Fixture f;
        f.add_local(0, "10.0.0.0", 24);
        f.add_local(1, "10.0.1.0", 24);
        REQUIRE(f.table().deviations().fix_failed_promotion);
        bool called = false;
        RouteInfo info;
        info.table_handle = &called;
        info.inet_install_proc = [](void* handle, CommonRouteTable&, const Prefix&) {
            *static_cast<bool*>(handle) = true;
            return false;  // the owner has no route to offer after all
        };
        f.table().set_route_info(routeproc_id(RouteProto::Bgp), info);
        f.add_process(RouteProto::Ospf, 0, 1);
        f.add_matrix(RouteProto::Ospf, RouteProto::Rip);
        REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
        REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Bgp, 170).outcome == AddOutcome::Backed);
        f.clear_records();
        REQUIRE(f.table().route_delete(p, routeproc_id(RouteProto::Rip)));
        CHECK(called);
        CHECK(f.table().find(p) == nullptr);
        CHECK(f.count(TableStat::RouteDeletions) == 1);
        CHECK(f.count_type(RedistType::Withdraw) == 1);
    }

    SECTION("a successful promotion still repairs the entry and writes no deletion") {
        Fixture f;
        f.add_local(0, "10.0.0.0", 24);
        f.add_local(1, "10.0.1.0", 24);
        RouteInfo info;
        info.inet_install_proc = [](void*, CommonRouteTable& t, const Prefix& prefix) {
            AddRequest req;
            req.prefix = prefix;
            req.next_hop = h4("10.0.1.9");
            req.port = PortInfo{1, 0};
            req.proto = routeproc_id(RouteProto::Bgp);
            req.admin_distance = 170;
            return t.add(req).ok;
        };
        f.table().set_route_info(routeproc_id(RouteProto::Bgp), info);
        REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
        REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Bgp, 170).outcome == AddOutcome::Backed);
        f.clear_records();
        REQUIRE(f.table().route_delete(p, routeproc_id(RouteProto::Rip)));
        const RouteEntry* e = f.table().find(p);
        REQUIRE(e != nullptr);
        CHECK(e->admin_distance == 170);
        CHECK(f.count(TableStat::RouteDeletions) == 0);
    }
}

TEST_CASE("regression: a withdrawn connected route carries no source object") {
    // A directly connected entry's `src_obj` points at the entry itself, which the tree destroys
    // before the WITHDRAW is delivered -- and delivery is a separate event at the same time.
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::DirectlyConnected);
    AddRequest conn;
    conn.prefix = p4("10.0.0.0", 24);
    conn.next_hop = h4("10.0.0.1");
    conn.port = PortInfo{0, 0};
    conn.proto = routeproc_id(RouteProto::DirectlyConnected);
    conn.admin_distance = 0;
    REQUIRE(f.table().add(conn).outcome == AddOutcome::Created);
    REQUIRE(f.table().find(conn.prefix)->src_obj == f.table().find(conn.prefix));
    f.clear_records();
    REQUIRE(f.table().route_delete(conn.prefix, routeproc_id(RouteProto::DirectlyConnected)));
    REQUIRE(f.count_type(RedistType::Withdraw) == 1);
    for (const Injected& i : f.injected()) {
        if (i.type == RedistType::Withdraw) CHECK(i.entry.src_obj == nullptr);
    }
}

namespace {

// A table plus a real `ip::IfaceTable` and a static route table, wired the way the control-plane
// process wires them, so that `iface_link_event` can be driven.
struct LinkHarness {
    ip::IfaceTable ifaces;
    StaticRouteTable statics;
    std::unique_ptr<CommonRouteTable> table;

    LinkHarness() {
        TableConfig cfg;
        cfg.node_name = "router";
        table = std::make_unique<CommonRouteTable>(cfg);
        table->set_static_table(&statics);
    }
    void add_iface(std::string name, std::string_view a, unsigned len, std::int32_t row) {
        ip::Iface f;
        f.name = std::move(name);
        f.primary.addr = a4(a);
        f.primary.prefix = Ipv4Prefix{f.primary.addr, len};
        f.has_address = true;
        f.addr_index = row;
        f.config_row = row;
        (void)ifaces.add(f);
    }
    void wire() { table->set_iface_view(make_iface_view(ifaces)); }
};

}  // namespace

TEST_CASE("regression: flapping the link that resolves a static route keeps one next hop") {
    // The resolver's withdrawal moved the static row back to the unresolved list but left its FIB
    // entry in place, so the recovery's re-install hit insertion case 2 and appended the SAME next
    // hop again, once per flap and for ever.
    LinkHarness h;
    h.add_iface("IF0", "10.0.0.1", 24, 0);
    h.add_iface("IF1", "10.0.1.1", 24, 1);
    h.wire();
    REQUIRE(insert_connected_routes(*h.table, h.ifaces) == 4);
    const Prefix via = p4("192.168.0.0", 16);
    REQUIRE(h.table->static_route_add(via, h4("10.0.1.5"), PortInfo{1, 0}, 18));
    REQUIRE(h.statics.resolved(Family::Ipv4).size() == 1);
    const RouteEntry* e = h.table->find(via);
    REQUIRE(e != nullptr);
    REQUIRE(e->next_hop_list.size() == 1);

    for (int flap = 0; flap < 3; ++flap) {
        iface_link_event(*h.table, h.ifaces, 1, false, false);
        // The resolver is gone, so the row is unresolved and its FIB entry is withdrawn.
        CHECK(h.statics.unresolved(Family::Ipv4).size() == 1);
        CHECK(h.statics.resolved(Family::Ipv4).empty());
        CHECK(h.table->find(via) == nullptr);
        iface_link_event(*h.table, h.ifaces, 1, true, false);
        CHECK(h.statics.resolved(Family::Ipv4).size() == 1);
        const RouteEntry* back = h.table->find(via);
        REQUIRE(back != nullptr);
        CHECK(back->next_hop_list.size() == 1);
        CHECK(h.table->hop_count(*back) == 1);
        CHECK(back->next_hop_list.front().next_hop == h4("10.0.1.5"));
    }
}

TEST_CASE("regression: a second route to the static next hop inherits the STATIC flag") {
    // When the resolver of a static route disappears but another route still resolves its next
    // hop, the row stays resolved and the new resolver must carry the STATIC flag -- otherwise its
    // own later withdrawal never re-checks the row.
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.add_local(1, "10.0.1.0", 24);
    REQUIRE(f.install(p4("10.0.1.0", 24), h4("10.0.1.1"), RouteProto::DirectlyConnected, 0, 0).ok);
    REQUIRE(f.table().static_route_add(p4("192.168.0.0", 16), h4("10.0.1.5"), PortInfo{1, 0}, 18));
    REQUIRE(f.table().find(p4("10.0.1.0", 24))->flag(entry_flag::kStatic));
    // A less specific route that also covers 10.0.1.5.
    REQUIRE(f.install(p4("10.0.0.0", 8), h4("10.0.0.2"), RouteProto::Ospf, 110, 1).ok);
    REQUIRE_FALSE(f.table().find(p4("10.0.0.0", 8))->flag(entry_flag::kStatic));

    REQUIRE(f.table().route_delete(p4("10.0.1.0", 24), routeproc_id(RouteProto::DirectlyConnected)));
    // The row stayed resolved through the /8, which now carries the flag.
    CHECK(f.statics().resolved(Family::Ipv4).size() == 1);
    CHECK(f.table().find(p4("192.168.0.0", 16)) != nullptr);
    CHECK(f.table().find(p4("10.0.0.0", 8))->flag(entry_flag::kStatic));

    // Withdrawing the /8 now does re-check the row, and its FIB entry goes with it.
    REQUIRE(f.table().route_delete(p4("10.0.0.0", 8), routeproc_id(RouteProto::Ospf)));
    CHECK(f.statics().unresolved(Family::Ipv4).size() == 1);
    CHECK(f.table().find(p4("192.168.0.0", 16)) == nullptr);
}

TEST_CASE("regression: a cyclic route-map next-map chain is reported, not fatal") {
    // A term with no match statements matches by default, so one map naming itself is enough to
    // recurse for ever in the unguarded model (deviation 22.23).
    auto run = [](bool self_reference) {
        PolicyEngine engine;
        std::vector<std::pair<PolicyEngine::ConfigError, std::string>> errors;
        engine.set_config_error_sink(
            [&errors](PolicyEngine::ConfigError e, std::string_view what) {
                errors.emplace_back(e, std::string(what));
            });
        RouteMapEntry a;
        a.label = "loop";
        a.next_label = self_reference ? "loop" : "other";
        a.term_array.push_back(RouteMapTerm{"t1", {}, {}, TermAction::NextMap});
        RouteMapEntry b;
        b.label = "other";
        b.next_label = "loop";
        b.term_array.push_back(RouteMapTerm{"t1", {}, {}, TermAction::NextMap});
        engine.maps().add(a);
        engine.maps().add(b);
        PolicyRoute route;
        route.prefix = p4("10.0.0.0", 8);
        route.next_hop = h4("10.0.0.1");
        const auto res = engine.apply_to_route(engine.maps().find("loop"), &route, nullptr, false,
                                               static_cast<std::int32_t>(RouteProto::Static),
                                               static_cast<std::int32_t>(RouteProto::Static));
        return std::pair{res.action, errors};
    };

    SECTION("a map that names itself") {
        auto [action, errors] = run(true);
        CHECK(action == TermAction::NoAction);
        REQUIRE(errors.size() == 1);
        CHECK(errors.front().first == PolicyEngine::ConfigError::RouteMapNextLoop);
        CHECK(errors.front().second == "loop");
    }
    SECTION("a two-map cycle") {
        auto [action, errors] = run(false);
        CHECK(action == TermAction::NoAction);
        REQUIRE(errors.size() == 1);
        CHECK(errors.front().first == PolicyEngine::ConfigError::RouteMapNextLoop);
        CHECK(errors.front().second == "loop");
    }
}

TEST_CASE("regression: a gateway change invalidates only the flows that used the old gateway") {
    // The whole destination cache used to be cleared, so every unrelated per-destination flow had
    // to re-resolve -- and a flow with several next hops then spent one extra draw of its
    // process's RNG stream, shifting every later draw of that process (spec 10.3).
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.table().set_load_type(1);
    f.table().set_usage_threshold(-1);
    std::size_t draws = 0;
    const Uniform u = [&draws](double limit) {
        ++draws;
        return 0.25 * limit;
    };
    // The connected route the default candidates resolve through.
    REQUIRE(f.install(p4("10.0.0.0", 24), h4("10.0.0.1"), RouteProto::DirectlyConnected, 0, 0).ok);
    const Prefix p = p4("172.16.0.0", 16);
    REQUIRE(f.install(p, h4("10.0.0.2"), RouteProto::Rip, 120, 1).outcome == AddOutcome::Created);
    REQUIRE(f.install(p, h4("10.0.0.3"), RouteProto::Rip, 120, 1).outcome == AddOutcome::HopAdded);
    // A RIP 0/0 default, which becomes the gateway of last resort.
    REQUIRE(f.install(p4("0.0.0.0", 0), h4("10.0.0.9"), RouteProto::Rip, 120, 1).outcome ==
            AddOutcome::DefaultStored);

    LookupOptions flow;
    flow.src_fast_addr = 1;
    flow.dest_fast_addr = 2;
    LookupOptions deflt;
    deflt.src_fast_addr = 1;
    deflt.dest_fast_addr = 3;

    f.advance(1.0);
    REQUIRE(f.table().lookup(h4("172.16.5.5"), u, flow).found);
    REQUIRE(draws == 1);
    const LookupResult via_golr = f.table().lookup(h4("9.9.9.9"), u, deflt);
    REQUIRE(via_golr.found);
    REQUIRE(via_golr.via_default);
    REQUIRE(f.table().hop_cache_size() == 2);
    draws = 0;
    REQUIRE(f.table().lookup(h4("172.16.5.5"), u, flow).found);
    CHECK(draws == 0);  // a hit

    // A better default takes the gateway over.
    REQUIRE(f.install(p4("0.0.0.0", 0), h4("10.0.0.8"), RouteProto::Ospf, 110, 1).outcome ==
            AddOutcome::DefaultStored);
    // Only the flow that went through the old gateway lost its entry.
    CHECK(f.table().hop_cache_size() == 1);
    draws = 0;
    REQUIRE(f.table().lookup(h4("172.16.5.5"), u, flow).found);
    CHECK(draws == 0);  // still a hit, so the multipath flow spends no extra draw
    const LookupResult again = f.table().lookup(h4("9.9.9.9"), u, deflt);
    CHECK(again.found);
    CHECK(again.next_hop == h4("10.0.0.8"));
}

TEST_CASE("regression: invalidating one prefix leaves the other prefixes' flows cached") {
    // The reverse index must stay in step with the cache through replacement, hop addition,
    // in-place update and withdrawal.
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.table().set_load_type(1);
    f.table().set_usage_threshold(-1);
    const Uniform u = Fixture::fixed(0.0);
    const Prefix a = p4("172.16.0.0", 16);
    const Prefix b = p4("192.168.0.0", 16);
    REQUIRE(f.install(a, h4("10.0.0.2"), RouteProto::Rip, 120, 1).ok);
    REQUIRE(f.install(b, h4("10.0.0.3"), RouteProto::Rip, 120, 1).ok);
    LookupOptions fa;
    fa.src_fast_addr = 1;
    fa.dest_fast_addr = 2;
    LookupOptions fb;
    fb.src_fast_addr = 1;
    fb.dest_fast_addr = 3;

    auto fill = [&] {
        REQUIRE(f.table().lookup(h4("172.16.5.5"), u, fa).found);
        REQUIRE(f.table().lookup(h4("192.168.5.5"), u, fb).found);
        REQUIRE(f.table().hop_cache_size() == 2);
    };

    SECTION("a further next hop of A") {
        fill();
        REQUIRE(f.install(a, h4("10.0.0.4"), RouteProto::Rip, 120, 1).outcome == AddOutcome::HopAdded);
        CHECK(f.table().hop_cache_size() == 1);
    }
    SECTION("a better protocol replaces A") {
        fill();
        REQUIRE(f.install(a, h4("10.0.0.5"), RouteProto::Ospf, 110, 1).outcome == AddOutcome::Replaced);
        CHECK(f.table().hop_cache_size() == 1);
    }
    SECTION("A is updated in place") {
        fill();
        REQUIRE(f.table().entry_update(a, h4("10.0.0.2"), routeproc_id(RouteProto::Rip), h4("10.0.0.6"),
                                       PortInfo{0, 0}, 9, nullptr));
        CHECK(f.table().hop_cache_size() == 1);
    }
    SECTION("A is withdrawn") {
        fill();
        REQUIRE(f.table().route_delete(a, routeproc_id(RouteProto::Rip)));
        CHECK(f.table().hop_cache_size() == 1);
        // And the surviving entry is still B's, not a stale pointer to A.
        const LookupResult r = f.table().lookup(h4("192.168.5.5"), u, fb);
        CHECK(r.found);
        CHECK(r.next_hop == h4("10.0.0.3"));
    }
    SECTION("re-resolving a flow onto another prefix moves its index entry") {
        // A more specific route appears, so A's flow re-resolves onto it; invalidating the old
        // prefix must then no longer touch that flow, and invalidating the new one must.
        fill();
        f.advance(1.0);
        REQUIRE(f.install(p4("172.16.5.0", 24), h4("10.0.0.7"), RouteProto::Ospf, 110, 1).ok);
        const LookupResult r = f.table().lookup(h4("172.16.5.5"), u, fa);
        REQUIRE(r.found);
        REQUIRE(r.next_hop == h4("10.0.0.7"));
        REQUIRE(f.table().hop_cache_size() == 2);
        // Touching the /16 leaves the flow alone now.
        REQUIRE(f.table().entry_update(a, h4("10.0.0.2"), routeproc_id(RouteProto::Rip), h4("10.0.0.2"),
                                       PortInfo{0, 0}, 4, nullptr));
        CHECK(f.table().hop_cache_size() == 2);
        // Touching the /24 drops it.
        REQUIRE(f.table().route_delete(p4("172.16.5.0", 24), routeproc_id(RouteProto::Ospf)));
        CHECK(f.table().hop_cache_size() == 1);
    }
}

TEST_CASE("regression: a locally installed routing-information record beats the registry lookup") {
    // The registry-backed lookup walks every process in the network under a network-wide mutex,
    // so the table's own record -- which phase 3 installs for every protocol it can resolve -- is
    // consulted first and the registry is not reached at all (spec 8.3.1).
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.add_local(1, "10.0.1.0", 24);
    std::size_t registry_calls = 0;
    f.table().set_route_info_lookup([&registry_calls](RouteProcId) -> const RouteInfo* {
        ++registry_calls;
        return nullptr;
    });
    RouteInfo local;
    local.inet_install_proc = [](void*, CommonRouteTable& t, const Prefix& prefix) {
        AddRequest req;
        req.prefix = prefix;
        req.next_hop = h4("10.0.1.9");
        req.port = PortInfo{1, 0};
        req.proto = routeproc_id(RouteProto::Bgp);
        req.admin_distance = 170;
        return t.add(req).ok;
    };
    f.table().set_route_info(routeproc_id(RouteProto::Bgp), local);
    const Prefix p = p4("172.16.0.0", 16);
    REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
    REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Bgp, 170).outcome == AddOutcome::Backed);
    REQUIRE(f.table().route_delete(p, routeproc_id(RouteProto::Rip)));
    CHECK(registry_calls == 0);
    REQUIRE(f.table().find(p) != nullptr);
    CHECK(f.table().find(p)->admin_distance == 170);

    // A protocol with no local record does fall back to the registry, exactly once.
    const Prefix q = p4("192.0.2.0", 24);
    REQUIRE(f.install(q, h4("10.0.0.1"), RouteProto::Rip, 120).outcome == AddOutcome::Created);
    REQUIRE(f.install(q, h4("10.0.1.1"), RouteProto::Isis, 200).outcome == AddOutcome::Backed);
    REQUIRE(f.table().route_delete(q, routeproc_id(RouteProto::Rip)));
    CHECK(registry_calls == 1);
}

TEST_CASE("regression: a positive vendor-matrix cell is the metric, not a refusal") {
    // A cell outside the sentinel band [-7, -1] is an ordinary metric and redistribution stays
    // enabled -- that is what the matrix exists for. Every positive cell used to be mapped to the
    // `Error` sentinel, which switched redistribution off for the pair (spec 14.4).
    VendorMetricTable vendors;
    VendorMetricTable::Range r;
    r.vendor = VendorMetricTable::kDefaultVendor;
    r.min_os_version = 12.0;
    r.max_os_version = 15.0;
    r.cells.assign(kDciSourceProtocols * kDciTargetProtocols,
                   static_cast<double>(static_cast<std::int32_t>(DciMetricCode::NoRedistribution)));
    r.cells[static_cast<std::size_t>(DciProtocol::Ospf) * kDciTargetProtocols +
            static_cast<std::size_t>(DciProtocol::Rip)] = 20;
    vendors.add(r);

    SECTION("the interpretation passes the number through") {
        const MetricInterpretation i = interpret_metric_cell(RouteProto::Rip, 20);
        CHECK(i.enabled);
        CHECK(i.metric == 20);
        // Zero is a metric too, not a sentinel.
        CHECK(interpret_metric_cell(RouteProto::Rip, 0).enabled);
        // The sentinels still translate.
        CHECK_FALSE(interpret_metric_cell(RouteProto::Rip, -1).enabled);
        CHECK(interpret_metric_cell(RouteProto::Rip, -2).metric ==
              static_cast<double>(static_cast<std::int32_t>(RteMetricCode::UseRedistProtoMetric)));
    }

    SECTION("the pair is installed at the cell's metric") {
        Fixture f;
        PolicyEngine policy;
        RedistConfig cfg;
        cfg.enabled = true;
        cfg.vendor = "cisco";
        cfg.os_version = 12.4;
        cfg.rows[RouteProto::Ospf].push_back(RedistPairConfig{});  // no metric at either level
        const RouteProcId me = routeproc_id(RouteProto::Rip);
        CHECK(configure_redistribution(f.table(), policy, me, cfg, vendors) == 1);
        CHECK(f.table().redist_metric(me, routeproc_id(RouteProto::Ospf), Family::Ipv4) == 20);
    }

    SECTION("a no-redistribution cell still installs nothing") {
        Fixture f;
        PolicyEngine policy;
        RedistConfig cfg;
        cfg.enabled = true;
        cfg.vendor = "cisco";
        cfg.os_version = 12.4;
        cfg.rows[RouteProto::Bgp].push_back(RedistPairConfig{});
        CHECK(configure_redistribution(f.table(), policy, routeproc_id(RouteProto::Rip), cfg, vendors) == 0);
    }
}

TEST_CASE("regression: a default network's resolver can itself resolve a 0/0 candidate") {
    // The resolver of a default network carries the CANDIDATE DEFAULT flag, but it is an ordinary
    // tree entry and a perfectly good resolver for anything else. Treating the flag as
    // "unresolvable" filed every 0/0 route that pointed through such an entry under the
    // unresolved candidates, so the node had no gateway of last resort from it (spec 10.2).
    Fixture f;
    f.add_local(1, "10.1.0.0", 16);
    REQUIRE(f.install(p4("10.0.0.0", 8), h4("10.1.0.2"), RouteProto::Rip, 120, 1).ok);
    REQUIRE(f.table().default_network_add(a4("10.0.0.0")));
    const RouteEntry* resolver = f.table().find(p4("10.0.0.0", 8));
    REQUIRE(resolver != nullptr);
    REQUIRE(resolver->flag(entry_flag::kCandidateDefault));

    // A protocol installs 0.0.0.0/0 via an address that only the /8 covers.
    AddRequest def;
    def.prefix = p4("0.0.0.0", 0);
    def.next_hop = h4("10.1.2.3");
    def.port = PortInfo{1, 0};
    def.metric = 1;
    def.proto = routeproc_id(RouteProto::Ospf);
    def.admin_distance = 110;
    REQUIRE(f.table().add(def).outcome == AddOutcome::DefaultStored);

    // It is resolved, not filed away, and it wins the gateway post at distance 110.
    CHECK(f.table().unresolved_default_routes().empty());
    REQUIRE(f.table().resolved_default_routes().size() == 2);
    const RouteEntry* golr = f.table().gateway_of_last_resort();
    REQUIRE(golr != nullptr);
    CHECK(proto_of(golr->route_src_proto) == RouteProto::Ospf);
    const LookupResult r = f.table().lookup(h4("200.0.0.1"), Fixture::fixed(0.0));
    CHECK(r.found);
    CHECK(r.via_default);
    CHECK(r.next_hop == h4("10.1.2.3"));

    // A static route through the same resolver is resolved too, not deferred.
    REQUIRE(f.table().static_route_add(p4("192.168.0.0", 16), h4("10.1.2.4"), PortInfo{1, 0}, 5));
    CHECK(f.statics().unresolved(Family::Ipv4).empty());
    CHECK(f.table().find(p4("192.168.0.0", 16)) != nullptr);
}

TEST_CASE("regression: a 0/0 candidate is always 0.0.0.0/0, whatever address the caller passed") {
    // The add path reaches the default handler on a mask length of 0 alone, and the handler builds
    // the candidate from the default-address literal, not from the caller's address. Keeping the
    // caller's address made the candidate look like a default NETWORK to rule 4 of 10.3 and to the
    // `is_default_network` test, and printed it in the convergence reason and the export.
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    REQUIRE(f.install(p4("10.0.0.0", 24), h4("10.0.0.1"), RouteProto::DirectlyConnected, 0, 0).ok);
    AddRequest def;
    def.prefix = Prefix::v4_raw(a4("10.0.0.0"), 0);  // a mask length of 0 on a network address
    def.next_hop = h4("10.0.0.9");
    def.port = PortInfo{0, 0};
    def.metric = 1;
    def.proto = routeproc_id(RouteProto::Rip);
    def.admin_distance = 120;
    REQUIRE(f.table().add(def).outcome == AddOutcome::DefaultStored);
    REQUIRE(f.table().resolved_default_routes().size() == 1);
    const RouteEntry* cand = f.table().resolved_default_routes().front();
    CHECK(cand->dest_prefix.a4 == a4("0.0.0.0"));
    CHECK(cand->dest_prefix.len == 0);
    CHECK_FALSE(cand->is_default_network());
    CHECK(f.table().best_default_route() == cand);  // a true 0/0 route, so it is the BDR
    // And the gateway cell of the export names 0.0.0.0, not 10.0.0.0.
    const OtTable t = export_forwarding_table(f.table(), Family::Ipv4, 1.0, nullptr);
    CHECK(t.rows[t.rows.size() - 2].cells[1] == "10.0.0.9 to network 0.0.0.0");
}

TEST_CASE("regression: the matrix installer appends, it does not update in place") {
    // The real installer finds (or creates) the SOURCE row and then appends a fresh record with
    // exactly one address-family flag, with no search for an existing (source, target) pair.
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.add_process(RouteProto::Ospf, 0, 1);

    SECTION("the same pair and family twice makes the target receive two interrupts") {
        f.add_matrix(RouteProto::Ospf, RouteProto::Rip, 5);
        f.add_matrix(RouteProto::Ospf, RouteProto::Rip, 9);
        const auto* row = f.table().redist_matrix().row(routeproc_id(RouteProto::Rip));
        REQUIRE(row != nullptr);
        CHECK(row->targets.size() == 2);
        REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.9"), RouteProto::Rip, 120).outcome ==
                AddOutcome::Created);
        CHECK(f.count_type(RedistType::Add) == 2);
    }

    SECTION("IPv4 then IPv6 for one pair leaves two one-family records") {
        f.add_matrix(RouteProto::Ospf, RouteProto::Rip, 5, 0, 0, Family::Ipv4);
        f.add_matrix(RouteProto::Ospf, RouteProto::Rip, 5, 0, 0, Family::Ipv6);
        const auto* row = f.table().redist_matrix().row(routeproc_id(RouteProto::Rip));
        REQUIRE(row != nullptr);
        REQUIRE(row->targets.size() == 2);
        CHECK(family_is_set(row->targets[0], Family::Ipv4));
        CHECK_FALSE(family_is_set(row->targets[0], Family::Ipv6));
        CHECK(family_is_set(row->targets[1], Family::Ipv6));
        CHECK_FALSE(family_is_set(row->targets[1], Family::Ipv4));
        // Only the IPv4 record matches an IPv4 route, so one interrupt, not two.
        REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.9"), RouteProto::Rip, 120).outcome ==
                AddOutcome::Created);
        CHECK(f.count_type(RedistType::Add) == 1);
    }
}

TEST_CASE("regression: a lookup without defaults is never answered from the cache") {
    // The cache key is (source, destination, lookup index) and knows nothing about the
    // no-defaults flag, so a mode-2 lookup used to be answered with the gateway of last resort it
    // has to ignore (spec 15.7).
    Fixture f;
    f.add_local(1, "192.168.1.0", 24);
    f.table().set_load_type(1);
    REQUIRE(f.install(p4("192.168.1.0", 24), h4("192.168.1.1"), RouteProto::DirectlyConnected, 0, 0).ok);
    AddRequest def;
    def.prefix = p4("0.0.0.0", 0);
    def.next_hop = h4("192.168.1.9");
    def.port = PortInfo{1, 0};
    def.proto = routeproc_id(RouteProto::Static);
    def.admin_distance = 1;
    REQUIRE(f.table().add(def).outcome == AddOutcome::DefaultStored);
    REQUIRE(f.table().gateway_of_last_resort() != nullptr);

    LookupOptions opt;
    opt.src_fast_addr = 1;
    opt.dest_fast_addr = 2;
    const LookupResult normal = f.table().lookup(h4("9.9.9.9"), Fixture::fixed(0.0), opt);
    REQUIRE(normal.found);
    REQUIRE(normal.via_default);
    REQUIRE(f.table().hop_cache_size() == 1);

    LookupOptions no_def = opt;  // the same (source, destination, index)
    no_def.ignore_defaults = true;
    const LookupResult plain = f.table().lookup(h4("9.9.9.9"), Fixture::fixed(0.0), no_def);
    CHECK_FALSE(plain.found);
    // It left the ordinary flow's entry alone and added none of its own.
    CHECK(f.table().hop_cache_size() == 1);
    const LookupResult again = f.table().lookup(h4("9.9.9.9"), Fixture::fixed(0.0), opt);
    CHECK(again.found);
    CHECK(again.via_default);
    CHECK(again.next_hop == h4("192.168.1.9"));
    // A destination the tree does answer is found in both modes.
    LookupOptions inside;
    inside.src_fast_addr = 1;
    inside.dest_fast_addr = 3;
    inside.ignore_defaults = true;
    const LookupResult hit = f.table().lookup(h4("192.168.1.7"), Fixture::fixed(0.0), inside);
    CHECK(hit.found);
    CHECK_FALSE(hit.via_default);
    CHECK(f.table().hop_cache_size() == 1);
}

TEST_CASE("regression: a rejected insertion writes no simulation-log entry") {
    // The real verifier writes a debug trace and the caller just returns failure, so a protocol
    // that offers an IPv6 prefix to an IPv4-only node produced a flood of protocol errors the
    // reference simulator never emits -- and it spent the recursive-lookup log kind on it, which
    // the real model has one single writer for (spec 7, 20).
    Fixture f(/*ipv4=*/true, /*ipv6=*/false);
    f.add_local(0, "10.0.0.0", 24);
    for (int i = 0; i < 5; ++i) {
        AddRequest req;
        req.prefix = p6("2001:db8::", 32);
        req.next_hop = h6("2001:db8::1");
        req.proto = routeproc_id(RouteProto::Ripng);
        req.admin_distance = 120;
        req.opt.indirect_next_hop = true;
        req.port = PortInfo{0, 0};
        CHECK(f.table().add(req).outcome == AddOutcome::Rejected);
    }
    CHECK(f.logs().empty());
    // An invalid prefix is just as quiet.
    AddRequest bad;
    bad.prefix = Prefix::v4_raw(a4("10.0.0.0"), 33);
    bad.next_hop = h4("10.0.0.1");
    bad.proto = routeproc_id(RouteProto::Rip);
    CHECK(f.table().add(bad).outcome == AddOutcome::Rejected);
    CHECK(f.logs().empty());
}

TEST_CASE("regression: the recursive lookup's multi-next-hop branch") {
    // The recursion stops at an entry whose capped hops are all directly connected, so the
    // caller can load-balance over all of them; otherwise it follows the FIRST hop that is not,
    // in list order and with no random draw (spec 9.5).
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.table().set_usage_threshold(-1);
    std::size_t draws = 0;
    const Uniform u = [&draws](double limit) {
        ++draws;
        return 0.99 * limit;  // the LAST hop, so following the first unresolved one is visible
    };

    SECTION("every hop resolved: the entry is returned for load balancing") {
        REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.2"), RouteProto::Rip, 120, 1).ok);
        REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.3"), RouteProto::Rip, 120, 1).ok);
        const LookupResult r = f.table().lookup_recursive(h4("172.16.5.5"), u);
        REQUIRE(r.found);
        CHECK(r.steps == 1);
        REQUIRE(r.entry != nullptr);
        CHECK(r.entry->dest_prefix == p4("172.16.0.0", 16).masked());
        CHECK(f.table().hop_count(*r.entry) == 2);
    }

    SECTION("two unresolved hops: the recursion follows the FIRST one, not the drawn one") {
        // Both hops point at addresses no interface covers, and each is resolved by its own
        // route. The draw picks the LAST hop; the recursion must still follow the first.
        auto add_hop = [&f](std::string_view hop_addr) {
            AddRequest hop;
            hop.prefix = p4("172.16.0.0", 16);
            hop.next_hop = h4(hop_addr);
            hop.metric = 1;
            hop.proto = routeproc_id(RouteProto::Rip);
            hop.admin_distance = 120;
            return f.table().add(hop).outcome;
        };
        REQUIRE(add_hop("192.0.2.9") == AddOutcome::Created);
        REQUIRE(add_hop("198.51.100.9") == AddOutcome::HopAdded);
        REQUIRE(f.install(p4("192.0.2.0", 24), h4("10.0.0.7"), RouteProto::Ospf, 110, 1).ok);
        REQUIRE(f.install(p4("198.51.100.0", 24), h4("10.0.0.8"), RouteProto::Ospf, 110, 1).ok);
        const RouteEntry* e = f.table().find(p4("172.16.0.0", 16));
        REQUIRE(e != nullptr);
        REQUIRE(e->next_hop_list.size() == 2);
        REQUIRE_FALSE(e->next_hop_list[0].port.is_real());
        REQUIRE_FALSE(e->next_hop_list[1].port.is_real());

        const LookupResult r = f.table().lookup_recursive(h4("172.16.5.5"), u);
        REQUIRE(r.found);
        CHECK(r.steps == 2);
        // The first hop's resolver, not the drawn second hop's.
        CHECK(r.next_hop == h4("10.0.0.7"));
        CHECK(r.port.iface == 0);
    }

    SECTION("a resolved hop before an unresolved one keeps the picked hop's port info") {
        // The model replaces only the next-hop ADDRESS and leaves the port info the inner lookup
        // wrote for the hop it picked, so a drawn hop that is directly connected ends the
        // recursion with the first unresolved hop's address and the drawn hop's interface. The
        // quirk is reproduced deliberately.
        REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.2"), RouteProto::Rip, 120, 1).ok);
        AddRequest hop;
        hop.prefix = p4("172.16.0.0", 16);
        hop.next_hop = h4("192.0.2.9");
        hop.metric = 1;
        hop.proto = routeproc_id(RouteProto::Rip);
        hop.admin_distance = 120;
        REQUIRE(f.table().add(hop).outcome == AddOutcome::HopAdded);
        const LookupResult r = f.table().lookup_recursive(h4("172.16.5.5"), Fixture::fixed(0.0));
        REQUIRE(r.found);
        CHECK(r.steps == 1);
        CHECK(r.next_hop == h4("192.0.2.9"));
        CHECK(r.port.iface == 0);
    }
}

TEST_CASE("regression: randomised operations keep the table's invariants") {
    // The fuzz harness one of the reviewers wrote broke exactly two invariants -- a tree entry
    // with an empty next-hop list, and a lookup that misses while a covering entry exists -- and
    // both came from the in-place update of 22.22. This is that harness, seeded so each round is
    // reproducible, extended with the invariants the other fixes established.
    const std::array<std::string_view, 6> nets = {"10.0.0.0",    "10.0.1.0",    "172.16.0.0",
                                                  "172.16.5.0",  "192.168.0.0", "192.168.7.0"};
    const std::array<unsigned, 6> lens = {8, 24, 12, 24, 16, 24};
    const std::array<RouteProto, 4> protos = {RouteProto::Rip, RouteProto::Ospf, RouteProto::Isis,
                                              RouteProto::Static};
    const std::array<std::int64_t, 4> dists = {120, 110, 115, 1};

    for (std::uint64_t round = 0; round < 40; ++round) {
        rng::Rng r(round, 7, 1);
        Fixture f;
        f.add_local(0, "10.0.1.0", 24);
        f.add_local(1, "192.168.7.0", 24);
        f.table().set_load_type(static_cast<int>(round % 2));
        f.table().set_usage_threshold(round % 3 == 0 ? -1 : 2);
        const Uniform u = Fixture::from_rng(r);

        for (int op = 0; op < 400; ++op) {
            const std::size_t k = static_cast<std::size_t>(r.below(nets.size()));
            const std::size_t pi = static_cast<std::size_t>(r.below(protos.size()));
            const Prefix p = p4(nets[k], lens[k]);
            const Address hop = h4(k % 2 == 0 ? "10.0.1.9" : "192.168.7.9");
            const Address other = h4(k % 2 == 0 ? "10.0.1.8" : "192.168.7.8");
            switch (r.below(6)) {
                case 0:
                case 1: (void)f.install(p, hop, protos[pi], dists[pi], 1 + static_cast<double>(r.below(5))); break;
                case 2: (void)f.install(p, other, protos[pi], dists[pi], 1 + static_cast<double>(r.below(5))); break;
                case 3: (void)f.table().route_delete(p, routeproc_id(protos[pi])); break;
                case 4: (void)f.table().entry_delete(p, hop, routeproc_id(protos[pi])); break;
                default:
                    // Half of these name a next hop the entry cannot hold (22.22).
                    (void)f.table().entry_update(p, r.below(2) == 0 ? hop : h4("10.0.0.99"),
                                                 routeproc_id(protos[pi]), other, f.local_lookup(other),
                                                 1 + static_cast<double>(r.below(5)), nullptr);
                    break;
            }
            f.advance(0.001);

            // 1. no tree entry may be left without a next hop.
            for (const RouteEntry* e : f.table().entries()) {
                REQUIRE_FALSE(e->next_hop_list.empty());
                // 2. a tree entry never borrows another entry's hop list.
                REQUIRE(e->hop_share == nullptr);
            }
            // 3. a lookup inside a prefix that exists must find a route.
            for (std::size_t j = 0; j < nets.size(); ++j) {
                const Address probe = h4(nets[j]);
                const RouteEntry* covering = f.table().tree_lookup(probe);
                const LookupResult res = f.table().lookup(probe, u);
                REQUIRE(res.found == (covering != nullptr && f.table().hop_count(*covering) > 0));
            }
            // 4. every resolved default-network candidate still has a live resolver.
            for (const RouteEntry* cand : f.table().resolved_default_routes()) {
                if (!cand->is_default_network()) continue;
                REQUIRE(cand->hop_share != nullptr);
                REQUIRE(f.table().find(cand->hop_share->dest_prefix) == cand->hop_share);
            }
            // 5. the gateway of last resort is always one of the resolved candidates.
            if (const RouteEntry* g = f.table().gateway_of_last_resort(); g != nullptr) {
                const auto& rs = f.table().resolved_default_routes();
                REQUIRE(std::find(rs.begin(), rs.end(), g) != rs.end());
            }
            // 6. the cache never holds more flows than the lookups that created them.
            REQUIRE(f.table().hop_cache_size() <= nets.size());
        }
    }
}

}  // namespace netlab::rtesupport::testing
