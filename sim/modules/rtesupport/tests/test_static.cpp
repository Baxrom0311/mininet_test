// Static routes, the resolved/unresolved lists and the static install procedure (spec section 11;
// acceptance tests 39-44).
#include <catch2/catch_test_macros.hpp>

#include "rtefix.hpp"

using namespace netlab::rtesupport;
using namespace netlab::rtesupport::testing;

namespace {

Fixture static_router() {
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.add_local(1, "10.0.1.0", 24);
    AddRequest conn;
    conn.prefix = p4("10.0.0.0", 24);
    conn.next_hop = h4("10.0.0.1");
    conn.port = PortInfo{0, 0};
    conn.proto = routeproc_id(RouteProto::DirectlyConnected);
    conn.admin_distance = 0;
    REQUIRE(f.table().add(conn).ok);
    f.table().set_route_info(routeproc_id(RouteProto::Static), f.statics().make_route_info());
    f.clear_records();
    return f;
}

}  // namespace

TEST_CASE("acceptance 39: a resolvable static row is installed at once") {
    Fixture f = static_router();
    const Prefix dest = p4("192.0.2.0", 24);
    REQUIRE(f.table().static_route_add(dest, h4("10.0.0.9"), f.local_lookup(h4("10.0.0.9")), 1));
    const RouteEntry* e = f.table().find(dest);
    REQUIRE(e != nullptr);
    REQUIRE(proto_of(e->route_src_proto) == RouteProto::Static);
    REQUIRE(e->admin_distance == 1);
    REQUIRE(e->next_hop_list.size() == 1);
    REQUIRE(e->next_hop_list.front().route_metric == 0);
    REQUIRE(e->next_hop_list.front().port.iface == 0);
    // The source object handed to the table is the configuration row, not nil.
    REQUIRE(e->src_obj != nullptr);
    // The resolver carries the static flag once the add has returned.
    REQUIRE(f.table().find(p4("10.0.0.0", 24))->flag(entry_flag::kStatic));
    REQUIRE(f.statics().resolved(Family::Ipv4).size() == 1);
    REQUIRE(f.statics().unresolved(Family::Ipv4).empty());
}

TEST_CASE("acceptance 40: an unresolved static row waits for its next hop") {
    Fixture f = static_router();
    const Prefix dest = p4("198.51.100.0", 24);
    REQUIRE(f.table().static_route_add(dest, h4("192.0.2.9"), PortInfo{}, 1));
    REQUIRE(f.table().find(dest) == nullptr);
    REQUIRE(f.statics().unresolved(Family::Ipv4).size() == 1);
    REQUIRE(f.statics().resolved(Family::Ipv4).empty());
    // A route that resolves 192.0.2.9 installs it.
    REQUIRE(f.install(p4("192.0.2.0", 24), h4("10.0.0.2"), RouteProto::Ospf, 110).outcome == AddOutcome::Created);
    REQUIRE(f.table().find(dest) != nullptr);
    REQUIRE(f.statics().unresolved(Family::Ipv4).empty());
    REQUIRE(f.statics().resolved(Family::Ipv4).size() == 1);
    REQUIRE(f.table().find(p4("192.0.2.0", 24))->flag(entry_flag::kStatic));
    // Deleting the resolving route returns the row to the unresolved list.
    REQUIRE(f.table().route_delete(p4("192.0.2.0", 24), routeproc_id(RouteProto::Ospf)));
    REQUIRE(f.statics().unresolved(Family::Ipv4).size() == 1);
    REQUIRE(f.statics().resolved(Family::Ipv4).empty());
}

TEST_CASE("acceptance 42: a /0 static row goes to the default handler and onto neither list") {
    Fixture f = static_router();
    const std::size_t before = f.table().num_entries();
    REQUIRE(f.table().static_route_add(p4("0.0.0.0", 0), h4("10.0.0.9"), f.local_lookup(h4("10.0.0.9")), 1));
    REQUIRE(f.table().num_entries() == before);
    REQUIRE(f.count(TableStat::Size) == 0);
    REQUIRE(f.statics().resolved(Family::Ipv4).empty());
    REQUIRE(f.statics().unresolved(Family::Ipv4).empty());
    REQUIRE(f.statics().row_count() == 1);
    const RouteEntry* golr = f.table().gateway_of_last_resort();
    REQUIRE(golr != nullptr);
    REQUIRE(golr->admin_distance == 1);
    REQUIRE(proto_of(golr->route_src_proto) == RouteProto::Static);
}

TEST_CASE("acceptance 43: a static route re-installed through the promotion path gets metric 1") {
    Fixture f = static_router();
    const Prefix dest = p4("192.0.2.0", 24);
    REQUIRE(f.table().static_route_add(dest, h4("10.0.0.9"), f.local_lookup(h4("10.0.0.9")), 1));
    REQUIRE(f.table().find(dest)->next_hop_list.front().route_metric == 0);
    // A directly connected route for the same prefix wins and pushes Static into the backup list.
    AddRequest conn;
    conn.prefix = dest;
    conn.next_hop = h4("10.0.0.1");
    conn.port = PortInfo{0, 0};
    conn.proto = routeproc_id(RouteProto::DirectlyConnected);
    conn.admin_distance = 0;
    REQUIRE(f.table().add(conn).outcome == AddOutcome::Replaced);
    REQUIRE(f.table().find(dest)->backup_list.size() == 1);
    // Withdrawing it promotes the static backup through the install procedure.
    REQUIRE(f.table().route_delete(dest, routeproc_id(RouteProto::DirectlyConnected)));
    const RouteEntry* e = f.table().find(dest);
    REQUIRE(e != nullptr);
    REQUIRE(proto_of(e->route_src_proto) == RouteProto::Static);
    REQUIRE(e->next_hop_list.size() == 1);
    REQUIRE(e->next_hop_list.front().route_metric == 1);
}

TEST_CASE("spec 11.4: two rows with the same prefix are both re-installed, both at metric 1") {
    Fixture f = static_router();
    const Prefix dest = p4("192.0.2.0", 24);
    REQUIRE(f.table().static_route_add(dest, h4("10.0.0.9"), f.local_lookup(h4("10.0.0.9")), 1));
    REQUIRE(f.table().static_route_add(dest, h4("10.0.0.8"), f.local_lookup(h4("10.0.0.8")), 1));
    // A plain parse gives two hops at metric 0.
    REQUIRE(f.table().find(dest)->next_hop_list.size() == 2);
    REQUIRE(f.table().find(dest)->next_hop_list.front().route_metric == 0);
    AddRequest conn;
    conn.prefix = dest;
    conn.next_hop = h4("10.0.0.1");
    conn.port = PortInfo{0, 0};
    conn.proto = routeproc_id(RouteProto::DirectlyConnected);
    conn.admin_distance = 0;
    REQUIRE(f.table().add(conn).outcome == AddOutcome::Replaced);
    REQUIRE(f.table().route_delete(dest, routeproc_id(RouteProto::DirectlyConnected)));
    const RouteEntry* e = f.table().find(dest);
    REQUIRE(e != nullptr);
    REQUIRE(e->next_hop_list.size() == 2);
    for (const NextHop& h : e->next_hop_list) REQUIRE(h.route_metric == 1);
}

TEST_CASE("acceptance 44: an interface-named or Null0 next hop skips the resolution lookup") {
    Fixture f = static_router();
    SECTION("Null0") {
        const Prefix dest = p4("203.0.113.0", 24);
        REQUIRE(f.table().static_route_add(dest, Address{}, PortInfo{kIfaceNull0, 0}, 1));
        const RouteEntry* e = f.table().find(dest);
        REQUIRE(e != nullptr);
        REQUIRE(e->next_hop_list.front().port.iface == kIfaceNull0);
        REQUIRE(f.statics().resolved(Family::Ipv4).size() == 1);
        // No resolver was flagged, because no resolution lookup ran.
        REQUIRE_FALSE(f.table().find(p4("10.0.0.0", 24))->flag(entry_flag::kStatic));
    }
    SECTION("an unnumbered interface") {
        f.add_local(2, "10.0.2.0", 24, /*unnumbered=*/true);
        const Prefix dest = p4("203.0.113.0", 24);
        REQUIRE(f.table().static_route_add(dest, h4("10.0.2.9"), PortInfo{2, 0}, 1));
        const RouteEntry* e = f.table().find(dest);
        REQUIRE(e != nullptr);
        REQUIRE(e->next_hop_list.front().port.iface == 2);
        REQUIRE(f.statics().resolved(Family::Ipv4).size() == 1);
    }
}

TEST_CASE("spec 11.1: the static table's rows are the configuration, not the FIB") {
    Fixture f = static_router();
    StaticEntry row;
    row.dest_prefix = p4("192.0.2.0", 24);
    row.next_hop = h4("10.0.0.9");
    row.admin_weight = 7;
    StaticEntry* stored = f.statics().add_row(row);
    REQUIRE(stored != nullptr);
    // The `valid` field is never written by the install path, exactly as in the real model.
    REQUIRE_FALSE(stored->valid);
    REQUIRE(f.statics().row_count() == 1);
    REQUIRE(f.statics().resolved(Family::Ipv4).empty());
    REQUIRE(f.table().find(row.dest_prefix) == nullptr);
    // A row the table never installed is also never re-installed by the install procedure.
    REQUIRE(StaticRouteTable::install(&f.statics(), f.table(), row.dest_prefix));
    REQUIRE(f.table().find(row.dest_prefix) == nullptr);
}

TEST_CASE("spec 11.3: a chain of recursive static routes resolves without deep recursion") {
    Fixture f = static_router();
    // Each row's next hop is inside the prefix of the previous row, so every installation
    // resolves the next one.
    for (int i = 0; i < 40; ++i) {
        const std::uint32_t base = 0xC6336400u + static_cast<std::uint32_t>(i) * 256u;
        const Prefix dest = Prefix::v4(Ipv4Prefix{Ipv4Address{base}, 24});
        const Address hop = i == 0 ? h4("10.0.0.9") : Address::v4(Ipv4Address{base - 256u + 9u});
        REQUIRE(f.table().static_route_add(dest, hop, f.local_lookup(hop), 1));
    }
    REQUIRE(f.statics().unresolved(Family::Ipv4).empty());
    REQUIRE(f.statics().resolved(Family::Ipv4).size() == 40);
    REQUIRE(f.table().num_entries() == 41);
}

TEST_CASE("spec 11.3: reversing the order still resolves the whole chain") {
    Fixture f = static_router();
    // The rows arrive in the opposite order, so each one is unresolved until the previous
    // appears; the queued re-check then installs them all.
    for (int i = 39; i >= 0; --i) {
        const std::uint32_t base = 0xC6336400u + static_cast<std::uint32_t>(i) * 256u;
        const Prefix dest = Prefix::v4(Ipv4Prefix{Ipv4Address{base}, 24});
        const Address hop = i == 0 ? h4("10.0.0.9") : Address::v4(Ipv4Address{base - 256u + 9u});
        REQUIRE(f.table().static_route_add(dest, hop, f.local_lookup(hop), 1));
    }
    REQUIRE(f.statics().unresolved(Family::Ipv4).empty());
    REQUIRE(f.statics().resolved(Family::Ipv4).size() == 40);
    REQUIRE(f.table().num_entries() == 41);
}
