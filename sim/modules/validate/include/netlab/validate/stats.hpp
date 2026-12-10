#pragma once
// The statistical comparison at the heart of the harness.
//
// A single run of a stochastic simulation says nothing: two simulators that implement exactly the
// same model produce different numbers from the same seed, because the seed drives a different
// random-number generator. What *is* comparable is the distribution of a per-run statistic over a
// set of independent replications. So every case is run for a list of seeds, each run is reduced
// to one number, and the resulting sample of per-seed numbers is compared with the reference
// sample (or with a closed-form value) by two tests at once:
//
//   * a difference test - Welch's two-sample t-test on the per-seed numbers (unequal variances,
//     Welch-Satterthwaite degrees of freedom), or a one-sample t-test against a closed-form
//     value. It answers "are the means distinguishable?".
//   * an equivalence test - TOST (two one-sided tests) against a declared equivalence band
//     +-delta. It answers "are the means provably within delta of each other?".
//
// Both are needed. Failing to reject the difference test is not evidence of agreement (it happens
// whenever there are too few seeds), and rejecting it is not evidence of disagreement that matters
// (with enough seeds any implementation difference of 0.01% becomes significant). A 1:1 claim is
// a positive statement, so the verdict is driven by the equivalence test and the difference test
// only decides between "different" and "inconclusive".
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "netlab/results/ci.hpp"
#include "netlab/validate/error.hpp"

namespace netlab::validate {

// Summary of a sample of per-seed numbers, including its empirical distribution.
struct SeriesSummary {
    std::size_t n = 0;
    double mean = 0;
    double stddev = 0;  // unbiased (n-1); 0 for n < 2
    double stderr_mean = 0;
    double min = 0, max = 0;
    double q1 = 0, median = 0, q3 = 0;
    double ci_lo = 0, ci_hi = 0, ci_half_width = 0;
    double level = 0.95;
    std::vector<double> values;  // in seed order, as measured
};

// `values` must be non-empty. Quantiles use the inclusive linear-interpolation definition
// (type 7, the usual one): index p*(n-1) into the sorted values.
Result<SeriesSummary> summarize(std::span<const double> values, double level = 0.95);

// How many of a sample's successive values sit on an arithmetic ladder. MEASURED 2026-12-10
// (sim/docs/validation.md section 12.1): a simulator whose seeding is affine in the seed turns an
// arithmetic seed list into an arithmetic progression of draws modulo the draw's support. Such a
// sample has none of the properties the two tests of section 2 assume - its mean is a stratified
// estimate at best and a biased one when the ladder does not wrap, and it has nothing like n-1
// degrees of freedom - so a capture must be able to SAY that it looks like one.
//
// The test is on the SORTED sample, which is what makes it independent of the order the capture's
// files happened to be given in: a rank-1 lattice, sorted, is an arithmetic progression.
struct LatticeSignature {
    std::size_t longest_run = 0;  // longest run of equal successive differences, counted in differences
    double step = 0;              // the repeated difference, 0 when longest_run < 2
    bool applicable = false;      // false for a sample with a repeated value or no spread
    bool detected = false;        // applicable and longest_run >= kLatticeRunThreshold
};

// A run of five is the threshold declared in validation.md 12.1: four coincidences in a row in a
// continuous sample is already a 1-in-a-very-large-number event, and the measured lattice had 18.
inline constexpr std::size_t kLatticeRunThreshold = 5;

// `tol_relative` is relative to the sample's range. A sample that repeats a value is reported as
// not applicable rather than as a lattice: a repeat means a discrete quantity (a hop count, a
// message count), where equal successive differences of zero say nothing about the seeds.
LatticeSignature lattice_signature(std::span<const double> values, double tol_relative = 1e-3);

struct TTest {
    double t = 0;
    double df = 0;
    double p_two_sided = 1.0;
    bool defined = false;  // false when the standard error is zero (or n too small)
};

// Welch's t-test for equal means of two independent samples with unequal variances.
TTest welch_t_test(const SeriesSummary& a, const SeriesSummary& b);
// One-sample t-test of mean(a) == mu0.
TTest one_sample_t_test(const SeriesSummary& a, double mu0);

// Equivalence band: half-width = max(absolute, relative * |reference|). At least one of the two
// must be > 0 for a case to be able to pass.
struct EquivalenceBand {
    double absolute = 0;
    double relative = 0;
    double half_width(double reference) const;
    bool declared() const { return absolute > 0 || relative > 0; }
};

struct TostResult {
    double p = 1.0;       // max of the two one-sided p-values
    double t_lower = 0;   // statistic of H0: difference <= -delta
    double t_upper = 0;   // statistic of H0: difference >= +delta
    double df = 0;
    bool defined = false;
};

// TOST on (mean(a) - mean(b)) against +-delta, standard error from Welch.
TostResult welch_tost(const SeriesSummary& a, const SeriesSummary& b, double delta);
// TOST on (mean(a) - mu0) against +-delta.
TostResult one_sample_tost(const SeriesSummary& a, double mu0, double delta);

enum class Verdict : std::uint8_t {
    Pass,          // equivalent within the band at the chosen confidence level
    Fail,          // significantly different *and* the point estimate is outside the band
    Inconclusive,  // neither: usually too few seeds or too much variance for the band
    NoReference,   // no reference number available for this statistic yet
    Error,         // the statistic could not be measured
};

std::string_view to_string(Verdict v);

enum class ReferenceKind : std::uint8_t {
    Analytic,  // closed-form ground truth
    Opnet,     // numbers measured on the real reference simulator
    None,
};

std::string_view to_string(ReferenceKind k);
Result<ReferenceKind> reference_kind_from_string(std::string_view s);

struct Comparison {
    std::string stat;  // StatKey::to_string()
    ReferenceKind kind = ReferenceKind::None;
    SeriesSummary ours;
    // Present for ReferenceKind::Opnet when the reference is a per-seed sample.
    std::optional<SeriesSummary> reference;
    double reference_value = 0;  // analytic value, or the reference sample mean
    double band = 0;             // equivalence half-width actually used
    double difference = 0;       // ours.mean - reference_value
    double relative_difference = 0;
    TTest difference_test;
    TostResult equivalence_test;
    double alpha = 0.05;
    Verdict verdict = Verdict::NoReference;
    std::string note;
};

// Applies the verdict rule described at the top of this file.
//
// Special case: a zero standard error on both sides (a deterministic model, or a single seed)
// makes every t-statistic infinite, so no test is defined. The comparison then degenerates to the
// exact check |difference| <= band, which is the right thing for a deterministic quantity and is
// reported as such in `note`.
Comparison compare_to_analytic(const std::string& stat, const SeriesSummary& ours, double theory,
                               const EquivalenceBand& band, double level = 0.95);
Comparison compare_to_reference(const std::string& stat, const SeriesSummary& ours, const SeriesSummary& ref,
                                const EquivalenceBand& band, double level = 0.95);

}  // namespace netlab::validate
