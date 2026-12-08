#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <set>

#include "netlab/rng/generator.hpp"

using namespace netlab::rng;

TEST_CASE("splitmix64 known answers (reference seed 0)") {
    std::uint64_t s = 0;
    REQUIRE(splitmix64_next(s) == 0xE220A8397B1DCDAFULL);
    REQUIRE(splitmix64_next(s) == 0x6E789E6AA1B965F4ULL);
    REQUIRE(splitmix64_next(s) == 0x06C45D188009454FULL);
}

TEST_CASE("xoshiro256** known answers from raw state {1,2,3,4}") {
    auto r = Rng::from_state({1, 2, 3, 4});
    REQUIRE(r.next_u64() == 11520ULL);
    REQUIRE(r.next_u64() == 0ULL);
    REQUIRE(r.next_u64() == 1509978240ULL);
    REQUIRE(r.next_u64() == 1215971899390074240ULL);
}

TEST_CASE("seeded generator output is pinned (regression guard)") {
    Rng r(42);
    const std::uint64_t expect[] = {
        0x15780b2e0c2ec716ULL, 0x6104d9866d113a7eULL, 0xae17533239e499a1ULL, 0xecb8ad4703b360a1ULL,
        0xfde6dc7fe2ec5e64ULL, 0xc50da53101795238ULL, 0xb82154855a65ddb2ULL, 0xd99a2743ebe60087ULL};
    for (auto e : expect) REQUIRE(r.next_u64() == e);
}

TEST_CASE("stream derivation output is pinned (regression guard)") {
    Rng r(42, 7, 3);
    const std::uint64_t expect[] = {
        0x71b4a554d8e6fa5aULL, 0x8716410063aabaf7ULL, 0xfa4072a269fde3f3ULL, 0x047571350bd41199ULL,
        0xf4cca29b4e48f6cbULL, 0x32467871c5bfc4a9ULL, 0x951a773b16acdaccULL, 0x7da95834eec0a059ULL};
    for (auto e : expect) REQUIRE(r.next_u64() == e);
}

TEST_CASE("jump output is pinned") {
    Rng r(1);
    r.jump();
    REQUIRE(r.next_u64() == 0x332802f81eaae9d0ULL);
}

TEST_CASE("bit-exact reproducibility and creation-order independence") {
    Rng a1(99, 1), b1(99, 2);
    std::uint64_t a_first[100], b_first[100];
    for (int i = 0; i < 100; ++i) {  // interleaved
        a_first[i] = a1.next_u64();
        b_first[i] = b1.next_u64();
    }
    Rng b2(99, 2), a2(99, 1);  // created in opposite order, consumed sequentially
    for (int i = 0; i < 100; ++i) REQUIRE(b2.next_u64() == b_first[i]);
    for (int i = 0; i < 100; ++i) REQUIRE(a2.next_u64() == a_first[i]);
}

TEST_CASE("distinct stream coordinates give distinct streams") {
    std::set<std::uint64_t> firsts;
    for (std::uint64_t seed = 0; seed < 4; ++seed)
        for (std::uint64_t id = 0; id < 8; ++id)
            for (std::uint64_t sub = 0; sub < 4; ++sub) firsts.insert(Rng(seed, id, sub).next_u64());
    REQUIRE(firsts.size() == 4 * 8 * 4);
    // Coordinate permutations must not collide.
    REQUIRE(Rng(1, 2, 3).next_u64() != Rng(3, 2, 1).next_u64());
    REQUIRE(Rng(1, 2, 3).next_u64() != Rng(2, 1, 3).next_u64());
}

TEST_CASE("sibling streams are uncorrelated") {
    // Pearson correlation of paired uniforms from adjacent stream ids; |rho| for n
    // independent pairs has sd ~ 1/sqrt(n) = 0.0032, so 0.02 is a >6-sigma bound.
    constexpr int n = 100000;
    for (std::uint64_t id = 0; id < 4; ++id) {
        Rng a(5, id), b(5, id + 1);
        double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
        for (int i = 0; i < n; ++i) {
            const double x = a.uniform01(), y = b.uniform01();
            sx += x; sy += y; sxx += x * x; syy += y * y; sxy += x * y;
        }
        const double cov = sxy / n - (sx / n) * (sy / n);
        const double rho = cov / std::sqrt((sxx / n - (sx / n) * (sx / n)) * (syy / n - (sy / n) * (sy / n)));
        REQUIRE(std::fabs(rho) < 0.02);
    }
}

TEST_CASE("uniform01 / uniform_open ranges and mean") {
    Rng r(3);
    double sum = 0;
    for (int i = 0; i < 100000; ++i) {
        const double u = r.uniform01(), v = r.uniform_open();
        REQUIRE(u >= 0.0);
        REQUIRE(u < 1.0);
        REQUIRE(v > 0.0);
        REQUIRE(v <= 1.0);
        sum += u;
    }
    REQUIRE(std::fabs(sum / 100000 - 0.5) < 0.005);  // sd of mean = 0.0009
}

TEST_CASE("bounded integers are unbiased and in range") {
    Rng r(11);
    constexpr int k = 6, n = 60000;
    int count[k] = {};
    for (int i = 0; i < n; ++i) {
        const auto v = r.uniform_int(-2, 3);
        REQUIRE(v >= -2);
        REQUIRE(v <= 3);
        ++count[v + 2];
    }
    double chi2 = 0;
    for (int c : count) chi2 += (c - n / double(k)) * (c - n / double(k)) / (n / double(k));
    REQUIRE(chi2 < 20.5);  // chi-square(5 dof) 99.9% quantile = 20.5
    REQUIRE(r.uniform_int(5, 5) == 5);
    REQUIRE(r.below(0) == 0);
    REQUIRE(r.below(1) == 0);
    (void)r.uniform_int(INT64_MIN, INT64_MAX);  // full range must not trap
}

TEST_CASE("mul_hi64 matches known products") {
    REQUIRE(mul_hi64(~0ULL, ~0ULL) == ~0ULL - 1);
    REQUIRE(mul_hi64(1ULL << 63, 4) == 2);
    REQUIRE(mul_hi64(12345, 6789) == 0);
}
