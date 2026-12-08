// (a) cancellable cross-partition events: tombstones with the same key, lookahead rule, determinism.
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <vector>

#include "netlab/kernel/simulation.hpp"
#include "workload.hpp"

using namespace netlab;
using namespace netlab::kernel;

namespace {
SimTime us(std::int64_t v) { return SimTime::from_us(v); }
Message msg(std::uint32_t kind = 0, std::uint64_t a = 0) { return Message{0, kind, a, 0, nullptr}; }
}  // namespace

TEST_CASE("remote event cancelled within the lookahead is never delivered") {
    for (std::uint32_t threads : {1u, 2u}) {
        Simulation sim({2, threads});
        std::vector<std::uint64_t> got;
        ModuleId b = 0;
        EventHandle h;
        bool plain_invalid = false, remote_flag = false, was_pending = false, cancelled = false, pending_after = true, second = true;
        auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
            if (m.kind == 0) {
                auto plain = *ctx.send(b, us(10), msg(1, 1));
                plain_invalid = !plain.valid();
                h = *ctx.send_cancellable(b, us(50), msg(1, 2));  // delivered at t=51us
                remote_flag = h.remote() && h.owner_partition() == 0;
                was_pending = ctx.pending(h);
                (void)ctx.schedule_self(us(20), msg(2));  // t=21: still 30us before delivery, lookahead 10
            } else if (m.kind == 2) {
                cancelled = ctx.cancel(h);
                pending_after = ctx.pending(h);
                second = ctx.cancel(h);  // double cancel
            }
        });
        b = *sim.add_module(1, [&](Context&, const Message& m) { got.push_back(m.a); });
        REQUIRE(sim.connect(a, b, us(10)));
        REQUIRE(sim.post(a, us(1), msg()));
        REQUIRE(sim.run_until(us(200)));
        CHECK(plain_invalid);
        CHECK(remote_flag);
        CHECK(was_pending);
        CHECK(cancelled);
        CHECK(!pending_after);
        CHECK(!second);
        CHECK(got == std::vector<std::uint64_t>{1});  // only the plain send arrived
        CHECK(sim.pending_events() == 0);
    }
}

TEST_CASE("remote cancel attempted later than lookahead before delivery fails deterministically") {
    Simulation sim({2, 2});
    std::vector<std::uint64_t> got;
    ModuleId b = 0;
    EventHandle h;
    bool late_cancel = true, late_pending = true, boundary_cancel = false;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) {
            h = *ctx.send_cancellable(b, us(30), msg(1, 7));  // delivery t=31, lookahead 10 -> deadline t=21
            (void)ctx.schedule_self(us(25), msg(2));          // t=26 > 21: too late
            auto h2 = *ctx.send_cancellable(b, us(40), msg(1, 8));  // delivery 41, deadline 31
            (void)ctx.schedule_self(us(30), Message{0, 3, h2.slot, h2.gen, nullptr});  // t=31 == deadline: allowed
        } else if (m.kind == 2) {
            late_cancel = ctx.cancel(h);
            late_pending = ctx.pending(h);
        } else if (m.kind == 3) {
            EventHandle h2{static_cast<std::uint32_t>(m.a), static_cast<std::uint32_t>(m.b), 0 | kRemoteHandleFlag};
            boundary_cancel = ctx.cancel(h2);
        }
    });
    b = *sim.add_module(1, [&](Context&, const Message& m) { got.push_back(m.a); });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.post(a, us(1), msg()));
    REQUIRE(sim.run_until(us(100)));
    CHECK(!late_cancel);
    CHECK(!late_pending);
    CHECK(boundary_cancel);
    CHECK(got == std::vector<std::uint64_t>{7});
}

TEST_CASE("a remote handle is only meaningful to the sending partition") {
    Simulation sim({3, 3});
    std::vector<std::uint64_t> got;
    ModuleId b = 0, c = 0;
    bool foreign_cancel = true, foreign_pending = true;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind != 0) return;
        auto h = *ctx.send_cancellable(b, us(100), msg(1, 1));
        (void)ctx.send(c, us(10), Message{0, 5, h.slot, h.gen, nullptr});  // hand the handle to c
    });
    b = *sim.add_module(1, [&](Context&, const Message& m) { got.push_back(m.a); });
    c = *sim.add_module(2, [&](Context& ctx, const Message& m) {
        EventHandle h{static_cast<std::uint32_t>(m.a), static_cast<std::uint32_t>(m.b), 0 | kRemoteHandleFlag};
        foreign_pending = ctx.pending(h);
        foreign_cancel = ctx.cancel(h);
    });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.connect(a, c, us(10)));
    REQUIRE(sim.post(a, us(1), msg()));
    REQUIRE(sim.run_until(us(200)));
    CHECK(!foreign_cancel);
    CHECK(!foreign_pending);
    CHECK(got == std::vector<std::uint64_t>{1});
}

TEST_CASE("remote handles can be cancelled between runs through Simulation::cancel") {
    Simulation sim({2, 2});
    std::vector<std::uint64_t> got;
    ModuleId b = 0;
    EventHandle h;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) h = *ctx.send_cancellable(b, us(100), msg(1, 9));  // delivery t=101
    });
    b = *sim.add_module(1, [&](Context&, const Message& m) { got.push_back(m.a); });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.post(a, us(1), msg()));
    REQUIRE(sim.run_until(us(50)));
    CHECK(sim.pending(h));
    CHECK(sim.pending_events() == 1);
    CHECK(sim.cancel(h));
    CHECK(!sim.pending(h));
    CHECK(sim.pending_events() == 0);
    REQUIRE(sim.run_until(us(200)));
    CHECK(got.empty());
    // stale after the deadline passed
    Simulation sim2({2, 1});
    EventHandle h2;
    ModuleId b2 = 0;
    auto a2 = *sim2.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) h2 = *ctx.send_cancellable(b2, us(20), msg(1));
    });
    b2 = *sim2.add_module(1, [](Context&, const Message&) {});
    REQUIRE(sim2.connect(a2, b2, us(10)));
    REQUIRE(sim2.post(a2, us(1), msg()));
    REQUIRE(sim2.run_until(us(15)));  // deadline is t=11 (21-10): already passed
    CHECK(!sim2.pending(h2));
    CHECK(!sim2.cancel(h2));
    REQUIRE(sim2.run_until(us(30)));
    CHECK(sim2.events_executed() == 2);
}

TEST_CASE("remote records are recycled and stale handles never cancel a reused record") {
    Simulation sim({2, 1});
    ModuleId b = 0;
    std::vector<EventHandle> handles;
    int delivered = 0;
    bool stale_cancel = false;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) {
            for (int i = 0; i < 100; ++i) handles.push_back(*ctx.send_cancellable(b, us(10), msg(1)));
            (void)ctx.schedule_self(us(50), msg(2));
        } else if (m.kind == 2) {
            // all 100 records expired (deadline t=1); new sends reuse their slots with new generations
            auto fresh = *ctx.send_cancellable(b, us(10), msg(1));
            CHECK(fresh.slot < 100);
            CHECK(fresh.gen != handles[fresh.slot].gen);
            for (auto& h : handles) stale_cancel = stale_cancel || ctx.cancel(h);
            CHECK(ctx.pending(fresh));
        }
    });
    b = *sim.add_module(1, [&](Context&, const Message&) { ++delivered; });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.post(a, us(1), msg()));
    REQUIRE(sim.run_until(us(100)));
    CHECK(!stale_cancel);
    CHECK(delivered == 101);
}

namespace {
// Ring workload variant: tokens are sent with send_cancellable and a share of them is cancelled
// by a later self-timer (always inside the lookahead); trace hash must not depend on threads.
std::uint64_t cancel_ring(std::uint32_t threads, std::uint32_t partitions, std::uint64_t* events) {
    const std::uint32_t M = 48;
    Simulation sim({partitions, threads});
    std::vector<testing::SplitMix> rng(M);
    std::vector<std::uint64_t> hash(M, 0xCBF29CE484222325ull);
    std::vector<EventHandle> last(M);
    const SimTime L = us(10);
    for (std::uint32_t i = 0; i < M; ++i) {
        rng[i] = testing::SplitMix{i + 99};
        (void)sim.add_module(i * partitions / M, [&, i](Context& ctx, const Message& m) {
            hash[i] = testing::fnv_mix(hash[i], static_cast<std::uint64_t>(ctx.now().ps()));
            hash[i] = testing::fnv_mix(hash[i], m.kind);
            hash[i] = testing::fnv_mix(hash[i], m.a);
            if (m.kind == 1) {  // cancel timer: cancel the last token if still allowed
                const bool ok = ctx.cancel(last[i]);
                hash[i] = testing::fnv_mix(hash[i], ok ? 1 : 0);
                if (!ok) return;
                // the token is gone: re-inject one so that the ring stays alive
                (void)ctx.send((i + 1) % M, L, Message{0, 0, m.a + 1, 0, nullptr});
                return;
            }
            const std::uint64_t r = rng[i].next();
            const ModuleId target = (r & 1) ? (i + 1) % M : (i + M - 1) % M;
            const SimTime delay = L + SimTime::from_us(static_cast<std::int64_t>(20 + (r >> 4) % 4));
            auto h = ctx.send_cancellable(target, delay, Message{0, 0, m.a, 0, nullptr});
            if (!h) return;
            last[i] = *h;
            // cancel 1/3 of the tokens, at a time that is both inside and (for the self timer) after now
            if ((r >> 8) % 3 == 0) (void)ctx.schedule_self(SimTime::from_us(static_cast<std::int64_t>((r >> 12) % 20)), Message{0, 1, m.a, 0, nullptr});
        });
    }
    for (std::uint32_t i = 0; i < M; ++i) {
        REQUIRE(sim.connect(i, (i + 1) % M, L));
        REQUIRE(sim.connect(i, (i + M - 1) % M, L));
    }
    for (std::uint32_t i = 0; i < M; ++i) REQUIRE(sim.post(i, us(static_cast<std::int64_t>(1 + i % 5)), Message{0, 0, i, 0, nullptr}));
    REQUIRE(sim.run_until(SimTime::from_ms(20)));
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (std::uint32_t i = 0; i < M; ++i) h = testing::fnv_mix(h, hash[i]);
    *events = sim.events_executed();
    return h;
}
}  // namespace

TEST_CASE("cross-partition cancellation is deterministic across threads and partitionings") {
    std::uint64_t ev_ref = 0, ev = 0;
    const std::uint64_t ref = cancel_ring(1, 1, &ev_ref);
    REQUIRE(ev_ref > 1000);
    for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
        CHECK(cancel_ring(threads, 6, &ev) == ref);
        CHECK(ev == ev_ref);
    }
    CHECK(cancel_ring(3, 3, &ev) == ref);
    CHECK(cancel_ring(8, 12, &ev) == ref);
}
