// The repeater hub: initialisation, deference timing, forwarding, collisions, statistics and the
// analytic CSMA/CD checks (acceptance tests 11-15 and the shared-medium throughput check).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <numeric>

#include "netlab/ethernet/bridge.hpp"
#include "netlab/ethernet/hub.hpp"
#include "netlab/ethernet/transceiver.hpp"
#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;
using Catch::Matchers::WithinAbs;

namespace {

struct HubNet {
    Scenario s;
    HubNode hub;
    std::vector<StationNode> st;

    HubNet(int n, double rate, SimTime delay, std::uint64_t seed = 1) : s(seed) {
        hub = s.build->add_hub("hub", n);
        for (int i = 0; i < n; ++i) {
            // Stations are half duplex on a hub (a full-duplex one is downgraded).
            st.push_back(add_test_station(s, std::string("S") + std::to_string(i), false));
            LinkSpec spec;
            spec.rate = rate;
            spec.delay = delay;
            s.build->connect(hub.ports[static_cast<std::size_t>(i)], st.back().port, spec);
        }
    }
};

std::vector<SimTime> tx_starts(process::Network& net, ObjId tx) {
    std::vector<SimTime> out;
    for (const auto& sm : stat(net, tx, stat_name::kTxBusy))
        if (sm.value == 1.0) out.push_back(sm.time);
    return out;
}

// Frames that reached a receiver after `after`.
std::size_t rx_frames_after(process::Network& net, ObjId rx, SimTime after) {
    std::size_t n = 0;
    for (const auto& sm : stat(net, rx, stat_name::kRxBusy))
        if (sm.value == 1.0 && sm.time > after) ++n;
    return n;
}

std::size_t successful_transmissions(process::Network& net, const std::vector<StationNode>& st) {
    std::size_t n = 0;
    for (const auto& s : st) n += stat(net, s.mac, "Ethernet.Transmission Attempts").size();
    return n;
}

}  // namespace

TEST_CASE("hub initialisation: half duplex clients, one data rate, no concatenation", "[hub][init]") {
    HubNet h(4, kRate10M, us(1));
    REQUIRE(h.s.n().run_until(SimTime::from_seconds(0.01)));
    for (const auto& s : h.st) {
        auto* mac = mac_of(h.s.n(), s.mac);
        REQUIRE(mac != nullptr);
        CHECK(mac->medium() == MediumKind::Hub);
        CHECK(mac->mode() == OpMode::HalfDuplex);
    }
    auto* hub = proc_of<EthernetHub>(h.s.n(), h.hub.hub);
    REQUIRE(hub != nullptr);
    CHECK(hub->client_count() == 4);
    CHECK(hub->bit_rate() == kRate10M);
    // Client addresses are known to the hub after the second initialisation step.
    for (std::size_t i = 0; i < hub->clients().size(); ++i)
        CHECK(hub->clients()[i].address == mac_of(h.s.n(), h.st[i].mac)->address());
    // A 1000BaseX hub uses the gigabit slot time.
    HubNet g(2, kRate1G, us(0.1));
    REQUIRE(g.s.n().run_until(SimTime::from_seconds(0.01)));
    CHECK(mac_of(g.s.n(), g.st[0].mac)->slot_time() == bit_time(4096, kRate1G));
}

TEST_CASE("hub deference: a frame queued during a transmission starts after the link delay and IFS",
          "[hub][deference]") {
    const double rate = kRate10M;
    const SimTime d = us(1);
    HubNet h(3, rate, d);
    const std::uint64_t payload = 1000;
    const std::uint64_t frame_bits = payload + kMacHeaderSize;
    set_injector(h.s.n(), h.st[0].mac_if, payload, 1, kProtoIp);
    set_injector(h.s.n(), h.st[1].mac_if, payload, 0, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(h.s.n(), h.st[0].mac_if, t0, 1);
    // S1 gets a frame while S0's frame is on the medium: it must defer.
    inject(h.s.n(), h.st[1].mac_if, t0 + d + us(2), 1);
    REQUIRE(h.s.n().run_until(SimTime::from_seconds(2.0)));

    // The hub's receiver on port 0 is busy from t0 + d to t0 + d + L/R; deference is released one
    // link delay plus one interframe spacing after that.
    const SimTime ifs = bit_time(kIfsSize, rate);
    const SimTime expected = t0 + d + bit_time(frame_bits, rate) + d + ifs;
    const auto starts = tx_starts(h.s.n(), h.st[1].port.tx);
    REQUIRE(starts.size() == 1);
    CHECK(starts[0] == expected);
    CHECK(stat_sum(h.s.n(), h.st[0].mac, "Ethernet.Collision Count") == 0.0);
    CHECK(stat_sum(h.s.n(), h.st[1].mac, "Ethernet.Collision Count") == 0.0);
    CHECK(llc_of(h.s.n(), h.st[1].mac_if)->received().size() == 1);
    CHECK(llc_of(h.s.n(), h.st[0].mac_if)->received().size() == 1);
}

TEST_CASE("hub forwarding: a unicast frame is repeated to every other port", "[hub][forward]") {
    HubNet h(4, kRate10M, us(1));
    set_injector(h.s.n(), h.st[0].mac_if, 1000, 1, kProtoIp);
    inject(h.s.n(), h.st[0].mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(h.s.n().run_until(SimTime::from_seconds(2.0)));
    // S1 keeps the frame, S2 and S3 drop it (not their address, not promiscuous).
    CHECK(llc_of(h.s.n(), h.st[1].mac_if)->received().size() == 1);
    CHECK(llc_of(h.s.n(), h.st[2].mac_if)->received().empty());
    CHECK(llc_of(h.s.n(), h.st[3].mac_if)->received().empty());
    CHECK(llc_of(h.s.n(), h.st[0].mac_if)->received().empty());  // never its own frame back
    // Traffic Forwarded counts the frame once, not once per copy.
    const double frame_bits = static_cast<double>(1000 + kMacHeaderSize);
    CHECK(stat_sum(h.s.n(), h.hub.hub, "Ethernet.Traffic Forwarded (bits/sec)") == frame_bits);
    CHECK(stat_sum(h.s.n(), h.hub.hub, "Ethernet.Traffic Received (bits/sec)") == frame_bits);
    // Utilization is 1 while a receiver is busy and 0 afterwards.
    const auto util = stat(h.s.n(), h.hub.hub, "Ethernet.Utilization");
    REQUIRE(util.size() >= 3);
    CHECK(util.front().value == 0.0);
    CHECK(util.back().value == 0.0);
}

TEST_CASE("hub collision: counted twice at the hub, once at each station", "[hub][collision]") {
    const double rate = kRate10M;
    const SimTime d = us(1);
    HubNet h(3, rate, d);
    set_injector(h.s.n(), h.st[0].mac_if, 1000, 1, kProtoIp);
    set_injector(h.s.n(), h.st[1].mac_if, 1000, 0, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(h.s.n(), h.st[0].mac_if, t0, 1);
    inject(h.s.n(), h.st[1].mac_if, t0, 1);
    REQUIRE(h.s.n().run_until(SimTime::from_seconds(2.0)));
    const double c0 = stat_sum(h.s.n(), h.st[0].mac, "Ethernet.Collision Count");
    const double c1 = stat_sum(h.s.n(), h.st[1].mac, "Ethernet.Collision Count");
    // Both start together, so both collide; with two stations drawing the same backoff slot the
    // retransmission may collide again, which is why the count is only bounded below.
    CHECK(c0 >= 1.0);
    CHECK(c1 >= 1.0);
    CHECK(c0 == c1);
    // The hub writes 1.0 twice per collision, so its count equals the sum of the stations' counts.
    CHECK(stat_sum(h.s.n(), h.hub.hub, "Ethernet.Collision Count") == c0 + c1);
    // Both frames are delivered after the backoff.
    CHECK(llc_of(h.s.n(), h.st[0].mac_if)->received().size() == 1);
    CHECK(llc_of(h.s.n(), h.st[1].mac_if)->received().size() == 1);
}

TEST_CASE("CSMA/CD vulnerable window on a hub is exactly the propagation delay", "[hub][analytic]") {
    // Station 1 starts at t0; station 0 gets a frame at t0 + delta. It can only hear station 1
    // after one link delay to the hub plus one link delay back, so a frame handed over before
    // that collides and one handed over at or after it defers. This is the closed-form
    // vulnerable period of CSMA/CD on a repeater.
    const double rate = kRate10M;
    const SimTime d = us(1);
    auto collisions_for = [&](SimTime delta) {
        HubNet h(2, rate, d);
        set_injector(h.s.n(), h.st[0].mac_if, 1000, 1, kProtoIp);
        set_injector(h.s.n(), h.st[1].mac_if, 1000, 0, kProtoIp);
        const SimTime t0 = SimTime::from_seconds(1.0);
        inject(h.s.n(), h.st[1].mac_if, t0, 1);
        inject(h.s.n(), h.st[0].mac_if, t0 + delta, 1);
        REQUIRE(h.s.n().run_until(SimTime::from_seconds(2.0)));
        return stat_sum(h.s.n(), h.st[0].mac, "Ethernet.Collision Count");
    };
    const SimTime window = SimTime::from_ps(2 * d.ps());
    CHECK(collisions_for(SimTime{}) >= 1.0);
    CHECK(collisions_for(window - SimTime::from_ps(1)) >= 1.0);
    CHECK(collisions_for(window) == 0.0);
    CHECK(collisions_for(window + us(1)) == 0.0);
}

TEST_CASE("hub optimization forwards only to the destination port", "[hub][forward]") {
    HubNet h(4, kRate10M, us(1));
    h.s.n().set_sim_attr("Eth Hub Optimization", process::AttrValue{std::int64_t{1}});
    set_injector(h.s.n(), h.st[0].mac_if, 1000, 1, kProtoIp);
    inject(h.s.n(), h.st[0].mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(h.s.n().run_until(SimTime::from_seconds(2.0)));
    CHECK(llc_of(h.s.n(), h.st[1].mac_if)->received().size() == 1);
    // With the optimization on, the other ports see no copy at all: their receivers stayed idle.
    CHECK(stat(h.s.n(), h.st[2].port.rx, stat_name::kRxBusy).size() == 1);  // only the initial 0.0
    CHECK(stat(h.s.n(), h.st[3].port.rx, stat_name::kRxBusy).size() == 1);
}

TEST_CASE("saturated shared medium: utilisation against the textbook efficiency", "[hub][analytic]") {
    // Textbook efficiency of CSMA/CD with binary exponential backoff (Kurose & Ross):
    //   E = 1 / (1 + 5a),  a = t_prop / t_trans,
    // where t_prop is the one-way propagation delay between the two most distant stations.
    // The formula is a coarse approximation of the contention overhead, so the tolerance is
    // wide (+-30%) and we additionally require the measured value to fall as `a` grows.
    struct Run {
        double efficiency = 0;
        double predicted = 0;
        std::size_t frames = 0;
        double collisions = 0;
    };
    auto measure = [](int stations, double rate, SimTime delay, std::uint64_t payload, SimTime until) {
        HubNet h(stations, rate, delay);
        for (int i = 0; i < stations; ++i) {
            // Every station always has a frame ready: 4000 frames are queued at t = 0.
            set_injector(h.s.n(), h.st[static_cast<std::size_t>(i)].mac_if, payload,
                         (i + 1) % stations, kProtoIp);
            inject(h.s.n(), h.st[static_cast<std::size_t>(i)].mac_if, SimTime{}, 4000);
        }
        REQUIRE(h.s.n().run_until(until));
        Run r;
        r.frames = successful_transmissions(h.s.n(), h.st);
        for (const auto& s : h.st) r.collisions += stat_sum(h.s.n(), s.mac, "Ethernet.Collision Count");
        const double frame_bits = static_cast<double>(std::max(payload + kMacHeaderSize, kMinFrameTotal));
        r.efficiency = static_cast<double>(r.frames) * frame_bits / (rate * until.seconds());
        const double a = delay.seconds() * 2 / (frame_bits / rate);
        r.predicted = 1.0 / (1.0 + 5.0 * a);
        return r;
    };

    // (a) Large frames, short links: a is tiny, so the medium is almost fully used.
    const Run big = measure(2, kRate10M, us(1), 12000, SimTime::from_seconds(0.05));
    CHECK(big.predicted > 0.98);
    CHECK(big.efficiency > 0.9);
    CHECK(big.efficiency <= 1.0);

    // (b) Minimum-size frames, long links and eight stations: a is large and the measured
    // efficiency must track the formula within the stated tolerance.
    const Run small = measure(8, kRate10M, us(5), 368, SimTime::from_seconds(0.05));
    CHECK(small.predicted < 0.7);
    CHECK(small.collisions > 0);
    CHECK(small.efficiency > 0.7 * small.predicted);
    CHECK(small.efficiency < 1.3 * small.predicted);
    // More contention and a larger `a` always cost throughput.
    CHECK(small.efficiency < big.efficiency);
}


TEST_CASE("hub optimization floods to bridge clients when the destination is unknown",
          "[hub][forward]") {
    // Port 0: a station, port 1: a switch (a Bridge-type client), port 2: a station.
    Scenario s(1);
    auto hub = s.build->add_hub("hub", 3);
    auto st0 = add_test_station(s, "S0", false);
    auto st2 = add_test_station(s, "S2", false);
    auto sw = s.build->add_switch("SW", 2);
    LinkSpec spec;
    spec.rate = kRate10M;
    spec.delay = us(1);
    s.build->connect(hub.ports[0], st0.port, spec);
    s.build->connect(hub.ports[1], sw.ports[0], spec);
    s.build->connect(hub.ports[2], st2.port, spec);
    s.n().set_sim_attr("Eth Hub Optimization", process::AttrValue{std::int64_t{1}});
    // Address 99 belongs to nobody the hub knows, so only the bridge client gets a copy.
    set_injector(s.n(), st0.mac_if, 368, 99, kProtoIp);
    inject(s.n(), st0.mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(s.n().run_until(SimTime::from_seconds(2.0)));
    auto* h = proc_of<EthernetHub>(s.n(), hub.hub);
    REQUIRE(h != nullptr);
    REQUIRE(h->client_count() == 3);
    CHECK(h->clients()[1].type == EthernetHub::ClientType::Bridge);
    CHECK(h->clients()[0].type == EthernetHub::ClientType::Station);
    // The switch port received the frame, the other station did not (only the initial BPDU).
    CHECK(rx_frames_after(s.n(), sw.ports[0].rx, SimTime::from_ms(1)) == 1);
    CHECK(rx_frames_after(s.n(), st2.port.rx, SimTime::from_ms(1)) == 0);
}
