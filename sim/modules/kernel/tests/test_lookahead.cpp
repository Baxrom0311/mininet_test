// (c) per-partition lookahead windows: safety with heterogeneous lookaheads and chained
// partitions, bit-identical results, and fewer windows than a single global Lmin would need.
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <vector>

#include "netlab/kernel/simulation.hpp"
#include "workload.hpp"

using namespace netlab;
using namespace netlab::kernel;
using namespace netlab::kernel::testing;

namespace {
SimTime us(std::int64_t v) { return SimTime::from_us(v); }

// Chain r -> s -> q with no direct r->q link. A one-hop bound for q ("sender s's earliest
// pending + L(s,q)") would be wrong when s is idle but r is about to wake it; the fixpoint must
// handle it. Returns the delivery log at q.
std::vector<std::pair<std::int64_t, std::uint64_t>> chain(std::uint32_t partitions, std::uint32_t threads) {
    Simulation sim({partitions, threads});
    std::vector<std::pair<std::int64_t, std::uint64_t>> log;
    ModuleId s = 0, q = 0;
    auto r = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        (void)ctx.send(s, us(1), Message{0, 1, m.a, 0, nullptr});  // relay immediately after lookahead
        if (m.a < 200) (void)ctx.schedule_self(us(3), Message{0, 0, m.a + 1, 0, nullptr});
    });
    s = *sim.add_module(partitions > 1 ? 1 : 0, [&](Context& ctx, const Message& m) {
        (void)ctx.send(q, us(1), Message{0, 2, m.a, 0, nullptr});
        // q also gets a late, low-priority duplicate from s to create same-time ties
        (void)ctx.send(q, us(2), Message{0, 3, m.a, 0, nullptr}, 1);
    });
    q = *sim.add_module(partitions > 2 ? 2 : 0, [&](Context& ctx, const Message& m) {
        log.emplace_back(ctx.now().ps(), m.kind * 1000 + m.a);
        if (m.kind == 2) (void)ctx.schedule_self(us(1), Message{0, 4, m.a, 0, nullptr}, -1);
    });
    REQUIRE(sim.connect(r, s, us(1)));
    REQUIRE(sim.connect(s, q, us(1)));
    REQUIRE(sim.post(r, us(0), Message{0, 0, 0, 0, nullptr}));
    REQUIRE(sim.run_until(SimTime::from_ms(5)));
    return log;
}
}  // namespace

TEST_CASE("chained partitions with no direct link are scheduled safely (fixpoint, not one hop)") {
    const auto ref = chain(1, 1);
    REQUIRE(ref.size() > 500);
    for (std::uint32_t threads : {1u, 2u, 3u}) {
        CHECK(chain(3, threads) == ref);
        CHECK(chain(2, threads) == ref);
    }
}

TEST_CASE("heterogeneous lookaheads: results identical to one partition, deterministic window count") {
    // Two rings with 1us internal delays. The "fast" half is split over partitions 0 and 1
    // (cross links with 1us lookahead); the "slow" half lives in partition 2 alone and is only
    // reachable over 500us links. Partition 2 may therefore run ~500us windows while 0 and 1
    // run ~1us windows: with a single global Lmin all three would be forced to 1us.
    auto build = [](std::uint32_t partitions, std::uint32_t threads) {
        const std::uint32_t M = 24, H = M / 2;
        std::vector<std::uint64_t> hash(M, 0xCBF29CE484222325ull);
        std::vector<SplitMix> rng(M);
        Simulation sim({partitions, threads});
        const SimTime fast = us(1), slow = us(500);
        // per-module counters: modules of the fast half live in two partitions, so a shared
        // per-half counter would be a data race between handler threads (TSAN caught this).
        std::vector<std::uint64_t> events_of(M, 0);
        for (std::uint32_t i = 0; i < M; ++i) {
            rng[i] = SplitMix{7 + i};
            const PartitionId part = partitions == 1 ? 0 : (i < H ? i % 2 : 2);
            (void)sim.add_module(part, [&, i](Context& ctx, const Message& m) {
                hash[i] = fnv_mix(hash[i], static_cast<std::uint64_t>(ctx.now().ps()));
                hash[i] = fnv_mix(hash[i], m.a);
                ++events_of[i];
                const std::uint64_t r = rng[i].next();
                const bool left = i < H;
                ModuleId t = left ? (i + 1) % H : H + (i + 1) % H;
                SimTime d = fast + SimTime::from_ps(static_cast<std::int64_t>((r >> 3) % 7) * 100'000);
                if ((r >> 10) % 512 == 0) {  // rare hop between the halves over the slow links
                    t = left ? H : 0;
                    d = slow;
                }
                if (!ctx.send(t, d, Message{0, 0, m.a + 1, 0, nullptr})) hash[i] = fnv_mix(hash[i], 0xBAD);
            });
        }
        for (std::uint32_t i = 0; i < H; ++i) {
            REQUIRE(sim.connect(i, (i + 1) % H, fast));
            REQUIRE(sim.connect(H + i, H + (i + 1) % H, fast));
            REQUIRE(sim.connect(i, H, slow));
            REQUIRE(sim.connect(H + i, 0, slow));
        }
        for (std::uint32_t i = 0; i < M; ++i) REQUIRE(sim.post(i, us(static_cast<std::int64_t>(i)), Message{0, 0, 0, 0, nullptr}));
        REQUIRE(sim.run_until(SimTime::from_ms(4)));
        std::uint64_t h = 0xCBF29CE484222325ull;
        for (auto x : hash) h = fnv_mix(h, x);
        std::uint64_t slow_half = 0;
        for (std::uint32_t i = H; i < M; ++i) slow_half += events_of[i];
        REQUIRE(slow_half > 1000);  // the slow half really is busy (1us internal steps)
        return std::tuple{h, sim.events_executed(), sim.windows_executed()};
    };
    auto [h1, e1, w1] = build(1, 1);
    REQUIRE(e1 > 20000);
    CHECK(w1 == 1);
    auto [hs, es, ws] = build(3, 1);
    CHECK(hs == h1);
    CHECK(es == e1);
    CHECK(ws > 1000);  // the fast half still needs ~1us windows over 4ms
    // the number of windows is a deterministic function of the model, not of the thread count
    for (std::uint32_t threads : {2u, 3u, 8u}) {
        auto [h, e, w] = build(3, threads);
        CHECK(h == h1);
        CHECK(e == e1);
        CHECK(w == ws);
    }
}

TEST_CASE("a partition with no incoming cross links runs to the end in its first window") {
    Simulation sim({2, 2});
    int na = 0, nb = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message&) {
        if (++na < 1000) (void)ctx.schedule_self(us(1), Message{});
    });
    auto b = *sim.add_module(1, [&](Context& ctx, const Message&) {
        if (++nb < 2000) (void)ctx.schedule_self(us(1), Message{});
    });
    REQUIRE(sim.connect(a, b, us(5)));  // b receives from a; a receives from nobody
    REQUIRE(sim.post(a, us(0), Message{}));
    REQUIRE(sim.post(b, us(0), Message{}));
    REQUIRE(sim.run_until(SimTime::from_ms(10)));
    // a: one window (bound = end); b: bounded by a's activity + 5us until a goes idle (~1ms),
    // then one final window. Far fewer than 2000 windows of 1us each either way.
    CHECK(sim.windows_executed() < 400);
    CHECK(sim.events_executed() == 3000);
    CHECK(na == 1000);
    CHECK(nb == 2000);
}

TEST_CASE("ring workload with mixed lookaheads is thread-count independent") {
    // Same ring as the determinism tests but the chord links carry a 5x larger lookahead and
    // senders respect the per-link minimum, so the per-partition bounds differ between partitions.
    auto run = [](std::uint32_t threads) {
        const std::uint32_t M = 60, P = 6;
        Simulation sim({P, threads});
        std::vector<std::uint64_t> hash(M, 0xCBF29CE484222325ull);
        std::vector<SplitMix> rng(M);
        const SimTime l1 = us(4), l2 = us(20);
        for (std::uint32_t i = 0; i < M; ++i) {
            rng[i] = SplitMix{i * 31 + 5};
            (void)sim.add_module(i * P / M, [&, i](Context& ctx, const Message& m) {
                hash[i] = fnv_mix(hash[i], static_cast<std::uint64_t>(ctx.now().ps()));
                hash[i] = fnv_mix(hash[i], m.from);
                hash[i] = fnv_mix(hash[i], m.a);
                const std::uint64_t r = rng[i].next();
                const bool chord = (r % 3) == 0;
                const ModuleId t = chord ? (i + M / 3) % M : (i + 1) % M;
                const SimTime d = (chord ? l2 : l1) + SimTime::from_ps(static_cast<std::int64_t>((r >> 8) % 5) * 1'000'000);
                if (!ctx.send(t, d, Message{0, 0, m.a + 1, 0, nullptr}, static_cast<Priority>((r >> 16) % 3) - 1)) hash[i] = 0;
            });
        }
        for (std::uint32_t i = 0; i < M; ++i) {
            REQUIRE(sim.connect(i, (i + 1) % M, l1));
            REQUIRE(sim.connect(i, (i + M / 3) % M, l2));
        }
        for (std::uint32_t i = 0; i < M; ++i)
            for (int k = 0; k < 3; ++k) REQUIRE(sim.post(i, us(static_cast<std::int64_t>(k * 2)), Message{0, 0, i, 0, nullptr}));
        REQUIRE(sim.run_until(SimTime::from_ms(6)));
        std::uint64_t h = 0xCBF29CE484222325ull;
        for (auto x : hash) h = fnv_mix(h, x);
        return std::pair{h, sim.events_executed()};
    };
    const auto ref = run(1);
    REQUIRE(ref.second > 20000);
    for (std::uint32_t t : {2u, 3u, 6u, 8u}) CHECK(run(t) == ref);
}
