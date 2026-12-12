// The comparison logic against synthetic data with known answers: reductions, summaries, the two
// tests, and the calibration of the verdict rule (how often it cries wolf, how often it misses).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <numbers>
#include <vector>

#include "netlab/results/ci.hpp"
#include "netlab/rng/distributions.hpp"
#include "netlab/rng/generator.hpp"
#include "netlab/validate/reduction.hpp"
#include "netlab/validate/stats.hpp"

using namespace netlab;
using namespace netlab::validate;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

std::vector<Sample> series(std::initializer_list<std::pair<double, double>> pts) {
    std::vector<Sample> out;
    for (const auto& [t, v] : pts) out.push_back(Sample{SimTime::from_seconds(t), v});
    return out;
}

Window win(double a, double b) { return Window{SimTime::from_seconds(a), SimTime::from_seconds(b)}; }

SeriesSummary make(std::vector<double> v) {
    auto s = summarize(v);
    REQUIRE(s.has_value());
    return *s;
}

// Independent closed forms for Student's t CDF, used to show that the p-values are real numbers
// and not just internally consistent ones.
double t_cdf_df1(double t) { return 0.5 + std::atan(t) / std::numbers::pi; }
double t_cdf_df2(double t) { return 0.5 + t / (2.0 * std::sqrt(2.0 + t * t)); }

}  // namespace

TEST_CASE("reduce: every reduction on a hand-checked series", "[validate][reduce]") {
    // A step signal: 0 until t=1, then 2 for one second, then 4 for two seconds, then 1.
    const auto s = series({{1.0, 2.0}, {2.0, 4.0}, {4.0, 1.0}, {5.0, 3.0}});

    // The sample set of a window is half-open, [start, end): the sample at t = 5 belongs to the
    // next window, the one at t = 2 to this one.
    CHECK(*reduce(Reduction::Count, s, win(0, 5)) == 3.0);
    CHECK(*reduce(Reduction::Count, s, win(0, 6)) == 4.0);
    CHECK(*reduce(Reduction::Count, s, win(2, 4)) == 1.0);
    CHECK(*reduce(Reduction::Count, s, win(2, 5)) == 2.0);
    CHECK(*reduce(Reduction::Sum, s, win(0, 5)) == 7.0);
    CHECK(*reduce(Reduction::Sum, s, win(0, 6)) == 10.0);
    CHECK_THAT(*reduce(Reduction::Mean, s, win(0, 5)), WithinRel(7.0 / 3.0, 1e-12));
    CHECK(*reduce(Reduction::Mean, s, win(0, 6)) == 2.5);
    CHECK(*reduce(Reduction::Min, s, win(0, 5)) == 1.0);
    CHECK(*reduce(Reduction::Max, s, win(0, 5)) == 4.0);
    // `last` is the signal's level at the closing instant, so it does see a sample sitting on the
    // end of the window.
    CHECK(*reduce(Reduction::Last, s, win(0, 5)) == 3.0);
    CHECK(*reduce(Reduction::Last, s, win(0, 3)) == 4.0);
    CHECK_THAT(*reduce(Reduction::SumPerTime, s, win(0, 5)), WithinRel(1.4, 1e-12));     // 7 / 5 s
    CHECK_THAT(*reduce(Reduction::CountPerTime, s, win(0, 5)), WithinRel(0.6, 1e-12));   // 3 / 5 s
    // Time average over [0,5]: 0 for 1 s, 2 for 1 s, 4 for 2 s, 1 for 1 s -> 11/5.
    CHECK_THAT(*reduce(Reduction::TimeAverage, s, win(0, 5)), WithinRel(2.2, 1e-12));
    // Over [2,5] the level at the window start is the sample at t=2: 4 for 2 s, 1 for 1 s -> 3.
    CHECK_THAT(*reduce(Reduction::TimeAverage, s, win(2, 5)), WithinRel(3.0, 1e-12));
    // Over [3,5] the level at the start is carried in from the sample at t=2: 4 for one second
    // (until t=4), then 1 for one second -> 2.5.
    CHECK_THAT(*reduce(Reduction::TimeAverage, s, win(3, 5)), WithinRel(2.5, 1e-12));

    SECTION("a reduction that has nothing to work with is an error, never a silent zero") {
        auto r = reduce(Reduction::Mean, s, win(2.1, 3.9));
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::Statistic);
        CHECK_FALSE(reduce(Reduction::Min, s, win(2.1, 3.9)).has_value());
        CHECK_FALSE(reduce(Reduction::Last, {}, win(0, 5)).has_value());
        CHECK_FALSE(reduce(Reduction::TimeAverage, {}, win(0, 5)).has_value());
        // Counting and summing nothing is a legitimate zero.
        CHECK(*reduce(Reduction::Count, s, win(2.1, 3.9)) == 0.0);
        CHECK(*reduce(Reduction::Sum, s, win(2.1, 3.9)) == 0.0);
        CHECK(*reduce(Reduction::SumPerTime, s, win(2.1, 3.9)) == 0.0);
    }
    SECTION("a window of zero length cannot carry a rate") {
        CHECK_FALSE(reduce(Reduction::SumPerTime, s, win(1, 1)).has_value());
        CHECK_FALSE(reduce(Reduction::TimeAverage, s, win(1, 1)).has_value());
        // A window of zero length holds no samples either, since it is half-open.
        CHECK_FALSE(reduce(Reduction::Mean, s, win(1, 1)).has_value());
        CHECK(*reduce(Reduction::Count, s, win(1, 1)) == 0.0);
        CHECK_FALSE(reduce(Reduction::Mean, s, win(3, 2)).has_value());  // inverted window
    }
}

TEST_CASE("reduce: a row that carries no value is not a sample", "[validate][reduce]") {
    // The E-V8 family. An object-attached statistic opens its series with one row at t = 0 carrying
    // the value it has there, or no value when it has none - `Undefined` in the reference's export,
    // a quiet NaN in ours (results/series_bounds.hpp). The reference's parser already drops those
    // rows; `reduce` drops them on both sides, so the same arithmetic runs over the same rows.
    const auto plain = series({{1.0, 2.0}, {2.0, 4.0}, {4.0, 1.0}, {5.0, 3.0}});
    const double nv = std::numeric_limits<double>::quiet_NaN();
    std::vector<Sample> opened = series({{0.0, 0.0}, {1.0, 2.0}, {2.0, 4.0}, {4.0, 1.0}, {5.0, 3.0}});
    opened[0].value = nv;

    for (Reduction r : {Reduction::Count, Reduction::Sum, Reduction::Mean, Reduction::Min, Reduction::Max,
                        Reduction::Last, Reduction::SumPerTime, Reduction::CountPerTime, Reduction::TimeAverage}) {
        INFO(to_string(r));
        for (const Window& w : {win(0, 5), win(0, 6), win(2, 5), win(3, 5)}) {
            auto a = reduce(r, plain, w);
            auto b = reduce(r, opened, w);
            REQUIRE(a.has_value() == b.has_value());
            if (a) CHECK(*a == *b);
        }
    }

    SECTION("the no-value row does not become the starting level of a time average") {
        // This is the half that a `count` test would miss: with a warm-up above 0 the opening row
        // sits just BEFORE the window, which is exactly where `time-average` reads the level the
        // signal starts at. Left in, the whole integral would be NaN.
        auto ta = reduce(Reduction::TimeAverage, opened, win(1.5, 5));
        REQUIRE(ta.has_value());
        CHECK_FALSE(std::isnan(*ta));
        CHECK(*ta == *reduce(Reduction::TimeAverage, plain, win(1.5, 5)));
    }
    SECTION("a series of nothing but no-value rows reduces like an empty one") {
        std::vector<Sample> only = series({{0.0, 0.0}});
        only[0].value = nv;
        CHECK(*reduce(Reduction::Count, only, win(0, 5)) == 0.0);
        CHECK(*reduce(Reduction::Sum, only, win(0, 5)) == 0.0);
        CHECK_FALSE(reduce(Reduction::Mean, only, win(0, 5)).has_value());
        CHECK_FALSE(reduce(Reduction::Last, only, win(0, 5)).has_value());
        CHECK_FALSE(reduce(Reduction::TimeAverage, only, win(0, 5)).has_value());
    }
    SECTION("an infinity is a value, wrong but present, and is reduced") {
        std::vector<Sample> inf = series({{1.0, 0.0}});
        inf[0].value = std::numeric_limits<double>::infinity();
        CHECK(*reduce(Reduction::Count, inf, win(0, 5)) == 1.0);
        CHECK(std::isinf(*reduce(Reduction::Sum, inf, win(0, 5))));
    }
}

TEST_CASE("StatKey round trips through its text form", "[validate][reduce]") {
    const StatKey k{"srv.sink", "Traffic Sink.End-to-End Delay (seconds)", Reduction::SumPerTime};
    const std::string s = k.to_string();
    CHECK(s == "srv.sink|Traffic Sink.End-to-End Delay (seconds)|sum-per-time");
    auto back = stat_key_from_string(s);
    REQUIRE(back.has_value());
    CHECK(*back == k);
    CHECK_FALSE(stat_key_from_string("a|b").has_value());
    CHECK_FALSE(stat_key_from_string("a|b|c|d").has_value());
    CHECK_FALSE(stat_key_from_string("a|b|nosuchreduction").has_value());
    CHECK_FALSE(stat_key_from_string("|b|mean").has_value());
}

TEST_CASE("summarize: distribution of the per-seed numbers", "[validate][stats]") {
    const SeriesSummary s = make({4, 1, 3, 2, 5});
    CHECK(s.n == 5);
    CHECK(s.mean == 3.0);
    CHECK_THAT(s.stddev, WithinRel(std::sqrt(2.5), 1e-12));
    CHECK_THAT(s.stderr_mean, WithinRel(std::sqrt(2.5 / 5.0), 1e-12));
    CHECK(s.min == 1.0);
    CHECK(s.max == 5.0);
    CHECK(s.median == 3.0);
    CHECK(s.q1 == 2.0);  // position 0.25*(5-1) = 1 -> second order statistic
    CHECK(s.q3 == 4.0);
    CHECK(s.values == std::vector<double>{4, 1, 3, 2, 5});  // measurement order is preserved
    // The confidence interval is the results module's, not a second implementation.
    const auto ci = results::confidence_interval(std::span<const double>(s.values), 0.95);
    CHECK_THAT(s.ci_half_width, WithinRel(ci.half_width, 1e-15));

    SECTION("interpolated quantiles") {
        const SeriesSummary q = make({1, 2, 3, 4});
        CHECK_THAT(q.q1, WithinRel(1.75, 1e-12));
        CHECK_THAT(q.median, WithinRel(2.5, 1e-12));
        CHECK_THAT(q.q3, WithinRel(3.25, 1e-12));
    }
    SECTION("degenerate and invalid samples") {
        const SeriesSummary one = make({7});
        CHECK(one.n == 1);
        CHECK(one.stddev == 0.0);
        CHECK(one.ci_half_width == 0.0);  // no interval from one observation
        CHECK_FALSE(summarize(std::vector<double>{}).has_value());
        CHECK_FALSE(summarize(std::vector<double>{1, std::nan("")}).has_value());
        CHECK_FALSE(summarize(std::vector<double>{1, 2}, 1.5).has_value());
    }
}

TEST_CASE("Welch's t-test and the one-sample t-test have the textbook statistics", "[validate][stats]") {
    // Two samples with identical, exactly representable variances: s^2 = 2.5, n = 5, so each
    // contributes 0.5 to the squared standard error, t = -3 and the Welch-Satterthwaite degrees
    // of freedom collapse to 2(n-1) = 8.
    const SeriesSummary a = make({1, 2, 3, 4, 5});
    const SeriesSummary b = make({4, 5, 6, 7, 8});
    const TTest w = welch_t_test(a, b);
    REQUIRE(w.defined);
    CHECK_THAT(w.t, WithinRel(-3.0, 1e-12));
    CHECK_THAT(w.df, WithinRel(8.0, 1e-12));
    CHECK_THAT(w.p_two_sided, WithinRel(2.0 * results::student_t_cdf(-3.0, 8.0), 1e-15));
    CHECK(w.p_two_sided > 0.01);
    CHECK(w.p_two_sided < 0.03);

    const TTest o = one_sample_t_test(a, 2.0);
    REQUIRE(o.defined);
    CHECK_THAT(o.t, WithinRel(1.0 / std::sqrt(0.5), 1e-12));
    CHECK_THAT(o.df, WithinRel(4.0, 1e-12));

    SECTION("undefined when there is no spread to measure") {
        CHECK_FALSE(welch_t_test(make({1}), b).defined);
        CHECK_FALSE(welch_t_test(make({3, 3, 3}), make({3, 3, 3})).defined);
        CHECK_FALSE(one_sample_t_test(make({3, 3, 3}), 3.0).defined);
    }
    SECTION("the p-values rest on a t distribution, checked against elementary closed forms") {
        for (double t : {0.0, 0.5, 1.3, 4.0}) {
            CHECK_THAT(results::student_t_cdf(t, 1.0), WithinAbs(t_cdf_df1(t), 1e-9));
            CHECK_THAT(results::student_t_cdf(t, 2.0), WithinAbs(t_cdf_df2(t), 1e-9));
        }
    }
}

TEST_CASE("the equivalence band and TOST", "[validate][stats]") {
    const EquivalenceBand band{.absolute = 0.5, .relative = 0.01};
    CHECK(band.declared());
    CHECK(band.half_width(10.0) == 0.5);     // the absolute floor wins
    CHECK(band.half_width(100.0) == 1.0);    // the relative part wins
    CHECK(band.half_width(-100.0) == 1.0);   // on the magnitude
    CHECK_FALSE(EquivalenceBand{}.declared());

    const SeriesSummary a = make({1, 2, 3, 4, 5});
    SECTION("a wide band makes the two one-sided tests easy to reject") {
        const TostResult r = one_sample_tost(a, 3.0, 5.0);
        REQUIRE(r.defined);
        CHECK(r.p < 0.002);
        CHECK_THAT(r.t_lower, WithinRel(5.0 / a.stderr_mean, 1e-12));
        CHECK_THAT(r.t_upper, WithinRel(-5.0 / a.stderr_mean, 1e-12));
    }
    SECTION("a band narrower than the noise cannot establish anything") {
        CHECK(one_sample_tost(a, 3.0, 0.01).p > 0.4);
    }
    SECTION("no band, no test") {
        CHECK_FALSE(one_sample_tost(a, 3.0, 0.0).defined);
        CHECK_FALSE(welch_tost(a, a, 0.0).defined);
    }
}

TEST_CASE("a rate reduction of an edge-aligned series is unbiased", "[validate][reduce]") {
    // One sample per second at t = 1 .. 100 s, a 90 s window [10, 100). The true rate is exactly
    // 1 per second. With a window closed at both ends this counted 91 samples over 90 s and every
    // count-per-time and sum-per-time came out 1.1% high - a systematic +1/n on every rate whose
    // series lines up with a window edge, which is exactly what a periodic source does when the
    // warm-up is a multiple of its interval.
    std::vector<Sample> s;
    for (int i = 1; i <= 100; ++i) s.push_back(Sample{SimTime::from_seconds(i), 1.0});
    const Window w = win(10, 100);
    CHECK(*reduce(Reduction::Count, s, w) == 90.0);
    CHECK_THAT(*reduce(Reduction::CountPerTime, s, w), WithinAbs(1.0, 1e-12));
    CHECK_THAT(*reduce(Reduction::SumPerTime, s, w), WithinAbs(1.0, 1e-12));
    // The sample on the closing edge is counted by the *next* window and by no other, so a
    // partition of the time line counts every sample exactly once.
    CHECK(*reduce(Reduction::Count, s, win(10, 55)) + *reduce(Reduction::Count, s, win(55, 100)) == 90.0);
}

TEST_CASE("the window edge tolerance snaps an instant printed just short of the edge",
          "[validate][reduce]") {
    // MEASURED on the coax capture: the reference's converter prints the instant of a write that
    // is nominally at 10 s as 9.999999999999831, because its clock accumulates 0.01 s in double
    // precision. Over a 100 s run those printed instants run from 4.2 ps early to 14.2 ps late and
    // 25.6 % of them are more than half a picosecond early - past where rounding to our picosecond
    // grid would put them back. Taken literally, a window edge on a write instant then keeps or
    // drops a whole sample on the sign of that drift: for this series the sum-per-time is 1.0 with
    // the sample and 0.98 without it. `Window::edge_tolerance` makes the decision explicit.
    std::vector<Sample> s;
    // One sample per second from 10 s to 59 s, but the one at the window start is printed 5 ps
    // early - well outside the half-picosecond that llround() would absorb.
    s.push_back(Sample{SimTime::from_ps(10'000'000'000'000 - 5), 1.0});
    for (int i = 11; i <= 59; ++i) s.push_back(Sample{SimTime::from_seconds(i), 1.0});

    Window literal = win(10, 60);
    CHECK(*reduce(Reduction::Count, s, literal) == 49.0);  // the edge sample is simply lost

    Window tolerant = literal;
    tolerant.edge_tolerance = SimTime::from_ns(1);
    CHECK(*reduce(Reduction::Count, s, tolerant) == 50.0);
    CHECK_THAT(*reduce(Reduction::SumPerTime, s, tolerant), WithinAbs(1.0, 1e-12));
    // The snapped sample is treated as written AT the window start, so it contributes no area
    // before it: a time average is unaffected by the 5 ps and no interval comes out negative.
    CHECK_THAT(*reduce(Reduction::TimeAverage, s, tolerant), WithinAbs(1.0, 1e-9));
    // The window stays half-open: a sample printed just short of the END belongs to the next
    // window, exactly as a sample sitting on it does.
    std::vector<Sample> t = s;
    t.push_back(Sample{SimTime::from_ps(60'000'000'000'000 - 5), 1.0});
    CHECK(*reduce(Reduction::Count, t, tolerant) == 50.0);
    CHECK(*reduce(Reduction::Count, t, literal) == 50.0);  // 49 in-window + the near-end one
    // Still a partition of the time line: every sample is counted by exactly one window.
    Window lo = win(10, 35), hi = win(35, 60);
    lo.edge_tolerance = hi.edge_tolerance = SimTime::from_ns(1);
    CHECK(*reduce(Reduction::Count, s, lo) + *reduce(Reduction::Count, s, hi) == 50.0);
}

TEST_CASE("the verdict rule", "[validate][stats]") {
    const EquivalenceBand band{.relative = 0.05};

    SECTION("a tight sample on top of the reference passes") {
        const auto c = compare_to_analytic("s", make({100.1, 99.9, 100.0, 100.2, 99.8}), 100.0, band);
        CHECK(c.verdict == Verdict::Pass);
        CHECK(c.kind == ReferenceKind::Analytic);
        CHECK_THAT(c.band, WithinRel(5.0, 1e-12));
    }
    SECTION("a clear, large difference fails") {
        const auto c = compare_to_analytic("s", make({130.0, 129.0, 131.0, 130.5, 129.5}), 100.0, band);
        CHECK(c.verdict == Verdict::Fail);
        CHECK(c.difference_test.p_two_sided < 0.05);
        CHECK(std::fabs(c.difference) > c.band);
    }
    SECTION("a noisy sample is inconclusive, not a pass and not a failure") {
        const auto c = compare_to_analytic("s", make({60.0, 140.0, 80.0, 120.0, 100.0}), 100.0, band);
        CHECK(c.verdict == Verdict::Inconclusive);
    }
    SECTION("a deterministic quantity is compared exactly") {
        const auto in = compare_to_analytic("s", make({100.0, 100.0, 100.0}), 100.0, EquivalenceBand{.absolute = 1e-9});
        CHECK(in.verdict == Verdict::Pass);
        CHECK(in.note.find("deterministic quantity") != std::string::npos);
        const auto out = compare_to_analytic("s", make({100.1, 100.1}), 100.0, EquivalenceBand{.absolute = 1e-9});
        CHECK(out.verdict == Verdict::Fail);
    }
    SECTION("a purely relative band around a zero reference collapses and is reported, not failed") {
        const auto c = compare_to_analytic("s", make({0.0, 0.0, 0.0}), 0.0, EquivalenceBand{.relative = 0.05});
        CHECK(c.band == 0.0);
        CHECK(c.verdict == Verdict::Inconclusive);
        CHECK(c.note.find("absolute band") != std::string::npos);
        // With an absolute floor the same comparison is decidable again.
        const auto ok = compare_to_analytic("s", make({0.0, 0.0, 0.0}), 0.0,
                                            EquivalenceBand{.absolute = 1e-9, .relative = 0.05});
        CHECK(ok.verdict == Verdict::Pass);
    }
    SECTION("a single replication on either side can never give a confident verdict") {
        // The failure mode this module exists to prevent: a 20-seed sample of ours whose spread is
        // twice the band, held against ONE run of the reference. The exact check would call the
        // same sample a pass against one reference value and a failure against another, which is a
        // statement about one run of a random process and about nothing else.
        std::vector<double> noisy;
        for (int i = 0; i < 20; ++i) noisy.push_back(100.0 + (i % 2 ? 1 : -1) * (10.0 + i * 0.3));
        const SeriesSummary ours = make(noisy);
        REQUIRE(ours.stddev > 10.0);
        for (double one : {100.0, 130.0}) {
            const auto c = compare_to_reference("s", ours, make({one}), band, 0.95);
            INFO("single reference value " << one << " -> " << c.note);
            CHECK(c.verdict == Verdict::Inconclusive);
            CHECK(c.note.find("the reference carries one run") != std::string::npos);
        }
        // Two reference runs make the test defined again (and this sample is far too noisy to
        // establish equivalence, so the honest answer stays "inconclusive").
        const auto two = compare_to_reference("s", ours, make({100.0, 101.0}), band, 0.95);
        CHECK(two.verdict == Verdict::Inconclusive);
        CHECK(two.equivalence_test.defined);
        // ... and the mirror image: one run of ours against a reference sample.
        const auto mirror = compare_to_reference("s", make({100.0}), make({100.0, 101.0}), band, 0.95);
        CHECK(mirror.verdict == Verdict::Inconclusive);
        CHECK(mirror.note.find("our sample carries one run") != std::string::npos);
        // A single run of ours against a closed form is equally undecidable.
        const auto analytic = compare_to_analytic("s", make({100.0}), 100.0, band);
        CHECK(analytic.verdict == Verdict::Inconclusive);
        CHECK(analytic.note.find("our sample carries one run") != std::string::npos);
    }
    SECTION("two deterministic sides are still compared exactly") {
        // Zero variance on both sides with several replications each is the one case where the
        // exact check is the right answer, and it must keep working.
        const auto c = compare_to_reference("s", make({7.0, 7.0, 7.0}), make({7.0, 7.0}),
                                            EquivalenceBand{.absolute = 1e-9}, 0.95);
        CHECK(c.verdict == Verdict::Pass);
        CHECK(c.note.find("deterministic quantity") != std::string::npos);
        const auto off = compare_to_reference("s", make({7.5, 7.5, 7.5}), make({7.0, 7.0}),
                                              EquivalenceBand{.absolute = 1e-9}, 0.95);
        CHECK(off.verdict == Verdict::Fail);
    }
    SECTION("without a declared band nothing can be decided") {
        const auto c = compare_to_analytic("s", make({100.0, 100.1}), 100.0, EquivalenceBand{});
        CHECK(c.verdict == Verdict::Inconclusive);
        CHECK(c.note.find("band") != std::string::npos);
    }
    SECTION("two-sample comparison keeps the reference distribution") {
        const SeriesSummary ours = make({10.0, 10.2, 9.8, 10.1, 9.9});
        const SeriesSummary ref = make({10.05, 10.15, 9.85, 10.0, 10.0});
        const auto c = compare_to_reference("s", ours, ref, EquivalenceBand{.relative = 0.05});
        CHECK(c.verdict == Verdict::Pass);
        CHECK(c.kind == ReferenceKind::Opnet);
        REQUIRE(c.reference.has_value());
        CHECK(c.reference->n == 5);
        CHECK_THAT(c.reference_value, WithinRel(ref.mean, 1e-15));
    }
}

// ---- calibration -------------------------------------------------------------------------------
// The point of a statistical verdict is its error rates. These tests drive the comparison with
// synthetic normal data whose true answer is known, and check that the rule behaves at the level
// it claims. The data come from our own generator with fixed seeds, so the counts are exact and
// reproducible, not "usually about right".

namespace {

struct Rates {
    double difference_rejects = 0;  // fraction of trials where the difference test rejected
    double passes = 0;              // fraction of trials with verdict Pass
    double fails = 0;
};

Rates two_sample_rates(std::size_t trials, std::size_t n, double true_difference, double sd, double band_relative,
                       std::uint64_t seed) {
    rng::Rng r(seed);
    Rates out;
    const EquivalenceBand band{.relative = band_relative};
    for (std::size_t k = 0; k < trials; ++k) {
        std::vector<double> a, b;
        a.reserve(n);
        b.reserve(n);
        for (std::size_t i = 0; i < n; ++i) a.push_back(rng::normal(r, 100.0 + true_difference, sd));
        for (std::size_t i = 0; i < n; ++i) b.push_back(rng::normal(r, 100.0, sd));
        const auto sa = summarize(a);
        const auto sb = summarize(b);
        REQUIRE(sa.has_value());
        REQUIRE(sb.has_value());
        const auto c = compare_to_reference("s", *sa, *sb, band);
        if (c.difference_test.defined && c.difference_test.p_two_sided < c.alpha) out.difference_rejects += 1;
        if (c.verdict == Verdict::Pass) out.passes += 1;
        if (c.verdict == Verdict::Fail) out.fails += 1;
    }
    const double t = static_cast<double>(trials);
    out.difference_rejects /= t;
    out.passes /= t;
    out.fails /= t;
    return out;
}

}  // namespace

TEST_CASE("calibration: two identical simulators are never declared different", "[validate][stats][calibration]") {
    // True difference zero, 20 replications, band 5% of the mean against a 2% standard deviation.
    const Rates r = two_sample_rates(1000, 20, 0.0, 2.0, 0.05, 20261209);
    INFO("difference rejections " << r.difference_rejects << ", pass " << r.passes << ", fail " << r.fails);
    // The difference test is a plain 5% test and must behave like one: this is the number that
    // would make a naive "p > 0.05 means agreement" harness fire roughly once in twenty.
    CHECK(r.difference_rejects > 0.03);
    CHECK(r.difference_rejects < 0.075);
    // The verdict rule never turns that into a failure, because the point estimate stays inside
    // the band: a harness built on it does not cry wolf.
    CHECK(r.fails == 0.0);
    // And with this much data inside this band it reaches a positive conclusion almost always.
    CHECK(r.passes > 0.95);
}

TEST_CASE("calibration: a real difference outside the band is caught", "[validate][stats][calibration]") {
    // True difference 15% of the mean, band 5%.
    const Rates r = two_sample_rates(400, 20, 15.0, 2.0, 0.05, 777001);
    INFO("pass " << r.passes << ", fail " << r.fails);
    CHECK(r.fails > 0.99);
    CHECK(r.passes == 0.0);
}

TEST_CASE("calibration: equivalence is not claimed when the difference exceeds the band", "[validate][stats][calibration]") {
    // True difference exactly 3x the band: claiming equivalence here is the error TOST bounds by
    // alpha, and in fact it never happens at this sample size.
    const Rates r = two_sample_rates(400, 20, 15.0, 2.0, 0.05, 31337);
    CHECK(r.passes <= 0.05);
    // Just outside the band (6% difference, 5% band): the rule must not pass, and with this much
    // noise it should mostly be honest about not knowing rather than failing.
    const Rates edge = two_sample_rates(400, 20, 6.0, 4.0, 0.05, 31338);
    INFO("edge pass " << edge.passes << ", fail " << edge.fails);
    CHECK(edge.passes < 0.05);
}

TEST_CASE("calibration: too few replications give inconclusive, not a false pass", "[validate][stats][calibration]") {
    // Three seeds and a standard deviation as wide as the band: the honest answer is "I cannot
    // tell", and that is what the rule says in the great majority of trials. It is not free: with
    // so few replications the difference test still rejects in 5% of trials and the point estimate
    // is then usually outside the band, so a few per cent of the trials end in a false Fail. That
    // rate is bounded by alpha and is the reason every ready case in the catalogue uses at least a
    // dozen seeds.
    const Rates r = two_sample_rates(400, 3, 0.0, 5.0, 0.05, 4242);
    INFO("pass " << r.passes << ", fail " << r.fails);
    CHECK(r.passes < 0.25);
    CHECK(r.fails <= 0.05);
    CHECK(r.passes + r.fails < 0.3);  // the rest is "inconclusive", the honest answer
}

TEST_CASE("calibration: the analytic branch has the same error rates", "[validate][stats][calibration]") {
    rng::Rng rr(99887766);
    const EquivalenceBand band{.relative = 0.05};
    std::size_t pass = 0, fail = 0, inconclusive = 0;
    for (std::size_t k = 0; k < 1000; ++k) {
        std::vector<double> v;
        for (std::size_t i = 0; i < 20; ++i) v.push_back(rng::normal(rr, 100.0, 2.0));
        const auto s = summarize(v);
        REQUIRE(s.has_value());
        const auto c = compare_to_analytic("s", *s, 100.0, band);
        switch (c.verdict) {
            case Verdict::Pass: ++pass; break;
            case Verdict::Fail: ++fail; break;
            default: ++inconclusive; break;
        }
    }
    INFO("pass " << pass << " fail " << fail << " inconclusive " << inconclusive);
    CHECK(fail == 0);
    CHECK(pass > 950);
}

TEST_CASE("a sample with no spread is recognised as having no spread", "[validate][stats]") {
    // The mean of n identical values x is fl(n*x)/n, which is x itself only when n*x is exactly
    // representable. For the coax case's frame delay (1.2105e-4 s) and n = 3 it is one unit in the
    // last place away, so the two-pass variance formula reported a standard deviation of 1.66e-20
    // for three bit-identical numbers - and a non-zero standard error makes the equivalence test
    // "defined", which silently moved a deterministic quantity off the exact branch of the verdict
    // rule onto a Welch/TOST pair on two degrees of freedom whose p-values mean nothing.
    // The value the coax case actually measures - the mean of 36000 picosecond-derived samples, so
    // not the nearest double to 1.2105e-4. Searching from it keeps the test independent of the
    // literal: what is pinned is the condition, not one number.
    double x = 0.00012104999999996998;
    for (int i = 0; i < 64 && (x + x + x) / 3.0 == x; ++i) x = std::nextafter(x, 1.0);
    REQUIRE((x + x + x) / 3.0 != x);  // the condition that used to break it
    const std::vector<double> three{x, x, x};
    auto s = summarize(three);
    REQUIRE(s.has_value());
    CHECK(s->mean == x);  // exactly x, not fl(3x)/3
    CHECK(s->stddev == 0.0);
    CHECK(s->stderr_mean == 0.0);

    // ... and the verdict takes the exact branch, which is what the doc promises for it.
    EquivalenceBand band{.absolute = 1e-15, .relative = 1e-12};
    const Comparison c = compare_to_analytic("k", *s, x, band, 0.95);
    CHECK_FALSE(c.equivalence_test.defined);
    CHECK(c.verdict == Verdict::Pass);
    CHECK(c.note.find("deterministic") != std::string::npos);

    // A sample that really does have spread is unaffected.
    const std::vector<double> uneven{x, x * 1.01, x};
    auto spread = summarize(uneven);
    REQUIRE(spread.has_value());
    CHECK(spread->stddev > 0);
}

// ================================================================================================
// The seed lattice
// ================================================================================================

TEST_CASE("a sample that sits on an arithmetic ladder is recognised as a lattice",
          "[validate][stats][lattice]") {
    SECTION("the measured one") {
        // MEASURED 2026-12-10 on the reference simulator, scenario NLRIP5, seeds 1, 9001, ...,
        // 153001: the instant r1's RIP send series first goes non-zero, i.e. its uniform(5, 10) s
        // start-time draw, in seed order. Numbers only - this is the reference's output reduced to
        // twenty doubles, and it is the evidence behind sim/docs/validation.md section 12.1. The
        // increments in seed order are all -0.1527 s; sorted, the sample is an arithmetic
        // progression in two runs (the walk wraps once), which is what the check sees.
        const std::vector<double> draws{8.5165, 7.0947, 6.9420, 6.7894, 6.6367, 6.4840, 6.3313,
                                        6.1786, 6.0260, 5.8733, 5.7206, 5.5679, 5.4152, 5.2625,
                                        5.1099, 9.9572, 9.8045, 9.6518, 9.4991, 9.3465};
        const LatticeSignature l = lattice_signature(draws);
        CHECK(l.applicable);
        CHECK(l.detected);
        CHECK(l.longest_run >= 5);
        CHECK_THAT(l.step, WithinAbs(0.1527, 1e-3));
    }

    SECTION("a uniform sample of the same size and support is not a lattice") {
        // The same quantity drawn properly. Our own generator, so the draw really is iid.
        rng::Rng r(20261210);
        std::vector<double> v;
        for (int i = 0; i < 20; ++i) v.push_back(5.0 + 5.0 * r.uniform01());
        const LatticeSignature l = lattice_signature(v);
        CHECK(l.applicable);
        CHECK_FALSE(l.detected);
    }

    SECTION("1000 independent uniform samples of 20 almost never trip the check") {
        // The false-positive rate of the threshold, measured rather than argued: a run of five
        // equal gaps in a sorted sample of twenty continuous draws needs five independent
        // quantities to agree to 1e-3 of the range.
        rng::Rng r(7);
        int tripped = 0;
        for (int trial = 0; trial < 1000; ++trial) {
            std::vector<double> v;
            for (int i = 0; i < 20; ++i) v.push_back(r.uniform01());
            if (lattice_signature(v).detected) ++tripped;
        }
        CHECK(tripped == 0);
    }

    SECTION("what the check must not call a lattice") {
        // A deterministic quantity - every exact statistic of every case - has no spread, and the
        // harness compares it exactly. Reporting it as a lattice would put a warning on all 67
        // exact numbers of rip-convergence.
        const std::vector<double> constant(20, 99.2);
        CHECK_FALSE(lattice_signature(constant).applicable);
        CHECK_FALSE(lattice_signature(constant).detected);
        // A discrete quantity: hop counts and message counts repeat values, and equal successive
        // differences of zero say nothing about the seeds.
        std::vector<double> hops(10, 16.0);
        hops.resize(20, -1.0);
        CHECK_FALSE(lattice_signature(hops).applicable);
        // Too few values to say anything.
        const std::vector<double> few{1.0, 2.0, 3.0, 4.0};
        CHECK_FALSE(lattice_signature(few).applicable);
        // A non-finite value is refused rather than sorted.
        const std::vector<double> nan_sample{1.0, 2.0, 3.0, 4.0, 5.0, 6.0, std::nan("")};
        CHECK_FALSE(lattice_signature(nan_sample).applicable);
    }

    SECTION("an exact ladder is caught and its step reported") {
        std::vector<double> v;
        for (int i = 0; i < 12; ++i) v.push_back(3.0 + 0.25 * i);
        const LatticeSignature l = lattice_signature(v);
        CHECK(l.detected);
        CHECK(l.longest_run == 11);
        CHECK_THAT(l.step, WithinRel(0.25, 1e-12));
    }
}
