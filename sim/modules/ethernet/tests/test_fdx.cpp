// Full-duplex operation (acceptance tests 3-6 of the Ethernet spec).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "netlab/ethernet/transceiver.hpp"
#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;

namespace {

struct Pair {
    Scenario s;
    StationNode a, b;
    Pair(double rate, SimTime delay, bool fdx_a = true, bool fdx_b = true) : s(1) {
        a = add_test_station(s, "A", fdx_a);
        b = add_test_station(s, "B", fdx_b);
        LinkSpec spec;
        spec.rate = rate;
        spec.delay = delay;
        s.build->connect(a.port, b.port, spec);
    }
};

// Times at which the transmitter started each frame.
std::vector<SimTime> tx_starts(process::Network& net, ObjId tx) {
    std::vector<SimTime> out;
    for (const auto& sm : stat(net, tx, stat_name::kTxBusy))
        if (sm.value == 1.0) out.push_back(sm.time);
    return out;
}

}  // namespace

TEST_CASE("full duplex: back-to-back frames leave one frame time plus one IFG apart", "[fdx]") {
    const double rate = kRate100M;
    Pair p(rate, us(10));
    const std::uint64_t payload = 1000;
    const std::uint64_t frame_bits = payload + kMacHeaderSize;  // 1208, above the 576 minimum
    set_injector(p.s.n(), p.a.mac_if, payload, 1, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(p.s.n(), p.a.mac_if, t0, 5);
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(2.0)));

    const SimTime slot = bit_time(frame_bits, rate) + bit_time(kIfsSize, rate);
    const auto starts = tx_starts(p.s.n(), p.a.port.tx);
    REQUIRE(starts.size() == 5);
    for (std::size_t k = 0; k < starts.size(); ++k)
        CHECK(starts[k] == t0 + SimTime::from_ps(static_cast<std::int64_t>(k) * slot.ps()));

    const auto* rx = llc_of(p.s.n(), p.b.mac_if);
    REQUIRE(rx != nullptr);
    REQUIRE(rx->received().size() == 5);
    for (std::size_t k = 0; k < 5; ++k) {
        const SimTime expect = t0 + SimTime::from_ps(static_cast<std::int64_t>(k) * slot.ps()) +
                               bit_time(frame_bits, rate) + us(10);
        CHECK(rx->received()[k].time == expect);
    }
    // A full-duplex MAC never collides and never reads the statistic wires.
    CHECK(stat(p.s.n(), p.a.mac, "Ethernet.Collision Count").empty());
    CHECK(mac_of(p.s.n(), p.a.mac)->mode() == OpMode::FullDuplex);
}

TEST_CASE("full duplex: both directions at once", "[fdx]") {
    Pair p(kRate100M, us(5));
    set_injector(p.s.n(), p.a.mac_if, 1000, 1, kProtoIp);
    set_injector(p.s.n(), p.b.mac_if, 1000, 0, kProtoIp);
    inject(p.s.n(), p.a.mac_if, SimTime::from_seconds(1.0), 3);
    inject(p.s.n(), p.b.mac_if, SimTime::from_seconds(1.0), 3);
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(2.0)));
    CHECK(llc_of(p.s.n(), p.a.mac_if)->received().size() == 3);
    CHECK(llc_of(p.s.n(), p.b.mac_if)->received().size() == 3);
    CHECK(stat(p.s.n(), p.a.mac, "Ethernet.Collision Count").empty());
    CHECK(stat(p.s.n(), p.b.mac, "Ethernet.Collision Count").empty());
}

TEST_CASE("duplex mismatch on a direct link resolves to full duplex", "[fdx][init]") {
    Pair p(kRate100M, us(1), /*fdx_a=*/false, /*fdx_b=*/true);
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(0.1)));
    CHECK(mac_of(p.s.n(), p.a.mac)->mode() == OpMode::FullDuplex);
    CHECK(mac_of(p.s.n(), p.b.mac)->mode() == OpMode::FullDuplex);
    bool logged = false;
    for (const std::string& line : p.s.n().logs())
        if (line.find("duplex mismatch") != std::string::npos) logged = true;
    CHECK(logged);
}

TEST_CASE("10 Gbps forces full duplex", "[fdx][init]") {
    Pair p(kRate10G, us(1), /*fdx_a=*/false, /*fdx_b=*/false);
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(0.1)));
    CHECK(mac_of(p.s.n(), p.a.mac)->mode() == OpMode::FullDuplex);
    CHECK(mac_of(p.s.n(), p.b.mac)->mode() == OpMode::FullDuplex);
    bool logged = false;
    for (const std::string& line : p.s.n().logs())
        if (line.find("full duplex only") != std::string::npos) logged = true;
    CHECK(logged);
}

TEST_CASE("an unsupported link rate is logged and forced to 100 Mbps", "[fdx][init]") {
    Pair p(2.5e9, us(1));
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(0.1)));
    CHECK(mac_of(p.s.n(), p.a.mac)->bit_rate() == kRate100M);
    bool logged = false;
    for (const std::string& line : p.s.n().logs())
        if (line.find("invalid Ethernet link rate") != std::string::npos) logged = true;
    CHECK(logged);
}

TEST_CASE("reception filter: only our own address, broadcast and multicast are accepted",
          "[fdx][filter]") {
    // One scenario per destination: the injector reads its attributes when it injects, and the
    // attributes are set before the run.
    auto run_with = [](std::int64_t dest) {
        Scenario s(1);
        auto a = add_test_station(s, "A");
        auto b = add_test_station(s, "B");
        LinkSpec spec;
        spec.rate = kRate100M;
        s.build->connect(a.port, b.port, spec);
        set_injector(s.n(), a.mac_if, 1000, dest, kProtoIp);
        inject(s.n(), a.mac_if, SimTime::from_seconds(1.0), 1);
        REQUIRE(s.n().run_until(SimTime::from_seconds(2.0)));
        const auto* rx = llc_of(s.n(), b.mac_if);
        REQUIRE(rx != nullptr);
        return rx->received().size();
    };
    CHECK(run_with(7) == 0);                      // nobody's address
    CHECK(run_with(1) == 1);                      // B's address
    CHECK(run_with(kBroadcastAddr) == 1);         // broadcast
    CHECK(run_with(131260LL << 23) == 1);         // 01:00:5E:00:00:00, an IPv4 multicast MAC
    CHECK(run_with(kBridgeBroadcastAddr) == 0);   // BPDUs are for bridges only
}

TEST_CASE("a promiscuous station accepts frames for others but refuses BPDUs", "[fdx][filter]") {
    Scenario s(1);
    auto a = add_test_station(s, "A");
    // B is promiscuous but not a bridge port (the one-armed router case).
    auto b = add_test_station(s, "B", true, kAutoAssignAddr, 0, /*promiscuous=*/true);
    LinkSpec spec;
    spec.rate = kRate100M;
    s.build->connect(a.port, b.port, spec);
    set_injector(s.n(), a.mac_if, 1000, 42, kProtoIp);  // nobody's address
    inject(s.n(), a.mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(s.n().run_until(SimTime::from_seconds(2.0)));
    const auto* rx = llc_of(s.n(), b.mac_if);
    REQUIRE(rx->received().size() == 1);
    CHECK(rx->received()[0].dst == 42);
    CHECK(mac_of(s.n(), b.mac)->bridge_port() == false);

    // The same station ignores a spanning-tree BPDU addressed to all bridges.
    Scenario s2(1);
    auto c = add_test_station(s2, "C");
    auto d = add_test_station(s2, "D", true, kAutoAssignAddr, 0, /*promiscuous=*/true);
    s2.build->connect(c.port, d.port, spec);
    set_injector(s2.n(), c.mac_if, 288, kBridgeBroadcastAddr, kProtoStp);
    inject(s2.n(), c.mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(s2.n().run_until(SimTime::from_seconds(2.0)));
    CHECK(llc_of(s2.n(), d.mac_if)->received().empty());
}
