// Registered statistic names must match the table in sim/docs/netmodel.md; results writing.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>

#include "netlab/results/reader.hpp"
#include "test_helpers.hpp"

using namespace nmtest;
using Catch::Matchers::WithinRel;
using behaviours::PeriodicSource;
using behaviours::Sink;

namespace {
std::vector<std::string> expected_names() {
    std::vector<std::string> v;
    // Per direction on duplex links (kernel string table): throughput, utilization, queuing delay, busy.
    auto link_dir = [&](const std::string& link, const std::string& k, const std::string& sfx) {
        v.push_back(link + "|" + k + ".throughput (bits/sec)" + sfx);
        v.push_back(link + "|" + k + ".throughput (packets/sec)" + sfx);
        v.push_back(link + "|" + k + ".utilization" + sfx);
        v.push_back(link + "|" + k + ".queuing delay (sec)" + sfx);
        v.push_back(link + "|low-level " + k + ".busy" + sfx);
    };
    // Once per link, no direction suffix: the low-level reception statistics.
    auto low_level = [&](const std::string& link, const std::string& k) {
        v.push_back(link + "|low-level " + k + ".bit error rate");
        v.push_back(link + "|low-level " + k + ".bit errors per packet");
        v.push_back(link + "|low-level " + k + ".packet loss ratio");
    };
    link_dir("l", "point-to-point", " -->");
    link_dir("l", "point-to-point", " <--");
    low_level("l", "point-to-point");
    link_dir("bus", "bus", "");
    low_level("bus", "bus");
    v.push_back("bus|low-level bus.collision status");
    auto tx = [&](const std::string& owner, const std::string& k) {
        for (const char* n : {"busy", "throughput (bits/sec)", "throughput (packets/sec)", "utilization", "queue size (bits)", "queue size (packets)",
                              "queuing delay (sec)"})
            v.push_back(owner + "|" + k + " transmitter." + n);
    };
    auto rx = [&](const std::string& owner, const std::string& k) {
        for (const char* n : {"busy", "throughput (bits/sec)", "throughput (packets/sec)", "utilization", "bit error rate", "bit errors per packet",
                              "packet loss ratio"})
            v.push_back(owner + "|" + k + " receiver." + n);
    };
    tx("A.tx.channel [0]", "point-to-point");
    rx("A.rx.channel [0]", "point-to-point");
    tx("B.tx.channel [0]", "point-to-point");
    rx("B.rx.channel [0]", "point-to-point");
    tx("S.btx.channel [0]", "bus");
    rx("S.brx.channel [0]", "bus");
    v.push_back("S.brx.channel [0]|bus receiver.collision status");
    tx("S.btx.channel [1]", "bus");
    rx("S.brx.channel [1]", "bus");
    v.push_back("S.brx.channel [1]|bus receiver.collision status");
    tx("R.rtx.channel [0]", "radio");
    for (const char* n : {"# of receiver channels passing closure stage", "% of receiver channels passing closure stage",
                          "# of receiver channels marked \"valid\" by channel match stage", "% of receiver channels marked \"valid\" by channel match stage",
                          "# of receiver channels marked \"noise\" by channel match stage", "% of receiver channels marked \"noise\" by channel match stage",
                          "# of receiver channels marked \"ignore\" by channel match stage", "% of receiver channels marked \"ignore\" by channel match stage"})
        v.push_back(std::string("R.rtx.channel [0]|radio transmitter.") + n);
    rx("R.rrx.channel [0]", "radio");
    v.push_back("R.rrx.channel [0]|radio receiver.received power (W)");
    v.push_back("R.rrx.channel [0]|radio receiver.signal/noise ratio (dB)");
    // processor-local statistics of the behaviours used
    v.push_back("A.src|Traffic Source.Traffic Sent (packets/sec)");
    v.push_back("A.sink|Traffic Sink.Traffic Received (packets/sec)");
    v.push_back("A.sink|Traffic Sink.End-to-End Delay (seconds)");
    v.push_back("B.src|Traffic Source.Traffic Sent (packets/sec)");
    v.push_back("B.sink|Traffic Sink.Traffic Received (packets/sec)");
    v.push_back("B.sink|Traffic Sink.End-to-End Delay (seconds)");
    return v;
}
}  // namespace

TEST_CASE("registered statistic names match the specification table", "[statistics]") {
    Network net(1);
    auto a = add_ptp_host(net, "A", std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_ms(1), 800, 10), std::make_unique<Sink>());
    auto b = add_ptp_host(net, "B", std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_ms(1), 800, 10), std::make_unique<Sink>());
    LinkAttrs la;
    la.data_rate_bps = 1e6;
    la.delay = SimTime::from_us(1);
    REQUIRE(net.add_ptp_link("l", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la));
    auto s = *net.add_node("S");
    TxChannelAttrs bt;
    bt.data_rate_bps = 1e6;
    auto btx = *net.add_transmitter(s, "btx", LinkKind::Bus, {bt, bt});
    auto brx = *net.add_receiver(s, "brx", LinkKind::Bus, {RxChannelAttrs{}, RxChannelAttrs{}});
    auto bus = *net.add_bus("bus", LinkAttrs{});
    REQUIRE(net.add_bus_tap(bus, Endpoint{s, btx, brx}));
    auto r = *net.add_node("R");
    TxChannelAttrs rt;
    rt.data_rate_bps = 1e6;
    rt.power_w = 0.1;
    rt.bandwidth_hz = 1e6;
    rt.min_frequency_hz = 1e9;
    (void)*net.add_transmitter(r, "rtx", LinkKind::Radio, {rt});
    (void)*net.add_receiver(r, "rrx", LinkKind::Radio, {RxChannelAttrs{}});

    auto part = partition_network(net, 1);
    kernel::Simulation sim(kernel::Config{1, 1});
    REQUIRE(net.attach(sim, part));
    auto names = net.stats().names();
    auto expect = expected_names();
    std::sort(names.begin(), names.end());
    std::sort(expect.begin(), expect.end());
    REQUIRE(names == expect);
}

TEST_CASE("statistics kinds, vectors and results writing", "[statistics]") {
    Network net(2);
    auto a = add_ptp_host(net, "A", std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_ms(10), 8000, 5), std::make_unique<Sink>());
    auto b = add_ptp_host(net, "B", std::make_unique<Sink>(), std::make_unique<Sink>());
    LinkAttrs la;
    la.data_rate_bps = 1e6;
    la.delay = SimTime::from_ms(1);
    REQUIRE(net.add_ptp_link("l", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la));
    net.request_vectors("B", "Traffic Sink.End-to-End Delay (seconds)");  // node pattern matches "B.sink"
    net.request_vectors("l", "point-to-point.utilization -->");
    REQUIRE(run_network(net, SimTime::from_ms(100)));

    auto* delay = net.stats().find("B.sink", "Traffic Sink.End-to-End Delay (seconds)");
    REQUIRE(delay != nullptr);
    REQUIRE(delay->kind() == StatKind::Sample);
    REQUIRE(delay->vector_enabled());
    REQUIRE(delay->series().size() == 5);
    REQUIRE_THAT(delay->samples().mean(), WithinRel(0.009, 1e-12));
    auto* util = net.stats().find("l", "point-to-point.utilization -->");
    REQUIRE(util != nullptr);
    REQUIRE(util->kind() == StatKind::TimeAverage);
    REQUIRE(util->series().size() == 10);
    REQUIRE_THAT(util->scalar(net.run_start(), net.run_end()), WithinRel(40.0, 1e-9));  // 5 x 8 ms of 100 ms
    auto* thr = net.stats().find("l", "point-to-point.throughput (bits/sec) -->");
    REQUIRE(thr->kind() == StatKind::SumPerTime);
    REQUIRE_FALSE(thr->vector_enabled());
    REQUIRE_THAT(thr->scalar(net.run_start(), net.run_end()), WithinRel(400000.0, 1e-12));
    auto* back = net.stats().find("l", "point-to-point.throughput (bits/sec) <--");
    REQUIRE(back != nullptr);
    REQUIRE(back->count() == 0);

    const auto dir = std::filesystem::temp_directory_path() / ("netlab_netmodel_stats_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    {
        auto w = results::RunWriter::create(dir, results::RunMeta{1, net.seed(), 0});
        REQUIRE(w.has_value());
        REQUIRE(net.write_results(*w));
        REQUIRE(w->close());
    }
    auto rr = results::RunReader::open(dir);
    REQUIRE(rr.has_value());
    const auto* sc = rr->scalars().find("l", "point-to-point.throughput (bits/sec) -->");
    REQUIRE(sc != nullptr);
    REQUIRE_THAT(sc->value, WithinRel(400000.0, 1e-12));
    const auto* ds = rr->scalars().find("B.sink", "Traffic Sink.End-to-End Delay (seconds)");
    REQUIRE(ds != nullptr);
    REQUIRE(ds->stat.has_value());
    REQUIRE(ds->stat->count() == 5);
    REQUIRE(rr->scalars().find("l", "point-to-point.throughput (bits/sec) <--") == nullptr);  // never written: no samples
    auto vec = rr->open_vector("B.sink", "Traffic Sink.End-to-End Delay (seconds)");
    REQUIRE(vec.has_value());
    // Six rows for five samples: the series opens with one row at the run's start carrying no
    // value, which is not a sample (tests/test_series_bounds.cpp).
    REQUIRE(vec->size() == 6);
    REQUIRE(vec->at(0).first == 0);
    REQUIRE(std::isnan(vec->at(0).second));
    REQUIRE(vec->at(1).first == SimTime::from_ms(9).ps());
    std::filesystem::remove_all(dir);
}

TEST_CASE("duplex low-level link statistics merge both directions deterministically", "[statistics]") {
    auto build_and_run = [](std::uint32_t partitions, std::uint32_t threads) {
        Network net(3);
        auto a = add_ptp_host(net, "A", std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(10), 8000, 5), std::make_unique<Sink>());
        auto b = add_ptp_host(net, "B", std::make_unique<PeriodicSource>(SimTime::from_ms(2), SimTime::from_ms(10), 8000, 3), std::make_unique<Sink>());
        LinkAttrs la;
        la.data_rate_bps = 1e6;
        la.delay = SimTime::from_ms(1);
        la.ber = 1e-3;
        REQUIRE(net.add_ptp_link("l", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la));
        net.request_vectors("l", "low-level point-to-point.packet loss ratio");
        REQUIRE(run_network(net, SimTime::from_ms(200), partitions, threads));
        const auto* ber = net.stats().find("l", "low-level point-to-point.bit error rate");
        const auto* epp = net.stats().find("l", "low-level point-to-point.bit errors per packet");
        const auto* loss = net.stats().find("l", "low-level point-to-point.packet loss ratio");
        REQUIRE((ber && epp && loss));
        REQUIRE(net.stats().find("l", "low-level point-to-point.bit error rate -->") == nullptr);
        REQUIRE(ber->count() == 8);  // 5 A->B + 3 B->A receptions
        REQUIRE(epp->count() == 8);
        REQUIRE(loss->count() == 8);
        REQUIRE(loss->vector_enabled());
        REQUIRE(loss->series().size() == 8);
        for (std::size_t i = 1; i < loss->series().size(); ++i) REQUIRE(loss->series()[i - 1].first <= loss->series()[i].first);
        // the per-channel statistics stay per direction
        REQUIRE(net.stats().find("B.rx.channel [0]", "point-to-point receiver.bit errors per packet")->count() == 5);
        REQUIRE(net.stats().find("A.rx.channel [0]", "point-to-point receiver.bit errors per packet")->count() == 3);
        REQUIRE_THAT(epp->sum(), WithinRel(static_cast<double>(net.rx_channel(a.node, a.rx, 0).bit_errors + net.rx_channel(b.node, b.rx, 0).bit_errors), 1e-12));
        return std::tuple{ber->samples().mean(), epp->samples().stddev(), loss->samples().mean(), loss->series()};
    };
    auto seq = build_and_run(1, 1);
    auto par = build_and_run(2, 2);
    REQUIRE(seq == par);  // bit-identical whatever the partitioning (fixed merge order)
}

TEST_CASE("statistic registration scales to thousands of nodes", "[statistics][performance]") {
    // 2000 hosts in a duplex chain: ~90k statistics. Registration must be O(n log n); the former
    // linear find per add took tens of seconds here.
    Network net(1);
    const std::size_t n = 2000;
    std::vector<PtpHost> hosts;
    hosts.reserve(n);
    for (std::size_t i = 0; i < n; ++i) hosts.push_back(add_ptp_host(net, "h" + std::to_string(i), std::make_unique<Sink>(), std::make_unique<Sink>()));
    for (std::size_t i = 0; i + 1 < n; ++i) {
        // a second receiver/transmitter pair per hop keeps every host usable as a chain member
        auto tx2 = *net.add_transmitter(hosts[i].node, "tx2", LinkKind::PointToPoint, {TxChannelAttrs{}});
        auto rx2 = *net.add_receiver(hosts[i].node, "rx2", LinkKind::PointToPoint, {RxChannelAttrs{}});
        LinkAttrs la;
        la.delay = SimTime::from_us(1);
        REQUIRE(net.add_ptp_link("l" + std::to_string(i), Endpoint{hosts[i].node, tx2, rx2}, Endpoint{hosts[i + 1].node, hosts[i + 1].tx, hosts[i + 1].rx}, la));
    }
    auto part = partition_network(net, 1);
    kernel::Simulation sim(kernel::Config{1, 1});
    const auto t0 = std::chrono::steady_clock::now();
    REQUIRE(net.attach(sim, part));
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(net.stats().size() > 80000);
    REQUIRE(net.stats().find("h1999.sink", "Traffic Sink.End-to-End Delay (seconds)") != nullptr);
    REQUIRE(secs < 20.0);  // generous for sanitizer builds on a loaded machine; quadratic registration takes minutes
}
