#include <catch2/catch_test_macros.hpp>

#include "workload.hpp"

using namespace netlab;
using namespace netlab::kernel;
using namespace netlab::kernel::testing;

TEST_CASE("stress: many modules/partitions/tokens, 8 threads, same result as 1 thread") {
    RingConfig cfg;
    cfg.modules = 512;
    cfg.partitions = 32;
    cfg.tokens_per_module = 8;
    cfg.end = SimTime::from_ms(2);
    cfg.lookahead = SimTime::from_us(4);  // small lookahead -> many windows
    cfg.threads = 1;
    const RingResult ref = run_ring(cfg);
    REQUIRE(ref.errors == 0);
    REQUIRE(ref.events > 100000);
    cfg.threads = 8;
    const RingResult par = run_ring(cfg);
    CHECK(par.errors == 0);
    CHECK(par.hash == ref.hash);
    CHECK(par.events == ref.events);
}

TEST_CASE("stress: more threads than partitions, and a single partition") {
    RingConfig cfg;
    cfg.modules = 32;
    cfg.end = SimTime::from_ms(2);
    cfg.partitions = 1;
    cfg.threads = 1;
    const RingResult ref = run_ring(cfg);
    cfg.partitions = 2;
    cfg.threads = 8;
    CHECK(run_ring(cfg).hash == ref.hash);
    cfg.partitions = 1;
    cfg.threads = 8;
    CHECK(run_ring(cfg).hash == ref.hash);
}

TEST_CASE("stress: idle simulation and sparse far-future events") {
    Simulation sim({4, 4});
    int n = 0;
    ModuleId b = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message&) {
        ++n;
        (void)ctx.send(b, SimTime::from_ms(500), Message{});
    });
    b = *sim.add_module(3, [&](Context&, const Message&) { ++n; });
    REQUIRE(sim.connect(a, b, SimTime::from_us(1)));
    REQUIRE(sim.run_until(SimTime::from_ms(1)));  // nothing scheduled
    REQUIRE(sim.post(a, SimTime::from_ms(2), Message{}));
    REQUIRE(sim.run_until(SimTime::from_ms(1000)));
    CHECK(n == 2);
    CHECK(sim.windows_executed() <= 4);  // sparse events: windows skip idle time
}
