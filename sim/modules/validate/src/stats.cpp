#include "netlab/validate/stats.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace netlab::validate {
namespace {

// Quantile of a sorted sample, linear interpolation between order statistics (the common
// "type 7" definition: position p*(n-1)).
double quantile_sorted(const std::vector<double>& v, double p) {
    const std::size_t n = v.size();
    if (n == 1) return v[0];
    const double pos = p * static_cast<double>(n - 1);
    const double lo = std::floor(pos);
    const std::size_t i = static_cast<std::size_t>(lo);
    if (i + 1 >= n) return v[n - 1];
    const double frac = pos - lo;
    return v[i] + frac * (v[i + 1] - v[i]);
}

double two_sided_p(double t, double df) {
    const double c = results::student_t_cdf(-std::fabs(t), df);
    return std::min(1.0, 2.0 * c);
}

}  // namespace

std::string_view to_string(Verdict v) {
    switch (v) {
        case Verdict::Pass: return "pass";
        case Verdict::Fail: return "fail";
        case Verdict::Inconclusive: return "inconclusive";
        case Verdict::NoReference: return "no-reference";
        case Verdict::Error: return "error";
    }
    return "error";
}

std::string_view to_string(ReferenceKind k) {
    switch (k) {
        case ReferenceKind::Analytic: return "analytic";
        case ReferenceKind::Opnet: return "opnet";
        case ReferenceKind::None: return "none";
    }
    return "none";
}

Result<ReferenceKind> reference_kind_from_string(std::string_view s) {
    if (s == "analytic") return ReferenceKind::Analytic;
    if (s == "opnet") return ReferenceKind::Opnet;
    if (s == "none") return ReferenceKind::None;
    return fail(Errc::Parse, "unknown reference source '" + std::string(s) + "'");
}

Result<SeriesSummary> summarize(std::span<const double> values, double level) {
    if (values.empty()) return fail(Errc::InvalidArgument, "cannot summarize an empty sample");
    if (!(level > 0 && level < 1)) return fail(Errc::InvalidArgument, "confidence level must be in (0,1)");
    SeriesSummary s;
    s.level = level;
    s.n = values.size();
    s.values.assign(values.begin(), values.end());
    double sum = 0;
    for (double x : values) {
        if (!std::isfinite(x)) return fail(Errc::InvalidArgument, "sample contains a non-finite value");
        sum += x;
    }
    s.mean = sum / static_cast<double>(s.n);
    // A sample with no spread has to be *recognised* as having no spread, and that cannot be left
    // to the two-pass formula below. The mean of n identical values x is fl(n*x)/n, which is x
    // itself only when n*x is exactly representable: for x = 1.2105e-4 and n = 3 it is one unit in
    // the last place away, and the formula then reports a standard deviation of 1.66e-20 for three
    // bit-identical numbers. That is not a rounding curiosity - it decides a verdict. A non-zero
    // standard error makes the equivalence test "defined", so a deterministic quantity takes the
    // statistical branch of the verdict rule (a Welch/TOST pair on two degrees of freedom whose
    // p-values mean nothing here) instead of the exact check |d| <= band that section 2 of
    // sim/docs/validation.md promises for it. Found by the coax-Ethernet case, which is
    // deterministic by construction and was being reported with a t-statistic.
    const bool constant_sample = std::all_of(values.begin(), values.end(), [&](double x) { return x == values[0]; });
    if (constant_sample) {
        s.mean = values[0];  // exact, and the only value the sample contains
        s.stddev = 0;
        s.stderr_mean = 0;
    } else if (s.n >= 2) {
        double ss = 0;
        for (double x : values) ss += (x - s.mean) * (x - s.mean);
        s.stddev = std::sqrt(ss / static_cast<double>(s.n - 1));
        s.stderr_mean = s.stddev / std::sqrt(static_cast<double>(s.n));
    }
    std::vector<double> sorted = s.values;
    std::sort(sorted.begin(), sorted.end());
    s.min = sorted.front();
    s.max = sorted.back();
    s.q1 = quantile_sorted(sorted, 0.25);
    s.median = quantile_sorted(sorted, 0.5);
    s.q3 = quantile_sorted(sorted, 0.75);
    const results::ConfidenceInterval ci = results::confidence_interval(values, level);
    s.ci_half_width = std::isfinite(ci.half_width) ? ci.half_width : 0.0;
    s.ci_lo = s.mean - s.ci_half_width;
    s.ci_hi = s.mean + s.ci_half_width;
    return s;
}

LatticeSignature lattice_signature(std::span<const double> values, double tol_relative) {
    LatticeSignature r;
    if (values.size() < kLatticeRunThreshold + 1) return r;
    std::vector<double> v(values.begin(), values.end());
    for (double x : v)
        if (!std::isfinite(x)) return r;
    std::sort(v.begin(), v.end());
    const double range = v.back() - v.front();
    if (!(range > 0)) return r;  // no spread: a deterministic quantity, compared exactly
    for (std::size_t i = 1; i < v.size(); ++i)
        if (v[i] == v[i - 1]) return r;  // a repeated value: discrete, not a draw
    r.applicable = true;
    const double tol = tol_relative * range;
    std::size_t run = 1, best = 1;
    double best_step = v[1] - v[0];
    for (std::size_t i = 2; i < v.size(); ++i) {
        const double d = v[i] - v[i - 1], prev = v[i - 1] - v[i - 2];
        run = std::fabs(d - prev) <= tol ? run + 1 : 1;
        if (run > best) {
            best = run;
            best_step = d;
        }
    }
    r.longest_run = best;
    r.step = best > 1 ? best_step : 0.0;
    r.detected = best >= kLatticeRunThreshold;
    return r;
}

TTest welch_t_test(const SeriesSummary& a, const SeriesSummary& b) {
    TTest r;
    if (a.n < 2 || b.n < 2) return r;
    const double va = a.stddev * a.stddev / static_cast<double>(a.n);
    const double vb = b.stddev * b.stddev / static_cast<double>(b.n);
    const double se2 = va + vb;
    if (!(se2 > 0)) return r;
    r.t = (a.mean - b.mean) / std::sqrt(se2);
    const double da = va * va / static_cast<double>(a.n - 1);
    const double db = vb * vb / static_cast<double>(b.n - 1);
    r.df = se2 * se2 / (da + db);
    r.p_two_sided = two_sided_p(r.t, r.df);
    r.defined = true;
    return r;
}

TTest one_sample_t_test(const SeriesSummary& a, double mu0) {
    TTest r;
    if (a.n < 2 || !(a.stderr_mean > 0)) return r;
    r.t = (a.mean - mu0) / a.stderr_mean;
    r.df = static_cast<double>(a.n - 1);
    r.p_two_sided = two_sided_p(r.t, r.df);
    r.defined = true;
    return r;
}

double EquivalenceBand::half_width(double reference) const {
    return std::max(absolute, relative * std::fabs(reference));
}

TostResult welch_tost(const SeriesSummary& a, const SeriesSummary& b, double delta) {
    TostResult r;
    if (a.n < 2 || b.n < 2 || !(delta > 0)) return r;
    const double va = a.stddev * a.stddev / static_cast<double>(a.n);
    const double vb = b.stddev * b.stddev / static_cast<double>(b.n);
    const double se2 = va + vb;
    if (!(se2 > 0)) return r;
    const double se = std::sqrt(se2);
    const double da = va * va / static_cast<double>(a.n - 1);
    const double db = vb * vb / static_cast<double>(b.n - 1);
    r.df = se2 * se2 / (da + db);
    const double d = a.mean - b.mean;
    r.t_lower = (d + delta) / se;
    r.t_upper = (d - delta) / se;
    const double p_lower = 1.0 - results::student_t_cdf(r.t_lower, r.df);
    const double p_upper = results::student_t_cdf(r.t_upper, r.df);
    r.p = std::max(p_lower, p_upper);
    r.defined = true;
    return r;
}

TostResult one_sample_tost(const SeriesSummary& a, double mu0, double delta) {
    TostResult r;
    if (a.n < 2 || !(a.stderr_mean > 0) || !(delta > 0)) return r;
    r.df = static_cast<double>(a.n - 1);
    const double d = a.mean - mu0;
    r.t_lower = (d + delta) / a.stderr_mean;
    r.t_upper = (d - delta) / a.stderr_mean;
    const double p_lower = 1.0 - results::student_t_cdf(r.t_lower, r.df);
    const double p_upper = results::student_t_cdf(r.t_upper, r.df);
    r.p = std::max(p_lower, p_upper);
    r.defined = true;
    return r;
}

namespace {

// The shared verdict rule, see stats.hpp.
void decide(Comparison& c, const EquivalenceBand& band) {
    if (!band.declared()) {
        c.verdict = Verdict::Inconclusive;
        c.note = "no equivalence band declared for this statistic";
        return;
    }
    if (!(c.band > 0)) {
        // A purely relative band around a reference of zero collapses to nothing, which would
        // make every comparison fail on the exact check below. Say so instead.
        c.verdict = Verdict::Inconclusive;
        c.note = "the declared band is zero at this reference value: declare an absolute band";
        return;
    }
    if (!c.equivalence_test.defined) {
        // No test is defined. There are two very different reasons for that and they must not share
        // a verdict:
        //
        //  * Both sides are *deterministic* (n >= 2 replications, every one the same number). Then
        //    the exact check |d| <= band is the right answer and carries full confidence.
        //  * A side carries a single replication. Then nothing is known about its spread, and an
        //    exact comparison would turn one run into a confident pass or fail - the precise
        //    failure mode this module exists to prevent (sim/docs/validation.md section 1).
        if (c.ours.n < 2) {
            c.verdict = Verdict::Inconclusive;
            c.note = "our sample carries one run: a single replication cannot be compared, run at least two seeds";
            return;
        }
        if (c.reference && c.reference->n < 2) {
            c.verdict = Verdict::Inconclusive;
            c.note = "the reference carries one run: a single replication cannot be compared, capture at least two seeds";
            return;
        }
        c.verdict = std::fabs(c.difference) <= c.band ? Verdict::Pass : Verdict::Fail;
        c.note = "deterministic quantity (zero variance on every side): exact comparison against the band";
        return;
    }
    if (c.equivalence_test.p < c.alpha) {
        c.verdict = Verdict::Pass;
        c.note = "equivalent within the band";
        return;
    }
    if (c.difference_test.defined && c.difference_test.p_two_sided < c.alpha && std::fabs(c.difference) > c.band) {
        c.verdict = Verdict::Fail;
        c.note = "means differ significantly and the point estimate is outside the band";
        return;
    }
    c.verdict = Verdict::Inconclusive;
    c.note = "neither equivalence nor a difference established: more seeds or a wider band needed";
}

void fill_difference(Comparison& c) {
    c.difference = c.ours.mean - c.reference_value;
    c.relative_difference = c.reference_value != 0 ? c.difference / std::fabs(c.reference_value) : 0.0;
}

}  // namespace

Comparison compare_to_analytic(const std::string& stat, const SeriesSummary& ours, double theory,
                               const EquivalenceBand& band, double level) {
    Comparison c;
    c.stat = stat;
    c.kind = ReferenceKind::Analytic;
    c.ours = ours;
    c.reference_value = theory;
    c.band = band.half_width(theory);
    c.alpha = 1.0 - level;
    fill_difference(c);
    c.difference_test = one_sample_t_test(ours, theory);
    c.equivalence_test = one_sample_tost(ours, theory, c.band);
    decide(c, band);
    return c;
}

Comparison compare_to_reference(const std::string& stat, const SeriesSummary& ours, const SeriesSummary& ref,
                                const EquivalenceBand& band, double level) {
    Comparison c;
    c.stat = stat;
    c.kind = ReferenceKind::Opnet;
    c.ours = ours;
    c.reference = ref;
    c.reference_value = ref.mean;
    c.band = band.half_width(ref.mean);
    c.alpha = 1.0 - level;
    fill_difference(c);
    c.difference_test = welch_t_test(ours, ref);
    c.equivalence_test = welch_tost(ours, ref, c.band);
    decide(c, band);
    return c;
}

}  // namespace netlab::validate
