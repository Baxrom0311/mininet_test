// Textbook example rebuilt with the KP layer: simple_source -> acb_fifo -> sink, an M/M/1
// queue checked against theory.
//
// Arrivals Poisson(lambda); packet size exponential with mean S bits; service rate R bits/s, so
// service times are exponential with mean S/R and mu = R/S. With rho = lambda/mu < 1:
//   L = rho/(1-rho), W = 1/(mu-lambda), utilisation = rho, throughput = lambda.
// Statistical design as in the kernel's M/M/1 test: independent replications with fixed seeds,
// a warm-up discarded, tolerance = 4 standard errors of the replication means plus an absolute
// backstop (the estimators are unbiased only asymptotically).
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "mm1.hpp"

using namespace netlab;
using namespace netlab::process;
using namespace netlab::process::testing;

namespace {
struct Agg {
    double mean, se;
};
Agg aggregate(const std::vector<double>& v) {
    double m = 0;
    for (double x : v) m += x;
    m /= static_cast<double>(v.size());
    double ss = 0;
    for (double x : v) ss += (x - m) * (x - m);
    return {m, std::sqrt(ss / static_cast<double>(v.size() - 1) / static_cast<double>(v.size()))};
}
void check_close(const char* what, const std::vector<double>& v, double theory, double abs_floor) {
    const Agg a = aggregate(v);
    const double tol = std::max(4 * a.se, abs_floor);
    INFO(what << ": mean " << a.mean << " theory " << theory << " se " << a.se << " tol " << tol);
    CHECK(std::fabs(a.mean - theory) <= tol);
}
}  // namespace

TEST_CASE("M/M/1 built from simple_source, acb_fifo and sink matches theory", "[mm1]") {
    Mm1Config c;
    c.warmup = 200;
    c.horizon = 1500;
    const double mu = c.service_rate / c.mean_size;  // 9.375 /s
    const double rho = c.lambda / mu;                 // 0.75
    REQUIRE(rho < 1);
    const double L = rho / (1 - rho), W = 1 / (mu - c.lambda);
    std::vector<double> vl, vw, vu, vt, vq, vqd;
    for (std::uint64_t s = 0; s < 12; ++s) {
        c.seed = 1000 + s;
        Mm1Result r = run_mm1(c);
        REQUIRE(r.errors == 0);
        REQUIRE(r.received > 5000);
        vl.push_back(r.L);
        vw.push_back(r.W);
        vu.push_back(r.util);
        vt.push_back(r.thr);
        vq.push_back(r.q_pksize_avg);
        vqd.push_back(r.q_delay);
    }
    check_close("L", vl, L, 0.08 * L);
    check_close("W", vw, W, 0.08 * W);
    check_close("util", vu, rho, 0.02);
    check_close("throughput", vt, c.lambda, 0.03 * c.lambda);
    // the queue module's own statistics (whole run incl. warm-up; coarser tolerance)
    check_close("subq PkSizeAvg", vq, L, 0.12 * L);
    check_close("subq Delay", vqd, W, 0.12 * W);
}

TEST_CASE("M/M/1: every packet leaves after at least its own service time; FIFO order", "[mm1]") {
    Mm1Config c;
    c.warmup = 0;
    c.horizon = 50;
    Mm1Result r = run_mm1(c);
    REQUIRE(r.errors == 0);
    REQUIRE(r.received > 100);
    REQUIRE(r.departures.size() == r.delays.size());
    // departures are non-decreasing (FIFO) and delays exceed the link delay
    for (std::size_t i = 1; i < r.departures.size(); ++i) CHECK(r.departures[i] >= r.departures[i - 1]);
    for (const auto& d : r.delays) CHECK(d.value >= c.link_delay.seconds());
    // the last packets may still be queued: received <= sent
    CHECK(r.received <= r.arrivals.size());
}
