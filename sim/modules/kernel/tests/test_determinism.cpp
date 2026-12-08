#include <catch2/catch_test_macros.hpp>
#include <cstdio>

#include "workload.hpp"

using namespace netlab;
using namespace netlab::kernel;
using namespace netlab::kernel::testing;

TEST_CASE("ring workload: trace hash identical for 1/2/4/8 threads") {
    RingConfig cfg;
    cfg.modules = 64;
    cfg.partitions = 8;
    cfg.tokens_per_module = 3;
    cfg.end = SimTime::from_ms(4);
    cfg.threads = 1;
    const RingResult ref = run_ring(cfg);
    REQUIRE(ref.errors == 0);
    REQUIRE(ref.events > 10000);
    REQUIRE(ref.windows > 100);
    for (std::uint32_t t : {2u, 4u, 8u}) {
        cfg.threads = t;
        const RingResult r = run_ring(cfg);
        CHECK(r.errors == 0);
        CHECK(r.hash == ref.hash);
        CHECK(r.events == ref.events);
    }
}

TEST_CASE("ring workload: identical across 50 repeated runs (4 and 8 threads)") {
    RingConfig cfg;
    cfg.modules = 48;
    cfg.partitions = 6;
    cfg.end = SimTime::from_ms(2);
    cfg.threads = 1;
    const RingResult ref = run_ring(cfg);
    REQUIRE(ref.errors == 0);
    for (int i = 0; i < 50; ++i) {
        cfg.threads = (i % 2) ? 8 : 4;
        const RingResult r = run_ring(cfg);
        REQUIRE(r.hash == ref.hash);
        REQUIRE(r.events == ref.events);
        REQUIRE(r.errors == 0);
    }
}

TEST_CASE("results do not depend on the partitioning either") {
    // Same model (all links share one lookahead), different partition counts: per-module
    // event order is fixed by the total EventKey, so the trace hash is invariant.
    RingConfig cfg;
    cfg.modules = 60;
    cfg.end = SimTime::from_ms(3);
    cfg.partitions = 1;
    const RingResult ref = run_ring(cfg);
    REQUIRE(ref.errors == 0);
    for (std::uint32_t p : {2u, 3u, 5u, 12u}) {
        cfg.partitions = p;
        cfg.threads = p;
        const RingResult r = run_ring(cfg);
        CHECK(r.hash == ref.hash);
        CHECK(r.events == ref.events);
    }
}

TEST_CASE("different seeds give different traces") {
    RingConfig a;
    a.seed = 1;
    RingConfig b;
    b.seed = 2;
    CHECK(run_ring(a).hash != run_ring(b).hash);
}
