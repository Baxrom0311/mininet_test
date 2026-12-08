#pragma once
// PdfSpec: a distribution name plus parameters, parsed from / printed to text such as
// "exponential(0.5)" or "discrete(1:0.2, 5:0.8)". Distribution: a validated, ready to
// sample instance built from a spec.
//
// Grammar:  name '(' [ arg { ',' arg } ] ')'     arg := number | number ':' number
// Names are case-insensitive. Parameter order and meaning:
//   constant(v)              uniform(lo,hi)          uniform_int(lo,hi)  [inclusive]
//   exponential(mean)        normal(mean,stddev)     lognormal(mu,sigma) [of ln X]
//   gamma(shape,scale)       erlang(k,scale)         weibull(shape,scale)
//   pareto(shape,scale)      triangular(lo,mode,hi)  poisson(mean)
//   binomial(n,p)            geometric(p)  [failures before 1st success, from 0]
//   bernoulli(p)  [returns 0 or 1]
//   discrete(w0,w1,...)      -> index i with probability proportional to w_i
//   discrete(v0:w0,v1:w1,..) / empirical(...) -> value v_i with probability ~ w_i
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/rng/distributions.hpp"
#include "netlab/rng/generator.hpp"

namespace netlab::rng {

struct Error {
    std::string message;
};

struct PdfSpec {
    std::string name;                // canonical lower case
    std::vector<double> params;      // for discrete: the weights
    std::vector<double> values;      // for discrete: the outcome values (empty => indices)

    [[nodiscard]] static std::expected<PdfSpec, Error> parse(std::string_view text);
    // Canonical text; parse(to_string()) round-trips exactly.
    [[nodiscard]] std::string to_string() const;
    friend bool operator==(const PdfSpec&, const PdfSpec&) = default;
};

class Distribution {
public:
    // Validates parameter counts and ranges.
    [[nodiscard]] static std::expected<Distribution, Error> create(const PdfSpec& spec);
    [[nodiscard]] static std::expected<Distribution, Error> parse(std::string_view text);

    // Draw one value (integer distributions return it as double).
    [[nodiscard]] double sample(Rng& r) const;
    // Analytic moments (may be +infinity, e.g. Pareto with shape <= 1).
    [[nodiscard]] double mean() const;
    [[nodiscard]] double variance() const;

    [[nodiscard]] const PdfSpec& spec() const noexcept { return spec_; }
    [[nodiscard]] std::string to_string() const { return spec_.to_string(); }

private:
    enum class Kind {
        Constant, Uniform, UniformInt, Exponential, Normal, Lognormal, Gamma, Erlang,
        Weibull, Pareto, Triangular, Poisson, Binomial, Geometric, Bernoulli, Discrete
    };
    Distribution(PdfSpec spec, Kind kind) : spec_(std::move(spec)), kind_(kind) {}
    PdfSpec spec_;
    Kind kind_;
    AliasTable alias_;
};

}  // namespace netlab::rng
