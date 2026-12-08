// Review tests: attempts to break the hardened kernel (remote cancellation after a window
// boundary, mixed per-pair lookaheads, random partition graphs vs. a sequential reference,
// tombstone bookkeeping, "never" events, rvalue arguments through MoveOnlyFunction).
#include <catch2/catch_test_macros.hpp>
#include <atomic>
#include <cstdint>
#include <memory>
#include <tuple>
#include <vector>

#include "netlab/kernel/scheduler.hpp"
#include "netlab/kernel/simulation.hpp"
#include "workload.hpp"

using namespace netlab;
using namespace netlab::kernel;
using namespace netlab::kernel::testing;

namespace {
SimTime us(std::int64_t v) { return SimTime::from_us(v); }
Message msg(std::uint32_t kind = 0, std::uint64_t a = 0) { return Message{0, kind, a, 0, nullptr}; }
}  // namespace

TEST_CASE("Scheduler tombstones: before/after insert, accounting, double tombstone") {
    Scheduler s;
    int ran = 0;
    const EventKey early{us(1), 0, 3, 0};
    const EventKey late{us(5), 0, 3, 1};
    CHECK(s.cancel_key(late));          // tombstone before the event exists
    CHECK_FALSE(s.cancel_key(late));    // second tombstone for the same key is refused
    CHECK(s.tombstones() == 1);
    REQUIRE(s.insert(early, [&] { ++ran; }));
    REQUIRE(s.insert(late, [&] { ran += 100; }));
    CHECK(s.size() == 2);  // tombstoned events count as live until they surface
    CHECK(s.cancel_key(early));
    CHECK(s.tombstones() == 2);
    CHECK_FALSE(s.next_time());  // both heads are dead: dropped, tombstones consumed
    CHECK(s.tombstones() == 0);
    CHECK(s.size() == 0);
    CHECK(s.run_until(us(10)) == 0);
    CHECK(ran == 0);
    // a tombstone for a key that never arrives stays (documented: the kernel never sends one)
    CHECK(s.cancel_key(EventKey{us(20), 0, 3, 7}));
    CHECK(s.tombstones() == 1);
}

TEST_CASE("remote cancel issued in a later window than the send still suppresses delivery") {
    // Lookahead 10us: windows are at most ~10us wide, so a cancel 25us after the send happens
    // several windows later, when the event already sits in the destination's heap. The
    // deadline (delivery 61 - 10 = 51) is still in the future at t=26.
    for (std::uint32_t threads : {1u, 2u}) {
        Simulation sim({2, threads});
        std::vector<std::uint64_t> got;
        ModuleId b = 0;
        EventHandle h;
        bool cancelled = false;
        std::uint64_t windows_at_cancel = 0;
        Simulation* sp = &sim;
        auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
            if (m.kind == 0) {
                h = *ctx.send_cancellable(b, us(60), msg(1, 42));  // delivery t=61
                (void)ctx.schedule_self(us(25), msg(2));           // t=26
            } else if (m.kind == 2) {
                windows_at_cancel = sp->windows_executed();
                cancelled = ctx.cancel(h);
            }
        });
        b = *sim.add_module(1, [&](Context& ctx, const Message& m) {
            got.push_back(m.a);
            if (m.kind == 7) (void)ctx.schedule_self(us(1), msg(7));  // keep b busy: 1us self events
        });
        REQUIRE(sim.connect(a, b, us(10)));
        REQUIRE(sim.connect(b, a, us(10)));  // a has an incoming link, so its windows are bounded too
        REQUIRE(sim.post(a, us(1), msg()));
        REQUIRE(sim.post(b, us(0), msg(7, 0)));
        REQUIRE(sim.run_until(us(100)));
        CHECK(cancelled);
        CHECK(windows_at_cancel >= 2);  // the cancel really happened after window boundaries
        for (auto v : got) CHECK(v != 42);
        CHECK(sim.pending_events() == 1);  // b's next 1us self event at t=101
    }
}

TEST_CASE("remote cancel with two links of different lookahead between the same partitions") {
    // a->b over 10us, c->b over 50us (same partition pair). The partition-level lookahead is
    // 10us, but c's cancel deadline must use its own link: delivery at 100 -> deadline 50.
    for (std::uint32_t threads : {1u, 2u}) {
        Simulation sim({2, threads});
        std::vector<std::uint64_t> got;
        ModuleId b = 0;
        EventHandle hc;
        bool at_deadline = false, after_deadline = true;
        auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
            if (m.kind == 0) {
                for (int k = 0; k < 20; ++k) (void)ctx.send(b, us(10), msg(1, 1));  // traffic over the fast link
                (void)ctx.schedule_self(us(10), msg(0));
            }
        });
        auto c = *sim.add_module(0, [&](Context& ctx, const Message& m) {
            if (m.kind == 0) {
                hc = *ctx.send_cancellable(b, us(99), msg(1, 99));  // delivery 100, deadline 50
                (void)ctx.schedule_self(us(49), msg(2));            // t=50: exactly the deadline
            } else if (m.kind == 2) {
                at_deadline = ctx.pending(hc);
                (void)ctx.schedule_self(SimTime::from_ps(1), msg(3));  // t=50+1ps: too late
            } else if (m.kind == 3) {
                after_deadline = ctx.pending(hc) || ctx.cancel(hc);
            }
        });
        b = *sim.add_module(1, [&](Context&, const Message& m) { got.push_back(m.a); });
        REQUIRE(sim.connect(a, b, us(10)));
        REQUIRE(sim.connect(c, b, us(50)));
        REQUIRE(sim.post(a, us(1), msg()));
        REQUIRE(sim.post(c, us(1), msg()));
        REQUIRE(sim.run_until(us(200)));
        CHECK(at_deadline);
        CHECK(!after_deadline);
        std::size_t n99 = 0;
        for (auto v : got) n99 += (v == 99);
        CHECK(n99 == 1);  // not cancelled: delivered exactly once
    }
}

TEST_CASE("send_cancellable to a module of the same partition is an ordinary local handle") {
    Simulation sim({2, 1});
    int got = 0;
    ModuleId b = 0;
    bool local = false, cancelled = false;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) {
            auto h = *ctx.send_cancellable(b, us(5), msg(1));
            local = !h.remote() && h.valid();
            cancelled = ctx.cancel(h);
        }
    });
    b = *sim.add_module(0, [&](Context&, const Message&) { ++got; });
    REQUIRE(sim.post(a, us(1), msg()));
    REQUIRE(sim.run_until(us(20)));
    CHECK(local);
    CHECK(cancelled);
    CHECK(got == 0);
}

TEST_CASE("a remote event parked at 'never' can be cancelled at any time") {
    Simulation sim({2, 2});
    ModuleId b = 0;
    EventHandle h;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) h = *ctx.send_cancellable(b, SimTime::max(), msg(1));  // saturates to max
    });
    b = *sim.add_module(1, [](Context&, const Message&) {});
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.post(a, us(1), msg()));
    REQUIRE(sim.run_until(SimTime::from_seconds(1000)));
    CHECK(h.remote());
    CHECK(sim.pending(h));
    CHECK(sim.pending_events() == 1);
    CHECK(sim.cancel(h));
    CHECK(sim.pending_events() == 0);
    REQUIRE(sim.run_until(SimTime::max()));
    CHECK(sim.events_executed() == 1);
}

TEST_CASE("remote cancel between runs when the tombstone and event land in different buffers") {
    // Event sent in one run, cancelled between runs, delivered (not) in the next run; the
    // pending count must be right at every step whatever outbox buffer parity is current.
    for (int warm : {0, 1, 2, 3}) {
        Simulation sim({2, 1});
        ModuleId b = 0;
        EventHandle h;
        int got = 0;
        auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
            if (m.kind == 0) h = *ctx.send_cancellable(b, us(500), msg(1));  // delivery 501
        });
        b = *sim.add_module(1, [&](Context& ctx, const Message& m) {
            if (m.kind == 7) {  // finite 1us chain of length m.a: forces a varying number of windows
                if (m.a > 0) (void)ctx.schedule_self(us(1), msg(7, m.a - 1));
                return;
            }
            ++got;
        });
        REQUIRE(sim.connect(a, b, us(10)));
        REQUIRE(sim.connect(b, a, us(10)));
        REQUIRE(sim.post(b, us(0), msg(7, static_cast<std::uint64_t>(12 * warm))));  // ends by t=36
        REQUIRE(sim.post(a, us(1), msg()));
        REQUIRE(sim.run_until(us(20)));
        REQUIRE(sim.run_until(us(40)));  // event merged, buffers possibly flipped
        CHECK(sim.pending_events() == 1);
        CHECK(sim.cancel(h));
        CHECK(sim.pending_events() == 0);
        REQUIRE(sim.run_until(us(1000)));
        CHECK(got == 0);
        CHECK(sim.pending_events() == 0);
    }
}

TEST_CASE("same-time cross-partition and local events are ordered by the full key") {
    // At t=20 the destination gets: a local self event with priority -1 scheduled late, a remote
    // event with priority 0 from source 0, a remote event with priority 0 from source 2 and a
    // local event with priority +1. Expected order: prio -1, src 0, src 2, prio +1 - and the
    // same with one partition.
    auto run = [](std::uint32_t partitions, std::uint32_t threads) {
        Simulation sim({partitions, threads});
        std::vector<std::uint64_t> order;
        ModuleId d = 0;
        auto s0 = *sim.add_module(0, [&](Context& ctx, const Message&) { (void)ctx.send(d, us(10), msg(1, 100), 0); });
        d = *sim.add_module(partitions > 1 ? 1 : 0, [&](Context& ctx, const Message& m) {
            if (m.kind == 9) {
                (void)ctx.schedule_self(us(10), msg(1, 300), 1);
                (void)ctx.schedule_self(us(10), msg(1, 1), -1);
                return;
            }
            order.push_back(m.a);
        });
        auto s2 = *sim.add_module(partitions > 2 ? 2 : 0, [&](Context& ctx, const Message&) { (void)ctx.send(d, us(10), msg(1, 200), 0); });
        REQUIRE(sim.connect(s0, d, us(10)));
        REQUIRE(sim.connect(s2, d, us(10)));
        REQUIRE(sim.post(s2, us(10), msg()));
        REQUIRE(sim.post(s0, us(10), msg()));
        REQUIRE(sim.post(d, us(10), msg(9)));
        REQUIRE(sim.run_until(us(30)));
        return order;
    };
    const std::vector<std::uint64_t> expect{1, 100, 200, 300};
    CHECK(run(1, 1) == expect);
    CHECK(run(2, 2) == expect);
    CHECK(run(3, 3) == expect);
}

namespace {
// Random partition graph with asymmetric lookaheads and sends that respect the per-link
// lookahead; compared against the one-partition run via the kernel's own trace.
// `late_cancels`: the cancel timer may fire after the lookahead deadline. The *outcome* of such
// a cancel is partition-dependent by design (a remote cancel is only accepted within the
// lookahead, a local one until the event runs), so with late cancels only thread-count
// independence is claimed; without them the result must also match the one-partition run.
struct GraphResult {
    std::uint64_t hash, events, windows;
    std::uint32_t errors;
};
GraphResult random_graph(std::uint32_t partitions, std::uint32_t threads, std::uint64_t seed, bool late_cancels) {
    const std::uint32_t M = 30;
    Simulation sim({partitions, threads});
    TraceOptions to;
    to.schedules = true;
    to.cancels = true;
    REQUIRE(sim.enable_trace(to));
    SplitMix g{seed};
    std::vector<SplitMix> rng(M);
    std::atomic<std::uint32_t> errors{0};  // no Catch2 assertions inside handlers (worker threads)
    // directed links i->j for a fixed random subset, lookahead in {3,7,11,25} us
    std::vector<std::vector<std::pair<ModuleId, SimTime>>> links(M);
    for (std::uint32_t i = 0; i < M; ++i) {
        rng[i] = SplitMix{seed * 7919 + i};
        for (std::uint32_t j = 0; j < M; ++j) {
            if (i == j) continue;
            const std::uint64_t r = g.next();
            if (r % 5 != 0) continue;
            const std::int64_t la[] = {3, 7, 11, 25};
            links[i].emplace_back(j, us(la[(r >> 8) % 4]));
        }
        if (links[i].empty()) links[i].emplace_back((i + 1) % M, us(3));
    }
    std::vector<EventHandle> last(M);
    for (std::uint32_t i = 0; i < M; ++i) {
        (void)sim.add_module(static_cast<PartitionId>((i * 2654435761u) % partitions), [&, i](Context& ctx, const Message& m) {
            if (m.kind == 1) {  // cancel the last cancellable send if still possible
                if (ctx.cancel(last[i])) {
                    // token killed: re-inject one over the first link so the population stays constant
                    if (!ctx.send(links[i][0].first, links[i][0].second, msg(0, m.a + 1))) errors++;
                }
                return;
            }
            const std::uint64_t r = rng[i].next();
            const auto& l = links[i][(r >> 3) % links[i].size()];
            const SimTime extra = SimTime::from_ps(static_cast<std::int64_t>((r >> 12) % 5) * 500'000);
            const SimTime d = l.second + extra;
            const Priority p = static_cast<Priority>((r >> 20) % 3) - 1;
            if ((r >> 24) % 4 == 0) {
                auto h = ctx.send_cancellable(l.first, d, msg(0, m.a + 1), p);
                if (!h) {
                    errors++;
                    return;
                }
                last[i] = *h;
                // deadline for the remote cancel is now + extra; late_cancels may exceed it
                const SimTime when = late_cancels ? SimTime::from_us(static_cast<std::int64_t>((r >> 28) % 30))
                                                  : ((r >> 28) & 1 ? extra : SimTime{});
                (void)ctx.schedule_self(when, msg(1, m.a));
            } else if (!ctx.send(l.first, d, msg(0, m.a + 1), p)) {
                errors++;
            }
        });
    }
    for (std::uint32_t i = 0; i < M; ++i)
        for (const auto& [j, L] : links[i]) REQUIRE(sim.connect(i, j, L));
    for (std::uint32_t i = 0; i < M; ++i) REQUIRE(sim.post(i, us(static_cast<std::int64_t>(i % 4)), msg(0, i * 100)));
    REQUIRE(sim.run_until(SimTime::from_ms(2)));
    return {sim.trace()->hash(), sim.events_executed(), sim.windows_executed(), errors.load()};
}
}  // namespace

TEST_CASE("random partition graphs with mixed lookaheads and in-deadline remote cancels match the sequential run") {
    for (std::uint64_t seed : {11ull, 13ull}) {
        const GraphResult ref = random_graph(1, 1, seed, false);
        REQUIRE(ref.errors == 0);
        REQUIRE(ref.events > 1500);
        for (std::uint32_t P : {2u, 3u, 5u, 7u}) {
            const GraphResult r1 = random_graph(P, 1, seed, false);
            CHECK(r1.errors == 0);
            CHECK(r1.hash == ref.hash);
            CHECK(r1.events == ref.events);
            const GraphResult rN = random_graph(P, 8, seed, false);
            CHECK(rN.hash == ref.hash);
            CHECK(rN.windows == r1.windows);  // window count is a function of the model only
        }
    }
}

TEST_CASE("late remote cancels: thread-count independent, but (by design) not partition independent") {
    const std::uint64_t seed = 21;
    const GraphResult ref1 = random_graph(1, 1, seed, true);
    REQUIRE(ref1.errors == 0);
    for (std::uint32_t P : {3u, 5u}) {
        const GraphResult r1 = random_graph(P, 1, seed, true);
        CHECK(r1.errors == 0);
        for (std::uint32_t threads : {2u, 4u, 8u}) {
            const GraphResult rN = random_graph(P, threads, seed, true);
            CHECK(rN.hash == r1.hash);
            CHECK(rN.events == r1.events);
            CHECK(rN.windows == r1.windows);
        }
        // documents the semantic difference: a late cancel succeeds locally, fails remotely
        CHECK(r1.hash != ref1.hash);
    }
}

TEST_CASE("run_until(now) and repeated run_until are no-ops that keep pending events") {
    Simulation sim({2, 2});
    int got = 0;
    auto m = *sim.add_module(1, [&](Context&, const Message&) { ++got; });
    REQUIRE(sim.post(m, us(5), msg()));
    REQUIRE(sim.run_until(SimTime{}));
    REQUIRE(sim.run_until(SimTime{}));
    CHECK(got == 0);
    CHECK(sim.pending_events() == 1);
    REQUIRE(sim.run_until(us(5)));
    REQUIRE(sim.run_until(us(5)));
    CHECK(got == 1);
    CHECK(sim.windows_executed() == 1);
}

TEST_CASE("MoveOnlyFunction forwards rvalue and by-value arguments") {
    MoveOnlyFunction<int(std::unique_ptr<int>, int)> f = [](std::unique_ptr<int> p, int k) { return *p + k; };
    CHECK(f(std::make_unique<int>(40), 2) == 42);
    MoveOnlyFunction<void(std::unique_ptr<int>&&)> g = [](std::unique_ptr<int>&& p) { p.reset(); };
    auto q = std::make_unique<int>(1);
    g(std::move(q));
    CHECK(q == nullptr);
    // self-move-assign and swap do not crash
    MoveOnlyFunction<int()> a = [] { return 1; }, b = [] { return 2; };
    a.swap(b);
    CHECK(a() == 2);
    CHECK(b() == 1);
}

TEST_CASE("handler state captured by unique_ptr is destroyed with the Simulation, not before") {
    struct Probe {
        int* flag;
        ~Probe() { ++*flag; }
    };
    int destroyed = 0;
    {
        Simulation sim({1, 1});
        auto m = *sim.add_module(0, [p = std::unique_ptr<Probe>(new Probe{&destroyed})](Context&, const Message&) { (void)p; });
        REQUIRE(sim.post(m, us(1), msg()));
        REQUIRE(sim.run_until(us(2)));
        CHECK(destroyed == 0);
    }
    CHECK(destroyed == 1);
}
