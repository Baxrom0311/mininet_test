#include "netlab/rng/distributions.hpp"

#include <cmath>
#include <numbers>

namespace netlab::rng {

double uniform_real(Rng& r, double lo, double hi) noexcept {
    const double v = lo + (hi - lo) * r.uniform01();
    // Rounding can land exactly on hi; keep the interval half-open.
    return v < hi ? v : std::nextafter(hi, lo);
}

double exponential(Rng& r, double mean) noexcept { return -mean * std::log(r.uniform_open()); }

double normal(Rng& r, double mean, double stddev) noexcept {
    const double u1 = r.uniform_open();
    const double u2 = r.uniform01();
    const double z = std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * std::numbers::pi * u2);
    return mean + stddev * z;
}

double lognormal(Rng& r, double mu, double sigma) noexcept { return std::exp(normal(r, mu, sigma)); }

double gamma(Rng& r, double shape, double scale) noexcept {
    if (shape < 1.0) {
        // Boost: Gamma(a) = Gamma(a+1) * U^(1/a).
        const double u = r.uniform_open();
        return gamma(r, shape + 1.0, scale) * std::pow(u, 1.0 / shape);
    }
    const double d = shape - 1.0 / 3.0;
    const double c = 1.0 / std::sqrt(9.0 * d);
    for (;;) {
        double x, v;
        do {
            x = normal(r, 0.0, 1.0);
            v = 1.0 + c * x;
        } while (v <= 0.0);
        v = v * v * v;
        const double u = r.uniform_open();
        const double x2 = x * x;
        if (u < 1.0 - 0.0331 * x2 * x2) return d * v * scale;
        if (std::log(u) < 0.5 * x2 + d * (1.0 - v + std::log(v))) return d * v * scale;
    }
}

double erlang(Rng& r, unsigned k, double scale) noexcept {
    // Product of uniforms in blocks to limit log() calls while avoiding underflow.
    double sum = 0.0;
    unsigned left = k;
    while (left > 0) {
        const unsigned blk = left < 16 ? left : 16;
        double prod = 1.0;
        for (unsigned i = 0; i < blk; ++i) prod *= r.uniform_open();
        sum += -std::log(prod);
        left -= blk;
    }
    return sum * scale;
}

double weibull(Rng& r, double shape, double scale) noexcept {
    return scale * std::pow(-std::log(r.uniform_open()), 1.0 / shape);
}

double pareto(Rng& r, double shape, double scale) noexcept {
    return scale * std::pow(r.uniform_open(), -1.0 / shape);
}

double triangular(Rng& r, double lo, double mode, double hi) noexcept {
    if (hi <= lo) return lo;
    const double u = r.uniform01();
    const double f = (mode - lo) / (hi - lo);
    if (u < f) return lo + std::sqrt(u * (hi - lo) * (mode - lo));
    return hi - std::sqrt((1.0 - u) * (hi - lo) * (hi - mode));
}

std::int64_t poisson(Rng& r, double mean) noexcept {
    if (!(mean > 0.0)) return 0;
    if (mean < 30.0) {
        const double limit = std::exp(-mean);
        std::int64_t k = 0;
        double p = r.uniform01();
        while (p > limit) {
            ++k;
            p *= r.uniform01();
        }
        return k;
    }
    const double slam = std::sqrt(mean);
    const double loglam = std::log(mean);
    const double b = 0.931 + 2.53 * slam;
    const double a = -0.059 + 0.02483 * b;
    const double inv_alpha = 1.1239 + 1.1328 / (b - 3.4);
    const double vr = 0.9277 - 3.6224 / (b - 2.0);
    for (;;) {
        const double u = r.uniform01() - 0.5;
        const double v = r.uniform01();
        const double us = 0.5 - std::fabs(u);
        const double kf = std::floor((2.0 * a / us + b) * u + mean + 0.43);
        if (us >= 0.07 && v <= vr) return static_cast<std::int64_t>(kf);
        if (kf < 0.0 || (us < 0.013 && v > us)) continue;
        if (v == 0.0) continue;
        if (std::log(v) + std::log(inv_alpha) - std::log(a / (us * us) + b) <=
            -mean + kf * loglam - std::lgamma(kf + 1.0))
            return static_cast<std::int64_t>(kf);
    }
}

std::int64_t binomial(Rng& r, std::int64_t n, double p) noexcept {
    if (n <= 0 || !(p > 0.0)) return 0;
    if (p >= 1.0) return n;
    const bool flip = p > 0.5;
    const double q_ = flip ? 1.0 - p : p;  // q_ <= 0.5
    const double nd = static_cast<double>(n);
    std::int64_t k;
    if (nd * q_ < 30.0) {
        // Sequential inversion on pmf recurrence.
        // log1p/expm1 keep full precision when q_ is below double epsilon (1 - q_ == 1).
        const double s = q_ / (1.0 - q_);
        const double a = (nd + 1.0) * s;
        double pk = std::exp(nd * std::log1p(-q_));
        double u = r.uniform01();
        k = 0;
        while (u > pk && k < n) {
            u -= pk;
            ++k;
            pk *= (a / static_cast<double>(k) - s);
        }
    } else {
        const double pp = q_, qq = 1.0 - q_;
        const double spq = std::sqrt(nd * pp * qq);
        const double b = 1.15 + 2.53 * spq;
        const double a = -0.0873 + 0.0248 * b + 0.01 * pp;
        const double c = nd * pp + 0.5;
        const double vr = 0.92 - 4.2 / b;
        const double alpha = (2.83 + 5.1 / b) * spq;
        const double lpq = std::log(pp / qq);
        const double m = std::floor((nd + 1.0) * pp);
        const double h = std::lgamma(m + 1.0) + std::lgamma(nd - m + 1.0);
        for (;;) {
            const double u = r.uniform01() - 0.5;
            double v = r.uniform01();
            const double us = 0.5 - std::fabs(u);
            const double kf = std::floor((2.0 * a / us + b) * u + c);
            if (kf < 0.0 || kf > nd) continue;
            if (us >= 0.07 && v <= vr) { k = static_cast<std::int64_t>(kf); break; }
            if (v == 0.0) continue;
            v = std::log(v * alpha / (a / (us * us) + b));
            if (v <= h - std::lgamma(kf + 1.0) - std::lgamma(nd - kf + 1.0) + (kf - m) * lpq) {
                k = static_cast<std::int64_t>(kf);
                break;
            }
        }
    }
    return flip ? n - k : k;
}

std::int64_t geometric(Rng& r, double p) noexcept {
    if (p >= 1.0) return 0;
    if (!(p > 0.0)) return INT64_MAX;
    const double v = std::floor(std::log(r.uniform_open()) / std::log1p(-p));
    if (v >= 9.2e18) return INT64_MAX;
    return static_cast<std::int64_t>(v);
}

bool bernoulli(Rng& r, double p) noexcept { return r.uniform01() < p; }

AliasTable::AliasTable(const std::vector<double>& weights) {
    const std::size_t n = weights.size();
    prob_.assign(n, 0.0);
    alias_.assign(n, 0);
    double total = 0.0;
    for (double w : weights) total += w;
    std::vector<double> scaled(n);
    std::vector<std::uint32_t> small, large;
    for (std::size_t i = 0; i < n; ++i) {
        scaled[i] = weights[i] * static_cast<double>(n) / total;
        (scaled[i] < 1.0 ? small : large).push_back(static_cast<std::uint32_t>(i));
    }
    while (!small.empty() && !large.empty()) {
        const std::uint32_t s = small.back(); small.pop_back();
        const std::uint32_t l = large.back(); large.pop_back();
        prob_[s] = scaled[s];
        alias_[s] = l;
        scaled[l] = (scaled[l] + scaled[s]) - 1.0;
        (scaled[l] < 1.0 ? small : large).push_back(l);
    }
    for (auto i : large) prob_[i] = 1.0;
    for (auto i : small) prob_[i] = 1.0;  // numerical leftovers
}

std::size_t AliasTable::sample(Rng& r) const noexcept {
    const std::size_t i = static_cast<std::size_t>(r.below(prob_.size()));
    return r.uniform01() < prob_[i] ? i : alias_[i];
}

}  // namespace netlab::rng
