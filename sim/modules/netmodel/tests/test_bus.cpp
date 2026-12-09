// Bus links: taps, collisions, back-to-back transmissions, collision statistics.
#include <catch2/catch_test_macros.hpp>

#include "test_helpers.hpp"

using namespace nmtest;
using behaviours::PeriodicSource;
using behaviours::Sink;

namespace {
struct Station {
    NodeIndex node;
    ModuleIndex src, tx, rx, sink;
    Recorder* rec;
};

Station add_station(Network& net, const std::string& name, double x, std::unique_ptr<ProcessBehaviour> source) {
    Station s{};
    s.node = *net.add_node(name, Position{x, 0, 0});
    s.src = *net.add_processor(s.node, "src", std::move(source));
    TxChannelAttrs ta;
    ta.data_rate_bps = 1e6;  // 1000 bits = 1 ms
    s.tx = *net.add_transmitter(s.node, "tx", LinkKind::Bus, {ta});
    s.rx = *net.add_receiver(s.node, "rx", LinkKind::Bus, {RxChannelAttrs{}});
    auto rec = std::make_unique<Recorder>();
    s.rec = rec.get();
    s.sink = *net.add_processor(s.node, "sink", std::move(rec));
    REQUIRE(net.add_stream(s.node, StreamSpec{s.src, 0, s.tx, 0}));
    REQUIRE(net.add_stream(s.node, StreamSpec{s.rx, 0, s.sink, 0}));
    return s;
}
}  // namespace

TEST_CASE("bus: simultaneous transmissions collide, later ones get through", "[bus]") {
    Network net(21);
    auto s0 = add_station(net, "S0", 0.0, std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_seconds(1), 1000, 2));
    auto s1 = add_station(net, "S1", 100.0, std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_seconds(1), 1000, 1));
    auto s2 = add_station(net, "S2", 200.0, std::make_unique<Sink>());
    LinkAttrs ba;
    ba.bus_delay_s_per_m = 5e-9;  // 5 ns per metre
    auto bus = *net.add_bus("bus", ba);
    REQUIRE(net.add_bus_tap(bus, Endpoint{s0.node, s0.tx, s0.rx}));
    REQUIRE(net.add_bus_tap(bus, Endpoint{s1.node, s1.tx, s1.rx}));
    REQUIRE(net.add_bus_tap(bus, Endpoint{s2.node, s2.tx, s2.rx}));
    REQUIRE_FALSE(net.add_bus_tap(bus, Endpoint{s2.node, s2.tx, s2.rx}));  // already tapped
    REQUIRE(run_network(net, SimTime::from_seconds(2)));

    // t=0: S0 and S1 both transmit -> every receiver sees two overlapping receptions -> both rejected.
    // t=1s: S0 alone -> accepted everywhere (including S0's own receiver: a tap hears itself).
    const auto& r2 = net.rx_channel(s2.node, s2.rx, 0);
    REQUIRE(r2.packets_received == 3);
    REQUIRE(r2.packets_rejected == 2);
    REQUIRE(r2.packets_accepted == 1);
    REQUIRE(r2.collisions >= 1);
    REQUIRE(s2.rec->arrivals.size() == 1);
    // S2 is 200 m from S0: prop delay 1 us; reception ends at 1 s + 1 ms + 1 us
    REQUIRE(s2.rec->arrivals[0] == SimTime::from_seconds(1) + SimTime::from_ms(1) + SimTime::from_us(1));
    const auto& r0 = net.rx_channel(s0.node, s0.rx, 0);
    REQUIRE(r0.packets_received == 3);  // hears its own two transmissions and S1's
    REQUIRE(r0.packets_accepted == 1);
    auto* coll = net.stats().find("bus", "low-level bus.collision status");
    REQUIRE(coll != nullptr);
    REQUIRE(coll->count() == 9);  // 3 receivers x 3 receptions
    REQUIRE(coll->sum() == 6.0);  // 2 collided receptions per receiver
    auto* thr = net.stats().find("bus", "bus.throughput (packets/sec)");
    REQUIRE(thr != nullptr);
    REQUIRE(thr->sum() == 3.0);  // three transmissions were put on the bus
}

TEST_CASE("bus: back-to-back transmissions do not collide", "[bus]") {
    Network net(22);
    // Two packets queued at once on S0: the second starts exactly when the first ends.
    auto s0 = add_station(net, "S0", 0.0, std::make_unique<PeriodicSource>(SimTime{}, SimTime{}, 1000, 2));
    auto s1 = add_station(net, "S1", 300.0, std::make_unique<Sink>());
    LinkAttrs ba;
    ba.bus_delay_s_per_m = 5e-9;
    auto bus = *net.add_bus("bus", ba);
    REQUIRE(net.add_bus_tap(bus, Endpoint{s0.node, s0.tx, s0.rx}));
    REQUIRE(net.add_bus_tap(bus, Endpoint{s1.node, kNone, s1.rx}));  // receive-only tap
    REQUIRE(run_network(net, SimTime::from_seconds(1)));
    const auto& r1 = net.rx_channel(s1.node, s1.rx, 0);
    REQUIRE(r1.packets_received == 2);
    REQUIRE(r1.packets_accepted == 2);
    REQUIRE(r1.collisions == 0);
    REQUIRE(s1.rec->arrivals.size() == 2);
    const SimTime pd = SimTime::from_ns(1500);
    REQUIRE(s1.rec->arrivals[0] == SimTime::from_ms(1) + pd);
    REQUIRE(s1.rec->arrivals[1] == SimTime::from_ms(2) + pd);
}

TEST_CASE("bus: collision status statwire and partition constraint", "[bus]") {
    Network net(23);
    auto s0 = add_station(net, "S0", 0.0, std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_seconds(1), 1000, 1));
    auto s1 = add_station(net, "S1", 10.0, std::make_unique<PeriodicSource>(SimTime::from_us(100), SimTime::from_seconds(1), 1000, 1));
    StatWireSpec w;
    w.src = s0.rx;
    w.src_stat = "channel [0] bus receiver.collision status";
    w.dst = s0.sink;
    REQUIRE(net.add_statwire(s0.node, w));
    LinkAttrs ba;
    auto bus = *net.add_bus("bus", ba);
    REQUIRE(net.add_bus_tap(bus, Endpoint{s0.node, s0.tx, s0.rx}));
    REQUIRE(net.add_bus_tap(bus, Endpoint{s1.node, s1.tx, s1.rx}));
    // all taps must share a partition
    auto part = partition_network(net, 2);
    REQUIRE(part[s0.node] == part[s1.node]);
    kernel::Simulation sim(kernel::Config{2, 1});
    std::vector<kernel::PartitionId> split{0, 1};
    REQUIRE_FALSE(net.attach(sim, split));
    REQUIRE(run_network(net, SimTime::from_seconds(1), 2, 2));
    REQUIRE(s0.rec->wires.size() >= 2);
    REQUIRE(s0.rec->wires.front().value == 1.0);
    REQUIRE(s0.rec->wires.front().time == SimTime::from_us(100));  // S1 starts arriving while S0 still transmits (zero bus delay)
    REQUIRE(s0.rec->wires.back().value == 0.0);
    REQUIRE(net.rx_channel(s0.node, s0.rx, 0).packets_rejected == 2);
}
