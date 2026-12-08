// Goodness-of-fit tests. All seeds are fixed, so outcomes are deterministic; thresholds
// are the alpha = 0.001 critical values, i.e. a correct sampler would fail a given test
// with probability 0.1% over random seeds. If a test fails, investigate -- do not just
// change the seed.
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

#include "netlab/rng/distributions.hpp"
#include "netlab/rng/pdf_spec.hpp"

using namespace netlab::rng;

namespace {

constexpr std::size_t kN = 20000;

Distribution make(const std::string& s) {
    auto d = Distribution::parse(s);
    REQUIRE(d);
    return *d;
}

// Kolmogorov-Smirnov: D_n < 1.949/sqrt(n) is the alpha=0.001 acceptance region.
void ks(const std::string& spec, const std::function<double(double)>& cdf, std::uint64_t seed) {
    INFO(spec);
    const auto d = make(spec);
    Rng r(seed, 100);
    std::vector<double> x(kN);
    for (auto& v : x) v = d.sample(r);
    std::sort(x.begin(), x.end());
    double dmax = 0;
    for (std::size_t i = 0; i < kN; ++i) {
        const double f = cdf(x[i]);
        dmax = std::max({dmax, f - static_cast<double>(i) / kN, static_cast<double>(i + 1) / kN - f});
    }
    INFO("D=" << dmax);
    REQUIRE(dmax < 1.949 / std::sqrt(static_cast<double>(kN)));
}

// Regularised lower incomplete gamma P(a,x) by series (adequate for the moderate a, x used).
double gamma_p(double a, double x) {
    if (x <= 0) return 0;
    double term = 1.0 / a, sum = term;
    for (int n = 1; n < 2000; ++n) {
        term *= x / (a + n);
        sum += term;
        if (term < 1e-17 * sum) break;
    }
    return sum * std::exp(-x + a * std::log(x) - std::lgamma(a));
}

// Chi-square upper critical value at alpha=0.001 via Wilson-Hilferty (z=3.0902).
double chi2_crit(double k) {
    const double t = 2.0 / (9.0 * k);
    return k * std::pow(1.0 - t + 3.0902 * std::sqrt(t), 3);
}

void chi2_discrete(const std::string& spec, const std::function<double(std::int64_t)>& pmf, std::int64_t lo,
                   std::int64_t hi, std::uint64_t seed) {
    INFO(spec);
    constexpr int n = 200000;
    const auto d = make(spec);
    Rng r(seed, 200);
    std::vector<double> counts(static_cast<std::size_t>(hi - lo + 1), 0.0);
    double below = 0, above = 0;
    for (int i = 0; i < n; ++i) {
        const auto v = static_cast<std::int64_t>(d.sample(r));
        if (v < lo) below += 1;
        else if (v > hi) above += 1;
        else counts[static_cast<std::size_t>(v - lo)] += 1;
    }
    // Build bins (expected >= 20), pooling neighbours; tails folded into end bins.
    std::vector<std::pair<double, double>> bins;  // (observed, expected)
    double obs = below, exp_ = 0;
    double covered = 0;
    for (std::int64_t k = lo; k <= hi; ++k) {
        const double p = pmf(k);
        covered += p;
        obs += counts[static_cast<std::size_t>(k - lo)];
        exp_ += p * n;
        if (exp_ >= 20) { bins.emplace_back(obs, exp_); obs = 0; exp_ = 0; }
    }
    obs += above;
    exp_ += (1.0 - covered) * n;
    if (exp_ > 0 || obs > 0) {
        if (bins.empty() || exp_ >= 20) bins.emplace_back(obs, exp_);
        else { bins.back().first += obs; bins.back().second += exp_; }
    }
    double chi2 = 0;
    for (auto& [o, e] : bins) chi2 += (o - e) * (o - e) / e;
    const double dof = static_cast<double>(bins.size()) - 1;
    INFO("chi2=" << chi2 << " dof=" << dof);
    REQUIRE(dof >= 1);
    REQUIRE(chi2 < chi2_crit(dof));
}

void moments(const std::string& spec, std::uint64_t seed, double var_rel_tol = 0.05) {
    INFO(spec);
    constexpr int n = 400000;
    const auto d = make(spec);
    Rng r(seed, 300);
    double s = 0, ss = 0;
    for (int i = 0; i < n; ++i) {
        const double v = d.sample(r);
        s += v;
        ss += v * v;
    }
    const double m = s / n, var = ss / n - m * m;
    REQUIRE(std::fabs(m - d.mean()) < 5.0 * std::sqrt(d.variance() / n) + 1e-12);
    REQUIRE(std::fabs(var - d.variance()) <= var_rel_tol * d.variance() + 1e-12);
}

double phi(double z) { return 0.5 * std::erfc(-z / std::sqrt(2.0)); }

}  // namespace

TEST_CASE("KS: continuous distributions fit their CDFs") {
    ks("uniform(2,5)", [](double x) { return std::clamp((x - 2) / 3, 0.0, 1.0); }, 1);
    ks("exponential(0.5)", [](double x) { return 1 - std::exp(-x / 0.5); }, 2);
    ks("normal(3,2)", [](double x) { return phi((x - 3) / 2); }, 3);
    ks("lognormal(0.5,0.75)", [](double x) { return x <= 0 ? 0.0 : phi((std::log(x) - 0.5) / 0.75); }, 4);
    ks("gamma(0.5,2)", [](double x) { return gamma_p(0.5, x / 2); }, 5);   // shape < 1 path
    ks("gamma(2.5,1.5)", [](double x) { return gamma_p(2.5, x / 1.5); }, 6);
    ks("gamma(9,0.5)", [](double x) { return gamma_p(9, x / 0.5); }, 7);
    ks("erlang(4,2)", [](double x) { return gamma_p(4, x / 2); }, 8);
    ks("erlang(40,1)", [](double x) { return gamma_p(40, x); }, 9);    // multi-block product path
    ks("weibull(1.5,3)", [](double x) { return 1 - std::exp(-std::pow(x / 3, 1.5)); }, 10);
    ks("pareto(2.5,4)", [](double x) { return x < 4 ? 0.0 : 1 - std::pow(4 / x, 2.5); }, 11);
    ks("triangular(1,2,5)", [](double x) {
        if (x <= 1) return 0.0;
        if (x <= 2) return (x - 1) * (x - 1) / (4.0 * 1.0);
        if (x < 5) return 1 - (5 - x) * (5 - x) / (4.0 * 3.0);
        return 1.0;
    }, 12);
}

TEST_CASE("chi-square: discrete distributions fit their pmfs") {
    auto pois = [](double l) { return [l](std::int64_t k) { return std::exp(static_cast<double>(k) * std::log(l) - l - std::lgamma(static_cast<double>(k) + 1)); }; };
    chi2_discrete("poisson(2.5)", pois(2.5), 0, 20, 21);
    chi2_discrete("poisson(29)", pois(29), 0, 80, 22);    // Knuth branch upper edge
    chi2_discrete("poisson(30)", pois(30), 0, 90, 23);    // PTRS branch lower edge
    chi2_discrete("poisson(250)", pois(250), 150, 350, 24);

    auto binom = [](double n, double p) {
        return [n, p](std::int64_t k) {
            const double kd = static_cast<double>(k);
            return std::exp(std::lgamma(n + 1) - std::lgamma(kd + 1) - std::lgamma(n - kd + 1) + kd * std::log(p) + (n - kd) * std::log1p(-p));
        };
    };
    chi2_discrete("binomial(20,0.3)", binom(20, 0.3), 0, 20, 31);
    chi2_discrete("binomial(40,0.9)", binom(40, 0.9), 0, 40, 32);   // flip + inversion
    chi2_discrete("binomial(1000,0.4)", binom(1000, 0.4), 300, 500, 33);  // BTRS
    chi2_discrete("binomial(500,0.8)", binom(500, 0.8), 330, 470, 34);    // BTRS + flip

    chi2_discrete("geometric(0.2)", [](std::int64_t k) { return 0.2 * std::pow(0.8, static_cast<double>(k)); }, 0, 60, 41);
    chi2_discrete("geometric(0.9)", [](std::int64_t k) { return 0.9 * std::pow(0.1, static_cast<double>(k)); }, 0, 8, 42);
    chi2_discrete("bernoulli(0.3)", [](std::int64_t k) { return k ? 0.3 : 0.7; }, 0, 1, 43);
    chi2_discrete("uniform_int(3,9)", [](std::int64_t) { return 1.0 / 7; }, 3, 9, 44);
}

TEST_CASE("chi-square: discrete/empirical via alias method") {
    const double w[] = {5, 1, 0, 3, 11, 0.5, 2.5};
    double tot = 0;
    for (double x : w) tot += x;
    chi2_discrete("discrete(5,1,0,3,11,0.5,2.5)", [&](std::int64_t k) { return w[k] / tot; }, 0, 6, 51);

    // Value form: outcomes 10,20,40 with weights 1,2,1.
    const auto d = make("empirical(10:1,20:2,40:1)");
    Rng r(52, 1);
    int c10 = 0, c20 = 0, c40 = 0;
    constexpr int n = 100000;
    for (int i = 0; i < n; ++i) {
        const double v = d.sample(r);
        if (v == 10) ++c10; else if (v == 20) ++c20; else if (v == 40) ++c40; else FAIL("bad outcome");
    }
    auto z = [&](int c, double p) { return std::fabs(c - n * p) / std::sqrt(n * p * (1 - p)); };
    REQUIRE(z(c10, 0.25) < 4);
    REQUIRE(z(c20, 0.5) < 4);
    REQUIRE(z(c40, 0.25) < 4);
    // zero-weight outcomes are never drawn
    const auto zw = make("discrete(0,1,0,1)");
    for (int i = 0; i < 20000; ++i) { const double v = zw.sample(r); REQUIRE((v == 1 || v == 3)); }
}

TEST_CASE("sample mean and variance agree with analytic moments") {
    moments("uniform(-1,3)", 61);
    moments("uniform_int(0,10)", 62);
    moments("exponential(2)", 63);
    moments("normal(5,3)", 64);
    moments("lognormal(0,0.5)", 65);
    moments("gamma(0.7,3)", 66);
    moments("gamma(5,0.2)", 67);
    moments("erlang(6,1.5)", 68);
    moments("weibull(2,4)", 69);
    moments("pareto(6,2)", 70, 0.15);  // finite but heavy 4th moment: looser variance bound
    moments("triangular(0,1,10)", 71);
    moments("poisson(4)", 72);
    moments("poisson(400)", 73);
    moments("binomial(30,0.25)", 74);
    moments("binomial(2000,0.6)", 75);
    moments("geometric(0.3)", 76);
    moments("bernoulli(0.15)", 77);
    moments("discrete(1:3,4:1,9:6)", 78);
}

TEST_CASE("edge cases are well-defined") {
    Rng r(1);
    REQUIRE(poisson(r, 0) == 0);
    REQUIRE(binomial(r, 10, 0) == 0);
    REQUIRE(binomial(r, 10, 1) == 10);
    REQUIRE(binomial(r, 0, 0.5) == 0);
    REQUIRE(geometric(r, 1.0) == 0);
    REQUIRE(normal(r, 4.0, 0.0) == 4.0);
    REQUIRE(triangular(r, 2, 2, 2) == 2);
    for (int i = 0; i < 1000; ++i) {
        const double t = triangular(r, 0, 0, 1);  // mode at the left edge
        REQUIRE(t >= 0);
        REQUIRE(t <= 1);
        REQUIRE(std::isfinite(exponential(r, 1)));
        REQUIRE(std::isfinite(weibull(r, 1, 1)));
    }
}

TEST_CASE("distribution draws are pinned (regression guard)") {
    Rng r(2024, 5);
    // Integer-valued draws are exactly reproducible across platforms.
    REQUIRE(poisson(r, 3.0) == 3);
    REQUIRE(binomial(r, 100, 0.5) == 47);
    REQUIRE(geometric(r, 0.25) == 11);
    REQUIRE(make("discrete(1,2,3,4)").sample(r) == 1.0);
    // Real-valued draws agree to libm precision.
    REQUIRE(std::fabs(exponential(r, 2.0) - 5.0257333961734405) < 1e-12);
    REQUIRE(std::fabs(normal(r, 0.0, 1.0) - 0.39495542945190132) < 1e-12);
}
