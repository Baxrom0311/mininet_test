// Regression tests for the defects the wave-4 reviewers of this module found. Each case is named
// after the finding it reproduces and would fail on the code as it stood before the fix.
#include <catch2/catch_test_macros.hpp>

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

}  // namespace netlab::rtesupport::testing
