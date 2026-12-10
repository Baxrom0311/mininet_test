// Convergence on the standard topologies of sim/docs/spec-rip.md section 20, with hand-computed
// tables and hand-computed times: acceptance tests 22, 23, 24, 29-31, 60 and 63.
#include <catch2/catch_test_macros.hpp>

#include "ripnet.hpp"

using namespace netlab;
using namespace netlab::rip;
using namespace netlab::rip::testing;

TEST_CASE("the stack comes up: RIP binds UDP port 520 and both routers send their first update") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t);
    REQUIRE(t.run(sec(8)).has_value());
    for (const std::string& name : {std::string("R1"), std::string("R2")}) {
        RipState* s = t.state(name);
        REQUIRE(s != nullptr);
        CHECK(s->gateway_status);
        CHECK(s->udp_module != kInvalidObjId);
        CHECK(s->input_strm == 0);
        CHECK(s->output_strm == 0);
        // Two interfaces plus the loopback.
        CHECK(s->ifaces.size() == 3);
        CHECK(s->ifaces[0].operational_mode == OperationalMode::Active);
        CHECK(s->ifaces[1].operational_mode == OperationalMode::Active);
        // The connected routes: one per interface running RIP.
        CHECK(s->global().rip_rte_table.size() >= 2);
        // One regular update per Active interface at the pinned start time.
        CHECK(s->regular_updates_fired == 1);
        CHECK(s->messages_sent == 2);
        CHECK(s->sent.front().time == sec(7.0));
    }
    CHECK(t.state("R1")->messages_received == 1);
    CHECK(t.state("R2")->messages_received == 1);
}

TEST_CASE("acceptance 22: S1 converges to metric 1 both ways") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t);
    REQUIRE(t.run(sec(10)).has_value());

    const RteEntry* e = t.route("R1", "10.0.3.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 1);
    CHECK(e->next_addr == a4("10.0.2.2"));
    CHECK(e->intf_rcvd == 1);
    const RteEntry* f = t.route("R2", "10.0.1.0/24");
    REQUIRE(f != nullptr);
    CHECK(f->metric == 1);
    CHECK(f->next_addr == a4("10.0.2.1"));
    CHECK(f->intf_rcvd == 0);

    // Both appear in the FIB with administrative distance 120.
    const ip::ModuleData* md = t.ip_data("R1");
    REQUIRE(md != nullptr);
    const ip::RouteEntry* r = md->fib.find(*netaddr::Ipv4Prefix::parse("10.0.3.0/24"));
    REQUIRE(r != nullptr);
    CHECK(r->proto == ip::RouteProto::Rip);
    CHECK(r->admin_distance == 120);
    REQUIRE(r->hops.size() == 1);
    CHECK(r->hops.front().addr == a4("10.0.2.2"));
    CHECK(r->hops.front().metric == 1.0);
}

TEST_CASE("acceptance 23: S2 converges to metric 2 across two hops") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s2(t);
    // R1 needs R2's second update to learn 10.0.5.0/24, which R2 itself only learns at 7.0: the
    // triggered update that follows carries it within 1 to 5 seconds.
    REQUIRE(t.run(sec(20)).has_value());
    const RteEntry* e = t.route("R1", "10.0.5.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 2);
    CHECK(e->next_addr == a4("10.0.2.2"));
    const RteEntry* f = t.route("R3", "10.0.1.0/24");
    REQUIRE(f != nullptr);
    CHECK(f->metric == 2);
    CHECK(f->next_addr == a4("10.0.4.1"));
}

TEST_CASE("acceptance 24: the interface Cost is applied by the receiver") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig r1 = rip_cfg(2);
    r1.interfaces[1].cost = 3;
    build_s1(t, r1, rip_cfg(2));
    REQUIRE(t.run(sec(10)).has_value());
    const RteEntry* e = t.route("R1", "10.0.3.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 3);
    const RteEntry* f = t.route("R2", "10.0.1.0/24");
    REQUIRE(f != nullptr);
    CHECK(f->metric == 1);
}
