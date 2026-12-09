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
