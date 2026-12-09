// 802.1Q VLAN handling on a switch: ingress and egress rules, tagging on trunk ports, tag
// round-trip and the per-VLAN statistics (acceptance test 26 of the Ethernet spec).
#include <catch2/catch_test_macros.hpp>
#include <format>

#include "netlab/ethernet/bridge.hpp"
#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;

namespace {

// Four hosts on a VLAN-aware switch: ports 1 and 3 are access ports in VLAN 10, port 2 is an
// access port in VLAN 20 and port 4 is a trunk carrying both.
struct VlanNet {
    Scenario s;
    std::vector<StationNode> host;
    SwitchNode sw;

    VlanNet() : s(1) {
        for (int i = 0; i < 4; ++i) host.push_back(add_test_station(s, std::format("H{}", i)));
        // Edge ports, so the VLAN rules can be tested without waiting for the spanning tree.
        sw = s.build->add_switch("SW", 4, 0, SwitchOptions{FastStart::Default});
        auto& net = s.n();
        net.set_attr(sw.dispatch, "VLAN Configuration.Scheme", process::AttrValue{std::int64_t{1}});
        net.set_attr(sw.dispatch, "VLAN Configuration.Spanning Tree Creation Mode", process::AttrValue{std::int64_t{1}});
        auto port = [&](int i, std::int64_t type, std::int64_t pvid, const std::string& vlans) {
            const std::string prefix = std::format("Port Configuration.{}.VLAN Parameters.", i);
            net.set_attr(sw.dispatch, prefix + "Port Type", process::AttrValue{type});
            net.set_attr(sw.dispatch, prefix + "Port VLAN Identifier", process::AttrValue{pvid});
            net.set_attr(sw.dispatch, prefix + "Supported VLANs", process::AttrValue{vlans});
        };
        port(0, 0, 10, "10:untagged");
        port(1, 0, 20, "20:untagged");
        port(2, 0, 10, "10:untagged");
        port(3, 1, 1, "10:tagged,20:tagged");
        for (int i = 0; i < 4; ++i) {
            LinkSpec spec;
            spec.rate = kRate100M;
            s.build->connect(host[static_cast<std::size_t>(i)].port, sw.ports[static_cast<std::size_t>(i)], spec);
        }
    }
    BridgeDispatch* dispatch() { return proc_of<BridgeDispatch>(s.n(), sw.dispatch); }
};

}  // namespace

TEST_CASE("VLAN configuration is parsed into port membership", "[vlan][config]") {
    VlanNet v;
    REQUIRE(v.s.n().run_until(SimTime::from_seconds(0.01)));
    const BridgeShared& sh = v.dispatch()->shared();
    REQUIRE(sh.cfg.vlan == VlanScheme::PortBased);
    CHECK(sh.port_by_number(1)->type == PortType::Access);
    CHECK(sh.port_by_number(1)->pvid == 10);
    CHECK(sh.port_by_number(1)->member_of(10));
    CHECK_FALSE(sh.port_by_number(1)->member_of(20));
    CHECK(sh.port_by_number(4)->type == PortType::Trunk);
    CHECK(sh.port_by_number(4)->member_of(10));
    CHECK(sh.port_by_number(4)->member_of(20));
}

TEST_CASE("VLANs isolate the access ports and the trunk carries tagged frames", "[vlan]") {
    VlanNet v;
    // H0 (VLAN 10) broadcasts: H2 (VLAN 10) and the trunk must see it, H1 (VLAN 20) must not.
    set_injector(v.s.n(), v.host[0].mac_if, 368, kBroadcastAddr, kProtoIp);
    inject(v.s.n(), v.host[0].mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(v.s.n().run_until(SimTime::from_seconds(2.0)));

    const auto* h1 = llc_of(v.s.n(), v.host[1].mac_if);
    const auto* h2 = llc_of(v.s.n(), v.host[2].mac_if);
    const auto* h3 = llc_of(v.s.n(), v.host[3].mac_if);
    CHECK(h1->received().empty());
    REQUIRE(h2->received().size() == 1);
    REQUIRE(h3->received().size() == 1);
    // The access port strips the tag, the trunk port adds one.
    CHECK(h2->received()[0].vlan == 0);
    CHECK(h3->received()[0].vlan == 10);
    // Exactly one frame was filtered by the egress rule of the VLAN-20 access port.
    CHECK(stat_sum(v.s.n(), v.sw.dispatch, "Bridge.Traffic Filtered (packets)") == 1.0);
    // Per-VLAN statistics exist for VLAN 10 and count the frame once on ingress.
    CHECK(stat_at(v.s.n(), v.sw.dispatch, "VLAN.Traffic Received (packets/sec)", 10).size() == 1);
    CHECK(stat_at(v.s.n(), v.sw.dispatch, "VLAN.Traffic Dropped (packets/sec)", 10).size() == 1);
}

TEST_CASE("a tagged frame from the trunk is delivered untagged to the access ports", "[vlan]") {
    VlanNet v;
    // H3 sends a frame tagged with VID 10; both VLAN-10 access ports must receive it untagged.
    set_injector(v.s.n(), v.host[3].mac_if, 368, kBroadcastAddr, kProtoIp, 10);
    inject(v.s.n(), v.host[3].mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(v.s.n().run_until(SimTime::from_seconds(2.0)));
    const auto* h0 = llc_of(v.s.n(), v.host[0].mac_if);
    const auto* h1 = llc_of(v.s.n(), v.host[1].mac_if);
    const auto* h2 = llc_of(v.s.n(), v.host[2].mac_if);
    REQUIRE(h0->received().size() == 1);
    REQUIRE(h2->received().size() == 1);
    CHECK(h1->received().empty());
    CHECK(h0->received()[0].vlan == 0);
    CHECK(h2->received()[0].vlan == 0);
}

TEST_CASE("an untagged frame on a trunk port is filtered by the ingress rule", "[vlan]") {
    VlanNet v;
    // The trunk's PVID is 1 and the port is not a member of VLAN 1.
    set_injector(v.s.n(), v.host[3].mac_if, 368, kBroadcastAddr, kProtoIp, 0);
    inject(v.s.n(), v.host[3].mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(v.s.n().run_until(SimTime::from_seconds(2.0)));
    CHECK(llc_of(v.s.n(), v.host[0].mac_if)->received().empty());
    CHECK(llc_of(v.s.n(), v.host[2].mac_if)->received().empty());
    CHECK(stat_sum(v.s.n(), v.sw.dispatch, "Bridge.Traffic Filtered (packets)") == 1.0);
    CHECK(stat_sum(v.s.n(), v.sw.dispatch, "Bridge.Traffic Forwarded (packets)") == 0.0);
}

TEST_CASE("a tagged frame is 32 bits longer and the tag survives the round trip", "[vlan][frames]") {
    VlanNet v;
    set_injector(v.s.n(), v.host[3].mac_if, 1000, kBroadcastAddr, kProtoIp, 20);
    inject(v.s.n(), v.host[3].mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(v.s.n().run_until(SimTime::from_seconds(2.0)));
    // H1 is the VLAN-20 access port: it receives the payload untagged.
    const auto* h1 = llc_of(v.s.n(), v.host[1].mac_if);
    REQUIRE(h1->received().size() == 1);
    CHECK(h1->received()[0].bits == 1000);
    CHECK(h1->received()[0].vlan == 0);
    // The frame that entered the switch carried the tag: 1000 + 208 + 32 bits.
    CHECK(stat_sum(v.s.n(), v.sw.dispatch, "Bridge.Traffic Received (bits/sec)") == 1240.0);
    // ... and the one that left the untagged access port is 32 bits shorter.
    CHECK(stat_sum(v.s.n(), v.sw.dispatch, "Bridge.Traffic Forwarded (bits)") == 1208.0);
}
