// The traffic generators: acceptance tests 30 and 31 of spec 19, plus the distribution-driven
// packet sizes and interarrivals checked against their configured means.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>

#include "netlab/apps/register.hpp"
#include "netlab/apps/traf_gen.hpp"
#include "netlab/process/models.hpp"
#include "netlab/process/module.hpp"

using namespace netlab;
using namespace netlab::apps;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

struct GenNet {
    process::Network net;
    ObjId gen = kInvalidObjId, sink = kInvalidObjId;

    explicit GenNet(const char* model, std::uint64_t seed = 1, std::uint32_t partitions = 1,
                    std::uint32_t threads = 1)
        : net(process::NetworkConfig{.seed = seed, .partitions = partitions, .threads = threads}) {
        register_models(net, std::make_shared<AppsEnv>());
        process::models::register_std_models(net.models());  // the sink
        const ObjId node = *net.add_node("station", 0);
        process::ModuleAttrs ga;
        ga.process_model = model;
        gen = *net.add_module(node, "generator", process::ModuleKind::Processor, ga);
        process::ModuleAttrs sa;
        sa.process_model = "sink";
        const ObjId snode = *net.add_node("sink_node", partitions > 1 ? 1u : 0u);
        sink = *net.add_module(snode, "sink", process::ModuleKind::Processor, sa);
        (void)net.add_stream(gen, sink,
                             process::StreamAttrs{.src_index = 0, .dest_index = 0, .delay = SimTime::from_ms(1)});
    }
    void set(std::string_view name, std::string value) { net.set_attr(gen, name, process::AttrValue{value}); }
    void set(std::string_view name, double value) { net.set_attr(gen, name, process::AttrValue{value}); }
    void run(double seconds) { (void)net.run_until(SimTime::from_seconds(seconds)); }
    std::vector<process::Sample> stat(std::string_view name) const {
        if (const auto* v = net.local_stat(gen, name)) return *v;
        return {};
    }
    std::vector<double> send_times() const {
        std::vector<double> v;
        for (const auto& s : stat("Generator.Traffic Sent (packets/sec)"))
            if (s.value == 1) v.push_back(s.time.seconds());
        return v;
    }
};

}  // namespace

TEST_CASE("simple_source with the shipped defaults", "[trafgen]") {
    // acceptance test 30
    GenNet g("simple_source");
    g.run(20);
    CHECK(g.net.errors().empty());
    const auto times = g.send_times();
    REQUIRE(times.size() == 11);  // t = 10, 11, ... 20
    for (std::size_t i = 0; i < times.size(); ++i) CHECK_THAT(times[i], WithinAbs(10.0 + static_cast<double>(i), 1e-9));
    for (const auto& s : g.stat("Generator.Packet Size (bits)")) CHECK(s.value == 1024);
    // The interarrival statistic is written by the transition executive from the value the
    // *previous* state's enter executive drew, and `init` draws one before scheduling the start
    // interrupt, so the first sample is that first drawn interarrival - not 0 (spec 15.1).
    const auto ia = g.stat("Generator.Packet Interarrival Time (secs)");
    REQUIRE(ia.size() == times.size());
    for (std::size_t i = 0; i < ia.size(); ++i) CHECK_THAT(ia[i].value, WithinAbs(1.0, 1e-12));
    // every packet but the last reached the sink before the run ended (1 ms link delay)
    const auto* received = g.net.local_stat(g.sink, "Traffic Sink.Traffic Received (packets)");
    REQUIRE(received);
    CHECK(received->size() == times.size() - 1);
}

TEST_CASE("simple_source Stop Time and the Infinity symbol", "[trafgen]") {
    {
        GenNet g("simple_source");
        g.set("Stop Time", 15.0);
        g.run(40);
        CHECK(g.net.errors().empty());
        const auto times = g.send_times();
        // packets at 10 .. 14: the stop interrupt of t = 15 was scheduled first (at init), so it
        // is processed before the generation interrupt of the same instant, which it cancels.
        REQUIRE(times.size() == 5);
        CHECK_THAT(times.front(), WithinAbs(10.0, 1e-9));
        CHECK_THAT(times.back(), WithinAbs(14.0, 1e-9));
    }
    {
        GenNet g("simple_source");
        g.set("Start Time", SimpleSource::kInfinity);  // the symbol `Infinity` disables the source
        g.run(40);
        CHECK(g.send_times().empty());
        CHECK(g.net.errors().empty());
    }
    {
        GenNet g("simple_source");
        g.set("Start Time", 10.0);
        g.set("Stop Time", 5.0);  // a stop time that is not after the start time disables it
        g.run(40);
        CHECK(g.send_times().empty());
        bool warned = false;
        for (const auto& line : g.net.logs())
            if (line.find("stop time") != std::string::npos) warned = true;
        CHECK(warned);
    }
}

TEST_CASE("simple_source interarrivals and sizes follow their distributions", "[trafgen]") {
    GenNet g("simple_source", 12345);
    g.set("Packet Interarrival Time", std::string("exponential (0.1)"));
    g.set("Packet Size", std::string("exponential (2048)"));
    g.set("Start Time", 0.0);
    g.run(2000);
    const auto sizes = g.stat("Generator.Packet Size (bits)");
    REQUIRE(sizes.size() > 15000);
    double sum = 0, sum_sq = 0;
    for (const auto& s : sizes) {
        sum += s.value;
        sum_sq += s.value * s.value;
    }
    const double n = static_cast<double>(sizes.size());
    const double mean = sum / n;
    const double var = sum_sq / n - mean * mean;
    // exponential: mean 2048, standard deviation 2048; 4 standard errors of the mean is ~65
    CHECK_THAT(mean, WithinAbs(2048.0, 100.0));
    CHECK_THAT(std::sqrt(var), WithinRel(2048.0, 0.1));
    const auto ia = g.stat("Generator.Packet Interarrival Time (secs)");
    double isum = 0;
    for (std::size_t i = 1; i < ia.size(); ++i) isum += ia[i].value;
    CHECK_THAT(isum / static_cast<double>(ia.size() - 1), WithinAbs(0.1, 0.005));
}

TEST_CASE("bursty_source ON/OFF pattern", "[trafgen]") {
    // acceptance test 31
    GenNet g("bursty_source");
    g.set("Start Time", std::string("constant (5.0)"));
    g.set("ON State Time", std::string("constant (10.0)"));
    g.set("OFF State Time", std::string("constant (90.0)"));
    g.set("Interarrival Time", std::string("constant (1.0)"));
    g.set("Packet Size", std::string("constant (1024)"));
    g.run(260);
    CHECK(g.net.errors().empty());
    std::vector<double> times;
    for (const auto& s : *g.net.local_stat(g.gen, "Traffic Source.Traffic Sent (packets)")) times.push_back(s.time.seconds());
    REQUIRE(times.size() >= 20);
    // the first ON period starts after the first OFF period: 5 + 90 = 95
    CHECK_THAT(times[0], WithinAbs(95.0, 1e-9));
    // one packet per second while the ON period lasts (95 .. 104)
    for (int i = 0; i < 10; ++i) CHECK_THAT(times[static_cast<std::size_t>(i)], WithinAbs(95.0 + i, 1e-9));
    // the next ON period starts at 105 + 90 = 195
    CHECK_THAT(times[10], WithinAbs(195.0, 1e-9));
    for (const auto& s : *g.net.local_stat(g.gen, "Traffic Source.Traffic Sent (bits)")) CHECK(s.value == 8192);
    // the status statistic is written for every packet
    CHECK(g.net.local_stat(g.gen, "Traffic Source.Packet Generation Status")->size() == times.size());
    // and the global twins carry the same samples
    CHECK(g.net.global_stat("Traffic Source.Traffic Sent (packets)").size() == times.size());
}

TEST_CASE("bursty_source Never never starts", "[trafgen]") {
    GenNet g("bursty_source");
    g.set("Start Time", std::string("Never"));
    g.run(300);
    const auto* sent = g.net.local_stat(g.gen, "Traffic Source.Traffic Sent (packets)");
    REQUIRE(sent);  // the statistic is registered, but nothing is ever written to it
    CHECK(sent->empty());
    CHECK(g.net.errors().empty());
}

TEST_CASE("generator results are identical across partitions and threads", "[trafgen][determinism]") {
    auto run = [](std::uint32_t parts, std::uint32_t threads) {
        GenNet g("simple_source", 99, parts, threads);
        g.set("Packet Interarrival Time", std::string("exponential (0.05)"));
        g.set("Packet Size", std::string("exponential (1024)"));
        g.set("Start Time", 0.0);
        g.run(200);
        std::vector<std::pair<double, double>> out;
        for (const auto& s : g.stat("Generator.Packet Size (bits)")) out.push_back({s.time.seconds(), s.value});
        return out;
    };
    const auto base = run(1, 1);
    REQUIRE(base.size() > 3000);
    for (auto [p, t] : {std::pair{1u, 2u}, std::pair{2u, 1u}, std::pair{2u, 2u}, std::pair{2u, 4u}, std::pair{2u, 8u}})
        CHECK(run(p, t) == base);
}
