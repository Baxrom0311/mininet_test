// Default routes, the gateway of last resort and default networks (spec section 10; acceptance
// tests 33-38).
#include <catch2/catch_test_macros.hpp>

#include "rtefix.hpp"

using namespace netlab::rtesupport;
using namespace netlab::rtesupport::testing;

namespace {

// A node with one connected /24, so that a default candidate's next hop is resolvable.
Fixture connected_router() {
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
    AddRequest conn1 = conn;
    conn1.prefix = p4("10.0.1.0", 24);
    conn1.next_hop = h4("10.0.1.1");
    conn1.port = PortInfo{1, 0};
    REQUIRE(f.table().add(conn1).ok);
    f.clear_records();
    return f;
}

AddResult add_default(Fixture& f, std::string_view hop, RouteProto proto, std::int64_t dist, double metric) {
    AddRequest req;
    req.prefix = p4("0.0.0.0", 0);
    req.next_hop = h4(hop);
    req.port = f.local_lookup(req.next_hop);
    req.metric = metric;
    req.proto = routeproc_id(proto);
    req.admin_distance = dist;
    return f.table().add(req);
}

}  // namespace

TEST_CASE("acceptance 33: the better default wins and no tree statistic is written") {
    Fixture f = connected_router();
    const std::size_t size_before = f.table().num_entries();
    REQUIRE(add_default(f, "10.0.0.9", RouteProto::Ospf, 110, 1).outcome == AddOutcome::DefaultStored);
    REQUIRE(add_default(f, "10.0.1.9", RouteProto::Static, 1, 1).outcome == AddOutcome::DefaultStored);
    REQUIRE(f.table().num_entries() == size_before);
    REQUIRE(f.count(TableStat::RouteAdditions) == 0);
    REQUIRE(f.count(TableStat::Size) == 0);
    REQUIRE(f.count(TableStat::TotalUpdates) == 2);
    const RouteEntry* golr = f.table().gateway_of_last_resort();
    REQUIRE(golr != nullptr);
    REQUIRE(golr->admin_distance == 1);
    REQUIRE(f.table().best_default_route() == golr);
    REQUIRE(f.table().resolved_default_routes().size() == 2);
    REQUIRE(golr->flag(entry_flag::kCandidateDefault));
}

TEST_CASE("acceptance 34: one owner with two default next hops is one candidate with two hops") {
    Fixture f = connected_router();
    f.add_process(RouteProto::Ospf, 0, 1);
    f.add_matrix(RouteProto::Ospf, RouteProto::Static);
    REQUIRE(add_default(f, "10.0.0.9", RouteProto::Static, 1, 1).outcome == AddOutcome::DefaultStored);
    REQUIRE(add_default(f, "10.0.1.9", RouteProto::Static, 1, 1).outcome == AddOutcome::DefaultStored);
    REQUIRE(f.table().resolved_default_routes().size() == 1);
    REQUIRE(f.table().resolved_default_routes().front()->next_hop_list.size() == 2);
    REQUIRE(f.injected().size() == 2);
    REQUIRE(f.injected()[0].type == RedistType::Add);
    REQUIRE(f.injected()[1].type == RedistType::Update);
}

TEST_CASE("acceptance 35: an unresolved default is promoted when its next hop appears") {
    Fixture f = connected_router();
    // 192.0.2.9 is not reachable yet, so the candidate goes to the unresolved list.
    AddRequest req;
    req.prefix = p4("0.0.0.0", 0);
    req.next_hop = h4("192.0.2.9");
    req.proto = routeproc_id(RouteProto::Static);
    req.admin_distance = 1;
    req.metric = 1;
    REQUIRE(f.table().add(req).outcome == AddOutcome::DefaultStored);
    REQUIRE(f.table().unresolved_default_routes().size() == 1);
    REQUIRE(f.table().resolved_default_routes().empty());
    REQUIRE(f.table().gateway_of_last_resort() == nullptr);
    f.clear_records();
    // A route that resolves 192.0.2.9 promotes it.
    REQUIRE(f.install(p4("192.0.2.0", 24), h4("10.0.0.2"), RouteProto::Ospf, 110).outcome == AddOutcome::Created);
    REQUIRE(f.table().unresolved_default_routes().empty());
    REQUIRE(f.table().resolved_default_routes().size() == 1);
    REQUIRE(f.table().gateway_of_last_resort() != nullptr);
    REQUIRE(f.table().find(p4("192.0.2.0", 24))->flag(entry_flag::kDefault));
    // Exactly one addition statistic, for the resolving route itself.
    REQUIRE(f.count(TableStat::RouteAdditions) == 1);
    // Deleting the resolving route sends the candidate back to the unresolved list.
    REQUIRE(f.table().route_delete(p4("192.0.2.0", 24), routeproc_id(RouteProto::Ospf)));
    REQUIRE(f.table().unresolved_default_routes().size() == 1);
    REQUIRE(f.table().gateway_of_last_resort() == nullptr);
}

TEST_CASE("acceptance 36: a tree miss returns the gateway of last resort") {
    Fixture f = connected_router();
    SECTION("with no default candidate the lookup fails") {
        const auto miss = f.table().lookup(h4("203.0.113.9"), Fixture::fixed(0.5));
        REQUIRE_FALSE(miss.found);
    }
    SECTION("with one it is used and flagged") {
        REQUIRE(add_default(f, "10.0.0.9", RouteProto::Static, 1, 1).outcome == AddOutcome::DefaultStored);
        const auto hit = f.table().lookup(h4("203.0.113.9"), Fixture::fixed(0.5));
        REQUIRE(hit.found);
        REQUIRE(hit.via_default);
        REQUIRE(hit.next_hop == h4("10.0.0.9"));
        REQUIRE(hit.port.iface == 0);
    }
}

TEST_CASE("acceptance 37: the four-rule default-candidate comparison") {
    auto with_networks = [](std::int64_t dist_a, double metric_a) {
        auto f = std::make_unique<Fixture>(connected_router());
        // 10.0.0.0 is a classful class-A network; its major-network route is the resolver.
        REQUIRE(f->install(p4("10.0.0.0", 8), h4("10.0.0.2"), RouteProto::Ospf, dist_a, metric_a).outcome ==
                AddOutcome::Created);
        REQUIRE(f->table().default_network_add(a4("10.0.0.0")));
        return f;
    };
    SECTION("rule 3: equal distance and equal metric prefers the default network") {
        auto f = with_networks(110, 5);
        REQUIRE(add_default(*f, "10.0.0.9", RouteProto::Isis, 110, 5).outcome == AddOutcome::DefaultStored);
        const RouteEntry* golr = f->table().gateway_of_last_resort();
        REQUIRE(golr != nullptr);
        REQUIRE(golr->is_default_network());
        // The best *true* 0/0 route is still the 0/0 candidate.
        REQUIRE(f->table().best_default_route() != nullptr);
        REQUIRE_FALSE(f->table().best_default_route()->is_default_network());
    }
    SECTION("rule 2: the lower least cost wins") {
        auto f = with_networks(110, 5);
        REQUIRE(add_default(*f, "10.0.0.9", RouteProto::Isis, 110, 3).outcome == AddOutcome::DefaultStored);
        const RouteEntry* golr = f->table().gateway_of_last_resort();
        REQUIRE(golr != nullptr);
        REQUIRE_FALSE(golr->is_default_network());
    }
    SECTION("rule 4: two default networks prefer the numerically lower prefix") {
        auto f = std::make_unique<Fixture>(connected_router());
        REQUIRE(f->install(p4("10.0.0.0", 8), h4("10.0.0.2"), RouteProto::Ospf, 110, 5).outcome ==
                AddOutcome::Created);
        REQUIRE(f->install(p4("192.168.0.0", 24), h4("10.0.1.2"), RouteProto::Ospf, 110, 5).outcome ==
                AddOutcome::Created);
        REQUIRE(f->table().default_network_add(a4("192.168.0.0")));
        REQUIRE(f->table().default_network_add(a4("10.0.0.0")));
        REQUIRE(f->table().resolved_default_routes().size() == 2);
        const RouteEntry* golr = f->table().gateway_of_last_resort();
        REQUIRE(golr != nullptr);
        REQUIRE(golr->dest_prefix.a4 == a4("10.0.0.0"));
    }
    SECTION("rule 1: the lower administrative distance always wins") {
        auto f = with_networks(200, 1);
        REQUIRE(add_default(*f, "10.0.0.9", RouteProto::Static, 1, 100).outcome == AddOutcome::DefaultStored);
        REQUIRE_FALSE(f->table().gateway_of_last_resort()->is_default_network());
    }
}

TEST_CASE("acceptance 38: two equal 0/0 candidates keep the first in list order") {
    Fixture f = connected_router();
    REQUIRE(add_default(f, "10.0.0.9", RouteProto::Ospf, 110, 1).outcome == AddOutcome::DefaultStored);
    const RouteEntry* first = f.table().gateway_of_last_resort();
    REQUIRE(add_default(f, "10.0.1.9", RouteProto::Isis, 110, 1).outcome == AddOutcome::DefaultStored);
    REQUIRE(f.table().resolved_default_routes().size() == 2);
    REQUIRE(f.table().gateway_of_last_resort() == first);
    REQUIRE(proto_of(f.table().gateway_of_last_resort()->route_src_proto) == RouteProto::Ospf);
}

TEST_CASE("spec 10.4: the candidate shares the resolver's hop list and tracks its distance") {
    Fixture f = connected_router();
    REQUIRE(f.install(p4("10.0.0.0", 8), h4("10.0.0.2"), RouteProto::Ospf, 110, 5).outcome == AddOutcome::Created);
    REQUIRE(f.table().default_network_add(a4("10.0.0.0")));
    const RouteEntry* resolver = f.table().find(p4("10.0.0.0", 8));
    REQUIRE(resolver != nullptr);
    // It is the RESOLVER that carries the two flags, not the candidate.
    REQUIRE(resolver->flag(entry_flag::kDefaultNetwork));
    REQUIRE(resolver->flag(entry_flag::kCandidateDefault));
    const RouteEntry* cand = f.table().gateway_of_last_resort();
    REQUIRE(cand != nullptr);
    REQUIRE(cand->is_default_network());
    REQUIRE(cand->dest_prefix.len == 0);
    REQUIRE(cand->dest_prefix.a4 == a4("10.0.0.0"));
    REQUIRE(cand->admin_distance == 110);
    // The shared list: the candidate sees the resolver's hops without a copy.
    REQUIRE(cand->hops().size() == 1);
    REQUIRE(cand->hops().front().next_hop == h4("10.0.0.2"));
    REQUIRE(f.install(p4("10.0.0.0", 8), h4("10.0.1.2"), RouteProto::Ospf, 110, 5).outcome == AddOutcome::HopAdded);
    REQUIRE(cand->hops().size() == 2);
    // A better owner for the resolver moves the candidate's distance with it.
    REQUIRE(f.install(p4("10.0.0.0", 8), h4("10.0.0.3"), RouteProto::Eigrp, 90, 2).outcome == AddOutcome::Replaced);
    REQUIRE(cand->admin_distance == 90);
}

TEST_CASE("spec 10.4: an unreachable default network is only listed, with no side effect") {
    Fixture f = connected_router();
    REQUIRE(f.table().default_network_add(a4("172.20.0.0")));
    REQUIRE(f.table().unresolved_default_routes().size() == 1);
    REQUIRE(f.statics().row_count() == 0);
    REQUIRE(f.table().gateway_of_last_resort() == nullptr);
}

TEST_CASE("spec 10.4: a non-classful default network installs a static route to its major network") {
    Fixture f = connected_router();
    f.add_local(2, "10.1.2.0", 24);
    AddRequest conn;
    conn.prefix = p4("10.1.2.0", 24);
    conn.next_hop = h4("10.1.2.1");
    conn.port = PortInfo{2, 0};
    conn.proto = routeproc_id(RouteProto::DirectlyConnected);
    conn.admin_distance = 0;
    REQUIRE(f.table().add(conn).ok);
    REQUIRE(f.statics().row_count() == 0);
    // 10.1.2.0 is not the network address of its class, so it is never resolved immediately and
    // the table installs a static route to 10.0.0.0/8 via it, at administrative distance 1.
    REQUIRE(f.table().default_network_add(a4("10.1.2.0")));
    REQUIRE(f.table().unresolved_default_routes().size() == 1);
    REQUIRE(f.statics().row_count() == 1);
    const RouteEntry* major = f.table().find(p4("10.0.0.0", 8));
    REQUIRE(major != nullptr);
    REQUIRE(proto_of(major->route_src_proto) == RouteProto::Static);
    REQUIRE(major->admin_distance == 1);
}

TEST_CASE("spec 10.2: a Null0 default candidate is resolved at once") {
    Fixture f = connected_router();
    AddRequest req;
    req.prefix = p4("0.0.0.0", 0);
    req.port = PortInfo{kIfaceNull0, 0};
    req.proto = routeproc_id(RouteProto::Static);
    req.admin_distance = 1;
    REQUIRE(f.table().add(req).outcome == AddOutcome::DefaultStored);
    REQUIRE(f.table().resolved_default_routes().size() == 1);
    REQUIRE(f.table().gateway_of_last_resort() != nullptr);
}

TEST_CASE("spec 10: deleting a default candidate and one of its next hops") {
    Fixture f = connected_router();
    REQUIRE(add_default(f, "10.0.0.9", RouteProto::Static, 1, 1).outcome == AddOutcome::DefaultStored);
    REQUIRE(add_default(f, "10.0.1.9", RouteProto::Static, 1, 1).outcome == AddOutcome::DefaultStored);
    f.clear_records();
    SECTION("one next hop") {
        REQUIRE(f.table().entry_delete(p4("0.0.0.0", 0), h4("10.0.0.9"), routeproc_id(RouteProto::Static)));
        REQUIRE(f.table().resolved_default_routes().size() == 1);
        REQUIRE(f.table().resolved_default_routes().front()->next_hop_list.size() == 1);
        REQUIRE(f.count(TableStat::TotalUpdates) == 1);
    }
    SECTION("the whole candidate") {
        REQUIRE(f.table().route_delete(p4("0.0.0.0", 0), routeproc_id(RouteProto::Static)));
        REQUIRE(f.table().resolved_default_routes().empty());
        REQUIRE(f.table().gateway_of_last_resort() == nullptr);
        REQUIRE(f.count(TableStat::TotalUpdates) == 1);
        REQUIRE(f.count(TableStat::RouteDeletions) == 0);
    }
    SECTION("an in-place update of a default candidate does substitute Local in its reason") {
        REQUIRE(f.table().entry_update(p4("0.0.0.0", 0), h4("10.0.0.9"), routeproc_id(RouteProto::Static),
                                       h4("10.0.1.8"), PortInfo{1, 0}, 4, nullptr));
        REQUIRE(f.count(TableStat::NextHopUpdates) == 1);
    }
}

TEST_CASE("spec 9.1: a 0/0 route cannot resolve another route's next hop") {
    Fixture f = connected_router();
    REQUIRE(add_default(f, "10.0.0.9", RouteProto::Static, 1, 1).outcome == AddOutcome::DefaultStored);
    // A static route whose next hop is only reachable through the default stays unresolved.
    REQUIRE(f.table().static_route_add(p4("198.51.100.0", 24), h4("203.0.113.1"), PortInfo{}, 1));
    REQUIRE(f.statics().unresolved(Family::Ipv4).size() == 1);
    REQUIRE(f.table().find(p4("198.51.100.0", 24)) == nullptr);
}
