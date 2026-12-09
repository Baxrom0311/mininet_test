// Fragmentation and reassembly, including the 120 s reassembly timer, partial loss, interleaved
// arrival, re-fragmentation on a smaller MTU and the DF drop.
// Spec section 10 and acceptance tests 13, 14, 15, 15b, 16.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

#include "ipnet.hpp"
#include "netlab/ip/stats.hpp"

using namespace netlab::ip;
using namespace netlab::ip::testing;
using Catch::Approx;

namespace {

// H1 --- R --- H2 with per-interface MTUs chosen by the caller.
struct FragNet {
    Topology topo;

    FragNet(std::uint32_t mtu_h1, std::uint32_t mtu_r0, std::uint32_t mtu_r1, std::uint32_t mtu_h2,
            LowerLayer lower = LowerLayer::Unspecified) {
        NodeIpConfig h1 = host({iface("10.0.1.2", "255.255.255.0", mtu_h1, lower)}, "10.0.1.1");
        NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0", mtu_r0, lower),
                                 iface("10.0.2.1", "255.255.255.0", mtu_r1, lower)});
        NodeIpConfig h2 = host({iface("10.0.2.2", "255.255.255.0", mtu_h2, lower)}, "10.0.2.1");
        topo.add("H1", h1);
        topo.add("R", r);
        topo.add("H2", h2);
        topo.connect("H1", 0, "R", 0, SimTime::from_ms(1));
        topo.connect("R", 1, "H2", 0, SimTime::from_ms(1));
    }
};

}  // namespace

TEST_CASE("a 3000-byte payload is cut into 1480, 1480 and 40 bytes") {
    // Acceptance test 13. The arithmetic: header 20 bytes, so 1480 payload bytes per fragment
    // and ceil(3000/1480) = 3 fragments with the last one carrying 40 bytes.
    const std::uint64_t per = 1500 - kIpv4HeaderBytes;
    CHECK(per == 1480);
    CHECK((3000 + per - 1) / per == 3);
    CHECK(3000 - 2 * per == 40);

    FragNet net(1500, 1500, 1500, 1500);
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = 3000 * 8;
    net.topo.node("H1").hooks->sends = {s};
    REQUIRE(net.topo.run(sec(3)).has_value());

    CHECK(net.topo.stat_count("H1", stat_name::traffic_sent) == 3);
    CHECK(net.topo.stat_count("R", stat_name::traffic_received) == 3);
    CHECK(net.topo.stat_count("R", stat_name::traffic_sent) == 3);
    // `IP.Processing Delay` is written once per datagram, before fragmentation.
    CHECK(net.topo.stat("H1", stat_name::processing_delay).size() == 1);
    const AppHooks& rx = *net.topo.node("H2").hooks;
    REQUIRE(rx.rx.size() == 1);
    CHECK(rx.rx[0].bits == 3000 * 8);

    SECTION("a PPP link adds and removes 56 bits per fragment") {
        FragNet ppp(1500, 1500, 1500, 1500, LowerLayer::Ppp);
        ppp.topo.node("H1").hooks->sends = {s};
        REQUIRE(ppp.topo.run(sec(3)).has_value());
        CHECK(ppp.topo.stat_count("H1", stat_name::traffic_sent) == 3);
        const AppHooks& got = *ppp.topo.node("H2").hooks;
        REQUIRE(got.rx.size() == 1);
        CHECK(got.rx[0].bits == 3000 * 8);
    }
}

TEST_CASE("DF set turns the fragmentation into a drop and nothing is sent") {
    // Acceptance test 14.
    FragNet net(1500, 1500, 1500, 1500);
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = 3000 * 8;
    s.df = true;
    net.topo.node("H1").hooks->sends = {s};
    REQUIRE(net.topo.run(sec(3)).has_value());
    const ModuleData* h1 = net.topo.data("H1");
    REQUIRE(h1 != nullptr);
    CHECK(h1->drops_by_reason.at(DropReason::DfBitSet) == 1);
    CHECK(net.topo.stat_count("H1", stat_name::traffic_sent) == 0);
    CHECK(net.topo.node("H2").hooks->rx.empty());
    // No ICMP Fragmentation Needed in the default (OPNET-compatible) mode.
    CHECK(h1->icmp_errors_sent == 0);

    SECTION("a datagram that fits is forwarded although DF is set") {
        FragNet ok(1500, 1500, 1500, 1500);
        SendSpec t = s;
        t.payload_bits = 1000 * 8;
        ok.topo.node("H1").hooks->sends = {t};
        REQUIRE(ok.topo.run(sec(3)).has_value());
        CHECK(ok.topo.node("H2").hooks->rx.size() == 1);
    }
}

TEST_CASE("a transit router re-fragments a fragment for a smaller MTU") {
    // Acceptance test 16: a 1500-byte fragment crossing a 576-byte link becomes
    // ceil(1480/556) = 3 fragments.
    const std::uint64_t per = 576 - kIpv4HeaderBytes;
    CHECK(per == 556);
    CHECK((1480 + per - 1) / per == 3);

    FragNet net(1500, 1500, 576, 1500);
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = 3000 * 8;
    net.topo.node("H1").hooks->sends = {s};
    REQUIRE(net.topo.run(sec(3)).has_value());
    // H1 sends 3 fragments (1480, 1480, 40); R re-fragments the two big ones into 3 each and
    // forwards the small one unchanged: 7 fragments leave R.
    CHECK(net.topo.stat_count("H1", stat_name::traffic_sent) == 3);
    CHECK(net.topo.stat_count("R", stat_name::traffic_sent) == 7);
    const AppHooks& rx = *net.topo.node("H2").hooks;
    REQUIRE(rx.rx.size() == 1);
    CHECK(rx.rx[0].bits == 3000 * 8);
    const ModuleData* h2 = net.topo.data("H2");
    REQUIRE(h2 != nullptr);
    CHECK(h2->reassembly.empty());
}

TEST_CASE("two interleaved datagrams reassemble independently") {
    // Acceptance test 15.
    FragNet net(1500, 1500, 1500, 1500);
    SendSpec a;
    a.at = 1.0;
    a.dest = "10.0.2.2";
    a.payload_bits = 3000 * 8;
    SendSpec b = a;
    b.payload_bits = 2500 * 8;  // sent in the same instant, so the fragments interleave
    net.topo.node("H1").hooks->sends = {a, b};
    REQUIRE(net.topo.run(sec(3)).has_value());
    const AppHooks& rx = *net.topo.node("H2").hooks;
    REQUIRE(rx.rx.size() == 2);
    std::vector<std::uint64_t> sizes = {rx.rx[0].bits, rx.rx[1].bits};
    std::sort(sizes.begin(), sizes.end());
    CHECK(sizes == std::vector<std::uint64_t>{2500 * 8, 3000 * 8});
    const ModuleData* h2 = net.topo.data("H2");
    REQUIRE(h2 != nullptr);
    CHECK(h2->reassembly.empty());
}

TEST_CASE("a partial payload is never delivered and is flushed 120 s after the first fragment") {
    // Acceptance test 15b. A FIFO output queue on H1's interface paces the three fragments
    // (1500, 1500, 60 bytes at 1 Mbps => departures at 0, 12 ms, 24 ms), so H2's interface can
    // be taken down between the second and the third.
    Topology topo;
    NodeIpConfig h1 = host({iface("10.0.1.2", "255.255.255.0", 1500)}, "10.0.1.1");
    h1.interfaces[0].qos_scheme = QueueScheme::Fifo;
    h1.interfaces[0].qos_profile = "FIFO Profile";
    h1.interfaces[0].reserved_bandwidth_type = BandwidthType::Absolute;
    h1.interfaces[0].max_reserved_bandwidth = 1e6;
    h1.interfaces[0].buffer_size = 1000000;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0", 1500), iface("10.0.2.1", "255.255.255.0", 1500)});
    NodeIpConfig h2 = host({iface("10.0.2.2", "255.255.255.0", 1500)}, "10.0.2.1");
    topo.add("H1", h1);
    topo.add("R", r);
    topo.add("H2", h2);
    topo.connect("H1", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "H2", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = 3000 * 8;
    topo.node("H1").hooks->sends = {s};
    // Down at t = 1.020 s: the first two fragments are through, the third is not.
    REQUIRE(post_iface_event(topo.net(), topo.node("H2").ip, 0, true, sec(1.020)).has_value());
    REQUIRE(topo.run(sec(200)).has_value());

    const ModuleData* h2d = topo.data("H2");
    REQUIRE(h2d != nullptr);
    CHECK(topo.node("H2").hooks->rx.empty());        // nothing was delivered whole
    CHECK(h2d->reassembly_timeouts == 1);            // the partial payload was flushed once
    CHECK(h2d->reassembly.empty());                  // and nothing is left pending
    // The flush writes no statistic and no drop sample of its own (spec 10.5). Asserted over
    // the whole map, which does constrain the flush: the only dropped packets at H2 are the
    // fragments its own failed interface refused, and nothing else was ever counted.
    CHECK(h2d->dropped_packets == 1);
    REQUIRE(h2d->drops_by_reason.size() == 1);
    CHECK(h2d->drops_by_reason.at(DropReason::ShutdownInterface) == 1);
}

TEST_CASE("fragments that all arrive within the timeout are delivered") {
    // The other half of acceptance test 15b: the same pacing, but the interface stays up.
    Topology topo;
    NodeIpConfig h1 = host({iface("10.0.1.2", "255.255.255.0", 1500)}, "10.0.1.1");
    h1.interfaces[0].qos_scheme = QueueScheme::Fifo;
    h1.interfaces[0].qos_profile = "FIFO Profile";
    h1.interfaces[0].reserved_bandwidth_type = BandwidthType::Absolute;
    h1.interfaces[0].max_reserved_bandwidth = 1e6;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0", 1500), iface("10.0.2.1", "255.255.255.0", 1500)});
    NodeIpConfig h2 = host({iface("10.0.2.2", "255.255.255.0", 1500)}, "10.0.2.1");
    topo.add("H1", h1);
    topo.add("R", r);
    topo.add("H2", h2);
    topo.connect("H1", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "H2", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = 3000 * 8;
    topo.node("H1").hooks->sends = {s};
    REQUIRE(topo.run(sec(200)).has_value());
    const AppHooks& rx = *topo.node("H2").hooks;
    REQUIRE(rx.rx.size() == 1);
    CHECK(rx.rx[0].bits == 3000 * 8);
    const ModuleData* h2d = topo.data("H2");
    REQUIRE(h2d != nullptr);
    CHECK(h2d->reassembly_timeouts == 0);
}

TEST_CASE("a transit router never reassembles") {
    FragNet net(1500, 1500, 1500, 1500);
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = 3000 * 8;
    net.topo.node("H1").hooks->sends = {s};
    REQUIRE(net.topo.run(sec(3)).has_value());
    const ModuleData* r = net.topo.data("R");
    REQUIRE(r != nullptr);
    CHECK(r->reassembly.empty());
    CHECK(r->delivered_packets == 0);
    CHECK(r->forwarded_packets == 3);
}
