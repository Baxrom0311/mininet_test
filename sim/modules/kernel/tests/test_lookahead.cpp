// Per-partition lookahead windows: distances over the partition graph, idle partitions no longer
// throttle the others, and heterogeneous lookaheads keep results bit-identical.
#include <catch2/catch_test_macros.hpp>
#include <cstdint>

#include "netlab/kernel/simulation.hpp"
#include "workload.hpp"

using namespace netlab;
using namespace netlab::kernel;
using namespace netlab::kernel::testing;

namespace {
SimTime us(std::int64_t v) { return SimTime::from_us(v); }
Message msg(std::uint32_t kind = 0, std::uint64_t a = 0) { return Message{0, kind, a, 0, nullptr}; }
}  // namespace

TEST_CASE("partition distances: shortest lookahead chains, cycles on the diagonal") {
    Simulation sim({4, 1});
    auto h = [](Context&, const Message&) {};
    ModuleId m[4];
    for (PartitionId p = 0; p < 4; ++p) m[p] = *sim.add_module(p, h);
    REQUIRE(sim.connect(m[0], m[1], us(1)));
    REQUIRE(sim.connect(m[1], m[2], us(100)));
    REQUIRE(sim.connect(m[2], m[0], us(50)));
    REQUIRE(sim.connect(m[0], m[2], us(500)));  // longer than the chain via 1: ignored
    // partition 3 has no cross links
    CHECK(sim.partition_distance(0, 1) == us(1));
    CHECK(sim.partition_distance(0, 2) == us(101));
    CHECK(sim.partition_distance(1, 2) == us(100));
    CHECK(sim.partition_distance(1, 0) == us(150));
    CHECK(sim.partition_distance(2, 0) == us(50));
    CHECK(sim.partition_distance(2, 1) == us(51));
    CHECK(sim.partition_distance(0, 0) == us(151));
    CHECK(sim.partition_distance(1, 1) == us(151));
    CHECK(sim.partition_distance(2, 2) == us(151));
    CHECK(sim.partition_distance(3, 0) == SimTime::max());
    CHECK(sim.partition_distance(0, 3) == SimTime::max());
    CHECK(sim.partition_distance(3, 3) == SimTime::max());
    CHECK(sim.partition_distance(9, 0) == SimTime::max());
    // a second module in partition 0 with a tighter link re-tightens the distance
    auto m0b = *sim.add_module(0, h);
    REQUIRE(sim.connect(m0b, m[2], us(20)));
    CHECK(sim.partition_distance(0, 2) == us(20));
    CHECK(sim.partition_distance(0, 0) == us(70));
    CHECK(sim.min_cross_lookahead() == us(1));
}

TEST_CASE("an idle partition with a tight link no longer throttles a busy one") {
    // Partition 0 has a single event; partition 1 is busy for 4ms. The 1us link 0->1 used to
    // force ~4000 windows of 1us; with per-partition bounds T(0) = inf after its event.
    Simulation sim({2, 2});
    int n = 0;
    ModuleId b = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message&) { (void)ctx.send(b, us(1), msg(1)); });
    b = *sim.add_module(1, [&](Context& ctx, const Message&) {
        ++n;
        if (ctx.now() < SimTime::from_ms(4)) (void)ctx.schedule_self(us(1), msg(2));
    });
    REQUIRE(sim.connect(a, b, us(1)));
    REQUIRE(sim.post(a, us(0), msg()));
    REQUIRE(sim.run_until(SimTime::from_ms(5)));
    CHECK(n >= 4000);
    CHECK(sim.windows_executed() <= 3);
}

TEST_CASE("ping-pong over an asymmetric pair uses the round-trip bound, same result for 1 and 2 threads") {
    // 0->1 L=1us, 1->0 L=1000us. Each hop is answered immediately. Partition 0's bound is
    // T(1) + 1000us, partition 1's is T(0) + 1us, so windows alternate yet nothing is lost.
    auto run = [](std::uint32_t threads) {
        Simulation sim({2, threads});
        std::uint64_t hash = 0xCBF29CE484222325ull;
        ModuleId m0 = 0, m1 = 0;
        int hops = 0;
        auto fold = [&](Context& ctx, const Message& m) {
            hash = fnv_mix(hash, static_cast<std::uint64_t>(ctx.now().ps()));
            hash = fnv_mix(hash, m.from);
            ++hops;
        };
        m0 = *sim.add_module(0, [&](Context& ctx, const Message& m) {
            fold(ctx, m);
            if (hops < 400) (void)ctx.send(m1, us(1), msg(1));
        });
        m1 = *sim.add_module(1, [&](Context& ctx, const Message& m) {
            fold(ctx, m);
            if (hops < 400) (void)ctx.send(m0, us(1000), msg(2));
        });
        REQUIRE(sim.connect(m0, m1, us(1)));
        REQUIRE(sim.connect(m1, m0, us(1000)));
        REQUIRE(sim.post(m0, us(0), msg()));
        REQUIRE(sim.run_until(SimTime::from_seconds(1)));
        REQUIRE(hops == 400);
        return hash;
    };
    CHECK(run(1) == run(2));
}

TEST_CASE("heterogeneous lookaheads: trace hash identical for 1/2/4/8 threads and 1..12 partitions") {
    RingConfig cfg;
    cfg.modules = 64;
    cfg.partitions = 8;
    cfg.tokens_per_module = 3;
    cfg.end = SimTime::from_ms(4);
    cfg.hetero_lookahead = true;
    cfg.threads = 1;
    const RingResult ref = run_ring(cfg);
    REQUIRE(ref.errors == 0);
    REQUIRE(ref.events > 5000);
    for (std::uint32_t t : {2u, 4u, 8u}) {
        cfg.threads = t;
        const RingResult r = run_ring(cfg);
        CHECK(r.errors == 0);
        CHECK(r.hash == ref.hash);
        CHECK(r.events == ref.events);
    }
    for (std::uint32_t p : {1u, 2u, 3u, 5u, 12u}) {
        cfg.partitions = p;
        cfg.threads = p;
        const RingResult r = run_ring(cfg);
        CHECK(r.errors == 0);
        CHECK(r.hash == ref.hash);
        CHECK(r.events == ref.events);
    }
}

TEST_CASE("heterogeneous lookaheads with cancellations, 30 repeated parallel runs") {
    RingConfig cfg;
    cfg.modules = 48;
    cfg.partitions = 6;
    cfg.end = SimTime::from_ms(2);
    cfg.hetero_lookahead = true;
    cfg.cancel_tokens = true;
    cfg.threads = 1;
    const RingResult ref = run_ring(cfg);
    REQUIRE(ref.errors == 0);
    REQUIRE(ref.cancels > 20);
    for (int i = 0; i < 30; ++i) {
        cfg.threads = (i % 3 == 0) ? 2 : (i % 3 == 1) ? 4 : 8;
        const RingResult r = run_ring(cfg);
        REQUIRE(r.hash == ref.hash);
        REQUIRE(r.events == ref.events);
        REQUIRE(r.cancel_failures == 0);
    }
}

TEST_CASE("a feed-forward source partition is paced instead of running the whole simulation at once") {
    // source (partition 0) -> sink (partition 1), no link back. Nothing can ever reach partition 0,
    // so its window bound is the end of the run: without a window budget it executes every event of
    // the whole simulation in the first window, buffers every message it will ever send (memory
    // linear in the simulated time) and leaves the sink nothing to do until window 2.
    auto run = [](SimTime end, std::uint32_t threads, std::uint64_t budget) {
        Simulation sim({2, threads, budget});
        std::uint64_t sent = 0, got = 0;
        ModuleId sink = 0;
        auto src = *sim.add_module(0, [&](Context& ctx, const Message&) {
            if (!ctx.send(sink, us(10), msg(1))) return;
            ++sent;
            if (ctx.now() + us(1) < end) (void)ctx.schedule_self(us(1), msg(0));
        });
        sink = *sim.add_module(1, [&](Context&, const Message&) { ++got; });
        REQUIRE(sim.connect(src, sink, us(10)));
        REQUIRE(sim.post(src, SimTime{}, msg()));
        REQUIRE(sim.run_until(end + us(20)));
        struct R {
            std::uint64_t sent, got, windows;
            std::size_t peak;
        };
        return R{sent, got, sim.windows_executed(), sim.max_outbox_events()};
    };
    const auto short_run = run(us(4000), 2, 512);
    const auto long_run = run(us(8000), 2, 512);
    CHECK(short_run.sent == 4000);
    CHECK(short_run.got == 4000);
    CHECK(long_run.sent == 8000);
    CHECK(long_run.got == 8000);
    // paced: the budget, not the length of the run, decides how much is buffered
    CHECK(short_run.peak <= 512);
    CHECK(long_run.peak == short_run.peak);
    CHECK(long_run.windows >= 16);
    CHECK(long_run.windows >= 2 * short_run.windows - 4);
    // and the results are exactly the same without the budget (it only cuts windows differently)
    const auto unpaced = run(us(4000), 1, 0);
    CHECK(unpaced.sent == short_run.sent);
    CHECK(unpaced.got == short_run.got);
    CHECK(unpaced.windows == 2);          // the whole run in one window, as before the fix
    CHECK(unpaced.peak == 4000);          // every message of the run buffered at once
    // a single thread sees the same pacing (the budget is a function of the model, not of threads)
    const auto one_thread = run(us(4000), 1, 512);
    CHECK(one_thread.windows == short_run.windows);
    CHECK(one_thread.peak == short_run.peak);
}

TEST_CASE("a large partition count costs memory proportional to the links, not to P^2") {
    // Each partition used to own P outbox pairs and P batch tables, so constructing this
    // simulation allocated about 13 GB (measured) before the cross-partition state was indexed by
    // linked pair; it now costs about half a kilobyte per partition. Above 512 partitions the
    // distance matrix is replaced by the global minimum lookahead, which this also exercises.
    Simulation sim({4096, 2});
    ModuleId b = 0;
    int got = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (!ctx.send(b, us(10), msg(1))) return;
        if (m.a < 99) (void)ctx.schedule_self(us(1), msg(0, m.a + 1));
    });
    b = *sim.add_module(4095, [&](Context&, const Message&) { ++got; });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.post(a, SimTime{}, msg()));
    REQUIRE(sim.run_until(us(500)));
    CHECK(got == 100);
    CHECK(sim.partition_distance(0, 4095) == us(10));  // uniform fallback: the global minimum
    CHECK(sim.partition_distance(4095, 0) == us(10));  // (not an exact chain distance any more)
    CHECK(sim.windows_executed() <= 16);  // the fallback bound is the global Tmin + Lmin rule
    CHECK(sim.remote_batches_live() <= 1);
}

// ---- run-ahead cap (Config::max_run_ahead) ----------------------------------------------------
// A conservative window lets a partition that nothing can reach execute the whole run in the first
// window. That is safe for message passing but not for a decision a *model* takes at a simulation
// time and that has to hold everywhere (the process module's op_sim_end). The cap bounds how far
// any partition may run ahead of the earliest event still unexecuted anywhere.

namespace {
// Partition 0 feeds partition 1 over a 1 ms link and keeps itself busy with a 1 us timer chain;
// nothing links back, so without a cap partition 0 runs the whole 2 ms in the first window while
// partition 1 still sits at its first event.
std::int64_t feed_forward_run_ahead(SimTime cap) {
    Simulation sim({2, 2, Config{}.max_events_per_window, false, cap});
    ModuleId b = 0;
    int got = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.a % 500 == 0) (void)ctx.send(b, SimTime::from_ms(1), msg(1));
        if (ctx.now() < SimTime::from_ms(2)) (void)ctx.schedule_self(us(1), msg(0, m.a + 1));
    });
    b = *sim.add_module(1, [&](Context&, const Message&) { ++got; });
    REQUIRE(sim.connect(a, b, SimTime::from_ms(1)));
    REQUIRE(sim.post(a, SimTime{}, msg()));
    REQUIRE(sim.run_until(SimTime::from_ms(4)));
    CHECK(got == 5);  // every handed-over message arrived, capped or not
    return sim.observed_run_ahead().ps();
}
}  // namespace

TEST_CASE("the run-ahead cap bounds how far a partition may run ahead of the others") {
    // Uncapped, partition 0 executes its whole 2 ms timer chain in the first window while
    // partition 1 is still at 1 ms.
    CHECK(feed_forward_run_ahead(SimTime::max()) >= SimTime::from_ms(1).ps());
    CHECK(feed_forward_run_ahead(us(10)) <= us(10).ps());
    CHECK(feed_forward_run_ahead(SimTime{}) == 0);  // only simultaneous events run together
}

TEST_CASE("the run-ahead cap does not change results, only the window structure") {
    RingConfig base;
    base.modules = 48;
    base.tokens_per_module = 2;
    base.end = SimTime::from_ms(1);
    base.trace = true;
    const RingResult ref = run_ring(base);
    REQUIRE(ref.errors == 0);
    REQUIRE(ref.events > 1000);
    for (SimTime cap : {SimTime{}, us(5), us(10), us(100), SimTime::max()})
        for (std::uint32_t parts : {1u, 2u, 6u})
            for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
                RingConfig c = base;
                c.max_run_ahead = cap;
                c.partitions = parts;
                c.threads = threads;
                INFO("cap " << cap.ps() << " partitions " << parts << " threads " << threads);
                const RingResult r = run_ring(c);
                CHECK(r.errors == 0);
                CHECK(r.hash == ref.hash);
                CHECK(r.trace_hash == ref.trace_hash);
                CHECK(r.events == ref.events);
                if (parts > 1 && cap != SimTime::max()) CHECK(r.run_ahead_ps <= cap.ps());
            }
}

TEST_CASE("the run-ahead cap still makes progress when partitions are idle or far apart") {
    // Partition 1 has a single event at 3 ms, partition 0 one every 1 us until 1 ms: with a cap of
    // 0 the busy partition still runs (it holds Tmin), and the run terminates.
    Simulation sim({3, 3, Config{}.max_events_per_window, false, SimTime{}});
    ModuleId b = 0, c = 0;
    int na = 0, nb = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        ++na;
        if (ctx.now() < SimTime::from_ms(1)) (void)ctx.schedule_self(us(1), msg(0, m.a + 1));
    });
    b = *sim.add_module(1, [&](Context&, const Message&) { ++nb; });
    c = *sim.add_module(2, [](Context&, const Message&) {});  // never scheduled: fully idle
    REQUIRE(sim.connect(a, b, us(1)));
    REQUIRE(sim.connect(b, c, us(1)));
    REQUIRE(sim.post(a, SimTime{}, msg()));
    REQUIRE(sim.post(b, SimTime::from_ms(3), msg()));
    REQUIRE(sim.run_until(SimTime::from_ms(5)));
    CHECK(na == 1001);
    CHECK(nb == 1);
    CHECK(sim.observed_run_ahead() == SimTime{});
    CHECK(sim.now() == SimTime::from_ms(5));
}

TEST_CASE("a negative run-ahead cap is clamped to zero instead of stalling") {
    Simulation sim({2, 2, Config{}.max_events_per_window, false, SimTime::from_ps(-5)});
    CHECK(sim.max_run_ahead() == SimTime{});
    int n = 0;
    auto a = *sim.add_module(0, [&](Context&, const Message&) { ++n; });
    auto b = *sim.add_module(1, [&](Context&, const Message&) { ++n; });
    REQUIRE(sim.connect(a, b, us(1)));
    REQUIRE(sim.post(a, us(1), msg()));
    REQUIRE(sim.post(b, us(2), msg()));
    REQUIRE(sim.run_until(us(10)));
    CHECK(n == 2);
}
