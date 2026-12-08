// Adversarial review tests: edge cases and cross-checks against independent references.
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>

#include "netlab/rng/pdf_spec.hpp"

using namespace netlab::rng;

TEST_CASE("mul_hi64 matches 128-bit reference", "[adv]") {
    Rng r(5);
    for (int i = 0; i < 100000; ++i) {
        const auto a = r.next_u64(), b = r.next_u64();
        __extension__ typedef unsigned __int128 u128;
        const auto ref = static_cast<std::uint64_t>((static_cast<u128>(a) * b) >> 64);
        REQUIRE(mul_hi64(a, b) == ref);
    }
    REQUIRE(mul_hi64(~0ULL, ~0ULL) == ~0ULL - 1);
    REQUIRE(mul_hi64(0, ~0ULL) == 0);
}

TEST_CASE("uniform_int extremes", "[adv]") {
    Rng r(1);
    constexpr auto mn = std::numeric_limits<std::int64_t>::min();
    constexpr auto mx = std::numeric_limits<std::int64_t>::max();
    for (int i = 0; i < 1000; ++i) {
        (void)r.uniform_int(mn, mx);
        const auto v = r.uniform_int(mn, mn + 2);
        REQUIRE(v >= mn);
        REQUIRE(v <= mn + 2);
        const auto w = r.uniform_int(mx - 1, mx);
        REQUIRE(w >= mx - 1);
    }
    REQUIRE(r.uniform_int(5, 5) == 5);
}

TEST_CASE("below is unbiased for awkward bounds", "[adv]") {
    Rng r(2);
    const std::uint64_t bound = (1ULL << 63) + 1;  // worst case for modulo bias
    std::size_t low = 0;
    constexpr int n = 40000;
    for (int i = 0; i < n; ++i) low += r.below(bound) < (bound / 2) ? 1 : 0;
    REQUIRE(std::abs(static_cast<double>(low) / n - 0.5) < 0.02);
}

TEST_CASE("binomial with huge n and tiny p keeps its mean", "[adv]") {
    Rng r(3);
    const double n = 1e15, p = 1e-14;  // mean 10; 1-p is inexact in double
    double sum = 0;
    constexpr int N = 20000;
    for (int i = 0; i < N; ++i) sum += static_cast<double>(binomial(r, static_cast<std::int64_t>(n), p));
    REQUIRE(std::abs(sum / N - 10.0) < 0.2);
    // p below machine epsilon: 1-p == 1.0
    double s2 = 0;
    for (int i = 0; i < N; ++i) s2 += static_cast<double>(binomial(r, 1'000'000'000'000'000'000LL, 1e-18 * 5));
    REQUIRE(std::abs(s2 / N - 5.0) < 0.2);
}

TEST_CASE("uniform_real stays below hi", "[adv]") {
    Rng r(4);
    for (int i = 0; i < 1000000; ++i) {
        const double v = uniform_real(r, 1.0, 1.0 + 1e-15);
        REQUIRE(v < 1.0 + 1e-15);
        REQUIRE(v >= 1.0);
    }
}

TEST_CASE("PdfSpec parse edge cases", "[adv]") {
    for (const char* bad : {"", "exponential", "exponential(", "exponential)", "exponential(1))", "exponential(1,)",
                            "exponential(,1)", "exponential(1,,2)", "exponential(nan)", "exponential(inf)",
                            "exponential(1e999)", "exponential(0x10)", "(1)", "exponential(0)", "exponential(-1)",
                            "exponential(1 2)", "uniform(2,1)", "uniform(1:2,3:4)", "discrete(1,2:3)",
                            "discrete()", "discrete(0,0)", "discrete(-1,2)", "discrete(1:1,2:-1)", "geometric(0)",
                            "binomial(2.5,0.5)", "binomial(5,1.5)", "erlang(0,1)", "erlang(2.5,1)", "triangular(0,5,3)",
                            "poisson(-1)", "bernoulli(2)", "foo(1)", "constant()", "constant(1,2)"})
        REQUIRE_FALSE(Distribution::parse(bad));
    REQUIRE(Distribution::parse("  EXPONENTIAL ( 0.5 ) "));
    REQUIRE(Distribution::parse("constant(+3)"));
    REQUIRE(Distribution::parse("constant(-0)"));
    REQUIRE(Distribution::parse("constant(1e-3)"));
    REQUIRE(Distribution::parse("empirical(1:1,2:3)"));
}

TEST_CASE("PdfSpec round trip over many specs", "[adv]") {
    for (const char* s : {"exponential(0.1)", "normal(-1.5,2)", "discrete(1:0.25,2.5:0.75)", "discrete(1,2,3)",
                          "pareto(1.5,1e-9)", "constant(1e300)", "uniform(0.1,0.30000000000000004)"}) {
        auto a = PdfSpec::parse(s);
        REQUIRE(a);
        auto b = PdfSpec::parse(a->to_string());
        REQUIRE(b);
        REQUIRE(*a == *b);
        REQUIRE(a->to_string() == b->to_string());
    }
}

TEST_CASE("Distribution copies sample identically", "[adv]") {
    auto d = Distribution::parse("discrete(1:1,2:2,3:3)");
    REQUIRE(d);
    Distribution c = *d;
    Rng a(9), b(9);
    for (int i = 0; i < 100; ++i) REQUIRE(d->sample(a) == c.sample(b));
}

TEST_CASE("Zero-variance and degenerate distributions", "[adv]") {
    Rng r(1);
    for (const char* s : {"normal(3,0)", "lognormal(0,0)", "uniform(2,2)", "triangular(1,1,1)", "uniform_int(4,4)",
                          "binomial(0,0.5)", "binomial(10,0)", "binomial(10,1)", "poisson(0)", "geometric(1)",
                          "bernoulli(0)", "bernoulli(1)"}) {
        auto d = Distribution::parse(s);
        REQUIRE(d);
        for (int i = 0; i < 100; ++i) REQUIRE(std::isfinite(d->sample(r)));
    }
    auto d = Distribution::parse("bernoulli(1)");
    for (int i = 0; i < 1000; ++i) REQUIRE(d->sample(r) == 1.0);
    auto z = Distribution::parse("bernoulli(0)");
    for (int i = 0; i < 1000; ++i) REQUIRE(z->sample(r) == 0.0);
}

TEST_CASE("Stream neighbours are not shifted copies", "[adv]") {
    Rng a(1, 0), b(1, 1);
    std::array<std::uint64_t, 64> xa{}, xb{};
    for (auto& v : xa) v = a.next_u64();
    for (auto& v : xb) v = b.next_u64();
    for (std::size_t sh = 0; sh < 8; ++sh)
        for (std::size_t i = 0; i + sh < 64; ++i) REQUIRE(xa[i + sh] != xb[i]);
    // coordinate permutations differ
    REQUIRE(Rng(1, 2, 3).state() != Rng(1, 3, 2).state());
    REQUIRE(Rng(2, 1, 3).state() != Rng(1, 2, 3).state());
}
