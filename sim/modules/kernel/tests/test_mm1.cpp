// M/M/1 queue on top of the kernel, validated against closed-form results.
//
// Theory for arrival rate lambda, service rate mu, rho = lambda/mu < 1:
//   mean number in system  L = rho/(1-rho)
//   mean sojourn time      W = 1/(mu-lambda)      (Little: L = lambda*W)
//   server utilisation     rho
//   throughput             lambda
//
// Statistical design (audited, see sim/docs/kernel.md "M/M/1 tolerances"):
// * One run's time-average is a correlated estimator, so we use R independent replications
//   (distinct seeds), average them, and estimate the standard error from the spread of the
//   replication means (they ARE independent). A 200 s warm-up removes the initial-empty-system
//   bias, which decays like exp(-(sqrt(mu)-sqrt(lambda))^2 t) (~ 2e-8 after 200 s at rho=0.5).
// * Test 1: |mean - theory| < 4 * SE. The replication means are close to normal (CLT over
//   >= 10^4 customers), so (mean - theory)/SE is Student-t with R-1 degrees of freedom:
//   P(|t_19| > 4) = 7.7e-4, P(|t_15| > 4) = 1.2e-3 (not the normal 6e-5: the SE is estimated).
//   With fixed seeds the outcome is deterministic; these are false-alarm rates for a fresh seed
//   set, i.e. the chance that this test has to be re-examined after a legitimate kernel change.
// * Test 2 (absolute backstop): guards against an unluckily *small* SE estimate making test 1
//   brittle, so it must be clearly looser than the expected 4 * SE. Expected per-replication sd
//   of the time-average number in system is sqrt(2 rho (1+rho) / ((1-rho)^4 mu T)) (asymptotic
//   variance of the M/M/1 queue-length process), giving 4 * SE / L of 2.2% (rho=0.5, T=4e4, R=20),
//   4.4% (rho=0.5, T=2e4, R=10: the previous two-partition setting, too close to a 5% backstop),
//   4.3% (rho=0.8, T=6e4, R=16). Backstops are set to
//   >= 2x these: 5% for the single-partition rho=0.5 case, 10% for rho=0.8, and the
//   two-partition case uses R=20 so that it has the same 5% margin as the single-partition case.
//   Utilisation and throughput are far less variable (throughput: sd = sqrt(lambda/T) ~ 3.5e-3 per
//   replication, 4 * SE / lambda ~ 0.6%; utilisation similar): the 0.02 and 2% backstops are > 3x
//   their 4 * SE.
// * Little's law on the measured values is a consistency check between estimators (3% of L).
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

#include "netlab/kernel/simulation.hpp"
#include "workload.hpp"  // SplitMix test PRNG

using namespace netlab;
using namespace netlab::kernel;

namespace {

struct Stats {
    double L, W, util, thr;
};

double exp_sample(testing::SplitMix& r, double rate) {
    const double u = (static_cast<double>(r.next() >> 11) + 1.0) / 9007199254740992.0;  // (0,1]
    return -std::log(u) / rate;
}

enum Kind : std::uint32_t { kTick = 0, kArrival = 1, kDeparture = 2, kReset = 3 };

Stats run_mm1(std::uint64_t seed, double lambda, double mu, double warmup, double horizon, bool two_partitions,
              std::uint32_t threads) {
    Simulation sim({two_partitions ? 2u : 1u, threads});
    testing::SplitMix arr_rng{seed * 2 + 1};
    testing::SplitMix svc_rng{seed * 2 + 2};
    const SimTime link = SimTime::from_ms(1);  // pure shift of the arrival process when partitioned

    // server state
    double area = 0, busy = 0, sojourn_sum = 0;
    std::uint64_t n = 0, completed = 0;
    SimTime last{};
    std::deque<SimTime> fifo;

    auto account = [&](SimTime t) {
        const double dt = (t - last).seconds();
        area += static_cast<double>(n) * dt;
        if (n > 0) busy += dt;
        last = t;
    };

    ModuleId server = 0;
    auto source = *sim.add_module(0, [&](Context& ctx, const Message&) {
        (void)ctx.send(server, two_partitions ? link : SimTime{}, Message{0, kArrival, 0, 0, nullptr});
        (void)ctx.schedule_self(SimTime::from_seconds(exp_sample(arr_rng, lambda)), Message{0, kTick, 0, 0, nullptr});
    });
    server = *sim.add_module(two_partitions ? 1u : 0u, [&](Context& ctx, const Message& m) {
        account(ctx.now());
        switch (m.kind) {
            case kArrival:
                fifo.push_back(ctx.now());
                if (++n == 1)
                    (void)ctx.schedule_self(SimTime::from_seconds(exp_sample(svc_rng, mu)), Message{0, kDeparture, 0, 0, nullptr});
                break;
            case kDeparture:
                sojourn_sum += (ctx.now() - fifo.front()).seconds();
                fifo.pop_front();
                ++completed;
                --n;
                if (n > 0)
                    (void)ctx.schedule_self(SimTime::from_seconds(exp_sample(svc_rng, mu)), Message{0, kDeparture, 0, 0, nullptr});
                break;
            case kReset:  // end of warm-up: restart the statistics (sojourn of in-flight customers is dropped)
                area = busy = sojourn_sum = 0;
                completed = 0;
                break;
            default: break;
        }
    });
    if (two_partitions) REQUIRE(sim.connect(source, server, link));
    REQUIRE(sim.post(source, SimTime{}, Message{0, kTick, 0, 0, nullptr}));
    REQUIRE(sim.post(server, SimTime::from_seconds(warmup), Message{0, kReset, 0, 0, nullptr}));
    REQUIRE(sim.run_until(SimTime::from_seconds(warmup + horizon)));
    account(sim.now());
    return Stats{area / horizon, sojourn_sum / static_cast<double>(completed), busy / horizon,
                 static_cast<double>(completed) / horizon};
}

struct Agg {
    double mean, se;
};
Agg aggregate(const std::vector<double>& v) {
    double m = 0;
    for (double x : v) m += x;
    m /= static_cast<double>(v.size());
    double ss = 0;
    for (double x : v) ss += (x - m) * (x - m);
    const double var = ss / static_cast<double>(v.size() - 1);
    return {m, std::sqrt(var / static_cast<double>(v.size()))};
}

void check_mm1(double lambda, double mu, double horizon, int reps, bool two_partitions, std::uint32_t threads) {
    const double rho = lambda / mu;
    const double L = rho / (1 - rho), W = 1 / (mu - lambda);
    std::vector<double> vl, vw, vu, vt;
    for (int i = 0; i < reps; ++i) {
        Stats s = run_mm1(static_cast<std::uint64_t>(1000 + i), lambda, mu, 200.0, horizon, two_partitions, threads);
        vl.push_back(s.L);
        vw.push_back(s.W);
        vu.push_back(s.util);
        vt.push_back(s.thr);
    }
    auto al = aggregate(vl), aw = aggregate(vw), au = aggregate(vu), at = aggregate(vt);
    INFO("L=" << al.mean << " se=" << al.se << " theory " << L);
    CHECK(std::abs(al.mean - L) < 4 * al.se);
    CHECK(std::abs(al.mean - L) < 0.05 * L);  // absolute backstop
    INFO("W=" << aw.mean << " se=" << aw.se << " theory " << W);
    CHECK(std::abs(aw.mean - W) < 4 * aw.se);
    CHECK(std::abs(aw.mean - W) < 0.05 * W);
    INFO("util=" << au.mean << " se=" << au.se << " theory " << rho);
    CHECK(std::abs(au.mean - rho) < 4 * au.se);
    CHECK(std::abs(au.mean - rho) < 0.02);
    INFO("thr=" << at.mean << " se=" << at.se << " theory " << lambda);
    CHECK(std::abs(at.mean - lambda) < 4 * at.se);
    CHECK(std::abs(at.mean - lambda) < 0.02 * lambda);
    // Little's law on the measured values
    CHECK(std::abs(al.mean - at.mean * aw.mean) < 0.03 * L);
}

}  // namespace

TEST_CASE("M/M/1 rho=0.5 matches theory (single partition)") { check_mm1(0.5, 1.0, 40000.0, 20, false, 1); }

TEST_CASE("M/M/1 rho=0.5 matches theory when source and server are in different partitions") {
    check_mm1(0.5, 1.0, 40000.0, 20, true, 2);
}

TEST_CASE("M/M/1 rho=0.8 matches theory (heavier load, slower mixing)") {
    // Estimator variance grows like 1/(1-rho)^4; longer horizon, 10% backstop (expected 4*SE/L = 4.3%).
    const double lambda = 0.8, mu = 1.0, rho = 0.8;
    std::vector<double> vl;
    for (int i = 0; i < 16; ++i) vl.push_back(run_mm1(static_cast<std::uint64_t>(5000 + i), lambda, mu, 500.0, 60000.0, false, 1).L);
    auto a = aggregate(vl);
    const double L = rho / (1 - rho);
    INFO("L=" << a.mean << " se=" << a.se);
    CHECK(std::abs(a.mean - L) < 4 * a.se);
    CHECK(std::abs(a.mean - L) < 0.10 * L);
}

TEST_CASE("M/M/1 is bit-identical for 1 vs 2 threads") {
    Stats a = run_mm1(77, 0.5, 1.0, 10.0, 2000.0, true, 1);
    Stats b = run_mm1(77, 0.5, 1.0, 10.0, 2000.0, true, 2);
    CHECK(a.L == b.L);
    CHECK(a.W == b.W);
    CHECK(a.util == b.util);
}
