#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <unistd.h>

#include "helpers.hpp"
#include "netlab/results/writer.hpp"

using namespace nmtest;
using Catch::Approx;

namespace {
// Two nodes: a(src -> tx) ==link==> b(rx -> sink). Returns ids.
struct TwoNodes {
    Network net;
    NodeId a = 0, b = 0;
    ModuleIndex a_src = 0, a_tx = 0, b_rx = 0, b_sink = 0;
    std::vector<Received> got;
};
void build_two(TwoNodes& t, std::vector<Send> sends, PtpLinkConfig link, std::uint32_t channels = 1, double rate = 1e6) {
    t.a = t.net.add_node("a", {0, 0, 0});
    t.b = t.net.add_node("b", {300, 0, 0});
    t.a_src = t.net.add_processor(t.a, "src", source(std::move(sends)));
    TransmitterConfig tx;
    tx.channels.assign(channels, TxChannelConfig{});
    for (auto& c : tx.channels) c.data_rate_bps = rate;
    t.a_tx = t.net.add_transmitter(t.a, "tx", tx);
    ReceiverConfig rx;
    rx.channels.assign(channels, RxChannelConfig{});
    for (auto& c : rx.channels) c.data_rate_bps = rate;
    t.b_rx = t.net.add_receiver(t.b, "rx", rx);
    t.b_sink = t.net.add_processor(t.b, "sink", sink(t.got));
    for (std::uint32_t c = 0; c < channels; ++c) {
        REQUIRE(t.net.add_stream(t.a, t.a_src, c, t.a_tx, c));
        REQUIRE(t.net.add_stream(t.b, t.b_rx, c, t.b_sink, c));
    }
    link.a = LinkEnd{t.a, t.a_tx, std::nullopt};
    link.b = LinkEnd{t.b, std::nullopt, t.b_rx};
    link.channel_count = channels;
    REQUIRE(t.net.add_ptp_link(std::move(link)));
}
}  // namespace

TEST_CASE("ptp transfer time is exactly txdel + propdel in picoseconds") {
    struct Case {
        std::uint64_t bits;
        double rate;
        SimTime delay;
    };
    for (const Case& c : {Case{1000, 1e6, us(10)}, Case{12345, 1.544e6, ps(123'456'789)}, Case{1, 1e9, ps(1)}, Case{8000, 10e6, SimTime{}}}) {
        TwoNodes t;
        PtpLinkConfig link;
        link.name = "l";
        link.delay = c.delay;
        build_two(t, {Send{us(5), c.bits}}, link, 1, c.rate);
        REQUIRE(t.net.start({}));
        REQUIRE(t.net.run_until(SimTime::from_ms(1000)));
        REQUIRE(t.got.size() == 1);
        CHECK(t.got[0].time == us(5) + transmission_delay(c.bits, c.rate) + c.delay);
        CHECK(t.got[0].bits == c.bits);
        CHECK_FALSE(t.net.first_error());
    }
}

TEST_CASE("ptp distance-based delay uses the node positions and propagation speed") {
    TwoNodes t;
    PtpLinkConfig link;
    link.name = "l";
    link.distance_based = true;
    link.propagation_speed = 3.0e8;  // 300 m -> 1 us
    build_two(t, {Send{SimTime{}, 1000}}, link);
    CHECK(t.net.ptp_link_delay(0) == us(1));
    REQUIRE(t.net.start({}));
    REQUIRE(t.net.run_until(SimTime::from_ms(10)));
    REQUIRE(t.got.size() == 1);
    CHECK(t.got[0].time == ms(1) + us(1));
}

TEST_CASE("ptp link data rate overrides channel 0 of both ends") {
    TwoNodes t;
    PtpLinkConfig link;
    link.name = "l";
    link.data_rate_bps = 2e6;
    build_two(t, {Send{SimTime{}, 2000}}, link, 1, 1e6);
    REQUIRE(t.net.start({}));
    REQUIRE(t.net.run_until(SimTime::from_ms(10)));
    REQUIRE(t.got.size() == 1);
    CHECK(t.got[0].time == ms(1));
    CHECK(t.net.transmitter(t.a, t.a_tx).channels[0].data_rate_bps == 1e6);  // config kept, runtime overridden
}

TEST_CASE("BER error stage: error count matches the binomial expectation; ecc split at a threshold") {
    const int n = 20000;
    std::vector<Send> sends;
    sends.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) sends.push_back(Send{ms(i), 1000});
    TwoNodes t;
    PtpLinkConfig link;
    link.name = "l";
    link.ber = 1e-3;
    build_two(t, sends, link, 1, 1e6);  // 1 ms per packet, back to back
    t.net.stats().enable_all();
    REQUIRE(t.net.start(run_opts(1, 1, 7)));
    REQUIRE(t.net.run_until(SimTime::from_ms(n + 10)));
    const std::string owner = Network::channel_owner("b", "rx", 0);
    const auto& errs = t.net.stats().samples(owner, "bit errors per packet");
    REQUIRE(errs.size() == static_cast<std::size_t>(n));
    double total = 0;
    for (const auto& s : errs) total += s.value;
    // n*p = 20000 errors expected, sd = sqrt(n * L * p (1-p)) with L=1000
    const double sd = std::sqrt(static_cast<double>(n) * 1000.0 * 1e-3 * (1 - 1e-3));
    CHECK(total == Approx(20000.0).margin(4 * sd));
    // threshold 0: every packet with an error is rejected
    const auto& loss = t.net.stats().samples(owner, "packet loss ratio");
    REQUIRE(loss.size() == errs.size());
    for (std::size_t i = 0; i < loss.size(); ++i) CHECK(loss[i].value == (errs[i].value > 0 ? 1.0 : 0.0));
    const double accepted = static_cast<double>(t.got.size()) / n;
    const double p0 = std::pow(0.999, 1000);  // P(no error) = 0.3677
    CHECK(accepted == Approx(p0).margin(4 * std::sqrt(p0 * (1 - p0) / n)));
    CHECK(t.net.stats().current(owner, "throughput (packets/sec)") == Approx(static_cast<double>(t.got.size()) / t.got.back().time.seconds()).epsilon(1e-9));
}

TEST_CASE("ecc threshold accepts packets up to the error ratio") {
    const int n = 20000;
    std::vector<Send> sends;
    for (int i = 0; i < n; ++i) sends.push_back(Send{ms(i), 1000});
    TwoNodes t;
    PtpLinkConfig link;
    link.name = "l";
    link.ber = 1e-3;
    build_two(t, sends, link, 1, 1e6);
    ReceiverConfig rx;
    rx.ecc_threshold = 0.0015;  // up to one error in 1000 bits
    TwoNodes u;
    u.a = u.net.add_node("a");
    u.b = u.net.add_node("b");
    u.a_src = u.net.add_processor(u.a, "src", source(sends));
    TransmitterConfig tx;
    tx.channels[0].data_rate_bps = 1e6;
    u.a_tx = u.net.add_transmitter(u.a, "tx", tx);
    rx.channels[0].data_rate_bps = 1e6;
    u.b_rx = u.net.add_receiver(u.b, "rx", rx);
    u.b_sink = u.net.add_processor(u.b, "sink", sink(u.got));
    REQUIRE(u.net.add_stream(u.a, u.a_src, 0, u.a_tx, 0));
    REQUIRE(u.net.add_stream(u.b, u.b_rx, 0, u.b_sink, 0));
    link.a = LinkEnd{u.a, u.a_tx, std::nullopt};
    link.b = LinkEnd{u.b, std::nullopt, u.b_rx};
    REQUIRE(u.net.add_ptp_link(link));
    REQUIRE(u.net.start(run_opts(1, 1, 11)));
    REQUIRE(u.net.run_until(SimTime::from_ms(n + 10)));
    const double p1 = std::pow(0.999, 1000) + 1000 * 0.001 * std::pow(0.999, 999);  // P(errors <= 1) = 0.7358
    const double accepted = static_cast<double>(u.got.size()) / n;
    CHECK(accepted == Approx(p1).margin(4 * std::sqrt(p1 * (1 - p1) / n)));
}

TEST_CASE("channel occupancy: packets on one channel serialise, other channels are independent") {
    TwoNodes t;
    PtpLinkConfig link;
    link.name = "l";
    link.delay = us(10);
    build_two(t, {Send{SimTime{}, 1000, 0}, Send{SimTime{}, 1000, 0}, Send{SimTime{}, 1000, 0}, Send{SimTime{}, 1000, 1}}, link, 2, 1e6);
    t.net.stats().enable_all();
    REQUIRE(t.net.start({}));
    REQUIRE(t.net.run_until(SimTime::from_ms(100)));
    REQUIRE(t.got.size() == 4);
    std::vector<SimTime> ch0, ch1;
    for (const auto& r : t.got) (r.stream == 0 ? ch0 : ch1).push_back(r.time);
    REQUIRE(ch0.size() == 3);
    REQUIRE(ch1.size() == 1);
    CHECK(ch0[0] == ms(1) + us(10));
    CHECK(ch0[1] == ms(2) + us(10));
    CHECK(ch0[2] == ms(3) + us(10));
    CHECK(ch1[0] == ms(1) + us(10));
    const std::string o0 = Network::channel_owner("a", "tx", 0);
    const auto& qd = t.net.stats().samples(o0, "queuing delay (sec)");
    REQUIRE(qd.size() == 3);
    CHECK(qd[0].value == Approx(1e-3));
    CHECK(qd[1].value == Approx(2e-3));
    CHECK(qd[2].value == Approx(3e-3));
    const auto& qp = t.net.stats().samples(o0, "queue size (packets)");
    REQUIRE(qp.size() >= 4);
    CHECK(qp[0].value == 1.0);
    CHECK(qp[1].value == 2.0);
    CHECK(qp[2].value == 3.0);
    CHECK(t.net.stats().current(o0, "utilization") == Approx(100.0));  // busy 3 ms of 3 ms
    CHECK(t.net.stats().current(o0, "throughput (bits/sec)") == Approx(1e6));
    const auto& busy = t.net.stats().samples(o0, "busy");
    REQUIRE(busy.size() == 6);
    CHECK(busy[0].value == 1.0);
    CHECK(busy[1].value == 0.0);
    CHECK(busy[1].time == ms(1));
}

TEST_CASE("transmitter queue capacity: overflows counted, packet formats enforced") {
    std::vector<Received> got;
    Network net;
    auto a = net.add_node("a");
    auto b = net.add_node("b");
    auto src = net.add_processor(a, "src", source({Send{SimTime{}, 100}, Send{SimTime{}, 100}, Send{SimTime{}, 100}, Send{SimTime{}, 100}}));
    TransmitterConfig tx;
    tx.channels[0].pk_capacity = 2;
    auto atx = net.add_transmitter(a, "tx", tx);
    ReceiverConfig rx;
    rx.channels[0].packet_formats = "all formatted";  // rejects unformatted packets
    auto brx = net.add_receiver(b, "rx", rx);
    auto snk = net.add_processor(b, "sink", sink(got));
    REQUIRE(net.add_stream(a, src, 0, atx, 0));
    REQUIRE(net.add_stream(b, brx, 0, snk, 0));
    PtpLinkConfig link;
    link.name = "l";
    link.a = LinkEnd{a, atx, std::nullopt};
    link.b = LinkEnd{b, std::nullopt, brx};
    REQUIRE(net.add_ptp_link(link));
    net.stats().enable_all();
    REQUIRE(net.start({}));
    REQUIRE(net.run_until(SimTime::from_ms(5000)));
    CHECK(net.stats().current(Network::channel_owner("a", "tx", 0), "overflows") == 2.0);
    CHECK(net.stats().current(Network::channel_owner("a", "tx", 0), "throughput (packets/sec)") > 0.0);
    CHECK(got.empty());  // link consistency at the receiver
    const auto& loss = net.stats().samples(Network::channel_owner("b", "rx", 0), "packet loss ratio");
    REQUIRE(loss.size() == 2);
    CHECK(loss[0].value == 1.0);
}

TEST_CASE("statistic wire from a transmitter channel delivers busy edges to a process") {
    std::vector<std::pair<SimTime, double>> seen;
    Network net;
    auto a = net.add_node("a");
    auto b = net.add_node("b");
    auto src = net.add_processor(a, "src", source({Send{SimTime{}, 1000}}));
    auto mon = net.add_processor(a, "mon", [&](ProcessContext& c, const ProcessEvent& ev) {
        if (ev.kind == ProcessEvent::Kind::Stat) seen.emplace_back(c.now(), ev.value);
    });
    auto atx = net.add_transmitter(a, "tx", {});
    auto brx = net.add_receiver(b, "rx", {});
    REQUIRE(net.add_stream(a, src, 0, atx, 0));
    REQUIRE(net.add_statwire(a, atx, "channel [0].point-to-point transmitter.busy", mon, 3));
    CHECK_FALSE(net.add_statwire(a, atx, "no such stat", mon, 0));
    PtpLinkConfig link;
    link.name = "l";
    link.data_rate_bps = 1e6;
    link.a = LinkEnd{a, atx, std::nullopt};
    link.b = LinkEnd{b, std::nullopt, brx};
    REQUIRE(net.add_ptp_link(link));
    REQUIRE(net.start({}));
    REQUIRE(net.run_until(SimTime::from_ms(100)));
    REQUIRE(seen.size() == 2);
    CHECK(seen[0] == std::make_pair(SimTime{}, 1.0));
    CHECK(seen[1] == std::make_pair(ms(1), 0.0));
}

TEST_CASE("16-node chain: identical traces for 1 partition/1 thread and 4 partitions/4 threads") {
    auto run = [](std::uint32_t parts, std::uint32_t threads, std::vector<std::vector<Received>>& traces,
                  std::vector<StatSample>& thr, std::vector<kernel::PartitionId>& assignment) {
        const int N = 16;
        Network net;
        traces.assign(N, {});
        std::vector<Send> sends;
        for (int i = 0; i < 60; ++i) sends.push_back(Send{us(i * 700), static_cast<std::uint64_t>(500 + 37 * i)});
        std::vector<ModuleIndex> txs(N), rxs(N);
        for (int i = 0; i < N; ++i) {
            auto n = net.add_node("n" + std::to_string(i), {100.0 * i, 0, 0});
            ModuleIndex proc = i == 0 ? net.add_processor(n, "p", source(sends))
                                      : (i == N - 1 ? net.add_processor(n, "p", sink(traces[static_cast<std::size_t>(i)]))
                                                    : net.add_processor(n, "p", forwarder(&traces[static_cast<std::size_t>(i)])));
            TransmitterConfig tx;
            tx.channels[0].data_rate_bps = 1e6 + 1e5 * i;
            txs[static_cast<std::size_t>(i)] = net.add_transmitter(n, "tx", tx);
            ReceiverConfig rx;
            rx.channels[0].data_rate_bps = 1e6 + 1e5 * (i - 1);
            rxs[static_cast<std::size_t>(i)] = net.add_receiver(n, "rx", rx);
            REQUIRE(net.add_stream(n, proc, 0, txs[static_cast<std::size_t>(i)], 0));
            REQUIRE(net.add_stream(n, rxs[static_cast<std::size_t>(i)], 0, proc, 0));
        }
        for (int i = 0; i + 1 < N; ++i) {
            PtpLinkConfig link;
            link.name = "l" + std::to_string(i);
            link.delay = us(3 + i);
            link.ber = 1e-6;
            link.a = LinkEnd{static_cast<NodeId>(i), txs[static_cast<std::size_t>(i)], std::nullopt};
            link.b = LinkEnd{static_cast<NodeId>(i + 1), std::nullopt, rxs[static_cast<std::size_t>(i + 1)]};
            REQUIRE(net.add_ptp_link(link));
        }
        net.stats().enable_all();
        REQUIRE(net.start(run_opts(parts, threads, 99)));
        REQUIRE(net.run_until(SimTime::from_ms(500)));
        REQUIRE_FALSE(net.first_error());
        thr = net.stats().samples(Network::channel_owner("n15", "rx", 0), "throughput (bits/sec)");
        assignment = net.assignment();
    };
    std::vector<std::vector<Received>> t1, t4, t42;
    std::vector<StatSample> s1, s4, s42;
    std::vector<kernel::PartitionId> a1, a4, a42;
    run(1, 1, t1, s1, a1);
    run(4, 4, t4, s4, a4);
    run(4, 2, t42, s42, a42);
    CHECK(t1 == t4);
    CHECK(t1 == t42);
    CHECK(s1 == s4);
    CHECK(s1 == s42);
    CHECK(s1.size() > 40);
    REQUIRE(t1.back().size() > 40);
    CHECK(a4 == a42);
    std::vector<int> load(4, 0);
    for (auto p : a4) load[p]++;
    for (int l : load) CHECK(l == 4);  // chain is cut into four groups of four
}

TEST_CASE("zero-delay links keep both nodes in one partition") {
    Network net;
    std::vector<ModuleIndex> txs, rxs;
    for (int i = 0; i < 6; ++i) {
        auto n = net.add_node("n" + std::to_string(i));
        txs.push_back(net.add_transmitter(n, "tx", {}));
        rxs.push_back(net.add_receiver(n, "rx", {}));
    }
    for (int i = 0; i + 1 < 6; ++i) {
        PtpLinkConfig link;
        link.name = "l" + std::to_string(i);
        link.delay = (i == 2) ? SimTime{} : us(1);
        link.a = LinkEnd{static_cast<NodeId>(i), txs[static_cast<std::size_t>(i)], rxs[static_cast<std::size_t>(i)]};
        link.b = LinkEnd{static_cast<NodeId>(i + 1), txs[static_cast<std::size_t>(i + 1)], rxs[static_cast<std::size_t>(i + 1)]};
        REQUIRE(net.add_ptp_link(link));
    }
    auto z = net.zero_lookahead_pairs();
    REQUIRE(z.size() == 1);
    CHECK(z[0] == std::make_pair(NodeId{2}, NodeId{3}));
    REQUIRE(net.start(run_opts(3, 3)));
    CHECK(net.assignment()[2] == net.assignment()[3]);
    REQUIRE(net.run_until(SimTime::from_ms(1)));
}

TEST_CASE("registered statistic names match the specification tables") {
    Network net;
    auto n = net.add_node("n");
    TransmitterConfig ptx;
    TransmitterConfig btx;
    btx.medium = Medium::Bus;
    TransmitterConfig rtx;
    rtx.medium = Medium::Radio;
    net.add_transmitter(n, "ptx", ptx);
    net.add_transmitter(n, "btx", btx);
    net.add_transmitter(n, "rtx", rtx);
    ReceiverConfig prx;
    ReceiverConfig brx;
    brx.medium = Medium::Bus;
    ReceiverConfig rrx;
    rrx.medium = Medium::Radio;
    net.add_receiver(n, "prx", prx);
    net.add_receiver(n, "brx", brx);
    net.add_receiver(n, "rrx", rrx);
    auto names = [&](const char* mod) {
        std::vector<std::string_view> v;
        static std::vector<std::string> keep;
        keep = net.stats().names(Network::channel_owner("n", mod, 0));
        for (const auto& s : keep) v.emplace_back(s);
        return v;
    };
    CHECK(names("ptx") == transmitter_channel_statistics());
    CHECK(names("btx") == transmitter_channel_statistics());
    CHECK(names("rtx") == transmitter_channel_statistics());
    CHECK(names("prx") == receiver_channel_statistics(Medium::PointToPoint));
    CHECK(names("brx") == receiver_channel_statistics(Medium::Bus));
    CHECK(names("rrx") == receiver_channel_statistics(Medium::Radio));
    CHECK(transmitter_channel_statistics().size() == 8);
    CHECK(receiver_channel_statistics(Medium::PointToPoint).size() == 7);
    CHECK(receiver_channel_statistics(Medium::Bus).size() == 8);
    CHECK(receiver_channel_statistics(Medium::Radio).size() == 10);
}

TEST_CASE("process statistics registered during a parallel run are merged deterministically") {
    auto run = [](std::uint32_t parts, std::uint32_t threads) {
        Network net;
        std::vector<ModuleIndex> txs, rxs;
        for (int i = 0; i < 8; ++i) {
            auto n = net.add_node("n" + std::to_string(i));
            net.add_processor(n, "p", [i](ProcessContext& c, const ProcessEvent& ev) {
                if (ev.kind == ProcessEvent::Kind::Begin) {
                    c.stat_write("ticks", 0.0);
                    for (int k = 1; k <= 20; ++k) c.schedule_self(us(k * 10 + i), static_cast<std::uint64_t>(k));
                } else if (ev.kind == ProcessEvent::Kind::Self) {
                    c.stat_write("ticks", static_cast<double>(ev.code));
                    if (ev.code == 7) c.stat_write("late stat", static_cast<double>(i));  // first seen mid-run
                }
            });
            txs.push_back(net.add_transmitter(n, "tx", {}));
            rxs.push_back(net.add_receiver(n, "rx", {}));
        }
        for (int i = 0; i + 1 < 8; ++i) {
            PtpLinkConfig link;
            link.name = "l" + std::to_string(i);
            link.delay = us(1);
            link.a = LinkEnd{static_cast<NodeId>(i), txs[static_cast<std::size_t>(i)], rxs[static_cast<std::size_t>(i)]};
            link.b = LinkEnd{static_cast<NodeId>(i + 1), txs[static_cast<std::size_t>(i + 1)], rxs[static_cast<std::size_t>(i + 1)]};
            REQUIRE(net.add_ptp_link(link));
        }
        REQUIRE(net.start(run_opts(parts, threads)));
        REQUIRE(net.run_until(us(100)));  // enable only after the first run: both stats must exist by now
        net.stats().enable_all();
        REQUIRE(net.run_until(ms(1)));
        std::vector<std::vector<StatSample>> out;
        for (int i = 0; i < 8; ++i) {
            const std::string owner = "n" + std::to_string(i) + ".p";
            out.push_back(net.stats().samples(owner, "ticks"));
            REQUIRE(net.stats().current(owner, "late stat") == static_cast<double>(i));
        }
        return out;
    };
    auto a = run(1, 1);
    auto b = run(4, 4);
    CHECK(a == b);
    REQUIRE(a.size() == 8);
    CHECK(a[0].size() == 10);  // ticks 11..20: tick 10 ran inside the first run_until (time <= 100 us)
    CHECK(a[0].front().value == 11.0);
}

TEST_CASE("results are written as vectors and scalars") {
    TwoNodes t;
    PtpLinkConfig link;
    link.name = "l";
    build_two(t, {Send{SimTime{}, 1000}, Send{ms(5), 1000}}, link);
    t.net.stats().enable("b.rx.channel [0]", "throughput (bits/sec)");
    REQUIRE(t.net.start({}));
    REQUIRE(t.net.run_until(SimTime::from_ms(100)));
    const auto dir = std::filesystem::temp_directory_path() / ("netlab_netmodel_test_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    auto w = results::RunWriter::create(dir, results::RunMeta{1, 0, 0});
    REQUIRE(w);
    REQUIRE(t.net.write_results(*w));
    REQUIRE(w->close());
    std::size_t vectors = 0;
    for (const auto& e : std::filesystem::directory_iterator(dir / "vectors")) {
        (void)e;
        ++vectors;
    }
    CHECK(vectors == 1);
    CHECK(std::filesystem::file_size(dir / "scalars.bin") > 16);
    std::filesystem::remove_all(dir);
}
