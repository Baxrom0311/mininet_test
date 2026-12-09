// The progress-callback overload of Network::run: the callback walks simulation time in fixed
// steps and stepping the kernel must not change a single result.
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cmath>
#include <memory>
#include <vector>

#include "test_helpers.hpp"

using namespace nmtest;

namespace {

struct Scenario {
    std::unique_ptr<Network> net;
    PtpHost a, b;
    behaviours::Sink* sink = nullptr;
};

Scenario build(std::uint64_t seed) {
    Scenario s;
    s.net = std::make_unique<Network>(seed);
    auto sink = std::make_unique<behaviours::Sink>();
    behaviours::Sink* sink_ptr = sink.get();
    s.a = add_ptp_host(*s.net, "a", std::make_unique<behaviours::PeriodicSource>(SimTime{}, SimTime::from_ms(10), 1024),
                       std::make_unique<behaviours::Sink>(), Position{}, 1e6);
    s.b = add_ptp_host(*s.net, "b", std::make_unique<behaviours::PeriodicSource>(SimTime::max(), SimTime::from_ms(10), 1024),
                       std::move(sink), Position{1000, 0, 0}, 1e6);
    s.sink = sink_ptr;
    LinkAttrs la;
    la.data_rate_bps = 1e6;
    la.delay = SimTime::from_ms(1);
    (void)s.net->add_ptp_link("l", Endpoint{s.a.node, s.a.tx, s.a.rx}, Endpoint{s.b.node, s.b.tx, s.b.rx}, la);
    return s;
}

std::vector<double> stat_values(const Network& net) {
    std::vector<double> out;
    for (const auto& st : net.stats().all()) out.push_back(st->scalar(net.run_start(), net.run_end()));
    return out;
}

// Bit-identical comparison: an unwritten statistic scalar is NaN, which never compares equal.
bool same_values(const std::vector<double>& a, const std::vector<double>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const bool both_nan = std::isnan(a[i]) && std::isnan(b[i]);
        if (!both_nan && std::bit_cast<std::uint64_t>(a[i]) != std::bit_cast<std::uint64_t>(b[i])) return false;
    }
    return true;
}

}  // namespace

TEST_CASE("progress callbacks step simulation time and leave the results untouched") {
    auto plain = build(3);
    auto part = partition_network(*plain.net, 1);
    kernel::Simulation sim1(kernel::Config{1, 1});
    REQUIRE(plain.net->attach(sim1, part).has_value());
    REQUIRE(plain.net->run(sim1, SimTime::from_seconds(1.0)).has_value());

    auto stepped = build(3);
    auto part2 = partition_network(*stepped.net, 1);
    kernel::Simulation sim2(kernel::Config{1, 1});
    REQUIRE(stepped.net->attach(sim2, part2).has_value());
    std::vector<std::int64_t> reported;
    REQUIRE(stepped.net
                ->run(sim2, SimTime::from_seconds(1.0), SimTime::from_ms(100),
                      [&](SimTime t) { reported.push_back(t.ps()); })
                .has_value());

    // 100 ms steps over 1 s: boundaries 0.1 .. 0.9 plus the final call at 1.0.
    REQUIRE(reported.size() == 10);
    CHECK(reported.front() == SimTime::from_ms(100).ps());
    CHECK(reported.back() == SimTime::from_seconds(1.0).ps());
    for (std::size_t i = 1; i < reported.size(); ++i) CHECK(reported[i] > reported[i - 1]);

    CHECK(sim2.events_executed() == sim1.events_executed());
    CHECK(sim2.windows_executed() > sim1.windows_executed());  // only the window cut differs
    CHECK(stepped.sink->received() == plain.sink->received());
    CHECK(same_values(stat_values(*stepped.net), stat_values(*plain.net)));
    CHECK(stepped.net->merged_trace().size() == plain.net->merged_trace().size());
}

TEST_CASE("a zero interval or an empty callback reports nothing") {
    auto s = build(3);
    auto part = partition_network(*s.net, 1);
    kernel::Simulation sim(kernel::Config{1, 1});
    REQUIRE(s.net->attach(sim, part).has_value());
    int calls = 0;
    REQUIRE(s.net->run(sim, SimTime::from_seconds(0.5), SimTime{}, [&](SimTime) { ++calls; }).has_value());
    CHECK(calls == 0);
    CHECK(sim.windows_executed() == 1);
}

TEST_CASE("an interval larger than the run still reports exactly once, at the end") {
    auto s = build(3);
    auto part = partition_network(*s.net, 1);
    kernel::Simulation sim(kernel::Config{1, 1});
    REQUIRE(s.net->attach(sim, part).has_value());
    std::vector<std::int64_t> reported;
    REQUIRE(s.net->run(sim, SimTime::from_seconds(0.5), SimTime::from_seconds(10),
                       [&](SimTime t) { reported.push_back(t.ps()); })
                .has_value());
    REQUIRE(reported.size() == 1);
    CHECK(reported.front() == SimTime::from_seconds(0.5).ps());
}
