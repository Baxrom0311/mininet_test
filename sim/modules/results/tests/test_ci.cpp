#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "netlab/results/ci.hpp"

using namespace netlab::results;
using Catch::Approx;

TEST_CASE("Student t quantiles match published tables") {
    struct Row { double df, q975, q95, q995; };
    // two-sided 95% -> p=0.975; 90% -> 0.95; 99% -> 0.995 (standard t tables)
    const Row rows[] = {
        {1, 12.7062047, 6.3137515, 63.6567412},
        {2, 4.3026527, 2.9199856, 9.9248432},
        {5, 2.5705818, 2.0150484, 4.0321430},
        {10, 2.2281389, 1.8124611, 3.1692727},
        {30, 2.0422725, 1.6972609, 2.7499957},
        {120, 1.9799304, 1.65765, 2.61742},
    };
    for (const auto& r : rows) {
        REQUIRE(student_t_quantile(0.975, r.df) == Approx(r.q975).epsilon(1e-6));
        REQUIRE(student_t_quantile(0.95, r.df) == Approx(r.q95).epsilon(1e-4));
        REQUIRE(student_t_quantile(0.995, r.df) == Approx(r.q995).epsilon(1e-4));
    }
    REQUIRE(student_t_quantile(0.975, 1e7) == Approx(1.959964).epsilon(1e-5));
}

TEST_CASE("Student t CDF properties") {
    REQUIRE(student_t_cdf(0.0, 7) == Approx(0.5));
    REQUIRE(student_t_cdf(1.3, 7) + student_t_cdf(-1.3, 7) == Approx(1.0));
    REQUIRE(student_t_cdf(1.0, 1) == Approx(0.75));  // Cauchy: 1/2 + atan(1)/pi
    REQUIRE(student_t_quantile(0.25, 5) == Approx(-student_t_quantile(0.75, 5)));
    REQUIRE(std::isnan(student_t_quantile(1.5, 5)));
    REQUIRE(std::isnan(student_t_quantile(0.9, 0)));
}

TEST_CASE("Quantile inverts CDF") {
    for (double df : {1.0, 3.0, 8.5, 40.0})
        for (double p : {0.6, 0.9, 0.99, 0.999}) REQUIRE(student_t_cdf(student_t_quantile(p, df), df) == Approx(p).epsilon(1e-9));
}

TEST_CASE("Confidence interval of {1..5}") {
    std::vector<double> x{1, 2, 3, 4, 5};
    auto ci = confidence_interval(x);
    REQUIRE(ci.n == 5);
    REQUIRE(ci.mean == Approx(3.0));
    REQUIRE(ci.stddev == Approx(std::sqrt(2.5)));
    REQUIRE(ci.half_width == Approx(2.7764451 * std::sqrt(2.5) / std::sqrt(5.0)).epsilon(1e-6));
    REQUIRE(ci.lo == Approx(3.0 - ci.half_width));
    REQUIRE(ci.hi == Approx(3.0 + ci.half_width));
    auto ci99 = confidence_interval(x, 0.99);
    REQUIRE(ci99.half_width > ci.half_width);
}

TEST_CASE("Confidence interval degenerate cases") {
    std::vector<double> one{4.0};
    auto ci = confidence_interval(one);
    REQUIRE(ci.mean == 4.0);
    REQUIRE(std::isnan(ci.half_width));
    std::vector<double> none;
    REQUIRE(confidence_interval(none).n == 0);
}

TEST_CASE("CI coverage on deterministic pseudo-random normal-ish data is near nominal") {
    // LCG + sum of 12 uniforms ~ N(0,1) approx; checks coverage of the true mean 0 at 95%.
    std::uint64_t st = 12345;
    auto u = [&] {
        st = st * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<double>(st >> 11) / 9007199254740992.0;
    };
    int covered = 0, trials = 2000;
    for (int t = 0; t < trials; ++t) {
        std::vector<double> x(10);
        for (auto& v : x) { v = -6.0; for (int k = 0; k < 12; ++k) v += u(); }
        auto ci = confidence_interval(x);
        if (ci.lo <= 0.0 && 0.0 <= ci.hi) ++covered;
    }
    double rate = static_cast<double>(covered) / trials;
    REQUIRE(rate > 0.93);
    REQUIRE(rate < 0.97);
}

TEST_CASE("Batch means") {
    std::vector<double> c(1000, 7.0);
    auto r = batch_means_ci(c, 10);
    REQUIRE(r.has_value());
    REQUIRE(r->mean == Approx(7.0));
    REQUIRE(r->half_width == Approx(0.0).margin(1e-12));
    REQUIRE(r->n == 10);

    std::vector<double> ramp(1005);  // 5 trailing samples are dropped
    for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = static_cast<double>(i);
    auto q = batch_means_ci(ramp, 5);
    REQUIRE(q.has_value());
    REQUIRE(q->mean == Approx(0.5 * (0 + 1004)));  // 5 batches of 201 -> samples 0..1004
    REQUIRE(!batch_means_ci(ramp, 1).has_value());
    REQUIRE(!batch_means_ci(std::span<const double>(ramp).first(3), 5).has_value());
}
