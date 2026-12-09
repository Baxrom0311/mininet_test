// The learning bridge / switch: learning, flooding order, aging, service time and statistics
// (acceptance tests 20-22, 45 of the Ethernet spec).
#include <catch2/catch_test_macros.hpp>

#include "netlab/ethernet/bridge.hpp"
#include "netlab/ethernet/transceiver.hpp"
#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;

namespace {

// `hosts` stations around one switch; station i is on switch port i. The stations are created
// first, so their MAC addresses are 0..hosts-1 and the switch ports follow. Every port is an
// edge port (`Fast Start Mode = Default`, the process model's own default), so the ports forward
// from t = 0 and these tests can look at the relay without waiting for the spanning tree; the
// port-row pattern of the switch *node* models is covered by its own test below.
struct SwitchNet {
    Scenario s;
    std::vector<StationNode> st;
    SwitchNode sw;

    explicit SwitchNet(int hosts, SimTime delay = SimTime{}, double rate = kRate100M,
                       int connected = -1) : s(1) {
        for (int i = 0; i < hosts; ++i) st.push_back(add_test_station(s, std::string("H") + std::to_string(i)));
        sw = s.build->add_switch("SW", hosts, 0, SwitchOptions{FastStart::Default});
        const int n = connected < 0 ? hosts : connected;
        for (int i = 0; i < n; ++i) {
            LinkSpec spec;
            spec.rate = rate;
            spec.delay = delay;
            s.build->connect(st[static_cast<std::size_t>(i)].port, sw.ports[static_cast<std::size_t>(i)], spec);
        }
    }
    BridgeDispatch* dispatch() { return proc_of<BridgeDispatch>(s.n(), sw.dispatch); }
};

// Frames that reached a station after `after` (one rising edge of the receiver busy statistic
// per frame). The initial RST BPDU of the switch arrives at t = 0, so a test that counts data
// frames starts after it.
std::size_t rx_frames(process::Network& net, ObjId rx, SimTime after = SimTime{}) {
    std::size_t n = 0;
    for (const auto& sm : stat(net, rx, stat_name::kRxBusy))
        if (sm.value == 1.0 && sm.time > after) ++n;
    return n;
}

constexpr SimTime kAfterInit = SimTime::from_ms(1);

}  // namespace

TEST_CASE("switch ports forward immediately when they are edge ports", "[bridge][init]") {
    SwitchNet n(4);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(0.001)));
    auto* d = n.dispatch();
    REQUIRE(d != nullptr);
    CHECK(d->shared().num_ports == 4);
    for (int p = 1; p <= 4; ++p) {
        const PortInfo* info = d->shared().port_by_number(p);
        REQUIRE(info != nullptr);
        CHECK(info->state == PortState::Forwarding);
        CHECK(info->cost == 19);  // 100BaseT
    }
    // The bridge identifier is the first port's MAC address with the unknown-OUI bits set.
    CHECK(d->shared().bridge_address == 4 + kBridgeAddrPrefix);
    CHECK(d->shared().bridge_id == make_bridge_id(32768, 4 + kBridgeAddrPrefix));
}

TEST_CASE("unknown unicast is flooded highest port first, known unicast is forwarded",
          "[bridge][learning]") {
    SwitchNet n(4);
    // H0 -> H1 (address 1): H1 is unknown, so the frame is flooded to ports 4, 3 and 2.
    set_injector(n.s.n(), n.st[0].mac_if, 1000, 1, kProtoIp);
    inject(n.s.n(), n.st[0].mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(1.5), false));
    CHECK(stat_sum(n.s.n(), n.sw.dispatch, "Bridge.Traffic Forwarded (packets)") == 3.0);
    CHECK(llc_of(n.s.n(), n.st[1].mac_if)->received().size() == 1);
    CHECK(rx_frames(n.s.n(), n.st[2].port.rx, kAfterInit) == 1);
    CHECK(rx_frames(n.s.n(), n.st[3].port.rx, kAfterInit) == 1);
    CHECK(llc_of(n.s.n(), n.st[2].mac_if)->received().empty());  // filtered by the MAC

    // The source is learned, so the reply goes to port 1 only.
    set_injector(n.s.n(), n.st[1].mac_if, 1000, 0, kProtoIp);
    inject(n.s.n(), n.st[1].mac_if, SimTime::from_seconds(2.0), 1);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(3.0)));
    CHECK(stat_sum(n.s.n(), n.sw.dispatch, "Bridge.Traffic Forwarded (packets)") == 4.0);
    CHECK(llc_of(n.s.n(), n.st[0].mac_if)->received().size() == 1);
    CHECK(rx_frames(n.s.n(), n.st[2].port.rx, kAfterInit) == 1);  // no second copy
    CHECK(rx_frames(n.s.n(), n.st[3].port.rx, kAfterInit) == 1);

    // Both addresses are in the filtering database, on the port they came from.
    auto* d = n.dispatch();
    const auto entries = d->shared().fdb.entries();
    REQUIRE(entries.size() == 2);
    for (const auto& e : entries) CHECK(e.port == static_cast<int>(e.address) + 1);
}

TEST_CASE("store-and-forward delay through the switch is the relay service time", "[bridge][timing]") {
    const SimTime d = us(1);
    SwitchNet n(2, d);
    const std::uint64_t payload = 1000;
    const std::uint64_t frame_bits = payload + kMacHeaderSize;
    set_injector(n.s.n(), n.st[0].mac_if, payload, 1, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(n.s.n(), n.st[0].mac_if, t0, 1);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(2.0)));
    const auto* rx = llc_of(n.s.n(), n.st[1].mac_if);
    REQUIRE(rx->received().size() == 1);
    const SimTime hop = bit_time(frame_bits, kRate100M) + d;
    const SimTime service = SimTime::from_seconds(1.0 / 500000.0);  // default Packet Service Rate
    CHECK(rx->received()[0].time == t0 + hop + service + hop);
}

TEST_CASE("the relay is a single FIFO server: the second frame waits one service time",
          "[bridge][timing]") {
    SwitchNet n(4);
    // H2 and H3 announce themselves first, so the two frames that follow are unicast and no
    // flooding puts extra frames into the output MACs.
    set_injector(n.s.n(), n.st[2].mac_if, 368, 0, kProtoIp);
    set_injector(n.s.n(), n.st[3].mac_if, 368, 0, kProtoIp);
    set_injector(n.s.n(), n.st[0].mac_if, 368, 2, kProtoIp);
    set_injector(n.s.n(), n.st[1].mac_if, 368, 3, kProtoIp);
    inject(n.s.n(), n.st[2].mac_if, SimTime::from_seconds(1.0), 1);
    inject(n.s.n(), n.st[3].mac_if, SimTime::from_seconds(1.1), 1);
    // H0 -> H2 and H1 -> H3 reach the switch at the same instant: the relay serves them one
    // after the other, so the two destinations see them exactly one service time apart.
    const SimTime t0 = SimTime::from_seconds(2.0);
    inject(n.s.n(), n.st[0].mac_if, t0, 1);
    inject(n.s.n(), n.st[1].mac_if, t0, 1);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(3.0)));
    const auto* rx2 = llc_of(n.s.n(), n.st[2].mac_if);
    const auto* rx3 = llc_of(n.s.n(), n.st[3].mac_if);
    REQUIRE(rx2->received().size() == 1);
    REQUIRE(rx3->received().size() == 1);
    const SimTime service = SimTime::from_seconds(1.0 / 500000.0);
    CHECK(rx3->received()[0].time - rx2->received()[0].time == service);
    // Each of the two frames was forwarded to exactly one port.
    CHECK(stat_sum(n.s.n(), n.sw.dispatch, "Bridge.Traffic Forwarded (packets)") == 8.0);
}

TEST_CASE("filtering database aging makes a stale destination unknown again", "[bridge][aging]") {
    SwitchNet n(4);
    n.s.n().set_attr(n.sw.dispatch, "Bridge Configuration.Timers.Aging Time", process::AttrValue{10.0});
    set_injector(n.s.n(), n.st[0].mac_if, 368, 1, kProtoIp);
    set_injector(n.s.n(), n.st[1].mac_if, 368, 0, kProtoIp);
    inject(n.s.n(), n.st[0].mac_if, SimTime::from_seconds(1.0), 1);   // flood (3)
    inject(n.s.n(), n.st[1].mac_if, SimTime::from_seconds(2.0), 1);   // forwarded (1)
    inject(n.s.n(), n.st[0].mac_if, SimTime::from_seconds(5.0), 1);   // forwarded (1)
    inject(n.s.n(), n.st[0].mac_if, SimTime::from_seconds(20.0), 1);  // H1 aged out: flood (3)
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(21.0)));
    CHECK(stat_sum(n.s.n(), n.sw.dispatch, "Bridge.Traffic Forwarded (packets)") == 8.0);
}

TEST_CASE("a frame destined to the port it came from is destroyed", "[bridge][learning]") {
    SwitchNet n(3);
    // H1 and H2 are behind the same port in the database: force it by sending from H1 first and
    // then having H0 address H1 after H1 moved (simulated by sending to our own port).
    set_injector(n.s.n(), n.st[1].mac_if, 368, 1, kProtoIp);  // H1 -> its own address
    inject(n.s.n(), n.st[1].mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(2.0)));
    // The source is learned on port 2 and the destination resolves to the same port: dropped.
    CHECK(stat_sum(n.s.n(), n.sw.dispatch, "Bridge.Traffic Forwarded (packets)") == 0.0);
}

TEST_CASE("a switch with one connected port forwards nothing", "[bridge][learning]") {
    SwitchNet n(2, SimTime{}, kRate100M, /*connected=*/1);
    set_injector(n.s.n(), n.st[0].mac_if, 368, 1, kProtoIp);
    inject(n.s.n(), n.st[0].mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(2.0)));
    auto* d = n.dispatch();
    REQUIRE(d != nullptr);
    CHECK(d->shared().num_ports == 1);
    CHECK(stat_sum(n.s.n(), n.sw.dispatch, "Bridge.Traffic Forwarded (packets)") == 0.0);
}

TEST_CASE("dispatch statistics count every accepted frame", "[bridge][stats]") {
    SwitchNet n(2);
    set_injector(n.s.n(), n.st[0].mac_if, 1000, 1, kProtoIp);
    inject(n.s.n(), n.st[0].mac_if, SimTime::from_seconds(1.0), 2);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(2.0)));
    const double frame_bits = static_cast<double>(1000 + kMacHeaderSize);
    CHECK(stat_sum(n.s.n(), n.sw.dispatch, "Bridge.Traffic Received (bits/sec)") == 2 * frame_bits);
    CHECK(stat_sum(n.s.n(), n.sw.dispatch, "Bridge.Traffic Received (packets/sec)") == 2.0);
    CHECK(stat_sum(n.s.n(), n.sw.dispatch, "Bridge.Traffic Dropped (packets)") == 0.0);
}

TEST_CASE("port cost follows the 802.1D table and the power-of-five formula", "[bridge][cost]") {
    CHECK(path_cost_for_rate(4e6) == 250);
    CHECK(path_cost_for_rate(kRate10M) == 100);
    CHECK(path_cost_for_rate(16e6) == 62);
    CHECK(path_cost_for_rate(kRate100M) == 19);
    CHECK(path_cost_for_rate(kRate1G) == 4);
    CHECK(path_cost_for_rate(kRate10G) == 1);      // 0.8 truncated to 0, clamped to the minimum
    CHECK(path_cost_for_rate(1e8 + 1) == 19);      // misses the exact-double table compare
    CHECK(path_cost_for_rate(1e6) == 500);  // 100 / 5^-1
}

TEST_CASE("a configured port cost overrides the link speed", "[bridge][cost]") {
    SwitchNet n(2);
    n.s.n().set_attr(n.sw.dispatch, "Port Configuration.0.Cost", process::AttrValue{std::int64_t{7}});
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(0.001)));
    CHECK(n.dispatch()->shared().port_by_number(1)->cost == 7);
    CHECK(n.dispatch()->shared().port_by_number(2)->cost == 19);
}


TEST_CASE("frames from an administratively disabled port are dropped and counted",
          "[bridge][stats]") {
    SwitchNet n(3);
    // Port 1 (stream 0) is disabled, so everything arriving on it is dropped.
    n.s.n().set_attr(n.sw.dispatch, "Port Configuration.0.Status", process::AttrValue{std::int64_t{0}});
    set_injector(n.s.n(), n.st[0].mac_if, 368, 1, kProtoIp);
    set_injector(n.s.n(), n.st[1].mac_if, 368, 2, kProtoIp);
    inject(n.s.n(), n.st[0].mac_if, SimTime::from_seconds(1.0), 2);
    inject(n.s.n(), n.st[1].mac_if, SimTime::from_seconds(2.0), 1);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(3.0)));
    // The two frames from the disabled port are counted as dropped, the third is forwarded.
    CHECK(stat_count(n.s.n(), n.sw.dispatch, "Bridge.Traffic Dropped (packets)", 1.0) == 2);
    CHECK(llc_of(n.s.n(), n.st[1].mac_if)->received().empty());
    // The third frame is flooded, but only to port 3: a disabled port is DISABLED for the
    // spanning tree, so nothing is sent out of it either.
    CHECK(stat_sum(n.s.n(), n.sw.dispatch, "Bridge.Traffic Forwarded (packets)") == 1.0);
    const PortInfo* p1 = n.dispatch()->shared().port_by_number(1);
    REQUIRE(p1 != nullptr);
    CHECK_FALSE(p1->enabled);
    CHECK(p1->state == PortState::Disabled);
    CHECK(llc_of(n.s.n(), n.st[2].mac_if)->received().size() == 1);
}

TEST_CASE("with switch simulation efficiency the timer attributes are not even read",
          "[bridge][init]") {
    // The studied dispatch reads and range-checks Maximum Age, Forward Delay and Hello Interval
    // only when `Switch Sim Efficiency` is disabled, so a scenario that leaves one of them at 0
    // runs fine with the default (enabled) setting and aborts without it.
    {
        SwitchNet n(2);
        n.s.n().set_attr(n.sw.dispatch, "Bridge Configuration.Timers.Maximum Age", process::AttrValue{0.0});
        REQUIRE(n.s.n().run_until(SimTime::from_seconds(1.0)));
        CHECK_FALSE(n.s.n().sim_ended());
        CHECK(n.dispatch()->shared().cfg.forward_delay == 2.0);
        CHECK(n.dispatch()->shared().cfg.max_age > 1e99);
    }
    {
        SwitchNet n(2);
        n.s.n().set_sim_attr("Switch Sim Efficiency", process::AttrValue{std::int64_t{0}});
        n.s.n().set_attr(n.sw.dispatch, "Bridge Configuration.Timers.Maximum Age", process::AttrValue{0.0});
        REQUIRE(n.s.n().run_until(SimTime::from_seconds(1.0)));
        CHECK(n.s.n().sim_ended());
        CHECK(n.s.n().end_message().find("not positive") != std::string::npos);
    }
}

TEST_CASE("an unconnected switch port registers no statistics", "[bridge][stats]") {
    // Only the first two ports of the four-port switch are cabled. The studied MAC registers
    // its statistic handles only on the connected path, so the two spare ports expose none.
    SwitchNet n(4, SimTime{}, kRate100M, /*connected=*/2);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(0.001)));
    CHECK(n.dispatch()->shared().num_ports == 2);
    for (const char* name : {"Ethernet.Load (packets)", "Ethernet.Collision Count",
                             "Ethernet.Traffic Received (bits)", "Ethernet.Burst ON/OFF"}) {
        CHECK(n.s.n().local_stat(n.sw.macs[0], name) != nullptr);
        CHECK(n.s.n().local_stat(n.sw.macs[3], name) == nullptr);
    }
}
