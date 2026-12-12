// Point-to-point links: exact timing, channel occupancy, BER statistics, formats, statwires.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>

#include "netlab/packet/format.hpp"
#include "test_helpers.hpp"

using namespace nmtest;
using Catch::Matchers::WithinRel;
using behaviours::PeriodicSource;
using behaviours::Sink;

namespace {
// Emits one packet of each given size at `start`, all at once.
class BurstSource : public ProcessBehaviour {
public:
    BurstSource(SimTime start, std::vector<std::uint64_t> sizes, std::shared_ptr<const packet::Format> fmt = nullptr)
        : start_(start), sizes_(std::move(sizes)), fmt_(std::move(fmt)) {}
    void begin(ModuleContext& c) override { c.schedule_self(start_, 1); }
    void on_self(ModuleContext& c, std::uint32_t, std::uint64_t) override {
        for (auto s : sizes_) {
            packet::Packet pk = fmt_ ? packet::Packet::create(c.ids(), c.now(), fmt_) : packet::Packet::abstract(c.ids(), c.now(), s);
            if (fmt_) pk.set_abstract_size(s);
            REQUIRE(c.send(0, std::move(pk)));
        }
    }

private:
    SimTime start_;
    std::vector<std::uint64_t> sizes_;
    std::shared_ptr<const packet::Format> fmt_;
};
}  // namespace

TEST_CASE("ptp transfer time = txdel + propdel exactly; occupancy serialises the channel", "[ptp]") {
    Network net(1);
    auto a = add_ptp_host(net, "A", std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(1), 8000, 3),
                          std::make_unique<Sink>());
    auto b = add_ptp_host(net, "B", std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(1), 8000, 0),
                          std::make_unique<Recorder>());
    // Give B's source nothing to do: count 0 means unlimited, so replace it with an empty link direction instead.
    LinkAttrs la;
    la.data_rate_bps = 1e6;  // 8000 bits -> 8 ms
    la.delay = SimTime::from_ms(2);
    REQUIRE(net.add_ptp_link("l", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la, /*duplex=*/false));
    net.request_vectors("B.sink", "*");
    REQUIRE(run_network(net, SimTime::from_ms(100)));
    // The recorder is B's sink module.
    // Arrivals: 1+8+2 = 11 ms; second packet queued at 2 ms, starts at 9 ms, arrives 19 ms; third 27 ms.
    const auto& tx = net.tx_channel(a.node, a.tx, 0);
    REQUIRE(tx.packets_sent == 3);
    REQUIRE(tx.bits_sent == 24000);
    const auto& rx = net.rx_channel(b.node, b.rx, 0);
    REQUIRE(rx.packets_received == 3);
    REQUIRE(rx.packets_accepted == 3);
    auto* s = net.stats().find("l", "point-to-point.throughput (bits/sec)");
    REQUIRE(s != nullptr);
    REQUIRE_THAT(s->scalar(net.run_start(), net.run_end()), WithinRel(24000.0 / 0.1, 1e-12));
    auto* util = net.stats().find("A.tx.channel [0]", "point-to-point transmitter.utilization");
    REQUIRE(util != nullptr);
    REQUIRE_THAT(util->scalar(net.run_start(), net.run_end()), WithinRel(24.0, 1e-9));  // 24 ms busy of 100 ms, percent
}

// Issue N-V2 in sim/docs/netmodel.md. `queuing delay (sec)` is the interval from a packet
// reaching the transmitter to its LAST bit leaving - its wait PLUS its own transmission time -
// and the sample is written at that last-bit instant, not when transmission begins. Both halves
// of that are the reference's behaviour and both were measured there (the definition packet by
// packet to 1.8e-15 s over 30 406 packets at rho = 0.8 with a random packet size, the write
// instant to 0 s exactly). The scenario below is the one above: three 8000-bit packets handed to
// a 1 Mbit/s transmitter at 1, 2 and 3 ms, so the queue is occupied, every packet's own service
// time is the same 8 ms, and wait and service are separately visible in each sample.
TEST_CASE("ptp queuing delay = wait + this packet's own transmission time, written at its last bit", "[ptp][nv2]") {
    Network net(1);
    auto a = add_ptp_host(net, "A", std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(1), 8000, 3),
                          std::make_unique<Sink>());
    auto b = add_ptp_host(net, "B", std::make_unique<Sink>(), std::make_unique<Recorder>());
    LinkAttrs la;
    la.data_rate_bps = 1e6;  // 8000 bits -> 8 ms
    la.delay = SimTime::from_ms(2);
    REQUIRE(net.add_ptp_link("l", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la, /*duplex=*/false));
    net.request_vectors("l", "*");
    net.request_vectors("A.tx.channel [0]", "*");
    REQUIRE(run_network(net, SimTime::from_ms(100)));

    // Transmissions: 1->9, 9->17, 17->25 ms; the packets reached the transmitter at 1, 2, 3 ms.
    // So the three samples are 8, 15 and 22 ms, written at 9, 17 and 25 ms. Under the OLD
    // definition they were 0, 7 and 14 ms written at 1, 9 and 17 ms - every value and every
    // instant moves, which is what makes this test the pin on the decision rather than on a
    // number.
    const std::vector<std::pair<std::int64_t, std::int64_t>> want = {{9, 8}, {17, 15}, {25, 22}};
    for (const char* owner : {"l", "A.tx.channel [0]"}) {
        const std::string name = std::string(owner) == "l" ? "point-to-point.queuing delay (sec)"
                                                           : "point-to-point transmitter.queuing delay (sec)";
        auto* qd = net.stats().find(owner, name);
        REQUIRE(qd != nullptr);
        REQUIRE(qd->count() == 3);
        const auto& s = qd->series();
        REQUIRE(s.size() == want.size());
        for (std::size_t i = 0; i < want.size(); ++i) {
            CHECK(s[i].first.ps() == want[i].first * 1'000'000'000);
            CHECK_THAT(s[i].second, WithinRel(static_cast<double>(want[i].second) * 1e-3, 1e-12));
        }
        // The service term is not merely right on average: every sample exceeds the wait by this
        // packet's own 8 ms, and the smallest sample is the service time of the packet that did
        // not wait at all.
        CHECK_THAT(qd->samples().min(), WithinRel(0.008, 1e-12));
        CHECK_THAT(qd->samples().max(), WithinRel(0.022, 1e-12));
    }
    // The control that separates the three candidate definitions from each other. With EQUAL
    // packet sizes "wait + own service" and "wait + the PREVIOUS packet's service" agree on every
    // sample but the first, which is why the measurement that settled this needed a random packet
    // size. Here the sizes differ: 4000, 8000 and 2000 bits all handed in at t = 1 ms, so the
    // transmissions are 1->5, 5->13 and 13->15 ms and the three candidates are three different
    // series.
    //   wait + own service      : 4, 12, 14 ms  (ours now, and the reference's)
    //   wait + previous service : 4,  8, 20 ms
    //   wait alone              : 0,  4, 12 ms  (ours before)
    Network net2(1);
    auto c = add_ptp_host(net2, "A",
                          std::make_unique<BurstSource>(SimTime::from_ms(1), std::vector<std::uint64_t>{4000, 8000, 2000}),
                          std::make_unique<Sink>());
    auto d = add_ptp_host(net2, "B", std::make_unique<Sink>(), std::make_unique<Recorder>());
    REQUIRE(net2.add_ptp_link("l", Endpoint{c.node, c.tx, c.rx}, Endpoint{d.node, d.tx, d.rx}, la, /*duplex=*/false));
    net2.request_vectors("l", "*");
    REQUIRE(run_network(net2, SimTime::from_ms(100)));
    auto* qd2 = net2.stats().find("l", "point-to-point.queuing delay (sec)");
    REQUIRE(qd2 != nullptr);
    const std::vector<std::pair<std::int64_t, std::int64_t>> want2 = {{5, 4}, {13, 12}, {15, 14}};
    const auto& s2 = qd2->series();
    REQUIRE(s2.size() == want2.size());
    for (std::size_t i = 0; i < want2.size(); ++i) {
        CHECK(s2[i].first.ps() == want2[i].first * 1'000'000'000);
        CHECK_THAT(s2[i].second, WithinRel(static_cast<double>(want2[i].second) * 1e-3, 1e-12));
    }
}

TEST_CASE("ptp arrival instants are exact in ps", "[ptp]") {
    Network net(3);
    auto a = add_ptp_host(net, "A", std::make_unique<BurstSource>(SimTime::from_us(5), std::vector<std::uint64_t>{1000, 1, 12000}),
                          std::make_unique<Sink>());
    auto b = add_ptp_host(net, "B", std::make_unique<Sink>(), std::make_unique<Recorder>());
    LinkAttrs la;
    la.data_rate_bps = 1'544'000;  // T1
    la.delay = SimTime::from_ps(123'456'789);
    REQUIRE(net.add_ptp_link("t1", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la));
    net.enable_trace(true);
    REQUIRE(run_network(net, SimTime::from_seconds(1)));
    // Expected: txdel(1000) = 647668393.782 ps -> 647668394; txdel(1) = 647668.39 -> 647668; txdel(12000) = 7772020725.39 -> 7772020725
    const std::int64_t t0 = 5'000'000, pd = 123'456'789;
    const std::int64_t d1 = 647'668'394, d2 = 647'668, d3 = 7'772'020'725;
    std::vector<SimTime> arrivals;
    for (const auto& r : net.trace(b.node))
        if (r.what.starts_with("rx accept")) arrivals.push_back(r.time);
    REQUIRE(arrivals.size() == 3);
    REQUIRE(arrivals[0].ps() == t0 + d1 + pd);
    REQUIRE(arrivals[1].ps() == t0 + d1 + d2 + pd);
    REQUIRE(arrivals[2].ps() == t0 + d1 + d2 + d3 + pd);
    // the merged trace is ordered by time
    auto merged = net.merged_trace();
    for (std::size_t i = 1; i < merged.size(); ++i) REQUIRE(merged[i - 1].time <= merged[i].time);
}

TEST_CASE("BER error stage statistics match the binomial expectation", "[ptp][ber]") {
    // 200 packets x 10000 bits at BER 1e-3: expected 2000 errors, sigma = sqrt(2e6 * 1e-3 * 0.999) = 44.7.
    // Tolerance 4 sigma (false failure probability ~6e-5 for one seed; the seed is fixed so the test is deterministic).
    Network net(2024);
    auto a = add_ptp_host(net, "A", std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_us(100), 10000, 200), std::make_unique<Sink>());
    auto b = add_ptp_host(net, "B", std::make_unique<Sink>(), std::make_unique<Sink>(), {}, 0.0, /*ecc=*/1.0);
    LinkAttrs la;
    la.data_rate_bps = 1e8;
    la.delay = SimTime::from_us(1);
    la.ber = 1e-3;
    REQUIRE(net.add_ptp_link("l", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la));
    REQUIRE(run_network(net, SimTime::from_ms(50)));
    const auto& rx = net.rx_channel(b.node, b.rx, 0);
    REQUIRE(rx.packets_received == 200);
    REQUIRE(rx.packets_accepted == 200);  // threshold 1.0 accepts everything
    const double expected = 2000.0, sigma = std::sqrt(2e6 * 1e-3 * (1 - 1e-3));
    REQUIRE(std::abs(static_cast<double>(rx.bit_errors) - expected) < 4 * sigma);
    auto* ber = net.stats().find("l", "low-level point-to-point.bit error rate");  // no direction suffix (kernel naming)
    REQUIRE(ber != nullptr);
    REQUIRE(ber->count() == 200);
    REQUIRE_THAT(ber->samples().mean(), WithinRel(static_cast<double>(rx.bit_errors) / 2e6, 1e-9));
    auto* epp = net.stats().find("B.rx.channel [0]", "point-to-point receiver.bit errors per packet");
    REQUIRE(epp != nullptr);
    REQUIRE_THAT(epp->sum(), WithinRel(static_cast<double>(rx.bit_errors), 1e-12));
}

TEST_CASE("ecc threshold 0 rejects errored packets; loss ratio statistic", "[ptp][ber]") {
    Network net(5);
    auto a = add_ptp_host(net, "A", std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_us(100), 10000, 200), std::make_unique<Sink>());
    auto b = add_ptp_host(net, "B", std::make_unique<Sink>(), std::make_unique<Sink>());
    LinkAttrs la;
    la.data_rate_bps = 1e8;
    la.delay = SimTime::from_us(1);
    la.ber = 1e-3;
    REQUIRE(net.add_ptp_link("l", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la));
    REQUIRE(run_network(net, SimTime::from_ms(50)));
    const auto& rx = net.rx_channel(b.node, b.rx, 0);
    // P(no error) = (1-1e-3)^10000 = 4.5e-5: essentially everything is rejected.
    REQUIRE(rx.packets_rejected >= 195);
    REQUIRE(rx.packets_accepted + rx.packets_rejected == 200);
    auto* loss = net.stats().find("l", "low-level point-to-point.packet loss ratio");
    REQUIRE(loss != nullptr);
    REQUIRE_THAT(loss->samples().mean(), WithinRel(static_cast<double>(rx.packets_rejected) / 200.0, 1e-12));
    // no errors with BER 0
    Network net2(5);
    auto a2 = add_ptp_host(net2, "A", std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_us(100), 10000, 50), std::make_unique<Sink>());
    auto b2 = add_ptp_host(net2, "B", std::make_unique<Sink>(), std::make_unique<Sink>());
    la.ber = 0.0;
    REQUIRE(net2.add_ptp_link("l", Endpoint{a2.node, a2.tx, a2.rx}, Endpoint{b2.node, b2.tx, b2.rx}, la));
    REQUIRE(run_network(net2, SimTime::from_ms(50)));
    REQUIRE(net2.rx_channel(b2.node, b2.rx, 0).packets_accepted == 50);
    REQUIRE(net2.rx_channel(b2.node, b2.rx, 0).bit_errors == 0);
}

TEST_CASE("multiple channels per transmitter are independent", "[ptp]") {
    Network net(9);
    const auto na = *net.add_node("A");
    auto s0 = *net.add_processor(na, "s0", std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_ms(1), 8000, 2));
    auto s1 = *net.add_processor(na, "s1", std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_ms(1), 8000, 2));
    TxChannelAttrs ta;
    ta.data_rate_bps = 1e6;
    auto tx = *net.add_transmitter(na, "tx", LinkKind::PointToPoint, {ta, ta});
    auto rxa = *net.add_receiver(na, "rx", LinkKind::PointToPoint, {RxChannelAttrs{}, RxChannelAttrs{}});
    REQUIRE(net.add_stream(na, StreamSpec{s0, 0, tx, 0}));
    REQUIRE(net.add_stream(na, StreamSpec{s1, 0, tx, 1}));
    const auto nb = *net.add_node("B");
    auto txb = *net.add_transmitter(nb, "tx", LinkKind::PointToPoint, {ta, ta});
    auto rxb = *net.add_receiver(nb, "rx", LinkKind::PointToPoint, {RxChannelAttrs{}, RxChannelAttrs{}});
    auto rec0 = std::make_unique<Recorder>();
    auto rec1 = std::make_unique<Recorder>();
    auto* r0 = rec0.get();
    auto* r1 = rec1.get();
    auto k0 = *net.add_processor(nb, "k0", std::move(rec0));
    auto k1 = *net.add_processor(nb, "k1", std::move(rec1));
    REQUIRE(net.add_stream(nb, StreamSpec{rxb, 0, k0, 0}));
    REQUIRE(net.add_stream(nb, StreamSpec{rxb, 1, k1, 0}));
    LinkAttrs la;
    la.delay = SimTime::from_ms(1);
    REQUIRE(net.add_ptp_link("l", Endpoint{na, tx, rxa}, Endpoint{nb, txb, rxb}, la));
    REQUIRE(run_network(net, SimTime::from_ms(100)));
    REQUIRE(r0->arrivals.size() == 2);
    REQUIRE(r1->arrivals.size() == 2);
    REQUIRE(r0->arrivals == r1->arrivals);  // channels do not block each other
    REQUIRE(r0->arrivals[0] == SimTime::from_ms(9));
    REQUIRE(r0->arrivals[1] == SimTime::from_ms(17));
    // channel count mismatch is rejected
    Network bad(1);
    auto n1 = *bad.add_node("x");
    auto n2 = *bad.add_node("y");
    auto t1 = *bad.add_transmitter(n1, "tx", LinkKind::PointToPoint, {ta, ta});
    auto r2 = *bad.add_receiver(n2, "rx", LinkKind::PointToPoint, {RxChannelAttrs{}});
    REQUIRE_FALSE(bad.add_ptp_link("l", Endpoint{n1, t1, kNone}, Endpoint{n2, kNone, r2}, la, false));
}

TEST_CASE("transmitter drops packets whose format the channel or link does not support", "[ptp]") {
    packet::FormatRegistry reg;
    auto fx = *reg.add(packet::FormatDef{"fx", {}});
    auto fy = *reg.add(packet::FormatDef{"fy", {}});
    Network net(4);
    const auto na = *net.add_node("A");
    auto sx = *net.add_processor(na, "sx", std::make_unique<BurstSource>(SimTime{}, std::vector<std::uint64_t>{100, 200}, fx));
    auto sy = *net.add_processor(na, "sy", std::make_unique<BurstSource>(SimTime::from_ms(1), std::vector<std::uint64_t>{300}, fy));
    auto fwd = *net.add_processor(na, "mux", std::make_unique<behaviours::Forwarder>(0));
    TxChannelAttrs ta;
    ta.data_rate_bps = 1e6;
    ta.packet_formats = {"fx"};
    auto tx = *net.add_transmitter(na, "tx", LinkKind::PointToPoint, {ta});
    REQUIRE(net.add_stream(na, StreamSpec{sx, 0, fwd, 0}));
    REQUIRE(net.add_stream(na, StreamSpec{sy, 0, fwd, 1}));
    REQUIRE(net.add_stream(na, StreamSpec{fwd, 0, tx, 0}));
    const auto nb = *net.add_node("B");
    auto rx = *net.add_receiver(nb, "rx", LinkKind::PointToPoint, {RxChannelAttrs{}});
    auto rec = std::make_unique<Recorder>();
    auto* rp = rec.get();
    auto k = *net.add_processor(nb, "k", std::move(rec));
    REQUIRE(net.add_stream(nb, StreamSpec{rx, 0, k, 0}));
    LinkAttrs la;
    la.delay = SimTime::from_us(10);
    REQUIRE(net.add_ptp_link("l", Endpoint{na, tx, kNone}, Endpoint{nb, kNone, rx}, la, false));
    REQUIRE(run_network(net, SimTime::from_ms(10)));
    REQUIRE(rp->arrivals.size() == 2);
    REQUIRE(net.tx_channel(na, tx, 0).packets_dropped == 1);
    REQUIRE(net.tx_channel(na, tx, 0).packets_sent == 2);
}

TEST_CASE("statwires deliver transmitter busy transitions to a processor", "[ptp][statwire]") {
    Network net(11);
    const auto na = *net.add_node("A");
    auto src = *net.add_processor(na, "src", std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(5), 1000, 2));
    auto rec = std::make_unique<Recorder>();
    auto* rp = rec.get();
    auto mac = *net.add_processor(na, "mac", std::move(rec));
    TxChannelAttrs ta;
    ta.data_rate_bps = 1e6;  // 1 ms per packet
    auto tx = *net.add_transmitter(na, "tx", LinkKind::PointToPoint, {ta});
    REQUIRE(net.add_stream(na, StreamSpec{src, 0, tx, 0}));
    StatWireSpec w;
    w.src = tx;
    w.src_stat = "channel [0] point-to-point transmitter.busy";
    w.dst = mac;
    w.dst_stat = "tx busy";
    REQUIRE(net.add_statwire(na, w));
    StatWireSpec w2 = w;
    w2.dst_index = 7;
    REQUIRE(net.add_statwire(na, w2));
    const auto nb = *net.add_node("B");
    auto rx = *net.add_receiver(nb, "rx", LinkKind::PointToPoint, {RxChannelAttrs{}});
    LinkAttrs la;
    la.delay = SimTime::from_us(10);
    REQUIRE(net.add_ptp_link("l", Endpoint{na, tx, kNone}, Endpoint{nb, kNone, rx}, la, false));
    REQUIRE(run_network(net, SimTime::from_ms(50)));
    REQUIRE(rp->wires.size() == 8);  // 2 transmissions x (1,0) x 2 wires
    std::vector<Recorder::Sample> w0, w7;
    for (const auto& s : rp->wires) (s.wire == 0 ? w0 : w7).push_back(s);
    REQUIRE(w0.size() == 4);
    REQUIRE(w7.size() == 4);
    REQUIRE(w0[0].value == 1.0);
    REQUIRE(w0[0].time == SimTime::from_ms(1));
    REQUIRE(w0[1].value == 0.0);
    REQUIRE(w0[1].time == SimTime::from_ms(2));
    REQUIRE(w0[2].time == SimTime::from_ms(6));
    REQUIRE(w0[3].time == SimTime::from_ms(7));
    // the destination must be a processor
    StatWireSpec bad = w;
    bad.dst = tx;
    REQUIRE_FALSE(net.add_statwire(na, bad));  // also: network already attached
}

TEST_CASE("topology validation errors", "[ptp]") {
    Network net(1);
    const auto na = *net.add_node("A");
    const auto nb = *net.add_node("B");
    TxChannelAttrs ta;
    auto tx = *net.add_transmitter(na, "tx", LinkKind::PointToPoint, {ta});
    auto rx = *net.add_receiver(nb, "rx", LinkKind::Bus, {RxChannelAttrs{}});
    auto p = *net.add_processor(na, "p", std::make_unique<Sink>());
    REQUIRE_FALSE(net.add_processor(na, "p", std::make_unique<Sink>()));  // duplicate
    REQUIRE_FALSE(net.add_transmitter(na, "t0", LinkKind::PointToPoint, {}));  // no channels
    REQUIRE_FALSE(net.add_ptp_link("l", Endpoint{na, tx, kNone}, Endpoint{nb, kNone, rx}, LinkAttrs{}, false));  // kind mismatch
    REQUIRE_FALSE(net.add_ptp_link("l", Endpoint{na, tx, kNone}, Endpoint{na, kNone, rx}, LinkAttrs{}, false));  // same node
    REQUIRE_FALSE(net.add_stream(na, StreamSpec{tx, 0, p, 0}));  // stream leaving a transmitter
    REQUIRE_FALSE(net.add_stream(na, StreamSpec{p, 0, tx, 3}));  // channel index out of range
    REQUIRE(net.add_stream(na, StreamSpec{p, 0, tx, 0}));
    REQUIRE_FALSE(net.add_stream(na, StreamSpec{p, 0, tx, 0}));  // duplicate output stream
    LinkAttrs bad;
    bad.ber = 2.0;
    auto rx2 = *net.add_receiver(nb, "rx2", LinkKind::PointToPoint, {RxChannelAttrs{}});
    REQUIRE_FALSE(net.add_ptp_link("l", Endpoint{na, tx, kNone}, Endpoint{nb, kNone, rx2}, bad, false));
    REQUIRE(net.add_ptp_link("l", Endpoint{na, tx, kNone}, Endpoint{nb, kNone, rx2}, LinkAttrs{}, false));
    REQUIRE_FALSE(net.add_ptp_link("l2", Endpoint{na, tx, kNone}, Endpoint{nb, kNone, rx2}, LinkAttrs{}, false));  // already connected
    REQUIRE(net.find_link("l").has_value());
    REQUIRE(net.find_node("B") == nb);
    REQUIRE(net.find_module(na, "tx") == tx);
    REQUIRE_FALSE(net.find_module(na, "zz").has_value());
}

TEST_CASE("parallel links between one node pair declare the smallest delay as lookahead", "[ptp][partition]") {
    // Two simplex links A -> B: 'fast' (1 ms, added first) and 'slow' (5 ms). Split A and B into two
    // partitions: the kernel must get the 1 ms lookahead, otherwise sends over 'fast' violate it.
    Network net(77);
    const auto na = *net.add_node("A");
    const auto nb = *net.add_node("B");
    auto s_fast = *net.add_processor(na, "s_fast", std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(10), 800, 3));
    auto s_slow = *net.add_processor(na, "s_slow", std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(10), 800, 3));
    TxChannelAttrs ta;
    ta.data_rate_bps = 1e6;
    auto tx_fast = *net.add_transmitter(na, "tx_fast", LinkKind::PointToPoint, {ta});
    auto tx_slow = *net.add_transmitter(na, "tx_slow", LinkKind::PointToPoint, {ta});
    REQUIRE(net.add_stream(na, StreamSpec{s_fast, 0, tx_fast, 0}));
    REQUIRE(net.add_stream(na, StreamSpec{s_slow, 0, tx_slow, 0}));
    auto rx_fast = *net.add_receiver(nb, "rx_fast", LinkKind::PointToPoint, {RxChannelAttrs{}});
    auto rx_slow = *net.add_receiver(nb, "rx_slow", LinkKind::PointToPoint, {RxChannelAttrs{}});
    auto rec_fast = std::make_unique<Recorder>();
    auto rec_slow = std::make_unique<Recorder>();
    auto* rf = rec_fast.get();
    auto* rs = rec_slow.get();
    auto k_fast = *net.add_processor(nb, "k_fast", std::move(rec_fast));
    auto k_slow = *net.add_processor(nb, "k_slow", std::move(rec_slow));
    REQUIRE(net.add_stream(nb, StreamSpec{rx_fast, 0, k_fast, 0}));
    REQUIRE(net.add_stream(nb, StreamSpec{rx_slow, 0, k_slow, 0}));
    LinkAttrs fast, slow;
    fast.delay = SimTime::from_ms(1);
    slow.delay = SimTime::from_ms(5);
    REQUIRE(net.add_ptp_link("fast", Endpoint{na, tx_fast, kNone}, Endpoint{nb, kNone, rx_fast}, fast, false));
    REQUIRE(net.add_ptp_link("slow", Endpoint{na, tx_slow, kNone}, Endpoint{nb, kNone, rx_slow}, slow, false));

    auto part = partition_network(net, 2);
    REQUIRE(part[na] != part[nb]);
    kernel::Simulation sim(kernel::Config{2, 2});
    REQUIRE(net.attach(sim, part));
    REQUIRE(sim.min_cross_lookahead() == SimTime::from_ms(1));  // the smaller of the two, whatever the insertion order
    REQUIRE(net.run(sim, SimTime::from_ms(100)));
    REQUIRE(rf->arrivals.size() == 3);
    REQUIRE(rs->arrivals.size() == 3);
    REQUIRE(rf->arrivals[0] == SimTime::from_ms(1) + SimTime::from_us(800) + SimTime::from_ms(1));
    REQUIRE(rs->arrivals[0] == SimTime::from_ms(1) + SimTime::from_us(800) + SimTime::from_ms(5));
}

TEST_CASE("duplicate or empty node names are rejected", "[ptp]") {
    Network net(1);
    REQUIRE(net.add_node("A"));
    auto dup = net.add_node("A");
    REQUIRE_FALSE(dup);
    REQUIRE(dup.error().code == Errc::Duplicate);
    REQUIRE(net.add_node("B"));
    REQUIRE(net.node_count() == 2);
    REQUIRE_FALSE(net.add_node(""));
    auto part = partition_network(net, 1);
    kernel::Simulation sim(kernel::Config{1, 1});
    REQUIRE(net.attach(sim, part));
    REQUIRE_FALSE(net.add_node("C"));  // attached
}

TEST_CASE("statistic owner collisions from dotted names are refused at attach", "[ptp][statistics]") {
    // "N" + module "a.b" and "N.a" + module "b" render to the same owner string "N.a.b".
    {
        Network net(1);
        auto n1 = *net.add_node("N");
        auto n2 = *net.add_node("N.a");
        TxChannelAttrs ta;
        REQUIRE(net.add_transmitter(n1, "a.b", LinkKind::PointToPoint, {ta}));
        REQUIRE(net.add_transmitter(n2, "b", LinkKind::PointToPoint, {ta}));
        auto part = partition_network(net, 1);
        kernel::Simulation sim(kernel::Config{1, 1});
        auto r = net.attach(sim, part);
        REQUIRE_FALSE(r);
        REQUIRE(r.error().code == Errc::Duplicate);
    }
    {
        Network net(1);
        auto n1 = *net.add_node("N");
        auto n2 = *net.add_node("N.a");
        REQUIRE(net.add_processor(n1, "a.b", std::make_unique<Sink>()));  // both Sinks register the same statistic names
        REQUIRE(net.add_processor(n2, "b", std::make_unique<Sink>()));
        auto part = partition_network(net, 1);
        kernel::Simulation sim(kernel::Config{1, 1});
        auto r = net.attach(sim, part);
        REQUIRE_FALSE(r);
        REQUIRE(r.error().code == Errc::Duplicate);
    }
}

TEST_CASE("pipeline setters refuse empty stages, wrong links and changes after attach", "[ptp][pipeline]") {
    Network net(3);
    auto a = add_ptp_host(net, "A", std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_ms(1), 800, 2), std::make_unique<Sink>());
    auto b = add_ptp_host(net, "B", std::make_unique<Sink>(), std::make_unique<Sink>());
    LinkAttrs la;
    la.delay = SimTime::from_us(10);
    auto l = *net.add_ptp_link("l", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la);
    auto bus = *net.add_bus("bus", LinkAttrs{});
    auto r = *net.add_node("R");
    TxChannelAttrs rt;
    rt.data_rate_bps = 1e6;
    auto rtx = *net.add_transmitter(r, "rtx", LinkKind::Radio, {rt});
    auto rp = *net.add_processor(r, "p", std::make_unique<Sink>());

    PtpPipeline no_error = default_ptp_pipeline();
    no_error.error = {};
    auto e = net.set_ptp_pipeline(l, no_error);
    REQUIRE_FALSE(e);
    REQUIRE(e.error().code == Errc::InvalidArgument);
    REQUIRE(net.set_ptp_pipeline(999, default_ptp_pipeline()).error().code == Errc::UnknownName);
    REQUIRE(net.set_bus_pipeline(l, default_bus_pipeline()).error().code == Errc::Topology);  // ptp link
    REQUIRE(net.set_ptp_pipeline(bus, default_ptp_pipeline()).error().code == Errc::Topology);  // bus
    BusPipeline no_coll = default_bus_pipeline();
    no_coll.coll = {};
    REQUIRE(net.set_bus_pipeline(bus, no_coll).error().code == Errc::InvalidArgument);
    RadioPipeline no_snr = default_radio_pipeline();
    no_snr.snr = {};
    REQUIRE(net.set_radio_pipeline(no_snr).error().code == Errc::InvalidArgument);
    REQUIRE(net.set_module_radio_pipeline(r, rtx, no_snr).error().code == Errc::InvalidArgument);
    REQUIRE(net.set_module_radio_pipeline(r, rp, default_radio_pipeline()).error().code == Errc::Topology);  // processor
    RadioPipeline no_group = default_radio_pipeline();
    no_group.rxgroup = {};  // optional stage
    REQUIRE(net.set_radio_pipeline(no_group));
    REQUIRE(net.set_ptp_pipeline(l, default_ptp_pipeline()));
    REQUIRE(net.set_bus_pipeline(bus, default_bus_pipeline()));
    REQUIRE(net.set_module_radio_pipeline(r, rtx, default_radio_pipeline()));

    auto part = partition_network(net, 1);
    kernel::Simulation sim(kernel::Config{1, 1});
    REQUIRE(net.attach(sim, part));
    REQUIRE(net.set_ptp_pipeline(l, default_ptp_pipeline()).error().code == Errc::InvalidArgument);
    REQUIRE(net.set_bus_pipeline(bus, default_bus_pipeline()).error().code == Errc::InvalidArgument);
    REQUIRE(net.set_radio_pipeline(default_radio_pipeline()).error().code == Errc::InvalidArgument);
    REQUIRE(net.set_module_radio_pipeline(r, rtx, default_radio_pipeline()).error().code == Errc::InvalidArgument);
    REQUIRE(net.run(sim, SimTime::from_ms(10)));
    REQUIRE(net.rx_channel(b.node, b.rx, 0).packets_accepted == 2);
}

TEST_CASE("packets handed to an unconnected transmitter are counted and traced as drops", "[ptp]") {
    Network net(4);
    const auto na = *net.add_node("A");
    auto src = *net.add_processor(na, "src", std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_ms(1), 800, 4));
    TxChannelAttrs ta;
    ta.data_rate_bps = 1e6;
    auto tx = *net.add_transmitter(na, "tx", LinkKind::PointToPoint, {ta});
    REQUIRE(net.add_stream(na, StreamSpec{src, 0, tx, 0}));
    auto bsrc = *net.add_processor(na, "bsrc", std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_ms(1), 800, 2));
    auto btx = *net.add_transmitter(na, "btx", LinkKind::Bus, {ta});
    REQUIRE(net.add_stream(na, StreamSpec{bsrc, 0, btx, 0}));
    net.enable_trace(true);
    REQUIRE(run_network(net, SimTime::from_ms(100)));
    REQUIRE(net.tx_channel(na, tx, 0).packets_sent == 0);
    REQUIRE(net.tx_channel(na, tx, 0).packets_dropped == 4);
    REQUIRE(net.tx_channel(na, btx, 0).packets_dropped == 2);
    std::size_t drops = 0;
    for (const auto& t : net.trace(na))
        if (t.what.starts_with("tx drop (unconnected)")) ++drops;
    REQUIRE(drops == 6);
}

TEST_CASE("run() is one-shot and name lookups use an index", "[ptp]") {
    Network net(5);
    auto a = add_ptp_host(net, "A", std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(1), 800, 2), std::make_unique<Sink>());
    auto b = add_ptp_host(net, "B", std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(1), 800, 2), std::make_unique<Sink>());
    LinkAttrs la;
    la.data_rate_bps = 1e6;
    la.delay = SimTime::from_us(10);
    la.ber = 1e-3;
    REQUIRE(net.add_ptp_link("l", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la));
    REQUIRE_FALSE(net.add_ptp_link("l", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la));  // duplicate name
    REQUIRE(net.find_node("A") == a.node);
    REQUIRE(net.find_node("B") == b.node);
    REQUIRE_FALSE(net.find_node("C").has_value());
    REQUIRE(net.find_link("l") == 0u);
    REQUIRE_FALSE(net.find_link("nope").has_value());
    auto part = partition_network(net, 1);
    kernel::Simulation sim(kernel::Config{1, 1});
    REQUIRE(net.attach(sim, part));
    REQUIRE(net.run(sim, SimTime::from_ms(50)));
    const auto* loss = net.stats().find("l", "low-level point-to-point.packet loss ratio");
    REQUIRE(loss != nullptr);
    REQUIRE(loss->count() == 4);
    // A second run would fold the per-direction shadows into the published statistic again.
    auto again = net.run(sim, SimTime::from_ms(100));
    REQUIRE_FALSE(again);
    REQUIRE(again.error().code == Errc::InvalidArgument);
    REQUIRE(loss->count() == 4);
}
