// Spanning tree: root election, port roles on a loop, the real 802.1D timers and link failure
// (acceptance tests 17-19, 23, 24, 41 of the Ethernet spec).
#include <catch2/catch_test_macros.hpp>

#include "netlab/ethernet/bridge.hpp"
#include "netlab/ethernet/stp.hpp"
#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;

namespace {

// `n` switches with `ports` ports each; switch i also carries host i on its last port.
struct Switches {
    Scenario s;
    std::vector<SwitchNode> sw;
    std::vector<StationNode> host;

    Switches(int n, int ports, bool sim_efficiency = true, StpVersion stp = StpVersion::Rstp)
        : s(1) {
        for (int i = 0; i < n; ++i) host.push_back(add_test_station(s, std::string("H") + std::to_string(i)));
        for (int i = 0; i < n; ++i) {
            sw.push_back(s.build->add_switch(std::string("SW") + std::to_string(i), ports));
            s.n().set_attr(sw.back().dispatch, "Bridge Configuration.Spanning Tree Protocol",
                           process::AttrValue{static_cast<std::int64_t>(stp)});
        }
        s.n().set_sim_attr("Switch Sim Efficiency",
                           process::AttrValue{static_cast<std::int64_t>(sim_efficiency ? 1 : 0)});
        // Host i hangs off the last port of switch i.
        for (int i = 0; i < n; ++i) {
            LinkSpec spec;
            spec.rate = kRate100M;
            s.build->connect(host[static_cast<std::size_t>(i)].port,
                             sw[static_cast<std::size_t>(i)].ports[static_cast<std::size_t>(ports - 1)], spec);
        }
    }

    void link(int a, int pa, int b, int pb, double rate = kRate100M) {
        LinkSpec spec;
        spec.rate = rate;
        s.build->connect(sw[static_cast<std::size_t>(a)].ports[static_cast<std::size_t>(pa)],
                         sw[static_cast<std::size_t>(b)].ports[static_cast<std::size_t>(pb)], spec);
    }
    void priority(int i, int value) {
        s.n().set_attr(sw[static_cast<std::size_t>(i)].dispatch, "Bridge Configuration.Priority",
                       process::AttrValue{static_cast<std::int64_t>(value)});
    }
    BridgeDispatch* dispatch(int i) { return proc_of<BridgeDispatch>(s.n(), sw[static_cast<std::size_t>(i)].dispatch); }
    BridgeProtocolEntity* bpe(int i) {
        auto* d = dispatch(i);
        if (d == nullptr) return nullptr;
        auto* m = s.n().module(sw[static_cast<std::size_t>(i)].dispatch);
        return dynamic_cast<BridgeProtocolEntity*>(m->process(d->bpe()));
    }
};

}  // namespace

TEST_CASE("RSTP root election by bridge priority and convergence of a two-switch tree",
          "[stp][election]") {
    Switches t(2, 2);
    t.priority(0, 4096);  // SW0 becomes root
    t.link(0, 0, 1, 0);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(5.0), false));

    auto* b0 = t.bpe(0);
    auto* b1 = t.bpe(1);
    REQUIRE(b0 != nullptr);
    REQUIRE(b1 != nullptr);
    CHECK(b0->is_root());
    CHECK_FALSE(b1->is_root());
    CHECK(b1->designated_root() == b0->designated_root());
    CHECK(b1->root_port() == 1);                     // the port towards SW0
    CHECK(b1->role_of(1) == PortRole::Root);
    CHECK(b0->role_of(1) == PortRole::Designated);
    CHECK(b1->root_path_cost() == 19.0);             // one 100BaseT hop
    CHECK(b1->state_of(1) == PortState::Forwarding);
    CHECK(b0->state_of(1) == PortState::Forwarding);
    CHECK(b0->bpdus_sent() >= 1);
    CHECK(b1->bpdus_received() >= 1);

    // The hosts can reach each other across the converged tree.
    set_injector(t.s.n(), t.host[0].mac_if, 368, 1, kProtoIp);
    inject(t.s.n(), t.host[0].mac_if, SimTime::from_seconds(6.0), 1);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(7.0)));
    CHECK(llc_of(t.s.n(), t.host[1].mac_if)->received().size() == 1);
}

TEST_CASE("equal priorities: the lower bridge address wins the root election", "[stp][election]") {
    Switches t(2, 2);
    t.link(0, 0, 1, 0);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(5.0)));
    auto* d0 = t.dispatch(0);
    auto* d1 = t.dispatch(1);
    REQUIRE(d0 != nullptr);
    REQUIRE(d1 != nullptr);
    CHECK(d0->shared().bridge_id < d1->shared().bridge_id);
    CHECK(t.bpe(0)->is_root());
    CHECK_FALSE(t.bpe(1)->is_root());
    // An auto-addressed bridge carries the unknown-OUI bits.
    CHECK(d0->shared().bridge_address > kBridgeAddrPrefix);
}

TEST_CASE("a loop of three switches blocks exactly one port", "[stp][loop]") {
    Switches t(3, 3);
    t.priority(0, 4096);  // SW0 is the root
    t.link(0, 0, 1, 0);   // SW0 - SW1
    t.link(0, 1, 2, 0);   // SW0 - SW2
    t.link(1, 1, 2, 1);   // SW1 - SW2 (the loop)
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(10.0), false));

    auto* b0 = t.bpe(0);
    auto* b1 = t.bpe(1);
    auto* b2 = t.bpe(2);
    REQUIRE(b1 != nullptr);
    CHECK(b0->is_root());
    // Both non-root bridges use the direct link to the root (cost 19 against 38).
    CHECK(b1->root_port() == 1);
    CHECK(b2->root_port() == 1);
    CHECK(b1->root_path_cost() == 19.0);
    CHECK(b2->root_path_cost() == 19.0);
    // On the SW1-SW2 link the lower bridge id is designated and the other port is blocked.
    const bool sw1_lower = t.dispatch(1)->shared().bridge_id < t.dispatch(2)->shared().bridge_id;
    auto* designated = sw1_lower ? b1 : b2;
    auto* blocked = sw1_lower ? b2 : b1;
    CHECK(designated->role_of(2) == PortRole::Designated);
    CHECK(designated->state_of(2) == PortState::Forwarding);
    CHECK(blocked->role_of(2) == PortRole::Alternate);
    CHECK(blocked->state_of(2) == PortState::Blocking);

    // A broadcast from H0 reaches H1 and H2 exactly once each: the loop is cut.
    set_injector(t.s.n(), t.host[0].mac_if, 368, kBroadcastAddr, kProtoIp);
    inject(t.s.n(), t.host[0].mac_if, SimTime::from_seconds(11.0), 1);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(12.0)));
    CHECK(llc_of(t.s.n(), t.host[1].mac_if)->received().size() == 1);
    CHECK(llc_of(t.s.n(), t.host[2].mac_if)->received().size() == 1);
}

TEST_CASE("802.1D with the real timers: listening, learning, hello and message age",
          "[stp][timers]") {
    Switches t(2, 2, /*sim_efficiency=*/false, StpVersion::Stp);
    t.priority(0, 4096);
    t.link(0, 0, 1, 0);

    // Before one forward delay the inter-switch ports are still listening.
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(14.0), false));
    CHECK(t.bpe(1)->state_of(1) == PortState::Listening);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(16.0), false));
    CHECK(t.bpe(1)->state_of(1) == PortState::Learning);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(31.0), false));
    CHECK(t.bpe(1)->state_of(1) == PortState::Forwarding);
    CHECK(t.bpe(0)->state_of(1) == PortState::Forwarding);

    // The root sends a configuration BPDU every hello interval; the relayed message age is 1.
    const std::uint64_t sent = t.bpe(0)->bpdus_sent();
    CHECK(sent >= 14);  // 30 s / 2 s
    const StpPort* rp = t.bpe(1)->port_record(1);
    REQUIRE(rp != nullptr);
    CHECK(rp->designated_cost == 0.0);
    // A bridge directly below the root sees message age 0, so its information expires after the
    // full maximum age.
    CHECK(rp->msg_age_timeout == 20.0);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(40.0)));
}

TEST_CASE("RSTP bounds the message age timer by three hello intervals", "[stp][timers]") {
    Switches t(2, 2, /*sim_efficiency=*/false, StpVersion::Rstp);
    t.priority(0, 4096);
    t.link(0, 0, 1, 0);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(10.0)));
    const StpPort* rp = t.bpe(1)->port_record(1);
    REQUIRE(rp != nullptr);
    CHECK(rp->msg_age_timeout == 6.0);  // min(max age - message age, 3 x hello)
}

TEST_CASE("the spanning tree performance checks end the simulation", "[stp][timers]") {
    Switches t(2, 2, /*sim_efficiency=*/false, StpVersion::Stp);
    t.s.n().set_attr(t.sw[0].dispatch, "Bridge Configuration.Timers.Forward Delay",
                     process::AttrValue{10.0});
    t.link(0, 0, 1, 0);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(1.0)));
    CHECK(t.s.n().sim_ended());
    CHECK(t.s.n().end_message().find("performance checks") != std::string::npos);
}

TEST_CASE("a failing root makes the other bridge the root", "[stp][failure]") {
    Switches t(2, 2);
    t.priority(0, 4096);
    t.link(0, 0, 1, 0);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(5.0), false));
    REQUIRE(t.bpe(1)->is_root() == false);
    // The root switch node fails: SW1's port to it goes down and SW1 elects itself.
    REQUIRE(t.s.n().fail(t.sw[0].node, SimTime::from_seconds(6.0)));
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(8.0), false));
    CHECK(t.bpe(1)->is_root());
    CHECK(t.bpe(1)->state_of(1) == PortState::Disabled);
    // And it comes back as a blocked port that re-runs the role selection.
    REQUIRE(t.s.n().recover(t.sw[0].node, SimTime::from_seconds(9.0)));
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(12.0)));
    CHECK(t.bpe(1)->state_of(1) != PortState::Disabled);
}

TEST_CASE("a BPDU leaves the bridge addressed to all bridges with the bridge id as source",
          "[stp][bpdu]") {
    Switches t(2, 2);
    t.priority(0, 4096);
    t.link(0, 0, 1, 0);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(5.0)));
    // SW1 stored SW0's bridge identifier as the designated bridge of its root port, which is
    // what the BPDU's source carried.
    const StpPort* rp = t.bpe(1)->port_record(1);
    REQUIRE(rp != nullptr);
    CHECK(rp->designated_bridge == t.dispatch(0)->shared().bridge_id);
    CHECK(rp->designated_root == t.dispatch(0)->shared().bridge_id);
    // The RST BPDU is 288 bits and its frame is padded to the 576-bit minimum: the receiving
    // port MAC decapsulates it and records the payload size.
    const auto received = stat(t.s.n(), t.sw[1].macs[0], "Ethernet.Traffic Received (bits)");
    REQUIRE_FALSE(received.empty());
    CHECK(received[0].value == static_cast<double>(kRstBpduSize));
    // Both bridges counted the BPDU traffic.
    CHECK(stat_sum(t.s.n(), t.sw[0].dispatch, "Bridge.BPDU Traffic Sent (bits/sec)") >=
          static_cast<double>(kRstBpduSize));
    CHECK(stat_sum(t.s.n(), t.sw[1].dispatch, "Bridge.BPDU Traffic Received (bits/sec)") >=
          static_cast<double>(kRstBpduSize));
}

TEST_CASE("the switch node model's port rows: P0 is an edge port, the others listen and learn",
          "[stp][init]") {
    // Two hosts on a two-port switch. The node models of the studied library write
    // `Fast Start Mode = Disabled` into the rows P1..P(N-1), so only the first port is an edge
    // port that forwards at once; the second walks the forward-delay ladder, which with
    // `Switch Sim Efficiency` (forward delay 2 s) means LISTENING, LEARNING at 2 s and
    // FORWARDING at 4 s (spec acceptance test 17).
    Scenario s(1);
    auto h0 = add_test_station(s, "H0");
    auto h1 = add_test_station(s, "H1");
    auto sw = s.build->add_switch("SW", 2);
    LinkSpec spec;
    spec.rate = kRate100M;
    s.build->connect(h0.port, sw.ports[0], spec);
    s.build->connect(h1.port, sw.ports[1], spec);
    auto* d = proc_of<BridgeDispatch>(s.n(), sw.dispatch);
    REQUIRE(s.n().run_until(SimTime::from_seconds(0.001), false));
    auto* m = s.n().module(sw.dispatch);
    auto* b = dynamic_cast<BridgeProtocolEntity*>(m->process(d->bpe()));
    REQUIRE(b != nullptr);
    CHECK(b->port_record(1)->oper_edge);
    CHECK_FALSE(b->port_record(2)->oper_edge);
    CHECK(b->state_of(1) == PortState::Forwarding);
    CHECK(b->state_of(2) == PortState::Listening);
    REQUIRE(s.n().run_until(SimTime::from_seconds(3.0), false));
    CHECK(b->state_of(2) == PortState::Learning);  // one forward delay of listening
    REQUIRE(s.n().run_until(SimTime::from_seconds(4.5), false));
    CHECK(b->state_of(2) == PortState::Forwarding);  // and one of learning
    // A frame that arrives while the port is still learning is learned and filtered, not
    // forwarded; after the ladder the path works.
    set_injector(s.n(), h1.mac_if, 368, 0, kProtoIp);
    inject(s.n(), h1.mac_if, SimTime::from_seconds(3.0), 1);
    inject(s.n(), h1.mac_if, SimTime::from_seconds(5.0), 1);
    REQUIRE(s.n().run_until(SimTime::from_seconds(6.0)));
    CHECK(llc_of(s.n(), h0.mac_if)->received().size() == 1);
}

TEST_CASE("an administratively disabled port is not re-enabled by a failure and a recovery",
          "[stp][disabled]") {
    Scenario s(1);
    std::vector<StationNode> h;
    for (int i = 0; i < 3; ++i) h.push_back(add_test_station(s, std::string("H") + std::to_string(i)));
    auto sw = s.build->add_switch("SW", 3);
    for (int i = 0; i < 3; ++i) {
        LinkSpec spec;
        spec.rate = kRate100M;
        s.build->connect(h[static_cast<std::size_t>(i)].port, sw.ports[static_cast<std::size_t>(i)], spec);
    }
    // The middle port is administratively disabled.
    s.n().set_attr(sw.dispatch, "Port Configuration.1.Status", process::AttrValue{std::int64_t{0}});
    auto* d = proc_of<BridgeDispatch>(s.n(), sw.dispatch);
    REQUIRE(s.n().run_until(SimTime::from_seconds(5.0), false));
    auto* m = s.n().module(sw.dispatch);
    auto* b = dynamic_cast<BridgeProtocolEntity*>(m->process(d->bpe()));
    REQUIRE(b != nullptr);
    CHECK(b->state_of(2) == PortState::Disabled);
    CHECK(b->role_of(2) == PortRole::Disabled);

    // The whole switch node fails and recovers: the disabled port must stay DISABLED and must
    // not be given a role, while the other ports come back.
    REQUIRE(s.n().fail(sw.node, SimTime::from_seconds(6.0)));
    REQUIRE(s.n().recover(sw.node, SimTime::from_seconds(7.0)));
    REQUIRE(s.n().run_until(SimTime::from_seconds(12.0), false));
    CHECK(b->state_of(2) == PortState::Disabled);
    CHECK(b->role_of(2) == PortRole::Disabled);
    CHECK(b->state_of(1) == PortState::Forwarding);
    CHECK(b->state_of(3) == PortState::Forwarding);
    // And nothing is forwarded out of the disabled port.
    set_injector(s.n(), h[0].mac_if, 368, kBroadcastAddr, kProtoIp);
    inject(s.n(), h[0].mac_if, SimTime::from_seconds(13.0), 1);
    REQUIRE(s.n().run_until(SimTime::from_seconds(14.0)));
    CHECK(llc_of(s.n(), h[1].mac_if)->received().empty());
    CHECK(llc_of(s.n(), h[2].mac_if)->received().size() == 1);
}

TEST_CASE("two ports of one bridge on a single LAN: one forwards, the other is a backup port",
          "[stp][loop]") {
    // Ports P1 and P2 of the switch hang off the same hub, so each receives the BPDUs of the
    // other. The port whose identifier is higher stores our own bridge identifier with its
    // sibling's port identifier, which makes it a *backup* port that blocks; without the
    // `designated_port == port_id` half of the predicate both ports would forward and every
    // broadcast would be duplicated onto the shared segment.
    Scenario s(1);
    auto a = add_test_station(s, "A");   // on the hub
    auto bst = add_test_station(s, "B");  // on a port of its own
    auto hub = s.build->add_hub("hub", 3);
    auto sw = s.build->add_switch("SW", 4);
    LinkSpec spec;
    spec.rate = kRate10M;
    spec.delay = us(1);
    s.build->connect(hub.ports[0], sw.ports[1], spec);
    s.build->connect(hub.ports[1], sw.ports[2], spec);
    s.build->connect(hub.ports[2], a.port, spec);
    LinkSpec fast;
    fast.rate = kRate100M;
    s.build->connect(bst.port, sw.ports[3], fast);
    auto* d = proc_of<BridgeDispatch>(s.n(), sw.dispatch);
    REQUIRE(s.n().run_until(SimTime::from_seconds(6.0), false));
    auto* m = s.n().module(sw.dispatch);
    auto* b = dynamic_cast<BridgeProtocolEntity*>(m->process(d->bpe()));
    REQUIRE(b != nullptr);
    // Port numbers 1 and 2 are the two hub ports (streams 1 and 2), 3 is the station.
    CHECK(b->role_of(1) == PortRole::Designated);
    CHECK(b->state_of(1) == PortState::Forwarding);
    CHECK(b->role_of(2) == PortRole::Backup);
    CHECK(b->state_of(2) == PortState::Blocking);
    // A MAC on a hub is half duplex, so the port is not an RSTP point-to-point link.
    CHECK_FALSE(b->port_record(1)->oper_ptp);
    CHECK_FALSE(d->shared().port_by_number(1)->full_duplex);
    // One copy of a broadcast reaches the shared segment, and one reaches the station.
    set_injector(s.n(), bst.mac_if, 368, kBroadcastAddr, kProtoIp);
    inject(s.n(), bst.mac_if, SimTime::from_seconds(7.0), 1);
    set_injector(s.n(), a.mac_if, 368, kBroadcastAddr, kProtoIp);
    inject(s.n(), a.mac_if, SimTime::from_seconds(8.0), 1);
    REQUIRE(s.n().run_until(SimTime::from_seconds(9.0)));
    CHECK(llc_of(s.n(), a.mac_if)->received().size() == 1);
    CHECK(llc_of(s.n(), bst.mac_if)->received().size() == 1);
}

TEST_CASE("a flapping port serves a full forward delay after every recovery", "[stp][failure]") {
    // The port is not an edge port, so it has to listen and learn again after the link comes
    // back: the timers of a failed port must not survive the failure.
    Scenario s(1);
    auto h = add_test_station(s, "H");
    auto sw = s.build->add_switch("SW", 2);
    LinkSpec spec;
    spec.rate = kRate100M;
    s.build->connect(h.port, sw.ports[1], spec);
    auto* d = proc_of<BridgeDispatch>(s.n(), sw.dispatch);
    REQUIRE(s.n().run_until(SimTime::from_seconds(0.4), false));
    auto* m = s.n().module(sw.dispatch);
    auto* b = dynamic_cast<BridgeProtocolEntity*>(m->process(d->bpe()));
    REQUIRE(b != nullptr);
    CHECK(b->state_of(1) == PortState::Listening);
    REQUIRE(s.n().fail(h.node, SimTime::from_seconds(0.5)));
    REQUIRE(s.n().recover(h.node, SimTime::from_seconds(1.0)));
    REQUIRE(s.n().run_until(SimTime::from_seconds(0.6), false));
    CHECK(b->state_of(1) == PortState::Disabled);
    REQUIRE(s.n().run_until(SimTime::from_seconds(1.1), false));
    CHECK(b->state_of(1) == PortState::Listening);
    // Two forward delays of 2 s from the recovery, not one (and never straight from BLOCKING).
    REQUIRE(s.n().run_until(SimTime::from_seconds(2.5), false));
    CHECK(b->state_of(1) == PortState::Listening);
    REQUIRE(s.n().run_until(SimTime::from_seconds(4.5), false));
    CHECK(b->state_of(1) == PortState::Learning);
    REQUIRE(s.n().run_until(SimTime::from_seconds(5.5)));
    CHECK(b->state_of(1) == PortState::Forwarding);
}

TEST_CASE("a BPDU sent on a root port carries the upstream bridge's priority vector",
          "[stp][bpdu]") {
    Switches t(2, 3);
    t.priority(0, 4096);
    t.link(0, 1, 1, 1);  // P1 of both switches: not an edge port, so they propose and agree
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(5.0)));
    auto* b0 = t.bpe(0);
    auto* b1 = t.bpe(1);
    REQUIRE(b1->root_port() == 1);
    const BpduMessage* sent = b1->last_sent_bpdu(1);
    REQUIRE(sent != nullptr);
    // The vector of the *port*, which on a root port is the upstream bridge's: its identifier,
    // its port identifier and its root path cost - not ours.
    CHECK(sent->bridge_id == t.dispatch(0)->shared().bridge_id);
    CHECK(sent->port_id == b0->port_record(1)->port_id);
    CHECK(sent->root_path_cost == 0.0);
    CHECK(sent->root_id == t.dispatch(0)->shared().bridge_id);
    CHECK(b1->root_path_cost() == 19.0);  // the bridge's own cost is one hop larger
}

TEST_CASE("a BPDU takes the port MAC's own address when the port is not promiscuous",
          "[stp][bpdu]") {
    Switches t(2, 2);
    t.priority(0, 4096);
    // The switch preset is promiscuous; P0 of SW1 is reconfigured.
    t.s.n().set_attr(t.sw[1].macs[0], "MAC Parameters.Promiscuous Mode", process::AttrValue{std::int64_t{0}});
    t.link(0, 0, 1, 0);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(5.0)));
    auto* promiscuous = mac_of(t.s.n(), t.sw[0].macs[0]);
    auto* plain = mac_of(t.s.n(), t.sw[1].macs[0]);
    REQUIRE(promiscuous != nullptr);
    REQUIRE(plain != nullptr);
    // The promiscuous bridge port stamps the ICI's source (the bridge identifier); the other
    // one stamps its own MAC address, because the BPDU ICI carries no `src_mac_addr`.
    CHECK(promiscuous->last_tx_src() == static_cast<std::int64_t>(t.dispatch(0)->shared().bridge_id));
    CHECK(plain->last_tx_src() == plain->address());
}

TEST_CASE("a broadcast is never duplicated in a triangle, converged or not", "[stp][loop]") {
    // Inter-switch ports are not edge ports, so none of them forwards before the tree has cut
    // the loop: a broadcast offered at the very start of the run is filtered, and one offered
    // after convergence reaches each host exactly once. (With edge ports on every row all nine
    // ports would forward at t = 0 and the frame would circle the triangle.)
    Switches t(3, 4);
    t.priority(0, 4096);
    t.link(0, 1, 1, 1);
    t.link(0, 2, 2, 1);
    t.link(1, 2, 2, 2);
    set_injector(t.s.n(), t.host[0].mac_if, 368, kBroadcastAddr, kProtoIp);
    inject(t.s.n(), t.host[0].mac_if, us(1), 1);                        // before convergence
    inject(t.s.n(), t.host[0].mac_if, SimTime::from_seconds(8.0), 1);   // after
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(10.0)));
    CHECK(llc_of(t.s.n(), t.host[1].mac_if)->received().size() == 1);
    CHECK(llc_of(t.s.n(), t.host[2].mac_if)->received().size() == 1);
    // Exactly one port of the loop blocks.
    int blocked = 0;
    for (int i = 0; i < 3; ++i)
        for (const PortInfo& p : t.dispatch(i)->shared().ports)
            if (p.used && p.state == PortState::Blocking) ++blocked;
    CHECK(blocked == 1);
}

TEST_CASE("a bridge port writes the end-to-end delay of a BPDU it hands up", "[stp][bpdu]") {
    Switches t(2, 2);
    t.priority(0, 4096);
    t.link(0, 0, 1, 0);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(5.0)));
    // The studied MAC writes `Ethernet.Delay (sec)` on every decapsulating reception, which for
    // a switch port MAC means every BPDU: one sample per received BPDU, locally and globally.
    const auto local = stat(t.s.n(), t.sw[1].macs[0], "Ethernet.Delay (sec)");
    REQUIRE_FALSE(local.empty());
    // A 576-bit frame on a 100BaseT link with no propagation delay.
    CHECK(local[0].value == bit_time(576, kRate100M).seconds());
    // `Traffic Received (packets)` writes 1.0 and then 0.0 per frame: one delay sample each. The
    // two extra rows are the end-of-run flush of the port MAC's rate statistics, written at
    // `t = duration` (issue E-V8 in sim/docs/ethernet.md, pinned in test_stat_shape.cpp).
    CHECK(2 * local.size() + 2 ==
          stat(t.s.n(), t.sw[1].macs[0], "Ethernet.Traffic Received (packets)").size());
    CHECK(local.size() == t.bpe(1)->bpdus_received());
    CHECK_FALSE(t.s.n().global_stat("Ethernet.Delay (sec)").empty());
}
