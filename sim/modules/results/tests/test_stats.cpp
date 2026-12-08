#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "netlab/results/stats.hpp"

using namespace netlab;
using namespace netlab::results;
using Catch::Approx;

TEST_CASE("SampleStat matches analytic values for 1..n") {
    SampleStat s;
    for (int i = 1; i <= 100; ++i) s.add(i);
    REQUIRE(s.count() == 100);
    REQUIRE(s.sum() == 5050.0);
    REQUIRE(s.min() == 1.0);
    REQUIRE(s.max() == 100.0);
    REQUIRE(s.mean() == Approx(50.5));
    REQUIRE(s.variance() == Approx(100.0 * 101.0 / 12.0));  // unbiased variance of 1..n is n(n+1)/12
    REQUIRE(s.stddev() == Approx(std::sqrt(100.0 * 101.0 / 12.0)));
}

TEST_CASE("SampleStat empty and single sample") {
    SampleStat s;
    REQUIRE(std::isnan(s.mean()));
    REQUIRE(std::isnan(s.min()));
    s.add(3.0);
    REQUIRE(s.mean() == 3.0);
    REQUIRE(std::isnan(s.variance()));
}

TEST_CASE("SampleStat is numerically stable with a large offset") {
    SampleStat s;
    for (int i = 0; i < 1000; ++i) s.add(1e9 + (i % 2 ? 1.0 : -1.0));
    REQUIRE(s.mean() == Approx(1e9));
    REQUIRE(s.variance() == Approx(1000.0 / 999.0).epsilon(1e-6));
}

TEST_CASE("SampleStat merge equals sequential accumulation") {
    SampleStat a, b, all;
    for (int i = 0; i < 37; ++i) { a.add(i * 0.5); all.add(i * 0.5); }
    for (int i = 0; i < 61; ++i) { b.add(100.0 - i * 1.3); all.add(100.0 - i * 1.3); }
    a.merge(b);
    REQUIRE(a.count() == all.count());
    REQUIRE(a.mean() == Approx(all.mean()));
    REQUIRE(a.variance() == Approx(all.variance()));
    REQUIRE(a.min() == all.min());
    REQUIRE(a.max() == all.max());
}

TEST_CASE("TimeAverage integrates a step function exactly") {
    TimeAverage ta(SimTime::from_seconds(0), 0.0);
    ta.update(SimTime::from_seconds(1), 10.0);
    ta.update(SimTime::from_seconds(3), 4.0);
    auto end = SimTime::from_seconds(5);
    REQUIRE(ta.integral(end) == Approx(28.0));  // 0*1 + 10*2 + 4*2
    REQUIRE(ta.average(end) == Approx(5.6));
    REQUIRE(ta.min() == 0.0);
    REQUIRE(ta.max() == 10.0);
    REQUIRE(std::isnan(ta.average(SimTime::from_seconds(0))));
}

TEST_CASE("TimeAverage of an M/M/1-like on/off signal equals duty cycle") {
    TimeAverage ta(SimTime::from_ms(0), 0.0);
    for (int i = 0; i < 1000; ++i) {
        ta.update(SimTime::from_ms(i * 10 + 2), 1.0);
        ta.update(SimTime::from_ms(i * 10 + 10), 0.0);
    }
    REQUIRE(ta.average(SimTime::from_ms(10000)) == Approx(0.8).epsilon(1e-12));
}

TEST_CASE("Histogram bins, PDF and CDF") {
    auto h = Histogram::uniform(0.0, 10.0, 10);
    for (int i = 0; i < 10; ++i) h.add(i + 0.5);
    h.add(-1.0);
    h.add(10.0);  // upper edge is overflow
    h.add(25.0);
    REQUIRE(h.total() == 13);
    REQUIRE(h.underflow() == 1);
    REQUIRE(h.overflow() == 2);
    for (std::size_t i = 0; i < 10; ++i) REQUIRE(h.count(i) == 1);
    REQUIRE(h.pdf(3) == Approx(1.0 / 13.0));
    REQUIRE(h.cdf(0) == Approx(2.0 / 13.0));
    REQUIRE(h.cdf(9) == Approx(11.0 / 13.0));
    REQUIRE(h.quantile(1.0) == Approx(10.0));
}

TEST_CASE("Histogram PDF integrates to in-range probability; custom edges") {
    auto h = Histogram::with_edges({0.0, 1.0, 3.0, 7.0});
    for (int i = 0; i < 100; ++i) h.add(i % 7 + 0.25);  // values 0.25..6.25
    double area = 0;
    for (std::size_t i = 0; i < h.bins(); ++i) area += h.pdf(i) * (h.edges()[i + 1] - h.edges()[i]);
    REQUIRE(area == Approx(1.0));
    REQUIRE(h.quantile(0.5) > 1.0);
    REQUIRE(h.quantile(0.5) < 7.0);
}

TEST_CASE("Histogram uniform samples give flat PDF") {
    auto h = Histogram::uniform(0.0, 1.0, 20);
    for (int i = 0; i < 20000; ++i) h.add((i + 0.5) / 20000.0);
    for (std::size_t i = 0; i < 20; ++i) REQUIRE(h.pdf(i) == Approx(1.0));
    REQUIRE(h.quantile(0.25) == Approx(0.25).margin(1e-9));
}

TEST_CASE("BucketCollector modes") {
    auto run = [](BucketMode mode, std::vector<std::pair<SimTime, double>> samples) {
        std::vector<std::pair<double, double>> out;
        BucketCollector bc(SimTime::from_seconds(0), SimTime::from_seconds(1), mode,
                           [&](SimTime t, double v) { out.emplace_back(t.seconds(), v); });
        for (auto& [t, v] : samples) bc.add(t, v);
        bc.advance(SimTime::from_seconds(4));
        return out;
    };
    std::vector<std::pair<SimTime, double>> s{{SimTime::from_ms(100), 2.0}, {SimTime::from_ms(600), 6.0},
                                              {SimTime::from_ms(2500), 5.0}};
    auto sum = run(BucketMode::sum, s);
    REQUIRE(sum.size() == 4);
    REQUIRE(sum[0].second == 8.0);
    REQUIRE(sum[1].second == 0.0);
    REQUIRE(sum[2].second == 5.0);
    auto cnt = run(BucketMode::count, s);
    REQUIRE(cnt[0].second == 2.0);
    auto mean = run(BucketMode::sample_mean, s);
    REQUIRE(mean.size() == 2);  // empty buckets emit nothing
    REQUIRE(mean[0].second == 4.0);
    auto mx = run(BucketMode::max, s);
    REQUIRE(mx[0].second == 6.0);
    auto mn = run(BucketMode::min, s);
    REQUIRE(mn[0].second == 2.0);
    auto rate = run(BucketMode::sum_per_time, {{SimTime::from_ms(500), 1000.0}});
    REQUIRE(rate[0].second == Approx(1000.0));
    REQUIRE(rate[0].first == Approx(1.0));
}

TEST_CASE("BucketCollector time_average holds value across buckets") {
    std::vector<double> out;
    BucketCollector bc(SimTime::from_seconds(0), SimTime::from_seconds(1), BucketMode::time_average,
                       [&](SimTime, double v) { out.push_back(v); });
    bc.add(SimTime::from_ms(500), 4.0);   // 0 for first half, 4 afterwards
    bc.add(SimTime::from_ms(2500), 1.0);  // 4 through bucket 2, then 1
    bc.advance(SimTime::from_seconds(3));
    REQUIRE(out.size() == 3);
    REQUIRE(out[0] == Approx(2.0));
    REQUIRE(out[1] == Approx(4.0));
    REQUIRE(out[2] == Approx(2.5));  // 4*0.5 + 1*0.5
}
