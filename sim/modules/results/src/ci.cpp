#include "netlab/results/ci.hpp"

#include <cmath>
#include <limits>

namespace netlab::results {
namespace {
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Continued-fraction evaluation for the regularized incomplete beta (modified Lentz).
double beta_cf(double a, double b, double x) {
    constexpr double tiny = 1e-300;
    double qab = a + b, qap = a + 1.0, qam = a - 1.0;
    double c = 1.0, d = 1.0 - qab * x / qap;
    if (std::fabs(d) < tiny) d = tiny;
    d = 1.0 / d;
    double h = d;
    for (int m = 1; m <= 1000; ++m) {
        double dm = m, m2 = 2.0 * m;
        double aa = dm * (b - dm) * x / ((qam + m2) * (a + m2));
        d = 1.0 + aa * d;
        if (std::fabs(d) < tiny) d = tiny;
        c = 1.0 + aa / c;
        if (std::fabs(c) < tiny) c = tiny;
        d = 1.0 / d;
        h *= d * c;
        aa = -(a + dm) * (qab + dm) * x / ((a + m2) * (qap + m2));
        d = 1.0 + aa * d;
        if (std::fabs(d) < tiny) d = tiny;
        c = 1.0 + aa / c;
        if (std::fabs(c) < tiny) c = tiny;
        d = 1.0 / d;
        double del = d * c;
        h *= del;
        if (std::fabs(del - 1.0) < 1e-16) break;
    }
    return h;
}

double inc_beta(double a, double b, double x) {
    if (x <= 0.0) return 0.0;
    if (x >= 1.0) return 1.0;
    double ln_front = std::lgamma(a + b) - std::lgamma(a) - std::lgamma(b) + a * std::log(x) + b * std::log1p(-x);
    double front = std::exp(ln_front);
    if (x < (a + 1.0) / (a + b + 2.0)) return front * beta_cf(a, b, x) / a;
    return 1.0 - front * beta_cf(b, a, 1.0 - x) / b;
}
}  // namespace

double student_t_cdf(double t, double df) {
    if (!(df > 0.0) || std::isnan(t)) return kNaN;
    if (std::isinf(t)) return t > 0 ? 1.0 : 0.0;
    double x = df / (df + t * t);
    double tail = 0.5 * inc_beta(df / 2.0, 0.5, x);  // P(T > |t|)
    return t > 0 ? 1.0 - tail : tail;
}

double student_t_quantile(double p, double df) {
    if (!(df > 0.0) || !(p > 0.0) || !(p < 1.0)) return kNaN;
    if (p == 0.5) return 0.0;
    if (p < 0.5) return -student_t_quantile(1.0 - p, df);
    double lo = 0.0, hi = 1.0;
    while (student_t_cdf(hi, df) < p) {
        lo = hi;
        hi *= 2.0;
        if (hi > 1e300) return kNaN;
    }
    for (int i = 0; i < 200; ++i) {  // fixed iteration count: deterministic
        double mid = 0.5 * (lo + hi);
        if (student_t_cdf(mid, df) < p) lo = mid; else hi = mid;
    }
    return 0.5 * (lo + hi);
}

ConfidenceInterval confidence_interval(const SampleStat& s, double level) {
    ConfidenceInterval ci;
    ci.n = static_cast<std::size_t>(s.count());
    ci.level = level;
    ci.mean = s.mean();
    ci.stddev = s.stddev();
    if (ci.n < 2) {
        ci.half_width = kNaN;
        ci.lo = ci.hi = kNaN;
        return ci;
    }
    double n = static_cast<double>(ci.n);
    ci.half_width = student_t_quantile(0.5 + level / 2.0, n - 1.0) * ci.stddev / std::sqrt(n);
    ci.lo = ci.mean - ci.half_width;
    ci.hi = ci.mean + ci.half_width;
    return ci;
}

ConfidenceInterval confidence_interval(std::span<const double> samples, double level) {
    SampleStat s;
    for (double x : samples) s.add(x);
    return confidence_interval(s, level);
}

Result<ConfidenceInterval> batch_means_ci(std::span<const double> series, std::size_t batches, double level) {
    if (batches < 2 || series.size() < batches)
        return std::unexpected(Error{Errc::invalid_argument, "batch_means_ci: need batches >= 2 and size >= batches"});
    std::size_t len = series.size() / batches;
    SampleStat bm;
    for (std::size_t b = 0; b < batches; ++b) {
        double sum = 0;
        for (std::size_t i = 0; i < len; ++i) sum += series[b * len + i];
        bm.add(sum / static_cast<double>(len));
    }
    return confidence_interval(bm, level);
}

}  // namespace netlab::results
