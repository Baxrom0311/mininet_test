#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"

using namespace nmtest;
using Catch::Approx;

namespace {
struct Station {
    NodeId node;
    ModuleIndex src, tx, rx, sink;
    std::vector<Received> got;
};
// Three stations on one bus at 0, 100 and 200 m; 5 ns/m (0.5 us per 100 m); 1 Mbit/s.
struct BusNet {
    Network net;
    std::vector<std::unique_ptr<Station>> st;
    LinkId bus = 0;
    void build(std::vector<std::vector<Send>> sends) {
        BusConfig cfg;
        cfg.name = "bus";
        cfg.delay_s_per_m = 5e-9;
        cfg.data_rate_bps = 1e6;
        bus = *net.add_bus(cfg);
        for (std::size_t i = 0; i < 3; ++i) {
            auto s = std::make_unique<Station>();
            s->node = net.add_node("s" + std::to_string(i));
            s->src = net.add_processor(s->node, "src", source(sends[i]));
            TransmitterConfig tx;
            tx.medium = Medium::Bus;
            s->tx = net.add_transmitter(s->node, "tx", tx);
            ReceiverConfig rx;
            rx.medium = Medium::Bus;
            s->rx = net.add_receiver(s->node, "rx", rx);
            s->sink = net.add_processor(s->node, "sink", sink(s->got));
            REQUIRE(net.add_stream(s->node, s->src, 0, s->tx, 0));
            REQUIRE(net.add_stream(s->node, s->rx, 0, s->sink, 0));
            REQUIRE(net.add_tap(bus, TapConfig{s->node, s->tx, s->rx, 100.0 * static_cast<double>(i)}));
            st.push_back(std::move(s));
        }
        net.stats().enable_all();
    }
};
}  // namespace

TEST_CASE("bus: a single transmission reaches every tap after delay * distance, including the sender") {
    BusNet b;
    b.build({{Send{SimTime{}, 1000}}, {}, {}});
    REQUIRE(b.net.start({}));
    REQUIRE(b.net.run_until(SimTime::from_ms(10)));
    REQUIRE(b.st[0]->got.size() == 1);
    REQUIRE(b.st[1]->got.size() == 1);
    REQUIRE(b.st[2]->got.size() == 1);
    CHECK(b.st[0]->got[0].time == ms(1));
    CHECK(b.st[1]->got[0].time == ms(1) + ps(500'000));
    CHECK(b.st[2]->got[0].time == ms(1) + us(1));
    CHECK(b.net.stats().current(Network::channel_owner("s2", "rx", 0), "collision status") == 0.0);
}

TEST_CASE("bus: two stations transmitting within the propagation window collide at every tap") {
    BusNet b;
    b.build({{Send{SimTime{}, 1000}}, {}, {Send{ps(200'000), 1000}}});
    REQUIRE(b.net.start(run_opts(2, 2)));
    REQUIRE(b.net.run_until(SimTime::from_ms(10)));
    REQUIRE_FALSE(b.net.first_error());
    for (const auto& s : b.st) CHECK(s->got.empty());
    for (int i = 0; i < 3; ++i) {
        const std::string owner = Network::channel_owner("s" + std::to_string(i), "rx", 0);
        const auto& loss = b.net.stats().samples(owner, "packet loss ratio");
        REQUIRE(loss.size() == 2);
        CHECK(loss[0].value == 1.0);
        CHECK(loss[1].value == 1.0);
        const auto& coll = b.net.stats().samples(owner, "collision status");
        REQUIRE(coll.size() == 2);
        CHECK(coll[0].value == 1.0);
        CHECK(coll[1].value == 0.0);
        const auto& busy = b.net.stats().samples(owner, "busy");
        REQUIRE(busy.size() == 2);  // one high edge for the overlapped pair, one low edge
    }
    // the collision at s1 (middle) starts when the second packet arrives: 0.2 us + 0.5 us
    const auto& coll1 = b.net.stats().samples(Network::channel_owner("s1", "rx", 0), "collision status");
    CHECK(coll1[0].time == ps(700'000));
    CHECK(b.net.stats().current(Network::channel_owner("s0", "rx", 0), "utilization") > 0.0);
}

TEST_CASE("bus: back-to-back packets (previous ends exactly as the next begins) do not collide") {
    // s0 at 0 m sends at 0 (arrives at s2 from 1 us to 1 ms + 1 us); s2 sends at exactly 1 ms + 1 us.
    BusNet b;
    b.build({{Send{SimTime{}, 1000}}, {}, {Send{ms(1) + us(1), 1000}}});
    REQUIRE(b.net.start({}));
    REQUIRE(b.net.run_until(SimTime::from_ms(10)));
    CHECK(b.st[2]->got.size() == 2);
    CHECK(b.st[0]->got.size() == 2);
    CHECK(b.st[1]->got.size() == 2);
    CHECK(b.net.stats().samples(Network::channel_owner("s2", "rx", 0), "collision status").empty());
}

TEST_CASE("bus: a NONE collision stage ignores overlaps and the ecc stage accepts") {
    BusNet b;
    BusConfig cfg;
    cfg.name = "bus";
    cfg.delay_s_per_m = 5e-9;
    cfg.pipeline.coll = nullptr;
    b.bus = *b.net.add_bus(cfg);
    Station s0, s1;
    s0.node = b.net.add_node("s0");
    s1.node = b.net.add_node("s1");
    s0.src = b.net.add_processor(s0.node, "src", source({Send{SimTime{}, 1000}}));
    s1.src = b.net.add_processor(s1.node, "src", source({Send{SimTime{}, 1000}}));
    TransmitterConfig tx;
    tx.medium = Medium::Bus;
    tx.channels[0].data_rate_bps = 1e6;
    ReceiverConfig rx;
    rx.medium = Medium::Bus;
    rx.channels[0].data_rate_bps = 1e6;
    s0.tx = b.net.add_transmitter(s0.node, "tx", tx);
    s1.tx = b.net.add_transmitter(s1.node, "tx", tx);
    s0.rx = b.net.add_receiver(s0.node, "rx", rx);
    s1.rx = b.net.add_receiver(s1.node, "rx", rx);
    s0.sink = b.net.add_processor(s0.node, "sink", sink(s0.got));
    s1.sink = b.net.add_processor(s1.node, "sink", sink(s1.got));
    REQUIRE(b.net.add_stream(s0.node, s0.src, 0, s0.tx, 0));
    REQUIRE(b.net.add_stream(s1.node, s1.src, 0, s1.tx, 0));
    REQUIRE(b.net.add_stream(s0.node, s0.rx, 0, s0.sink, 0));
    REQUIRE(b.net.add_stream(s1.node, s1.rx, 0, s1.sink, 0));
    REQUIRE(b.net.add_tap(b.bus, TapConfig{s0.node, s0.tx, s0.rx, 0.0}));
    REQUIRE(b.net.add_tap(b.bus, TapConfig{s1.node, s1.tx, s1.rx, 100.0}));
    REQUIRE(b.net.start({}));
    REQUIRE(b.net.run_until(SimTime::from_ms(10)));
    CHECK(s0.got.size() == 2);
    CHECK(s1.got.size() == 2);
}
