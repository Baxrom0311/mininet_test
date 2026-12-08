// Review tests: scenarios chosen to break the engine (parallel links, duplicate packet ids,
// re-bound transceivers, failed nodes, bus/radio traces across partitions, lookup edges).
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>

#include "helpers.hpp"

using namespace nmtest;
using Catch::Approx;

namespace {
// Forwards the first packet it receives on output 0 (same packet object, same id), then stops.
ProcessFn forward_once() {
    auto done = std::make_shared<bool>(false);
    return [done](ProcessContext& c, const ProcessEvent& ev) {
        if (ev.kind != ProcessEvent::Kind::Stream || *done) return;
        *done = true;
        c.send(ev.packet, 0);
    };
}
TransmitterConfig radio_tx(double rate) {
    TransmitterConfig t;
    t.medium = Medium::Radio;
    t.channels[0].data_rate_bps = rate;
    t.channels[0].power_w = 1.0;
    t.channels[0].min_frequency_mhz = 2400.0;
    t.channels[0].bandwidth_khz = 1000.0;
    return t;
}
ReceiverConfig radio_rx(double rate, double ecc = 0.0) {
    ReceiverConfig r;
    r.medium = Medium::Radio;
    r.channels[0].data_rate_bps = rate;
    r.channels[0].min_frequency_mhz = 2400.0;
    r.channels[0].bandwidth_khz = 1000.0;
    r.ecc_threshold = ecc;
    return r;
}
}  // namespace

TEST_CASE("two ptp links between the same nodes with different delays both deliver across partitions") {
    // The kernel keeps one lookahead per directed module pair: the engine must declare the minimum.
    std::vector<Received> got;
    Network net;
    auto a = net.add_node("a");
    auto b = net.add_node("b");
    auto src = net.add_processor(a, "src", source({Send{SimTime{}, 1000, 0}, Send{SimTime{}, 1000, 1}}));
    TransmitterConfig tx;
    tx.channels[0].data_rate_bps = 1e6;
    auto tx1 = net.add_transmitter(a, "tx1", tx);
    auto tx2 = net.add_transmitter(a, "tx2", tx);
    ReceiverConfig rx;
    rx.channels[0].data_rate_bps = 1e6;
    auto rx1 = net.add_receiver(b, "rx1", rx);
    auto rx2 = net.add_receiver(b, "rx2", rx);
    auto snk = net.add_processor(b, "sink", sink(got));
    REQUIRE(net.add_stream(a, src, 0, tx1, 0));
    REQUIRE(net.add_stream(a, src, 1, tx2, 0));
    REQUIRE(net.add_stream(b, rx1, 0, snk, 0));
    REQUIRE(net.add_stream(b, rx2, 0, snk, 1));
    PtpLinkConfig l1;
    l1.name = "fast";
    l1.delay = us(1);
    l1.a = LinkEnd{a, tx1, std::nullopt};
    l1.b = LinkEnd{b, std::nullopt, rx1};
    PtpLinkConfig l2;
    l2.name = "slow";
    l2.delay = ms(1);
    l2.a = LinkEnd{a, tx2, std::nullopt};
    l2.b = LinkEnd{b, std::nullopt, rx2};
    REQUIRE(net.add_ptp_link(l1));
    REQUIRE(net.add_ptp_link(l2));  // declared last: must not raise the pair's lookahead to 1 ms
    RunOptions o = run_opts(2, 2);
    o.assignment = {0, 1};
    REQUIRE(net.start(o));
    REQUIRE(net.run_until(ms(10)));
    CHECK_FALSE(net.first_error());
    REQUIRE(got.size() == 2);
    CHECK(got[0].time == ms(1) + us(1));
    CHECK(got[0].stream == 0);
    CHECK(got[1].time == ms(2));
    CHECK(got[1].stream == 1);
}

TEST_CASE("a bus and a ptp link between the same nodes: the smaller lookahead wins") {
    std::vector<Received> got;
    Network net;
    auto a = net.add_node("a");
    auto b = net.add_node("b");
    auto src = net.add_processor(a, "src", source({Send{SimTime{}, 1000, 0}, Send{SimTime{}, 1000, 1}}));
    TransmitterConfig ptx;
    ptx.channels[0].data_rate_bps = 1e6;
    TransmitterConfig btx;
    btx.medium = Medium::Bus;
    btx.channels[0].data_rate_bps = 1e6;
    auto atx = net.add_transmitter(a, "ptx", ptx);
    auto abtx = net.add_transmitter(a, "btx", btx);
    ReceiverConfig prx;
    prx.channels[0].data_rate_bps = 1e6;
    ReceiverConfig brx;
    brx.medium = Medium::Bus;
    brx.channels[0].data_rate_bps = 1e6;
    auto bprx = net.add_receiver(b, "prx", prx);
    auto bbrx = net.add_receiver(b, "brx", brx);
    auto snk = net.add_processor(b, "sink", sink(got));
    REQUIRE(net.add_stream(a, src, 0, atx, 0));
    REQUIRE(net.add_stream(a, src, 1, abtx, 0));
    REQUIRE(net.add_stream(b, bprx, 0, snk, 0));
    REQUIRE(net.add_stream(b, bbrx, 0, snk, 1));
    PtpLinkConfig l;
    l.name = "p";
    l.delay = ms(1);
    l.a = LinkEnd{a, atx, std::nullopt};
    l.b = LinkEnd{b, std::nullopt, bprx};
    REQUIRE(net.add_ptp_link(l));
    BusConfig bc;
    bc.name = "bus";
    bc.delay_s_per_m = 5e-9;  // 100 m -> 0.5 us: much less than the ptp delay declared first
    auto bus = net.add_bus(bc);
    REQUIRE(bus);
    REQUIRE(net.add_tap(*bus, TapConfig{a, abtx, std::nullopt, 0.0}));
    REQUIRE(net.add_tap(*bus, TapConfig{b, std::nullopt, bbrx, 100.0}));
    RunOptions o = run_opts(2, 2);
    o.assignment = {0, 1};
    REQUIRE(net.start(o));
    REQUIRE(net.run_until(ms(10)));
    CHECK_FALSE(net.first_error());
    REQUIRE(got.size() == 2);
    CHECK(got[0].time == ms(1) + ps(500'000));
    CHECK(got[1].time == ms(2));
}

TEST_CASE("radio relays forwarding the same packet object: overlapping arrivals with one packet id") {
    // A broadcasts once; B (valid rate) and C (mismatched rate -> noise at D) both forward the very
    // same packet. At D the noise copy ends first; it must not close the valid copy's reception.
    std::vector<Received> got;
    Network net;
    auto d = net.add_node("d", {0, 0, 0});
    auto b = net.add_node("b", {150, 0, 0});
    auto c = net.add_node("c", {-300, 0, 0});
    auto a = net.add_node("a", {-75, 0, 0});  // 225 m from both b and c, 75 m from d
    auto a_src = net.add_processor(a, "src", source({Send{SimTime{}, 1000}}));
    auto a_tx = net.add_transmitter(a, "tx", radio_tx(1e6));
    REQUIRE(net.add_stream(a, a_src, 0, a_tx, 0));
    for (auto [n, rate] : {std::pair{b, 1e6}, std::pair{c, 2e6}}) {
        auto fwd = net.add_processor(n, "fwd", forward_once());
        auto tx = net.add_transmitter(n, "tx", radio_tx(rate));
        auto rx = net.add_receiver(n, "rx", radio_rx(1e6));
        REQUIRE(net.add_stream(n, fwd, 0, tx, 0));
        REQUIRE(net.add_stream(n, rx, 0, fwd, 0));
    }
    auto d_rx = net.add_receiver(d, "rx", radio_rx(1e6, 1.0));  // accept whatever the errors
    auto d_snk = net.add_processor(d, "sink", sink(got));
    REQUIRE(net.add_stream(d, d_rx, 0, d_snk, 0));
    REQUIRE(net.start({}));
    REQUIRE(net.run_until(ms(10)));
    REQUIRE_FALSE(net.first_error());
    REQUIRE(got.size() == 2);
    CHECK(got[0].time == ms(1) + ps(250'000));        // a's copy: 75 m
    CHECK(got[1].time == ms(2) + ps(1'250'000));      // b's copy: forwarded at 1 ms + 0.75 us, 150 m
    CHECK(got[0].id == got[1].id);
}

TEST_CASE("a transmitter channel or tap module cannot be bound twice") {
    Network net;
    auto a = net.add_node("a");
    auto b = net.add_node("b");
    auto c = net.add_node("c");
    auto atx = net.add_transmitter(a, "tx", {});
    auto brx = net.add_receiver(b, "rx", {});
    auto crx = net.add_receiver(c, "rx", {});
    PtpLinkConfig l1;
    l1.name = "l1";
    l1.a = LinkEnd{a, atx, std::nullopt};
    l1.b = LinkEnd{b, std::nullopt, brx};
    REQUIRE(net.add_ptp_link(l1));
    PtpLinkConfig l2 = l1;
    l2.name = "l2";
    l2.b = LinkEnd{c, std::nullopt, crx};
    CHECK_FALSE(net.add_ptp_link(l2));  // tx channel 0 already attached to l1
    TransmitterConfig bt;
    bt.medium = Medium::Bus;
    auto abt = net.add_transmitter(a, "btx", bt);
    BusConfig b1;
    b1.name = "b1";
    BusConfig b2;
    b2.name = "b2";
    auto bus1 = net.add_bus(b1);
    auto bus2 = net.add_bus(b2);
    REQUIRE(bus1);
    REQUIRE(bus2);
    REQUIRE(net.add_tap(*bus1, TapConfig{a, abt, std::nullopt, 0.0}));
    CHECK_FALSE(net.add_tap(*bus2, TapConfig{a, abt, std::nullopt, 0.0}));
}

TEST_CASE("a disabled receiving node rejects every packet on ptp, bus and radio") {
    std::vector<Received> got;
    Network net;
    auto a = net.add_node("a", {0, 0, 0});
    auto b = net.add_node("b", {100, 0, 0});
    auto src = net.add_processor(a, "src", source({Send{SimTime{}, 1000, 0}, Send{SimTime{}, 1000, 1}, Send{SimTime{}, 1000, 2}}));
    TransmitterConfig ptx;
    TransmitterConfig btx;
    btx.medium = Medium::Bus;
    auto atx = net.add_transmitter(a, "ptx", ptx);
    auto abtx = net.add_transmitter(a, "btx", btx);
    auto artx = net.add_transmitter(a, "rtx", radio_tx(1024.0));
    ReceiverConfig brx;
    brx.medium = Medium::Bus;
    auto bprx = net.add_receiver(b, "prx", {});
    auto bbrx = net.add_receiver(b, "brx", brx);
    auto brrx = net.add_receiver(b, "rrx", radio_rx(1024.0));
    auto snk = net.add_processor(b, "sink", sink(got));
    REQUIRE(net.add_stream(a, src, 0, atx, 0));
    REQUIRE(net.add_stream(a, src, 1, abtx, 0));
    REQUIRE(net.add_stream(a, src, 2, artx, 0));
    REQUIRE(net.add_stream(b, bprx, 0, snk, 0));
    REQUIRE(net.add_stream(b, bbrx, 0, snk, 1));
    REQUIRE(net.add_stream(b, brrx, 0, snk, 2));
    PtpLinkConfig l;
    l.name = "l";
    l.a = LinkEnd{a, atx, std::nullopt};
    l.b = LinkEnd{b, std::nullopt, bprx};
    REQUIRE(net.add_ptp_link(l));
    BusConfig bc;
    bc.name = "bus";
    auto bus = net.add_bus(bc);
    REQUIRE(bus);
    REQUIRE(net.add_tap(*bus, TapConfig{a, abtx, std::nullopt, 0.0}));
    REQUIRE(net.add_tap(*bus, TapConfig{b, std::nullopt, bbrx, 10.0}));
    net.set_node_enabled(b, false);
    net.stats().enable_all();
    REQUIRE(net.start({}));
    REQUIRE(net.run_until(SimTime::from_seconds(5.0)));
    REQUIRE_FALSE(net.first_error());
    CHECK(got.empty());
    for (const char* m : {"prx", "brx"}) {
        const auto& loss = net.stats().samples(Network::channel_owner("b", m, 0), "packet loss ratio");
        REQUIRE(loss.size() == 1);
        CHECK(loss[0].value == 1.0);
    }
    // radio: the power stage turns the packet into noise on a failed node, so it is never judged
    CHECK(net.stats().samples(Network::channel_owner("b", "rrx", 0), "packet loss ratio").empty());
    CHECK(net.stats().samples(Network::channel_owner("b", "rrx", 0), "received power (W)").size() == 2);
}

TEST_CASE("ecc threshold boundary: an error ratio exactly equal to the threshold is accepted") {
    PtpRecord r;
    r.size_bits = 1000;
    r.num_errors = 1;
    r.ecc_threshold = 0.001;
    stages::ptp_ecc(r);
    CHECK(r.accept);
    r.num_errors = 2;
    stages::ptp_ecc(r);
    CHECK_FALSE(r.accept);
    BusRecord b;
    b.size_bits = 1000;
    b.num_errors = 1;
    b.ecc_threshold = 0.001;
    stages::bus_ecc(b);
    CHECK(b.accept);
    RadioRecord x;
    RadioRxState st{true};
    x.size_bits = 1000;
    x.num_errors = 1;
    x.rx.ecc_threshold = 0.001;
    stages::radio_ecc(x, st);
    CHECK(x.accept);
    // the error stage caps the running count at the first value above the threshold
    x.num_errors = 0;
    x.ber = 1.0;
    x.rx.data_rate_bps = 1e6;
    x.snr_calc_time = SimTime{};
    rng::Rng g(3);
    stages::radio_error(x, g, SimTime::from_ms(1));
    CHECK(x.num_errors == 1000);  // ber >= 1: every bit of the segment, no cap (reference rule)
    RadioRecord y = x;
    y.num_errors = 0;
    y.ber = 0.5;
    stages::radio_error(y, g, SimTime::from_ms(1));
    CHECK(y.num_errors == 2);  // 0.5 * 1000 bits would give ~500; capped at floor(0.001*1000)+1
}

TEST_CASE("bus with four stations: identical traces for 1 and 4 partitions") {
    auto run = [](std::uint32_t parts, std::uint32_t threads) {
        Network net;
        std::vector<std::unique_ptr<std::vector<Received>>> traces;
        BusConfig cfg;
        cfg.name = "bus";
        cfg.delay_s_per_m = 5e-9;
        cfg.data_rate_bps = 1e6;
        cfg.ber = 1e-5;
        auto bus = *net.add_bus(cfg);
        for (int i = 0; i < 4; ++i) {
            traces.push_back(std::make_unique<std::vector<Received>>());
            auto n = net.add_node("s" + std::to_string(i));
            std::vector<Send> sends;
            // slots of 3 ms; s2 (1.4 ms + 500..703 us) overlaps s3 (2.0 ms) for k > 14, the rest is clear
            const int offset[] = {0, 700, 1400, 2000};
            for (int k = 0; k < 30; ++k) sends.push_back(Send{us(3000 * k + offset[i]), static_cast<std::uint64_t>(400 + 50 * i + 7 * k)});
            auto src = net.add_processor(n, "src", source(sends));
            TransmitterConfig tx;
            tx.medium = Medium::Bus;
            auto t = net.add_transmitter(n, "tx", tx);
            ReceiverConfig rx;
            rx.medium = Medium::Bus;
            auto r = net.add_receiver(n, "rx", rx);
            auto s = net.add_processor(n, "sink", sink(*traces.back()));
            REQUIRE(net.add_stream(n, src, 0, t, 0));
            REQUIRE(net.add_stream(n, r, 0, s, 0));
            REQUIRE(net.add_tap(bus, TapConfig{n, t, r, 250.0 * i}));
        }
        net.stats().enable_all();
        REQUIRE(net.start(run_opts(parts, threads, 3)));
        REQUIRE(net.run_until(ms(100)));
        REQUIRE_FALSE(net.first_error());
        std::vector<std::vector<Received>> out;
        for (auto& t : traces) out.push_back(*t);
        std::vector<std::vector<StatSample>> stats;
        for (int i = 0; i < 4; ++i) {
            const std::string owner = Network::channel_owner("s" + std::to_string(i), "rx", 0);
            stats.push_back(net.stats().samples(owner, "collision status"));
            stats.push_back(net.stats().samples(owner, "bit errors per packet"));
        }
        std::vector<int> load(parts, 0);
        for (auto p : net.assignment()) load[p]++;
        return std::make_tuple(out, stats, load);
    };
    auto [t1, s1, l1] = run(1, 1);
    auto [t4, s4, l4] = run(4, 4);
    CHECK(t1 == t4);
    CHECK(s1 == s4);
    CHECK(l4 == std::vector<int>{1, 1, 1, 1});
    std::size_t total = 0;
    for (const auto& t : t1) total += t.size();
    CHECK(total > 40);
    bool any_coll = false;
    for (const auto& s : s1) for (const auto& x : s) any_coll = any_coll || x.value == 1.0;
    CHECK(any_coll);
}

TEST_CASE("radio broadcast with a minimum-distance promise: traces equal for 1 and 3 partitions") {
    auto run = [](std::uint32_t parts) {
        Network net;
        std::vector<std::unique_ptr<std::vector<Received>>> traces;
        for (int i = 0; i < 3; ++i) {
            traces.push_back(std::make_unique<std::vector<Received>>());
            auto n = net.add_node("r" + std::to_string(i), {1000.0 * (i + 1), 500.0 * i, 0});
            std::vector<Send> sends;
            for (int k = 0; k < 20; ++k) sends.push_back(Send{us(900 * k + 300 * i), static_cast<std::uint64_t>(300 + 20 * i + 3 * k)});
            auto src = net.add_processor(n, "src", source(sends));
            auto t = net.add_transmitter(n, "tx", radio_tx(1e6));
            auto r = net.add_receiver(n, "rx", radio_rx(1e6, 0.5));
            auto s = net.add_processor(n, "sink", sink(*traces.back()));
            REQUIRE(net.add_stream(n, src, 0, t, 0));
            REQUIRE(net.add_stream(n, r, 0, s, 0));
        }
        net.set_radio_min_distance(900.0);
        net.stats().enable_all();
        REQUIRE(net.start(run_opts(parts, parts, 9)));
        REQUIRE(net.run_until(ms(50)));
        REQUIRE_FALSE(net.first_error());
        std::vector<std::vector<Received>> out;
        for (auto& t : traces) out.push_back(*t);
        std::vector<std::vector<StatSample>> stats;
        for (int i = 0; i < 3; ++i)
            stats.push_back(net.stats().samples(Network::channel_owner("r" + std::to_string(i), "rx", 0), "signal/noise ratio (dB)"));
        return std::make_pair(out, stats);
    };
    auto [t1, s1] = run(1);
    auto [t3, s3] = run(3);
    CHECK(t1 == t3);
    CHECK(s1 == s3);
    std::size_t total = 0;
    for (const auto& t : t1) total += t.size();
    CHECK(total > 20);
    CHECK(s1[0].size() > 20);
}

TEST_CASE("modulation lookup: exact grid points, clamping above the range, single-point tables") {
    ModulationTable t;
    t.ebno_min_db = -10.0;
    t.spacing_db = 0.38;
    t.ber = {0.3, 0.2, 0.1, 0.05};
    CHECK(t.lookup(-10.0) == Approx(0.3));
    CHECK(t.lookup(-10.0 + 0.38) == Approx(0.2));
    CHECK(t.lookup(-10.0 + 2 * 0.38) == Approx(0.1));
    CHECK(t.lookup(-10.0 + 3 * 0.38) == Approx(0.05));
    CHECK(t.lookup(100.0) == Approx(0.05));
    CHECK(t.lookup(-100.0) == Approx(0.3));
    ModulationTable one;
    one.ber = {0.42};
    CHECK(one.lookup(5.0) == 0.42);
    ModulationTable none;
    CHECK(none.lookup(5.0) == 0.0);
    // built-in curves cover the reference range (-10 dB, 0.38 dB steps, 100 points)
    ModulationRegistry reg = ModulationRegistry::builtin();
    const ModulationTable* bpsk = reg.find("bpsk");
    REQUIRE(bpsk);
    CHECK(bpsk->ebno_min_db == -10.0);
    CHECK(bpsk->spacing_db == Approx(0.38));
    CHECK(bpsk->ber.size() == 100);
}

TEST_CASE("statistic wire triggers: only edges fire by default, repeated values do not") {
    std::vector<std::pair<SimTime, double>> seen;
    Network net;
    auto a = net.add_node("a");
    auto p = net.add_processor(a, "p", [](ProcessContext& c, const ProcessEvent& ev) {
        if (ev.kind == ProcessEvent::Kind::Begin) {
            c.stat_write("x", 1.0);
            c.stat_write("x", 1.0);  // repeated: no event
            c.stat_write("x", 0.0);  // falling edge
            c.stat_write("x", 0.0);
            c.stat_write("x", 2.0);  // rising edge
        }
    });
    auto mon = net.add_processor(a, "mon", [&](ProcessContext& c, const ProcessEvent& ev) {
        if (ev.kind == ProcessEvent::Kind::Stat) seen.emplace_back(c.now(), ev.value);
    });
    REQUIRE(net.add_statwire(a, p, "x", mon, 0));
    REQUIRE(net.start({}));
    REQUIRE(net.run_until(ms(1)));
    REQUIRE(seen.size() == 3);
    CHECK(seen[0].second == 1.0);
    CHECK(seen[1].second == 0.0);
    CHECK(seen[2].second == 2.0);
}
