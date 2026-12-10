// Gigabit half duplex: carrier extension and frame bursting (acceptance test 16), the attempt
// limit, and the generic station stack (source -> mac_if -> MAC -> sink).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "netlab/ethernet/station.hpp"
#include "netlab/ethernet/transceiver.hpp"
#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;

namespace {

struct GigPair {
    Scenario s;
    StationNode a, b;
    explicit GigPair(bool bursting) : s(1) {
        a = add_test_station(s, "A", /*full_duplex=*/false);
        b = add_test_station(s, "B", /*full_duplex=*/false);
        s.n().set_attr(a.mac, "MAC Parameters.Frame Bursting",
                       process::AttrValue{static_cast<std::int64_t>(bursting ? 1 : 0)});
        s.n().set_attr(b.mac, "MAC Parameters.Frame Bursting",
                       process::AttrValue{static_cast<std::int64_t>(bursting ? 1 : 0)});
        LinkSpec spec;
        spec.rate = kRate1G;
        spec.delay = SimTime::from_seconds(1e-7);  // 100 ns, far below the 4.096 us slot time
        s.build->connect(a.port, b.port, spec);
    }
};

// (start, end) of every transmission of a transmitter.
std::vector<std::pair<SimTime, SimTime>> transmissions(process::Network& net, ObjId tx) {
    std::vector<std::pair<SimTime, SimTime>> out;
    for (const auto& sm : stat(net, tx, stat_name::kTxBusy)) {
        if (sm.value == 1.0) {
            out.emplace_back(sm.time, sm.time);
        } else if (!out.empty()) {
            out.back().second = sm.time;
        }
    }
    return out;
}

}  // namespace

TEST_CASE("a short gigabit frame is carrier extended to 4096 bits", "[burst]") {
    GigPair p(/*bursting=*/true);
    set_injector(p.s.n(), p.a.mac_if, 368, 1, kProtoIp);  // a 576-bit frame
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(p.s.n(), p.a.mac_if, t0, 1);
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(2.0)));
    CHECK(mac_of(p.s.n(), p.a.mac)->mode() == OpMode::HalfDuplex);
    CHECK(mac_of(p.s.n(), p.a.mac)->slot_time() == bit_time(kGigabitMinFrameSize, kRate1G));
    const auto tx = transmissions(p.s.n(), p.a.port.tx);
    REQUIRE(tx.size() == 1);
    // The frame occupies the medium for one slot time, not for 576 bit times.
    CHECK(tx[0].second - tx[0].first == bit_time(kGigabitMinFrameSize, kRate1G));
    // The payload still arrives unchanged.
    const auto* rx = llc_of(p.s.n(), p.b.mac_if);
    REQUIRE(rx->received().size() == 1);
    CHECK(rx->received()[0].bits == 368);
}

TEST_CASE("frame bursting sends the following frames one interframe gap apart", "[burst]") {
    GigPair p(/*bursting=*/true);
    set_injector(p.s.n(), p.a.mac_if, 368, 1, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(p.s.n(), p.a.mac_if, t0, 3);
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(2.0)));

    const auto tx = transmissions(p.s.n(), p.a.port.tx);
    REQUIRE(tx.size() == 3);
    const SimTime ifg = bit_time(kIfsSize, kRate1G);
    const SimTime extended = bit_time(kGigabitMinFrameSize, kRate1G);
    const SimTime plain = bit_time(kMinFrameTotal, kRate1G);
    // The first frame carries the carrier extension, the ones inside the burst do not and follow
    // exactly one interframe gap after the previous one.
    CHECK(tx[0].second - tx[0].first == extended);
    CHECK(tx[1].first == tx[0].second + ifg);
    CHECK(tx[1].second - tx[1].first == plain);
    CHECK(tx[2].first == tx[1].second + ifg);
    CHECK(tx[2].second - tx[2].first == plain);
    // The burst statistics are written once per burst.
    const auto onoff = stat(p.s.n(), p.a.mac, "Ethernet.Burst ON/OFF");
    REQUIRE(onoff.size() == 3);  // 0 at init, 1 when the burst starts, 0 when it ends
    CHECK(onoff[0].value == 0.0);
    CHECK(onoff[1].value == 1.0);
    CHECK(onoff[2].value == 0.0);
    const auto size = stat(p.s.n(), p.a.mac, "Ethernet.Burst Size (packets)");
    REQUIRE(size.size() == 1);
    CHECK(size[0].value == 3.0);
    const auto duration = stat(p.s.n(), p.a.mac, "Ethernet.Burst Duration (sec)");
    REQUIRE(duration.size() == 1);
    CHECK(duration[0].value == (tx[2].second - tx[0].first).seconds());
    CHECK(duration[0].value < bit_time(kBurstLengthBits, kRate1G).seconds());
    CHECK(llc_of(p.s.n(), p.b.mac_if)->received().size() == 3);
}

TEST_CASE("without frame bursting every short gigabit frame is extended", "[burst]") {
    GigPair p(/*bursting=*/false);
    set_injector(p.s.n(), p.a.mac_if, 368, 1, kProtoIp);
    inject(p.s.n(), p.a.mac_if, SimTime::from_seconds(1.0), 3);
    REQUIRE(p.s.n().run_until(SimTime::from_seconds(2.0)));
    const auto tx = transmissions(p.s.n(), p.a.port.tx);
    REQUIRE(tx.size() == 3);
    const SimTime extended = bit_time(kGigabitMinFrameSize, kRate1G);
    for (const auto& t : tx) CHECK(t.second - t.first == extended);
    CHECK(stat(p.s.n(), p.a.mac, "Ethernet.Burst Size (packets)").empty());
    CHECK(llc_of(p.s.n(), p.b.mac_if)->received().size() == 3);
}

TEST_CASE("a heavily contended hub retransmits within the attempt limit", "[burst][collision]") {
    // Thirty-two half-duplex stations with minimum-size frames all start at the same instant:
    // the medium collides constantly, yet the truncated binary exponential backoff resolves
    // every frame well inside the 16 attempts (which is why no scenario in this suite reaches
    // the excessive-collision branch; see the module's open issues).
    const int stations = 32;
    Scenario s(3);
    auto hub = s.build->add_hub("hub", stations);
    std::vector<StationNode> st;
    for (int i = 0; i < stations; ++i) {
        st.push_back(add_test_station(s, std::string("S") + std::to_string(i), false));
        LinkSpec spec;
        spec.rate = kRate10M;
        spec.delay = us(2);
        s.build->connect(hub.ports[static_cast<std::size_t>(i)], st.back().port, spec);
    }
    for (int i = 0; i < stations; ++i) {
        set_injector(s.n(), st[static_cast<std::size_t>(i)].mac_if, 368, (i + 1) % stations, kProtoIp);
        inject(s.n(), st[static_cast<std::size_t>(i)].mac_if, SimTime{}, 120);
    }
    REQUIRE(s.n().run_until(SimTime::from_seconds(0.1)));
    double collisions = 0;
    double max_attempts = 0;
    std::size_t retransmitted = 0;
    for (const auto& x : st) {
        collisions += stat_sum(s.n(), x.mac, "Ethernet.Collision Count");
        for (const auto& sm : stat(s.n(), x.mac, "Ethernet.Transmission Attempts")) {
            if (sm.value > max_attempts) max_attempts = sm.value;
            if (sm.value > 1.0) ++retransmitted;
        }
        // The backoff window never exceeds 2^10, whatever the collision history.
        CHECK(mac_of(s.n(), x.mac)->max_backoff() <= 1024);
    }
    CHECK(collisions > 100);
    CHECK(retransmitted > 0);
    CHECK(max_attempts > 1.0);
    CHECK(max_attempts <= static_cast<double>(kAttemptLimit));
    // The hub counted every collision twice, once for each station involved.
    CHECK(stat_sum(s.n(), hub.hub, "Ethernet.Collision Count") >= collisions);
    // No frame was lost: every successful transmission is accounted for by a reception, except
    // for the frames still on the medium when the run was cut off (at most one per station).
    std::size_t sent = 0, received = 0;
    for (const auto& x : st) {
        sent += stat(s.n(), x.mac, "Ethernet.Transmission Attempts").size();
        received += llc_of(s.n(), x.mac_if)->received().size();
    }
    CHECK(received <= sent);
    CHECK(sent - received <= static_cast<std::size_t>(stations));
}

TEST_CASE("the generic station stack generates and sinks traffic", "[station]") {
    // source -> mac_if -> MAC -> transceivers, and back up into the sink.
    Scenario s(5);
    StationOptions opt;
    opt.interarrival = "constant (0.01)";
    opt.packet_size = "constant (1000)";
    opt.start_time = 1.0;
    auto a = s.build->add_station("A", opt);
    auto b = s.build->add_station("B", opt);
    LinkSpec spec;
    spec.rate = kRate100M;
    spec.delay = us(1);
    s.build->connect(a.port, b.port, spec);
    // 100 packets per station: at t = 1.0, 1.01, ... 1.99.
    REQUIRE(s.n().run_until(SimTime::from_seconds(1.995)));

    // Both interfaces picked destinations out of the address pool and the frames arrived.
    auto* if_a = proc_of<MacInterface>(s.n(), a.mac_if);
    auto* if_b = proc_of<MacInterface>(s.n(), b.mac_if);
    REQUIRE(if_a != nullptr);
    REQUIRE(if_b != nullptr);
    CHECK(if_a->sent() == 100);  // 1.0 s of traffic at 100 packets/s
    CHECK(if_b->sent() == 100);
    CHECK(if_a->received() == 100);
    CHECK(if_b->received() == 100);
    // The sink has two states and destroys the packet in `DISCARD`'s *exit* executive, so it
    // reads each packet one arrival late and holds the last one to the end of the run. Of the
    // 100 arrivals, the first enters `Init` (a process starts on its first interrupt), the
    // second leaves it, and every later one destroys its predecessor: 98 packets.
    auto* sink_a = proc_of<EthSink>(s.n(), a.sink);
    REQUIRE(sink_a != nullptr);
    CHECK(sink_a->received() == 98);
    CHECK(sink_a->bits() == 98 * 1000);
    // A station never picks its own address as the destination. The sums are taken over the
    // half-open run window, because the station MAC closes its rate statistics at `t = duration`
    // with the ordinary update pattern and that pattern carries a 1.0 on the packet counters
    // (issue E-V8 in sim/docs/ethernet.md, and the tests in test_stat_shape.cpp). Every
    // measurement window in sim/validation is half-open at the top for the same reason.
    const SimTime run_end = SimTime::from_seconds(1.995);
    auto offered = [&](ObjId mod, std::string_view name) {
        double total = 0;
        for (const auto& sm : stat(s.n(), mod, name))
            if (sm.time < run_end) total += sm.value;
        return total;
    };
    CHECK(offered(a.mac, "Ethernet.Load (packets)") == 100.0);
    CHECK(offered(b.mac, "Ethernet.Traffic Received (packets)") == 100.0);
}

TEST_CASE("splitting a gigabit half-duplex pair across partitions is refused",
          "[determinism]") {
    // A 1 Gbps half-duplex MAC reads the frame-burst status out of its neighbour's state cell,
    // which is shared memory like the hub's deference cells: the two must share a partition.
    Scenario s(1, 2, 1);
    StationOptions opt;
    opt.full_duplex = false;
    opt.with_traffic_stack = false;
    opt.higher_model = "eth_test_llc";
    auto a = s.build->add_station("G0", opt, 0);
    auto b = s.build->add_station("G1", opt, 1);  // wrong partition
    LinkSpec spec;
    spec.rate = kRate1G;
    spec.delay = us(1);
    s.build->connect(a.port, b.port, spec);
    (void)s.n().run_until(SimTime::from_seconds(0.01));
    CHECK(s.n().sim_ended());
    CHECK(s.n().end_message().find("different partitions") != std::string::npos);
}
