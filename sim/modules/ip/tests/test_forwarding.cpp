// End-to-end forwarding tests on real process-model networks: encapsulation, static routing
// across several hops with the delay checked in picoseconds, TTL expiry, host rules, broadcast,
// shutdown interfaces and the statistics semantics.
// Spec acceptance tests 1, 4, 5, 6, 7, 9, 10, 11, 12, 17, 33, 34.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>

#include "ipnet.hpp"
#include "netlab/ip/stats.hpp"

using namespace netlab::ip;
using namespace netlab::ip::testing;
using Catch::Approx;

namespace {

// H1 --- R1 --- R2 --- H2, /24 subnets, static routes in both directions.
//   H1 10.0.1.2   R1 10.0.1.1 / 10.0.2.1   R2 10.0.2.2 / 10.0.3.1   H2 10.0.3.2
struct Chain {
    Topology topo;
    SimTime delay1, delay2, delay3;

    explicit Chain(double forwarding_rate = -1, netlab::process::NetworkConfig cfg = {},
                   std::uint32_t mtu = 1500)
        : topo(cfg),
          delay1(SimTime::from_ms(1)),
          delay2(SimTime::from_ms(2)),
          delay3(SimTime::from_ms(4)) {
        NodeIpConfig h1 = host({iface("10.0.1.2", "255.255.255.0", mtu)}, "10.0.1.1");
        NodeIpConfig h2 = host({iface("10.0.3.2", "255.255.255.0", mtu)}, "10.0.3.1");
        NodeIpConfig r1 = router({iface("10.0.1.1", "255.255.255.0", mtu),
                                  iface("10.0.2.1", "255.255.255.0", mtu)},
                                 forwarding_rate);
        r1.static_routes = {StaticRouteConfig{"10.0.3.0", "255.255.255.0", "10.0.2.2", 1}};
        NodeIpConfig r2 = router({iface("10.0.2.2", "255.255.255.0", mtu),
                                  iface("10.0.3.1", "255.255.255.0", mtu)},
                                 forwarding_rate);
        r2.static_routes = {StaticRouteConfig{"10.0.1.0", "255.255.255.0", "10.0.2.1", 1}};
        topo.add("H1", h1);
        topo.add("R1", r1);
        topo.add("R2", r2);
        topo.add("H2", h2);
        topo.connect("H1", 0, "R1", 0, delay1);
        topo.connect("R1", 1, "R2", 0, delay2);
        topo.connect("R2", 1, "H2", 0, delay3);
    }
};

}  // namespace

TEST_CASE("encapsulation builds the datagram the specification describes") {
    // Acceptance test 1: a 1000-byte PDU becomes 160 + 8000 bits with ttl 32 and protocol 17.
    Chain c;
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.3.2";
    s.payload_bits = 8000;
    s.tos = 96;
    c.topo.node("H1").hooks->sends = {s, s};
    c.topo.node("H1").hooks->sends[1].at = 2.0;
    REQUIRE(c.topo.run(sec(5)).has_value());

    const AppHooks& rx = *c.topo.node("H2").hooks;
    REQUIRE(rx.rx.size() == 2);
    CHECK(rx.rx[0].bits == 8000);  // the payload arrives, the header was stripped
    CHECK(rx.rx[0].src == netaddr::Ipv4Address::parse("10.0.1.2").value());
    CHECK(rx.rx[0].dest == netaddr::Ipv4Address::parse("10.0.3.2").value());
    CHECK(rx.rx[0].tos == 96);

    // `ident` counts the locally originated datagrams of the source node, starting at 1 for the
    // first (OPNET's counter starts at 0 and is pre-incremented, so the first datagram carries 1).
    const ModuleData* md = c.topo.data("H1");
    REQUIRE(md != nullptr);
    CHECK(md->dgram_id == 2);
}

TEST_CASE("a packet crosses the chain with the right TTL, hop count and delay") {
    // Acceptance test 5: TTL 30 at H2, hop count 3; and the end-to-end delay is the sum of the
    // link delays plus the per-node forwarding service, exact to the picosecond.
    const double rate = 50000;  // packets/second => 20 us per node
    Chain c(rate);
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.3.2";
    s.payload_bits = 8000;
    c.topo.node("H1").hooks->sends = {s};
    REQUIRE(c.topo.run(sec(3)).has_value());

    const AppHooks& rx = *c.topo.node("H2").hooks;
    REQUIRE(rx.rx.size() == 1);
    // H1 serves it (Efficiency Mode is off on the hosts too? hosts use -1), R1 and R2 each add
    // 1/50000 s = 20 us. H1 and H2 are hosts configured with Efficiency Mode, so they add none.
    const SimTime expected = sec(1.0) + c.delay1 + SimTime::from_us(20) + c.delay2 + SimTime::from_us(20) +
                             c.delay3;
    CHECK(rx.rx[0].time == expected);

    const auto hops = c.topo.stat("H2", stat_name::hops_dest);
    REQUIRE(hops.size() == 1);
    CHECK(hops[0].value == 3.0);  // 33 - 30
    const auto global = c.topo.net().global_stat(stat_name::hops_global);
    REQUIRE(global.size() == 1);
    CHECK(global[0].value == 3.0);

    SECTION("the processing delay of each router is its own service time") {
        const auto pd = c.topo.stat("R1", stat_name::processing_delay);
        REQUIRE(pd.size() == 1);
        CHECK(pd[0].value == Approx(20e-6));
    }
    SECTION("traffic sent and received are counted once per node") {
        CHECK(c.topo.stat_count("H1", stat_name::traffic_sent) == 1);
        CHECK(c.topo.stat_count("R1", stat_name::traffic_received) == 1);
        CHECK(c.topo.stat_count("R1", stat_name::traffic_sent) == 1);
        CHECK(c.topo.stat_count("H2", stat_name::traffic_received) == 1);
        // A locally originated packet is never counted as received (spec 8 step 19).
        CHECK(c.topo.stat_count("H1", stat_name::traffic_received) == 0);
    }
    SECTION("the end-to-end delay statistic is the packet's age at delivery") {
        const auto ete = c.topo.stat("H2", stat_name::ete_delay, 1);
        REQUIRE(ete.size() == 1);
        CHECK(ete[0].value == Approx((expected - sec(1.0)).seconds()));
    }
}

TEST_CASE("two back-to-back arrivals queue in the forwarding CPU") {
    // Acceptance test 17: FIFO service, processing delays 20 us and 40 us.
    Chain c(50000);
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.3.2";
    s.count = 2;
    s.interval = 0;  // both at the same instant
    c.topo.node("H1").hooks->sends = {s};
    REQUIRE(c.topo.run(sec(3)).has_value());
    const auto pd = c.topo.stat("R1", stat_name::processing_delay);
    REQUIRE(pd.size() == 2);
    CHECK(pd[0].value == Approx(20e-6));
    CHECK(pd[1].value == Approx(40e-6));
}

TEST_CASE("a TTL that reaches zero is dropped with no ICMP in the default mode") {
    // Acceptance test 6.
    Chain c;
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.3.2";
    s.ttl = 1;  // R1 decrements it to 0
    c.topo.node("H1").hooks->sends = {s};
    REQUIRE(c.topo.run(sec(3)).has_value());
    CHECK(c.topo.node("H2").hooks->rx.empty());
    const ModuleData* r1 = c.topo.data("R1");
    REQUIRE(r1 != nullptr);
    CHECK(r1->drops_by_reason.at(DropReason::RoutingLoop) == 1);
    CHECK(r1->icmp_errors_sent == 0);
    CHECK(c.topo.stat_count("R1", stat_name::traffic_dropped) == 1);
    const auto global = c.topo.net().global_stat(stat_name::traffic_dropped);
    CHECK(std::count_if(global.begin(), global.end(), [](const netlab::process::Sample& x) {
              return x.value != 0.0;
          }) == 1);

    SECTION("a packet addressed to the router itself with TTL 1 is still accepted") {
        Chain d;
        SendSpec t;
        t.at = 1.0;
        t.dest = "10.0.1.1";  // R1's own address
        t.ttl = 1;
        d.topo.node("H1").hooks->sends = {t};
        REQUIRE(d.topo.run(sec(3)).has_value());
        CHECK(d.topo.node("R1").hooks->rx.size() == 1);
    }
}

TEST_CASE("the RFC mode generates the ICMP errors OPNET never sends") {
    // Spec 20.1: TTL expiry and "no route" are silent in OPNET; our opt-in mode answers them.
    Chain c;
    c.topo.net().set_attr(c.topo.node("R1").ip, "rfc icmp errors", netlab::process::AttrValue{std::int64_t{1}});
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.3.2";
    s.ttl = 1;
    c.topo.node("H1").hooks->sends = {s};
    REQUIRE(c.topo.run(sec(3)).has_value());
    const ModuleData* r1 = c.topo.data("R1");
    REQUIRE(r1 != nullptr);
    CHECK(r1->icmp_errors_sent == 1);
    CHECK(r1->drops_by_reason.at(DropReason::RoutingLoop) == 1);
}

TEST_CASE("longest prefix match picks the right interface and no route drops the packet") {
    // Acceptance test 7 through the live forwarding path.
    Topology topo;
    NodeIpConfig r = router({iface("192.168.0.1", "255.255.255.0"), iface("192.168.1.1", "255.255.255.0"),
                             iface("192.168.2.1", "255.255.255.0")});
    r.static_routes = {StaticRouteConfig{"10.0.0.0", "255.0.0.0", "192.168.1.2", 1},
                       StaticRouteConfig{"10.1.0.0", "255.255.0.0", "192.168.2.2", 1}};
    NodeIpConfig h = host({iface("192.168.0.2", "255.255.255.0")}, "192.168.0.1");
    NodeIpConfig a = host({iface("192.168.1.2", "255.255.255.0")}, "192.168.1.1");
    NodeIpConfig b = host({iface("192.168.2.2", "255.255.255.0")}, "192.168.2.1");
    topo.add("H", h);
    topo.add("R", r);
    topo.add("A", a);
    topo.add("B", b);
    topo.connect("H", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("A", 0, "R", 1, SimTime::from_ms(1));
    topo.connect("B", 0, "R", 2, SimTime::from_ms(1));

    // 10.1.2.3 -> B (the /16), 10.2.0.1 -> A (the /8), 11.0.0.1 -> dropped.
    SendSpec s1;
    s1.at = 1.0;
    s1.dest = "10.1.2.3";
    SendSpec s2 = s1;
    s2.at = 2.0;
    s2.dest = "10.2.0.1";
    SendSpec s3 = s1;
    s3.at = 3.0;
    s3.dest = "11.0.0.1";
    topo.node("H").hooks->sends = {s1, s2, s3};
    REQUIRE(topo.run(sec(5)).has_value());

    const ModuleData* rd = topo.data("R");
    REQUIRE(rd != nullptr);
    CHECK(rd->forwarded_packets == 2);
    CHECK(rd->drops_by_reason.count(DropReason::NoRouteToDestination) == 1);
    CHECK(rd->drops_by_reason.at(DropReason::NoRouteToDestination) == 1);
}

TEST_CASE("a packet to the router's own address is delivered up through the local route") {
    // Acceptance test 8: a covering prefix installed by another protocol does not shadow the /32.
    Topology topo;
    NodeIpConfig r = router({iface("192.168.0.1", "255.255.255.0"), iface("10.0.0.1", "255.255.255.0")});
    // A static route for the whole 192.168.0.0/16 pointing elsewhere.
    r.static_routes = {StaticRouteConfig{"192.168.0.0", "255.255.0.0", "10.0.0.2", 1}};
    NodeIpConfig h = host({iface("192.168.0.2", "255.255.255.0")}, "192.168.0.1");
    NodeIpConfig x = host({iface("10.0.0.2", "255.255.255.0")}, "10.0.0.1");
    topo.add("H", h);
    topo.add("R", r);
    topo.add("X", x);
    topo.connect("H", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("X", 0, "R", 1, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "192.168.0.1";
    topo.node("H").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());
    CHECK(topo.node("R").hooks->rx.size() == 1);
    CHECK(topo.node("X").hooks->rx.empty());
}

TEST_CASE("host rules: on-link, default route, no route and a transit packet at a host") {
    // Acceptance test 9.
    Topology topo;
    NodeIpConfig h = host({iface("192.168.1.2", "255.255.255.0")}, "192.168.1.1");
    NodeIpConfig peer = host({iface("192.168.1.9", "255.255.255.0")}, "192.168.1.1");
    NodeIpConfig r = router({iface("192.168.1.1", "255.255.255.0"), iface("10.0.0.1", "255.255.255.0")});
    NodeIpConfig far = host({iface("10.0.0.2", "255.255.255.0")}, "10.0.0.1");
    topo.add("H", h);
    topo.add("P", peer);
    topo.add("R", r);
    topo.add("F", far);
    // H and P share the 192.168.1.0/24 "LAN" through R, which is enough for this test: H's
    // on-link packet to P is sent with next hop = destination out of H's only interface.
    topo.connect("H", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("F", 0, "R", 1, SimTime::from_ms(1));

    SendSpec on_link;
    on_link.at = 1.0;
    on_link.dest = "192.168.1.9";
    SendSpec off_link;
    off_link.at = 2.0;
    off_link.dest = "10.0.0.2";
    topo.node("H").hooks->sends = {on_link, off_link};
    REQUIRE(topo.run(sec(4)).has_value());

    // The off-link packet reached F through the default route.
    CHECK(topo.node("F").hooks->rx.size() == 1);
    // The on-link packet went to R, which is not 192.168.1.9: a router forwards it, but there is
    // no route to that host, so it is dropped there with "No route to destination".
    const ModuleData* rd = topo.data("R");
    REQUIRE(rd != nullptr);
    // 192.168.1.9 is inside R's directly connected 192.168.1.0/24, so R tries to deliver it
    // on-link; the next hop is the destination and it leaves on IF0 again.
    CHECK(rd->forwarded_packets >= 1);

    SECTION("a host with no default route drops off-link traffic") {
        Topology t2;
        NodeIpConfig lone = host({iface("192.168.1.2", "255.255.255.0")});  // Auto Assigned
        NodeIpConfig rr = router({iface("192.168.1.1", "255.255.255.0")});
        t2.add("H", lone);
        t2.add("R", rr);
        t2.connect("H", 0, "R", 0, SimTime::from_ms(1));
        SendSpec s;
        s.at = 1.0;
        s.dest = "8.8.8.8";
        t2.node("H").hooks->sends = {s};
        REQUIRE(t2.run(sec(3)).has_value());
        const ModuleData* hd = t2.data("H");
        REQUIRE(hd != nullptr);
        CHECK(hd->drops_by_reason.at(DropReason::NoRouteToDestinationHost) == 1);
    }

    SECTION("a packet that is not for a host and not its subnet broadcast is dropped there") {
        Topology t3;
        NodeIpConfig lone = host({iface("192.168.1.2", "255.255.255.0")}, "192.168.1.1");
        NodeIpConfig rr = router({iface("192.168.1.1", "255.255.255.0"), iface("10.0.0.1", "255.255.255.0")});
        // R has a (wrong) static route that sends 192.168.1.9 to the host H.
        rr.static_routes = {StaticRouteConfig{"192.168.1.9", "255.255.255.255", "192.168.1.2", 1}};
        NodeIpConfig src = host({iface("10.0.0.2", "255.255.255.0")}, "10.0.0.1");
        t3.add("H", lone);
        t3.add("R", rr);
        t3.add("S", src);
        t3.connect("H", 0, "R", 0, SimTime::from_ms(1));
        t3.connect("S", 0, "R", 1, SimTime::from_ms(1));
        SendSpec s;
        s.at = 1.0;
        s.dest = "192.168.1.9";
        t3.node("S").hooks->sends = {s};
        REQUIRE(t3.run(sec(3)).has_value());
        const ModuleData* hd = t3.data("H");
        REQUIRE(hd != nullptr);
        CHECK(hd->drops_by_reason.at(DropReason::DroppedOnNonRoutingNode) == 1);
    }
}

TEST_CASE("the source address of a locally originated packet is the output interface's") {
    // Acceptance test 11.
    Chain c;
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.3.2";  // src left unspecified
    c.topo.node("H1").hooks->sends = {s};
    REQUIRE(c.topo.run(sec(3)).has_value());
    const AppHooks& rx = *c.topo.node("H2").hooks;
    REQUIRE(rx.rx.size() == 1);
    CHECK(rx.rx[0].src == netaddr::Ipv4Address::parse("10.0.1.2").value());

    SECTION("a packet a host sends to itself comes up with source = destination") {
        Chain d;
        SendSpec t;
        t.at = 1.0;
        t.dest = "10.0.1.2";  // H1's own address
        d.topo.node("H1").hooks->sends = {t};
        REQUIRE(d.topo.run(sec(3)).has_value());
        const AppHooks& own = *d.topo.node("H1").hooks;
        REQUIRE(own.rx.size() == 1);
        CHECK(own.rx[0].src == own.rx[0].dest);
    }
}

TEST_CASE("255.255.255.255 goes out of every active interface with TTL 1") {
    // Acceptance test 10.
    Topology topo;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("R", r);
    topo.add("A", a);
    topo.add("B", b);
    topo.connect("R", 0, "A", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "255.255.255.255";
    topo.node("R").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());
    // One copy per active, connected, non-loopback interface.
    CHECK(topo.stat_count("R", stat_name::traffic_sent) == 2);
    CHECK(topo.stat_count("R", stat_name::bcast_sent) == 2);
    CHECK(topo.node("A").hooks->rx.size() == 1);
    CHECK(topo.node("B").hooks->rx.size() == 1);
    // Each copy carries the source address of the interface it left on.
    CHECK(topo.node("A").hooks->rx[0].src == netaddr::Ipv4Address::parse("10.0.1.1").value());
    CHECK(topo.node("B").hooks->rx[0].src == netaddr::Ipv4Address::parse("10.0.2.1").value());
    // The receivers deliver it up and do not forward it.
    const ModuleData* ad = topo.data("A");
    REQUIRE(ad != nullptr);
    CHECK(ad->delivered_packets == 1);
    CHECK(ad->forwarded_packets == 0);
}

TEST_CASE("shutdown and unconnected interfaces drop what they are given") {
    // Acceptance test 12.
    SECTION("a packet routed to a shutdown interface is rejected and contributes no route") {
        Topology topo;
        NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
        r.interfaces[1].status = "Shutdown";
        NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
        NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
        topo.add("R", r);
        topo.add("A", a);
        topo.add("B", b);
        topo.connect("R", 0, "A", 0, SimTime::from_ms(1));
        topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
        SendSpec s;
        s.at = 1.0;
        s.dest = "10.0.2.2";
        topo.node("A").hooks->sends = {s};
        REQUIRE(topo.run(sec(3)).has_value());
        const ModuleData* rd = topo.data("R");
        REQUIRE(rd != nullptr);
        // The shutdown interface contributed no connected route, so there is no route at all.
        CHECK(rd->drops_by_reason.count(DropReason::NoRouteToDestination) == 1);
        CHECK(rd->fib.find(netaddr::Ipv4Prefix::parse("10.0.2.0/24").value()) == nullptr);
    }
    SECTION("an interface with no stream is Unconnected and its traffic is dropped") {
        Topology topo;
        NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
        NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
        r.static_routes = {StaticRouteConfig{"10.9.0.0", "255.255.0.0", "10.0.2.9", 1}};
        topo.add("R", r);
        topo.add("A", a);
        topo.connect("R", 0, "A", 0, SimTime::from_ms(1));  // IF1 of R stays unconnected
        SendSpec s;
        s.at = 1.0;
        s.dest = "10.9.1.1";
        topo.node("A").hooks->sends = {s};
        REQUIRE(topo.run(sec(3)).has_value());
        const ModuleData* rd = topo.data("R");
        REQUIRE(rd != nullptr);
        CHECK(rd->ifaces.at(1).status == IfaceStatus::Unconnected);
        CHECK(rd->drops_by_reason.count(DropReason::OutputInterfaceUnconnected) == 1);
    }
}

TEST_CASE("the interface table and the FIB are built from the attribute tree") {
    Chain c;
    REQUIRE(c.topo.run(sec(1)).has_value());
    const ModuleData* r1 = c.topo.data("R1");
    REQUIRE(r1 != nullptr);
    // Two physical interfaces plus one loopback, loopback last (spec 3.1).
    REQUIRE(r1->ifaces.size() == 3);
    CHECK(r1->ifaces.at(0).name == "IF0");
    CHECK(r1->ifaces.at(2).is_loopback());
    CHECK(r1->ifaces.first_loopback() == 2);
    CHECK(r1->ifaces.at(0).primary.addr == netaddr::Ipv4Address::parse("10.0.1.1").value());
    CHECK(r1->ifaces.at(0).primary.prefix == netaddr::Ipv4Prefix::parse("10.0.1.0/24").value());
    // Connected, local and the static route are all in the table; local /32 routes are hidden
    // from the count.
    CHECK(r1->fib.find(netaddr::Ipv4Prefix::parse("10.0.1.0/24").value()) != nullptr);
    CHECK(r1->fib.find(netaddr::Ipv4Prefix::parse("10.0.1.1/32").value()) != nullptr);
    CHECK(r1->fib.find(netaddr::Ipv4Prefix::parse("10.0.1.1/32").value())->hidden);
    CHECK(r1->fib.find(netaddr::Ipv4Prefix::parse("10.0.3.0/24").value()) != nullptr);
    CHECK(r1->fib.find(netaddr::Ipv4Prefix::parse("10.0.3.0/24").value())->proto == RouteProto::Static);
    // A host keeps its default route in module data, not in the FIB (spec 13.5).
    const ModuleData* h1 = c.topo.data("H1");
    REQUIRE(h1 != nullptr);
    REQUIRE(h1->host_default_route.has_value());
    CHECK(h1->host_default_route->addr == netaddr::Ipv4Address::parse("10.0.1.1").value());
    CHECK(h1->fib.size() == 0);
}

TEST_CASE("ip_encap drops a routing-protocol datagram arriving at a host") {
    // Acceptance test 4.
    Topology topo;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0")});
    NodeIpConfig h = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    topo.add("R", r, 0, "ospf");
    topo.add("H", h, 0, "ospf");
    topo.connect("R", 0, "H", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.1.2";
    topo.node("R").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());
    // IP delivered it, but ip_encap refused to pass OSPF up on a non-gateway node.
    const ModuleData* hd = topo.data("H");
    REQUIRE(hd != nullptr);
    CHECK(hd->delivered_packets == 1);
    CHECK(topo.node("H").hooks->rx.empty());
}

TEST_CASE("a link failure withdraws only the failing interface's connected next hop") {
    // Regression: two interfaces in the same subnet share one Directly-Connected entry with two
    // next hops, and the failure of one used to delete the whole prefix, so the surviving
    // interface stopped forwarding for good. Spec 13.6: a failure deletes the routes that
    // interface contributed.
    Topology topo;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0"),
                             iface("10.0.2.3", "255.255.255.0")});
    NodeIpConfig h1 = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig h3 = host({iface("10.0.2.4", "255.255.255.0")}, "10.0.2.3");
    topo.add("H1", h1);
    topo.add("R", r);
    topo.add("H3", h3);
    topo.connect("H1", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 2, "H3", 0, SimTime::from_ms(1));
    // IF1 (10.0.2.1) has no peer at all; its link fails at t = 10 s. IF2 is untouched.
    REQUIRE(post_iface_event(topo.net(), topo.node("R").ip, 1, true, sec(10)).has_value());
    SendSpec s;
    s.at = 20.0;  // while IF1 is down
    s.dest = "10.0.2.4";
    topo.node("H1").hooks->sends = {s};
    REQUIRE(topo.run(sec(30)).has_value());

    const ModuleData* rd = topo.data("R");
    REQUIRE(rd != nullptr);
    const auto subnet = netaddr::Ipv4Prefix::parse("10.0.2.0/24").value();
    const RouteEntry* entry = rd->fib.find(subnet);
    REQUIRE(entry != nullptr);                      // the prefix survived the failure
    REQUIRE(entry->hops.size() == 1);               // only IF1's next hop went
    CHECK(entry->hops[0].addr == netaddr::Ipv4Address::parse("10.0.2.3").value());
    CHECK(entry->hops[0].port.iface == 2);
    // IF1's own /32 Local route is gone, IF2's is not.
    CHECK(rd->fib.find(netaddr::Ipv4Prefix::parse("10.0.2.1/32").value()) == nullptr);
    CHECK(rd->fib.find(netaddr::Ipv4Prefix::parse("10.0.2.3/32").value()) != nullptr);
    // And the surviving interface still forwards.
    REQUIRE(topo.node("H3").hooks->rx.size() == 1);
    CHECK(topo.node("H3").hooks->rx[0].time == sec(20) + SimTime::from_ms(2));
}

TEST_CASE("a failed link loses what is transmitted into it") {
    // Regression: a static route whose next hop sits on a failed interface kept its resolved
    // port, so the datagram was transmitted and the far end (whose own link object our streams
    // do not have) delivered it. The real model counts `IP.Traffic Sent` and then loses the
    // packet in the link's transmission pipeline; nothing arrives (deviation 20.25).
    Chain c;
    SendSpec s;
    s.at = 20.0;
    s.dest = "10.0.3.2";
    c.topo.node("H1").hooks->sends = {s};
    REQUIRE(post_iface_event(c.topo.net(), c.topo.node("R1").ip, 1, true, sec(10)).has_value());
    REQUIRE(c.topo.run(sec(30)).has_value());

    const ModuleData* r1 = c.topo.data("R1");
    const ModuleData* r2 = c.topo.data("R2");
    REQUIRE(r1 != nullptr);
    REQUIRE(r2 != nullptr);
    // R1 routed it the way the real model does: the static route is unchanged and `Traffic Sent`
    // counts the datagram...
    CHECK(r1->forwarded_packets == 1);
    CHECK(c.topo.stat_count("R1", stat_name::traffic_sent) == 1);
    // ...but the failed link ate it, with no drop statistic of its own.
    CHECK(r1->link_lost_packets == 1);
    CHECK(r1->drops_by_reason.empty());
    CHECK(r2->delivered_packets == 0);
    CHECK(c.topo.stat_count("R2", stat_name::traffic_received) == 0);
    CHECK(c.topo.node("H2").hooks->rx.empty());
}

namespace {

// Two routers whose static routes for 10.9.9.0/24 point at each other over a 1 ms link: every
// datagram for that prefix bounces until its TTL runs out.
struct TtlLoop {
    Topology topo;
    TtlLoop() {
        NodeIpConfig r1 = router({iface("10.0.2.1", "255.255.255.0")});
        r1.static_routes = {StaticRouteConfig{"10.9.9.0", "255.255.255.0", "10.0.2.2", 1}};
        NodeIpConfig r2 = router({iface("10.0.2.2", "255.255.255.0")});
        r2.static_routes = {StaticRouteConfig{"10.9.9.0", "255.255.255.0", "10.0.2.1", 1}};
        topo.add("R1", r1);
        topo.add("R2", r2);
        topo.connect("R1", 0, "R2", 0, SimTime::from_ms(1));
    }
    // Sends one datagram with `ttl` at t = 1 s and runs to t = 2 s.
    void send(std::int32_t ttl) {
        SendSpec s;
        s.at = 1.0;
        s.dest = "10.9.9.9";
        s.ttl = ttl;
        topo.node("R1").hooks->sends = {s};
        REQUIRE(topo.run(sec(2)).has_value());
    }
    std::uint64_t forwarded() const {
        return topo.data("R1")->forwarded_packets + topo.data("R2")->forwarded_packets;
    }
    std::uint64_t loops() const {
        auto count = [](const ModuleData* m) {
            const auto it = m->drops_by_reason.find(DropReason::RoutingLoop);
            return it == m->drops_by_reason.end() ? std::uint64_t{0} : it->second;
        };
        return count(topo.data("R1")) + count(topo.data("R2"));
    }
};

}  // namespace

TEST_CASE("TTL expiry is tested before the decrement and never reads a stale sentinel") {
    // Regression: the guard was `d.ttl -= 1; if (d.ttl == 0)`, so a TTL of 0 became -1 and was
    // read as "unset" at the next hop (a fresh 32 hops), and anything below -1 circulated until
    // the run ended and would eventually overflow the counter. Spec 9.6.
    SECTION("an unset TTL gets the default 32 and dies after 32 hops") {
        TtlLoop net;
        net.send(kTtlUnset);
        CHECK(net.forwarded() == 32);  // the origination plus 31 transits
        CHECK(net.loops() == 1);
    }
    SECTION("TTL 5 survives exactly four transits") {
        TtlLoop net;
        net.send(5);
        CHECK(net.forwarded() == 5);
        CHECK(net.loops() == 1);
    }
    SECTION("TTL 1 dies at the first transit node") {
        TtlLoop net;
        net.send(1);
        CHECK(net.forwarded() == 1);
        CHECK(net.loops() == 1);
    }
    SECTION("TTL 0 dies at the first transit node instead of being refilled") {
        TtlLoop net;
        net.send(0);
        CHECK(net.forwarded() == 1);
        CHECK(net.loops() == 1);
    }
    SECTION("a negative TTL from the higher layer is refused and replaced by the default") {
        TtlLoop net;
        net.send(-2);
        CHECK(net.forwarded() == 32);
        CHECK(net.loops() == 1);
    }
    SECTION("a TTL above 255 is refused and replaced by the default") {
        TtlLoop net;
        net.send(100000);
        CHECK(net.forwarded() == 32);
        CHECK(net.loops() == 1);
    }
}

TEST_CASE("the higher layer can force a datagram out one named interface") {
    // Spec 8 step 13: an installed `ip_rte_req_v4` ICI bypasses the lookup. Without it the
    // wave-4 protocols cannot send a hello out one interface; the ICI used to be built, carried
    // and then discarded.
    Topology topo;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    NodeIpConfig peer = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("R", r);
    topo.add("P", peer);
    topo.connect("R", 1, "P", 0, SimTime::from_ms(1));

    SendSpec forced;
    forced.at = 1.0;
    forced.dest = "10.0.9.9";  // no route anywhere
    forced.out_intf = 1;
    SendSpec unrouted = forced;
    unrouted.at = 2.0;
    unrouted.out_intf = kIfaceInvalid;
    SendSpec bad = forced;
    bad.at = 3.0;
    bad.out_intf = 7;  // no such interface
    topo.node("R").hooks->sends = {forced, unrouted, bad};
    REQUIRE(topo.run(sec(5)).has_value());

    const ModuleData* rd = topo.data("R");
    const ModuleData* pd = topo.data("P");
    REQUIRE(rd != nullptr);
    REQUIRE(pd != nullptr);
    // The forced datagram left over IF1 although nothing in the table matches 10.0.9.9...
    CHECK(rd->forwarded_packets == 1);
    CHECK(topo.stat_count("R", stat_name::traffic_sent) == 1);
    CHECK(pd->drops_by_reason.at(DropReason::DroppedOnNonRoutingNode) == 1);
    // ...the one without the ICI found no route...
    CHECK(rd->drops_by_reason.at(DropReason::NoRouteToDestination) == 1);
    // ...and an index that names no interface is refused rather than used.
    CHECK(rd->drops_by_reason.at(DropReason::InvalidOutputInterface) == 1);
}

TEST_CASE("the harness scripts more than a thousand repetitions without losing or swapping them") {
    // Regression in the test harness itself: the interrupt code packed the specification index
    // and the repetition number with a stride of 1000, so repetition 1000 of specification 0
    // decoded as specification 1. With one specification the packets vanished; with two they
    // were sent as the other specification's and collided with its own codes. Nothing was wrong
    // yet, but the first load or determinism test to ask for real volume would have been
    // quietly weaker than it reads.
    Chain c;
    SendSpec first;
    first.at = 1.0;
    first.dest = "10.0.3.2";
    first.payload_bits = 8000;
    first.count = 1500;
    first.interval = 0.001;
    SendSpec second = first;
    second.at = 4.0;
    second.payload_bits = 800;
    c.topo.node("H1").hooks->sends = {first, second};
    REQUIRE(c.topo.run(sec(10)).has_value());

    const AppHooks& tx = *c.topo.node("H1").hooks;
    const AppHooks& rx = *c.topo.node("H2").hooks;
    CHECK(tx.sent == 3000);
    REQUIRE(rx.rx.size() == 3000);
    // Every repetition was sent as its own specification's packet, so the payload sizes split
    // exactly 1500/1500.
    const auto big = std::count_if(rx.rx.begin(), rx.rx.end(), [](const Rx& r) { return r.bits == 8000; });
    const auto small = std::count_if(rx.rx.begin(), rx.rx.end(), [](const Rx& r) { return r.bits == 800; });
    CHECK(big == 1500);
    CHECK(small == 1500);
}

TEST_CASE("an IS-IS PDU is sent out the interface its ICI names") {
    // The builder's own open issue: ip_encap's IS-IS branch always installs an `ip_rte_req_v4`
    // ICI (so the PDU can be aimed at one interface) and nothing exercised it. With the ICI now
    // read, the PDU leaves by the named interface although the destination matches no route.
    Topology topo;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    NodeIpConfig peer = router({iface("10.0.2.2", "255.255.255.0")});
    topo.add("R", r, 0, "isis");
    topo.add("P", peer, 0, "isis");
    topo.connect("R", 1, "P", 0, SimTime::from_ms(1));

    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.9.9";  // no route anywhere
    s.out_intf = 1;
    s.payload_bits = 8000;
    topo.node("R").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());

    const ModuleData* rd = topo.data("R");
    const ModuleData* pd = topo.data("P");
    REQUIRE(rd != nullptr);
    REQUIRE(pd != nullptr);
    CHECK(rd->forwarded_packets == 1);
    CHECK(rd->drops_by_reason.empty());
    // It reached the peer, which has no route for 10.0.9.9 either and says so.
    CHECK(pd->drops_by_reason.at(DropReason::NoRouteToDestination) == 1);
}

TEST_CASE("link-local multicast reaches the higher layer only on an interface that joined") {
    // The minimum IP needs for a link-state routing protocol (OSPF's 224.0.0.5 / 224.0.0.6): a
    // per-interface set of joined group addresses consulted by the local-delivery test. Nothing
    // else about multicast is modelled, and a group nobody joined is still refused.
    const NodeIpConfig a = router({iface("10.0.1.1", "255.255.255.0")});
    const NodeIpConfig b = router({iface("10.0.1.2", "255.255.255.0")});
    const Ipv4Address all_spf = *netaddr::Ipv4Address::parse("224.0.0.5");
    const Ipv4Address all_dr = *netaddr::Ipv4Address::parse("224.0.0.6");

    SendSpec s;
    s.at = 1.0;
    s.dest = "224.0.0.5";
    s.out_intf = 0;  // leave by the named interface, as a routing protocol does
    s.payload_bits = 352;

    SECTION("nobody joined: the datagram is refused exactly as before") {
        Topology topo;
        topo.add("A", a, 0, "ospf");
        topo.add("B", b, 0, "ospf");
        topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
        topo.node("A").hooks->sends = {s};
        REQUIRE(topo.run(sec(3)).has_value());
        const ModuleData* bd = topo.data("B");
        REQUIRE(bd != nullptr);
        CHECK(topo.node("B").hooks->rx.empty());
        CHECK(bd->drops_by_reason.at(DropReason::RoutingBlackhole) == 1);
    }

    SECTION("after the join the datagram is delivered up") {
        Topology topo;
        topo.add("A", a, 0, "ospf");
        topo.add("B", b, 0, "ospf");
        topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
        topo.node("A").hooks->sends = {s};
        // Let begsim build the interface table, then join before the datagram is sent.
        REQUIRE(topo.run(sec(0.5), false).has_value());
        auto* bd = const_cast<ModuleData*>(topo.data("B"));
        REQUIRE(bd != nullptr);
        RouteApi api(bd);
        CHECK(!api.multicast_joined(0, all_spf));
        api.multicast_join(0, all_spf);
        CHECK(api.multicast_joined(0, all_spf));
        // Membership is per interface and per group.
        CHECK(!api.multicast_joined(0, all_dr));
        CHECK(!api.multicast_joined(1, all_spf));
        REQUIRE(topo.run(sec(3)).has_value());
        REQUIRE(topo.node("B").hooks->rx.size() == 1);
        CHECK(topo.node("B").hooks->rx.front().dest == all_spf);
        CHECK(topo.node("B").hooks->rx.front().incoming_iface == 0);
        CHECK(bd->drops_by_reason.find(DropReason::RoutingBlackhole) == bd->drops_by_reason.end());
        // Leaving the group restores the refusal.
        api.multicast_leave(0, all_spf);
        CHECK(!api.multicast_joined(0, all_spf));
    }

    SECTION("a group the interface did not join is still refused") {
        Topology topo;
        topo.add("A", a, 0, "ospf");
        topo.add("B", b, 0, "ospf");
        topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
        SendSpec dr = s;
        dr.dest = "224.0.0.6";
        topo.node("A").hooks->sends = {dr};
        REQUIRE(topo.run(sec(0.5), false).has_value());
        auto* bd = const_cast<ModuleData*>(topo.data("B"));
        REQUIRE(bd != nullptr);
        RouteApi(bd).multicast_join(0, all_spf);  // joined the OTHER group
        REQUIRE(topo.run(sec(3)).has_value());
        CHECK(topo.node("B").hooks->rx.empty());
        CHECK(bd->drops_by_reason.at(DropReason::RoutingBlackhole) == 1);
    }
}

// ---- the encapsulation ICI's declared defaults (finding K1) -------------------------------------
//
// A higher layer sets the attributes it cares about and leaves the rest to the format. That is what
// the reference's own TCP does -- tcp_conn_v3 sets five of the thirteen -- and it is only safe
// because ip/ip_encap_req_v4.ic.m declares a default for each: `TTL@integer@32`,
// `out_intf_index@integer@-50`, `version@integer@4`, `src_mac_addr@integer@-1`,
// `vrf_index@integer@-1`, `src_addr@integer@-16843010`.
//
// Until 2026-12-18 FieldDef could not express a default, every attribute started at zero, and this
// test would have read TTL 0 and out_intf_index 0 -- the second of which is not kIfaceInvalid, so
// ip_encap installed a route request forcing interface 0 with no route lookup, for every segment
// of every TCP connection in the simulator.

TEST_CASE("a transport that sets only its own attributes still gets the reference's defaults",
          "[encap][ici][k1]") {
    netlab::packet::FormatRegistry reg;
    register_formats(reg);
    auto fmt = reg.find(fmt_name::encap_req_v4);
    REQUIRE(fmt);
    netlab::packet::Ici ici{fmt};

    // Exactly the five attributes sim/modules/tcp/src/conn.cpp:1420-1424 sets, and nothing else.
    REQUIRE(ici.set_int("dest_addr", 0x0A000302));
    REQUIRE(ici.set_int("src_addr", 0x0A000102));
    REQUIRE(ici.set_int("Type of Service", 0));
    REQUIRE(ici.set_int("vrf_index", 0));
    REQUIRE(ici.set_int("ECN", 0));

    // What ip_encap reads back for everything the transport did not touch.
    CHECK(ici.get_int("TTL").value() == 32);
    CHECK(ici.get_int("out_intf_index").value() == kIfaceInvalid);
    CHECK(ici.get_int("version").value() == 4);
    CHECK(ici.get_int("src_mac_addr").value() == -1);
    CHECK(ici.get_int("connection_class").value() == 0);
    CHECK(ici.get_int("multicast_minor_port").value() == 0);

    // The two that caused the defect. A TTL of 0 passes encap.cpp:226's own range test, so it
    // would have gone on the wire; and 0 is not kIfaceInvalid, so encap.cpp:258 installed a route
    // request pinning the datagram to interface 0.
    CHECK(ici.get_int("TTL").value() != 0);
    CHECK(ici.get_int("out_intf_index").value() != 0);
    CHECK(kIfaceInvalid == -50);
}
