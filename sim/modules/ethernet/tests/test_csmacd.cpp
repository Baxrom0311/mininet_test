// Half-duplex CSMA/CD on a direct link (acceptance tests 7-9 of the Ethernet spec).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "netlab/ethernet/transceiver.hpp"
#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;

namespace {

struct HdxPair {
    Scenario s;
    StationNode a, b;
    HdxPair(double rate, SimTime delay) : s(1) {
        a = add_test_station(s, "A", /*full_duplex=*/false);
        b = add_test_station(s, "B", /*full_duplex=*/false);
        LinkSpec spec;
        spec.rate = rate;
        spec.delay = delay;
        s.build->connect(a.port, b.port, spec);
    }
};

std::vector<SimTime> tx_starts(process::Network& net, ObjId tx) {
    std::vector<SimTime> out;
    for (const auto& sm : stat(net, tx, stat_name::kTxBusy))
        if (sm.value == 1.0) out.push_back(sm.time);
    return out;
}

}  // namespace

TEST_CASE("half duplex: both ends stay half duplex and transmit without collisions", "[hdx]") {
    const double rate = kRate10M;
    HdxPair p(rate, us(1));
    REQUIRE(mac_of(p.s.n(), p.a.mac) != nullptr);
    set_injector(p.s.n(), p.a.mac_if, 1000, 1, kProtoIp);
    inject(p.s.n(), p.a.mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(2.0)));
    CHECK(mac_of(p.s.n(), p.a.mac)->mode() == OpMode::HalfDuplex);
    CHECK(mac_of(p.s.n(), p.a.mac)->medium() == MediumKind::Direct);
    CHECK(mac_of(p.s.n(), p.a.mac)->slot_time() == bit_time(512, rate));
    const auto* rx = llc_of(p.s.n(), p.b.mac_if);
    REQUIRE(rx->received().size() == 1);
    CHECK(stat(p.s.n(), p.a.mac, "Ethernet.Collision Count").empty());
    // One clean send: the attempt count written at the end of the transmission is 1.
    const auto attempts = stat(p.s.n(), p.a.mac, "Ethernet.Transmission Attempts");
    REQUIRE(attempts.size() == 1);
    CHECK(attempts[0].value == 1.0);
}

TEST_CASE("half duplex deference: a frame queued inside the interframe gap starts exactly at its end",
          "[hdx][ifg]") {
    const double rate = kRate10M;
    const SimTime d = us(1);
    HdxPair p(rate, d);
    // B sends one frame; A queues a frame while B's frame is still arriving, so A defers and
    // starts one interframe gap after the end of the reception.
    const std::uint64_t payload = 1000;
    const std::uint64_t frame_bits = payload + kMacHeaderSize;
    set_injector(p.s.n(), p.b.mac_if, payload, 0, kProtoIp);
    set_injector(p.s.n(), p.a.mac_if, payload, 1, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(p.s.n(), p.b.mac_if, t0, 1);
    // B's frame occupies A's receiver from t0 + d to t0 + d + L/R.
    const SimTime rx_end = t0 + d + bit_time(frame_bits, rate);
    const SimTime ifg = bit_time(kIfsSize, rate);
    inject(p.s.n(), p.a.mac_if, rx_end - SimTime::from_ps(ifg.ps() / 2), 1);
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(2.0)));

    const auto starts = tx_starts(p.s.n(), p.a.port.tx);
    REQUIRE(starts.size() == 1);
    CHECK(starts[0] == rx_end + ifg);
    CHECK(stat(p.s.n(), p.a.mac, "Ethernet.Collision Count").empty());
    CHECK(llc_of(p.s.n(), p.b.mac_if)->received().size() == 1);
}

TEST_CASE("half duplex collision: jam, abort, backoff and retransmission", "[hdx][collision]") {
    const double rate = kRate10M;
    const SimTime d = us(1);  // well below the 51.2 us slot time
    HdxPair p(rate, d);
    set_injector(p.s.n(), p.a.mac_if, 1000, 1, kProtoIp);
    set_injector(p.s.n(), p.b.mac_if, 1000, 0, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(p.s.n(), p.a.mac_if, t0, 1);
    inject(p.s.n(), p.b.mac_if, t0 + SimTime::from_ps(d.ps() / 2), 1);
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(2.0)));

    // Each MAC detects the collision when its own receiver goes busy while transmitting.
    CHECK(stat_sum(p.s.n(), p.a.mac, "Ethernet.Collision Count") == 1.0);
    CHECK(stat_sum(p.s.n(), p.b.mac, "Ethernet.Collision Count") == 1.0);
    // The backoff window of the first collision is two slots.
    CHECK(mac_of(p.s.n(), p.a.mac)->max_backoff() == 2);
    CHECK(mac_of(p.s.n(), p.b.mac)->max_backoff() == 2);
    // Both frames get through after the backoff.
    CHECK(llc_of(p.s.n(), p.a.mac_if)->received().size() == 1);
    CHECK(llc_of(p.s.n(), p.b.mac_if)->received().size() == 1);

    // A detects the collision when B's first bit arrives (t0 + d/2 + d), jams for 32 bit times
    // and aborts; B's own abort reaches A one propagation delay later, so A's channel is free at
    // t0 + d/2 + 32/R + d. The retransmission starts a whole number of slot times after the abort
    // or, when that falls inside the interframe gap, at the end of that gap.
    const auto starts_a = tx_starts(p.s.n(), p.a.port.tx);
    REQUIRE(starts_a.size() >= 2);
    const SimTime slot = bit_time(512, rate);
    const SimTime jam = bit_time(kJamSize, rate);
    const SimTime ifg = bit_time(kIfsSize, rate);
    const SimTime half = SimTime::from_ps(d.ps() / 2);
    const SimTime abort_a = t0 + half + d + jam;
    // B sees A's first bit at t0 + d, jams and aborts at t0 + d + 32/R; that abort reaches A's
    // receiver one propagation delay later.
    const SimTime channel_free_a = t0 + d + jam + d;
    const bool deferred = starts_a[1] == channel_free_a + ifg;
    const std::int64_t delta = (starts_a[1] - abort_a).ps();
    CHECK((deferred || (delta >= 0 && delta % slot.ps() == 0)));
    CHECK(starts_a[1] >= channel_free_a + ifg);
}

TEST_CASE("late collision: the frame is discarded without a retransmission", "[hdx][collision]") {
    const double rate = kRate10M;
    // The slot time at 10 Mbps is 51.2 us; a 60 us link makes every collision a late one.
    const SimTime d = us(60);
    HdxPair p(rate, d);
    set_injector(p.s.n(), p.a.mac_if, 1000, 1, kProtoIp);
    set_injector(p.s.n(), p.b.mac_if, 1000, 0, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(p.s.n(), p.a.mac_if, t0, 1);
    inject(p.s.n(), p.b.mac_if, t0, 1);
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(2.0)));

    CHECK(stat_sum(p.s.n(), p.a.mac, "Ethernet.Collision Count") == 1.0);
    CHECK(stat_sum(p.s.n(), p.b.mac, "Ethernet.Collision Count") == 1.0);
    // No retransmission: each MAC transmitted exactly once and no frame arrived.
    CHECK(tx_starts(p.s.n(), p.a.port.tx).size() == 1);
    CHECK(tx_starts(p.s.n(), p.b.port.tx).size() == 1);
    CHECK(llc_of(p.s.n(), p.a.mac_if)->received().empty());
    CHECK(llc_of(p.s.n(), p.b.mac_if)->received().empty());
    CHECK(stat(p.s.n(), p.a.mac, "Ethernet.Transmission Attempts").empty());
    bool warned = false;
    for (const std::string& line : p.s.n().logs())
        if (line.find("propagation delay exceeds the slot time") != std::string::npos) warned = true;
    CHECK(warned);
}

TEST_CASE("the backoff window doubles up to 1024 and the draws are reproducible", "[hdx][backoff]") {
    // Two saturated half-duplex stations: the collision and backoff sequence must be identical
    // for the same seed and the window must never exceed 2^10.
    auto run = [](std::uint64_t seed) {
        Scenario s(seed);
        auto a = add_test_station(s, "A", false);
        auto b = add_test_station(s, "B", false);
        LinkSpec spec;
        spec.rate = kRate10M;
        spec.delay = us(5);
        s.build->connect(a.port, b.port, spec);
        set_injector(s.n(), a.mac_if, 1000, 1, kProtoIp);
        set_injector(s.n(), b.mac_if, 1000, 0, kProtoIp);
        for (int i = 0; i < 40; ++i) {
            const SimTime t = SimTime::from_seconds(0.001 * static_cast<double>(i + 1));
            inject(s.n(), a.mac_if, t, 1);
            inject(s.n(), b.mac_if, t, 1);
        }
        REQUIRE(s.n().run_until(SimTime::from_seconds(1.0)));
        struct Result {
            double collisions_a = 0, collisions_b = 0;
            std::size_t rx_a = 0, rx_b = 0;
            int max_backoff_a = 0;
        };
        Result r;
        r.collisions_a = stat_sum(s.n(), a.mac, "Ethernet.Collision Count");
        r.collisions_b = stat_sum(s.n(), b.mac, "Ethernet.Collision Count");
        r.rx_a = llc_of(s.n(), a.mac_if)->received().size();
        r.rx_b = llc_of(s.n(), b.mac_if)->received().size();
        r.max_backoff_a = mac_of(s.n(), a.mac)->max_backoff();
        return r;
    };
    const auto r1 = run(1);
    const auto r2 = run(1);
    const auto r3 = run(2);
    CHECK(r1.collisions_a == r2.collisions_a);
    CHECK(r1.collisions_b == r2.collisions_b);
    CHECK(r1.rx_a == r2.rx_a);
    CHECK(r1.rx_b == r2.rx_b);
    CHECK(r1.max_backoff_a == r2.max_backoff_a);
    CHECK(r1.collisions_a > 0);
    CHECK(r1.max_backoff_a <= 1024);
    CHECK(r1.max_backoff_a >= 2);
    // Both ends delivered all 40 frames (the backoff always resolves the contention).
    CHECK(r1.rx_a == 40);
    CHECK(r1.rx_b == 40);
    // A different seed gives a different collision pattern (not a different outcome).
    CHECK(r3.rx_a == 40);
}
