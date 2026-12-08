#pragma once
// Distribution samplers implemented from scratch (the std:: distribution classes are
// not portable across standard libraries). Each function consumes a deterministic
// number of draws from the Rng given the parameters and the stream state, so results
// depend only on (stream, parameters).
//
// Real-valued samplers use std::log/exp/sqrt/cos/lgamma; sqrt is exactly rounded by
// IEEE-754, the others may differ in the last ulp between libm implementations.
// Integer-valued samplers inherit that only through their rejection tests, so they
// agree across platforms except with vanishing probability. See sim/docs/rng.md.
//
// Parameters are NOT validated here (hot path); PdfSpec/Distribution validate.
#include <cstdint>
#include <vector>

#include "netlab/rng/generator.hpp"

namespace netlab::rng {

[[nodiscard]] double uniform_real(Rng& r, double lo, double hi) noexcept;   // [lo, hi)
[[nodiscard]] double exponential(Rng& r, double mean) noexcept;
// Box-Muller (stateless variant: one cos branch per call, two uniforms consumed).
[[nodiscard]] double normal(Rng& r, double mean, double stddev) noexcept;
[[nodiscard]] double lognormal(Rng& r, double mu, double sigma) noexcept;   // exp(N(mu,sigma))
// Marsaglia-Tsang; shape > 0, scale > 0.
[[nodiscard]] double gamma(Rng& r, double shape, double scale) noexcept;
// Sum of k exponentials, each with the given mean (scale).
[[nodiscard]] double erlang(Rng& r, unsigned k, double scale) noexcept;
[[nodiscard]] double weibull(Rng& r, double shape, double scale) noexcept;
[[nodiscard]] double pareto(Rng& r, double shape, double scale) noexcept;   // support [scale, inf)
[[nodiscard]] double triangular(Rng& r, double lo, double mode, double hi) noexcept;
// Knuth multiplication for mean < 30, PTRS (Hoermann 1993) otherwise.
[[nodiscard]] std::int64_t poisson(Rng& r, double mean) noexcept;
// Inversion when n*min(p,1-p) < 30, BTRS (Hoermann 1993) otherwise.
[[nodiscard]] std::int64_t binomial(Rng& r, std::int64_t n, double p) noexcept;
// Number of failures before the first success, support {0,1,2,...}; p in (0,1].
[[nodiscard]] std::int64_t geometric(Rng& r, double p) noexcept;
[[nodiscard]] bool bernoulli(Rng& r, double p) noexcept;

// Walker/Vose alias table: O(1) sampling of an index from non-negative weights.
class AliasTable {
public:
    AliasTable() = default;
    // Requires at least one weight, all finite and >= 0, with positive sum.
    explicit AliasTable(const std::vector<double>& weights);
    [[nodiscard]] std::size_t sample(Rng& r) const noexcept;  // consumes 2 draws
    [[nodiscard]] std::size_t size() const noexcept { return prob_.size(); }

private:
    std::vector<double> prob_;
    std::vector<std::uint32_t> alias_;
};

}  // namespace netlab::rng
