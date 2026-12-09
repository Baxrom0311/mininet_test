// Cross-partition cancellation: a remote handle can be cancelled from the sending partition while
// now + L <= event time (the cancellation is itself bound by the link lookahead), in the same
// window (outbox entry killed) or a later one (anti-message), from a handler or between runs.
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
Message msg(std::uint32_t kind = 0, std::uint64_t a = 0) { return Message{0, kind, a, 0, nullptr}; }

// A: at t=1us sends a token to B (other partition, L=10us) with `delay`; a self-timer at
// `cancel_at` cancels it. Returns (cancel result, pending before, pending after, B received).
struct Outcome {
    bool cancelled = false, pending_before = false, pending_after = false, received = false;
    bool handle_remote = false;
    std::uint64_t windows = 0;
};
Outcome scenario(SimTime delay, SimTime cancel_at, std::uint32_t threads, bool b_busy) {
    Simulation sim({2, threads});
    Outcome o;
    ModuleId b = 0;
    EventHandle h;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) {
            h = *ctx.send(b, delay, msg(1));
            o.handle_remote = h.remote();
            (void)ctx.schedule_self(cancel_at - ctx.now(), msg(2));
        } else if (m.kind == 2) {
            o.pending_before = ctx.pending(h);
            o.cancelled = ctx.cancel(h);
            o.pending_after = ctx.pending(h);
        }
    });
    b = *sim.add_module(1, [&](Context& ctx, const Message& m) {
        if (m.kind == 1) o.received = true;
        if (m.kind == 3 && ctx.now() < us(400)) {
            (void)ctx.schedule_self(us(1), msg(3));
            (void)ctx.send(a, us(10), msg(4));  // A ignores it; it only bounds A's windows to ~10us
        }
    });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.connect(b, a, us(10)));
    REQUIRE(sim.post(a, us(1), msg()));
    if (b_busy) REQUIRE(sim.post(b, us(0), msg(3)));
    REQUIRE(sim.run_until(us(500)));
    REQUIRE(sim.remote_cancel_failures() == 0);
    o.windows = sim.windows_executed();
    return o;
}
}  // namespace

TEST_CASE("remote cancel in the same window kills the outbox entry") {
    for (std::uint32_t t : {1u, 2u}) {
        Outcome o = scenario(us(100), us(1), t, false);  // cancel at the same instant it was sent
        CHECK(o.handle_remote);
        CHECK(o.pending_before);
        CHECK(o.cancelled);
        CHECK_FALSE(o.pending_after);
        CHECK_FALSE(o.received);
    }
}

TEST_CASE("remote cancel from a later window travels as an anti-message") {
    for (std::uint32_t t : {1u, 2u}) {
        Outcome o = scenario(us(100), us(50), t, true);  // B is busy, so several windows pass first
        CHECK(o.windows > 5);
        CHECK(o.pending_before);
        CHECK(o.cancelled);
        CHECK_FALSE(o.received);
    }
}

TEST_CASE("remote cancel obeys the lookahead: exactly L ahead ok, less than L too late") {
    Outcome ok = scenario(us(100), us(91), 2, true);  // event at 101us, cancel at 91 = 101 - L
    CHECK(ok.pending_before);
    CHECK(ok.cancelled);
    CHECK_FALSE(ok.received);
    Outcome late = scenario(us(100), us(92), 2, true);  // 92 + 10 > 101: cannot overtake the event
    CHECK_FALSE(late.pending_before);
    CHECK_FALSE(late.cancelled);
    CHECK(late.received);
    // ... and the same answers with one thread (the rule is a function of times only)
    Outcome late1 = scenario(us(100), us(92), 1, true);
    CHECK_FALSE(late1.cancelled);
    CHECK(late1.received);
}

TEST_CASE("remote handles can be cancelled between runs via Simulation::cancel") {
    Simulation sim({2, 2});
    int got = 0;
    EventHandle h;
    ModuleId b = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message&) { h = *ctx.send(b, us(100), msg(1)); });
    b = *sim.add_module(1, [&](Context&, const Message&) { ++got; });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.post(a, us(0), msg()));
    REQUIRE(sim.run_until(us(10)));
    REQUIRE(h.remote());
    CHECK(sim.cancel(h));  // now=10, L=10, event at 100
    CHECK_FALSE(sim.cancel(h));
    REQUIRE(sim.run_until(us(200)));
    CHECK(got == 0);
    CHECK(sim.remote_cancels() == 1);

    // too late between runs
    REQUIRE(sim.post(a, us(200), msg()));  // event at 300
    REQUIRE(sim.run_until(us(295)));
    CHECK_FALSE(sim.cancel(h));
    REQUIRE(sim.run_until(us(400)));
    CHECK(got == 1);
}

TEST_CASE("a remote handle is only honoured by its owning partition; stale handles stay dead") {
    Simulation sim({3, 1});
    EventHandle h;
    bool foreign_cancel = true, stale_cancel = true;
    int got = 0;
    ModuleId b = 0, c = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) h = *ctx.send(b, us(100), msg(1));
    });
    b = *sim.add_module(1, [&](Context&, const Message&) { ++got; });
    c = *sim.add_module(2, [&](Context& ctx, const Message&) {
        foreign_cancel = ctx.cancel(h);  // not c's handle
        stale_cancel = ctx.cancel(EventHandle{h.slot, h.gen + 1, h.owner});
    });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.post(a, us(0), msg()));
    REQUIRE(sim.post(c, us(5), msg()));
    REQUIRE(sim.run_until(us(200)));
    CHECK_FALSE(foreign_cancel);
    CHECK_FALSE(stale_cancel);
    CHECK(got == 1);
    // after the run the record has expired (now > deadline) -> not pending, not cancellable
    CHECK_FALSE(sim.cancel(h));
}

TEST_CASE("many uncancelled remote events: records expire, handles go stale, nothing leaks") {
    Simulation sim({2, 2});
    std::vector<EventHandle> handles;
    ModuleId b = 0;
    int got = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (ctx.now() < us(2000)) {
            handles.push_back(*ctx.send(b, us(20), msg(1, m.a)));
            (void)ctx.schedule_self(us(1), msg(0, m.a + 1));
        }
    });
    b = *sim.add_module(1, [&](Context&, const Message&) { ++got; });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.post(a, us(0), msg()));
    // sampled in slices: neither table may grow with the length of the run, only with the events
    // in flight (20us of sends at one per us, plus whatever the current window holds)
    for (int slice = 1; slice <= 20; ++slice) {
        REQUIRE(sim.run_until(us(100 * slice)));
        CHECK(sim.remote_records_live() <= 64);
        CHECK(sim.remote_batches_live() <= 64);
    }
    REQUIRE(sim.run_until(us(3000)));
    CHECK(got == 2000);
    CHECK(handles.size() == 2000);
    CHECK(sim.remote_records_live() == 0);  // every record expired, nothing retained
    CHECK(sim.remote_batches_live() <= 1);  // the last merged batch is released at the next merge
    CHECK(sim.max_outbox_events() <= 128);  // one slice of sends (100us at one per us)
    for (const auto& h : handles) CHECK_FALSE(sim.cancel(h));
    CHECK(sim.remote_cancels() == 0);
    CHECK(sim.remote_cancel_failures() == 0);
}

TEST_CASE("ring workload with cancellations: identical for 1/2/4/8 threads and any partitioning") {
    RingConfig cfg;
    cfg.modules = 60;
    cfg.partitions = 6;
    cfg.tokens_per_module = 3;
    cfg.end = SimTime::from_ms(3);
    cfg.cancel_tokens = true;
    cfg.threads = 1;
    const RingResult ref = run_ring(cfg);
    REQUIRE(ref.errors == 0);
    REQUIRE(ref.cancels > 100);
    REQUIRE(ref.remote_cancels > 50);  // some of them crossed partitions
    REQUIRE(ref.cancel_failures == 0);
    for (std::uint32_t t : {2u, 4u, 8u}) {
        cfg.threads = t;
        const RingResult r = run_ring(cfg);
        CHECK(r.errors == 0);
        CHECK(r.hash == ref.hash);
        CHECK(r.events == ref.events);
        CHECK(r.cancels == ref.cancels);
        CHECK(r.cancel_failures == 0);
    }
    // The cancellation rule depends on times only, so the partitioning does not change the trace.
    for (std::uint32_t p : {1u, 2u, 3u, 5u, 12u}) {
        cfg.partitions = p;
        cfg.threads = p;
        const RingResult r = run_ring(cfg);
        CHECK(r.hash == ref.hash);
        CHECK(r.events == ref.events);
        CHECK(r.cancels == ref.cancels);
        CHECK(r.cancel_failures == 0);
    }
}

TEST_CASE("the cancellation rule is evaluated at cancel time, not frozen at send time") {
    // connect() may raise a link's lookahead between runs. The window bound then uses the new,
    // larger distance, so a deadline frozen at send time would let cancel() report success for an
    // event the destination has already been allowed to execute (remote_cancel_failures() > 0).
    for (std::uint32_t threads : {1u, 2u}) {
        Simulation sim({2, threads});
        int got = 0;
        EventHandle h;
        ModuleId b = 0;
        auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
            if (m.kind == 0) h = *ctx.send(b, us(100), msg(1));
        });
        b = *sim.add_module(1, [&](Context&, const Message&) { ++got; });
        REQUIRE(sim.connect(a, b, us(10)));
        REQUIRE(sim.post(a, us(0), msg()));
        REQUIRE(sim.run_until(us(20)));  // event at 100us, sent with L = 10us
        REQUIRE(h.remote());
        CHECK(sim.partition_distance(0, 1) == us(10));
        REQUIRE(sim.connect(a, b, us(500)));  // same link, much larger lookahead
        CHECK(sim.partition_distance(0, 1) == us(500));
        CHECK_FALSE(sim.pending(h));  // 20us + 500us > 100us: a cancellation cannot overtake it
        CHECK_FALSE(sim.cancel(h));
        REQUIRE(sim.run_until(us(200)));
        CHECK(got == 1);
        CHECK(sim.remote_cancel_failures() == 0);
    }
}

TEST_CASE("a cancel from a handler also uses the current distance, not the one at send time") {
    Simulation sim({2, 2});
    int got = 0;
    bool cancelled = true, pending = true;
    EventHandle h;
    ModuleId b = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) {
            h = *ctx.send(b, us(100), msg(1));
        } else if (m.kind == 2) {
            pending = ctx.pending(h);
            cancelled = ctx.cancel(h);
        }
    });
    b = *sim.add_module(1, [&](Context&, const Message&) { ++got; });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.post(a, us(0), msg()));
    REQUIRE(sim.run_until(us(20)));
    REQUIRE(sim.connect(a, b, us(500)));
    REQUIRE(sim.post(a, us(50), msg(2)));  // tries to cancel the event at 100us
    REQUIRE(sim.run_until(us(200)));
    CHECK_FALSE(pending);
    CHECK_FALSE(cancelled);
    CHECK(got == 1);
    CHECK(sim.remote_cancel_failures() == 0);
}

TEST_CASE("a shorter chain of links makes a remote event cancellable later than its own link allows") {
    // a -> b is a 100us link, but a -> c -> b exists with 1us + 1us, so the destination's window
    // bound is T(a) + 2us, not T(a) + 100us: the exact rule is the partition distance.
    Simulation sim({3, 3});
    int got = 0;
    EventHandle h;
    ModuleId b = 0, c = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) h = *ctx.send(b, us(100), msg(1));
    });
    b = *sim.add_module(1, [&](Context&, const Message&) { ++got; });
    c = *sim.add_module(2, [&](Context&, const Message&) {});
    REQUIRE(sim.connect(a, b, us(100)));
    REQUIRE(sim.connect(a, c, us(1)));
    REQUIRE(sim.connect(c, b, us(1)));
    REQUIRE(sim.post(a, us(0), msg()));
    REQUIRE(sim.run_until(us(50)));
    CHECK(sim.partition_distance(0, 1) == us(2));
    CHECK(sim.pending(h));  // 50 + 2 <= 100, although 50 + 100 > 100
    CHECK(sim.cancel(h));
    REQUIRE(sim.run_until(us(200)));
    CHECK(got == 0);
    CHECK(sim.remote_cancel_failures() == 0);
}

TEST_CASE("a far-future remote event does not pin the destination's batch table") {
    // The destination keeps, per sender, the queue handles of every batch of remote events it
    // merged, so an anti-message can find its event. Those batches must be released as soon as
    // all their events have run - independently of each other. One "never" event (the documented
    // SimTime::max() idiom) or a long remote timer must not keep every later batch alive.
    for (bool with_never : {false, true}) {
        Simulation sim({2, 2});
        ModuleId b = 0;
        int got = 0;
        auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
            if (m.kind == 0) {  // one remote event per window, for 2000 windows
                (void)ctx.send(b, us(20), msg(1));
                if (ctx.now() < us(20000)) (void)ctx.schedule_self(us(10), msg(0));
            }
        });
        b = *sim.add_module(1, [&](Context&, const Message&) { ++got; });
        REQUIRE(sim.connect(a, b, us(10)));
        REQUIRE(sim.connect(b, a, us(10)));  // back link, so the sender is paced
        if (with_never) {  // a "never" event in the first batch: it can never be released
            auto far = *sim.add_module(0, [&](Context& ctx, const Message&) { (void)ctx.send(b, SimTime::max(), msg(1)); });
            REQUIRE(sim.connect(far, b, us(10)));
            REQUIRE(sim.post(far, SimTime{}, msg()));
        }
        REQUIRE(sim.post(a, SimTime{}, msg()));
        REQUIRE(sim.run_until(us(21000)));
        CHECK(got == 2001);  // the never-event is unreachable by any run
        CHECK(sim.windows_executed() > 1000);
        // at most the batches of events still in flight (plus the one pinned by the never-event)
        CHECK(sim.remote_batches_live() <= 8);
        CHECK(sim.remote_records_live() <= 8);
    }
}

TEST_CASE("strict link cancel: the lookahead rule also applies inside a partition") {
    // Without it, the same model cancels successfully at 1 partition and is refused at 2, i.e. its
    // results depend on the partitioning. With it, both answer the same, by construction.
    auto run = [](std::uint32_t partitions, bool strict, SimTime cancel_at) {
        Simulation sim({partitions, partitions, 8192, strict});
        struct R {
            bool pending = false, cancelled = false;
            int got = 0;
            std::uint64_t late = 0;
        } r;
        EventHandle h;
        ModuleId b = 0;
        auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
            if (m.kind == 0) {
                h = *ctx.send(b, us(100), msg(1));
                (void)ctx.schedule_self(cancel_at, msg(2));
            } else if (m.kind == 2) {
                r.pending = ctx.pending(h);
                r.cancelled = ctx.cancel(h);
            }
        });
        b = *sim.add_module(partitions - 1, [&](Context&, const Message&) { ++r.got; });
        REQUIRE(sim.connect(a, b, us(10)));
        REQUIRE(sim.post(a, SimTime{}, msg()));
        REQUIRE(sim.run_until(us(300)));
        REQUIRE(sim.remote_cancel_failures() == 0);
        r.late = sim.late_cancels();
        return r;
    };
    SECTION("in time: cancelled everywhere, with and without the strict rule") {
        for (bool strict : {false, true})
            for (std::uint32_t p : {1u, 2u}) {
                const auto r = run(p, strict, us(90));  // event at 100us, L = 10us
                CHECK(r.pending);
                CHECK(r.cancelled);
                CHECK(r.got == 0);
                CHECK(r.late == 0);
            }
    }
    SECTION("too late: without the strict rule the answer depends on the partitioning") {
        const auto one = run(1, false, us(95));
        const auto two = run(2, false, us(95));
        CHECK(one.cancelled);       // same partition: any pending event, any time
        CHECK(one.got == 0);
        CHECK_FALSE(two.cancelled);  // across partitions: a cancellation cannot overtake the event
        CHECK(two.got == 1);
        CHECK(two.late == 1);        // ... and the counter says so
    }
    SECTION("too late with the strict rule: refused in both, and counted") {
        for (std::uint32_t p : {1u, 2u}) {
            const auto r = run(p, true, us(95));
            CHECK_FALSE(r.pending);
            CHECK_FALSE(r.cancelled);
            CHECK(r.got == 1);
            CHECK(r.late == 1);
        }
    }
}

TEST_CASE("strict link cancel: an intra-partition send needs the link and the lookahead too") {
    Simulation sim({1, 1, 8192, true});
    Error no_link = Error::Running, violation = Error::Running;
    bool self_ok = false, link_ok = false;
    ModuleId b = 0, c = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind != 0) return;
        auto r1 = ctx.send(c, us(100), msg(1));  // no link declared
        if (!r1) no_link = r1.error();
        auto r2 = ctx.send(b, us(1), msg(1));  // below the link lookahead
        if (!r2) violation = r2.error();
        self_ok = ctx.schedule_self(SimTime{}, msg(9)).has_value();  // never restricted
        link_ok = ctx.send(b, us(10), msg(1)).has_value();
    });
    b = *sim.add_module(0, [&](Context&, const Message&) {});
    c = *sim.add_module(0, [&](Context&, const Message&) {});
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.post(a, SimTime{}, msg()));
    REQUIRE(sim.run_until(us(200)));
    CHECK(no_link == Error::NoLink);
    CHECK(violation == Error::LookaheadViolation);
    CHECK(self_ok);
    CHECK(link_ok);
}

TEST_CASE("strict link cancel: the ring workload keeps one trace for every partitioning") {
    RingConfig cfg;
    cfg.modules = 60;
    cfg.partitions = 1;
    cfg.tokens_per_module = 3;
    cfg.end = SimTime::from_ms(2);
    cfg.cancel_tokens = true;
    cfg.threads = 1;
    const RingResult ref = run_ring(cfg);  // reference: one partition, no strict rule
    REQUIRE(ref.errors == 0);
    REQUIRE(ref.cancels > 50);
    cfg.strict_link_cancel = true;
    for (std::uint32_t p : {1u, 2u, 6u, 12u}) {
        cfg.partitions = p;
        cfg.threads = p;
        const RingResult r = run_ring(cfg);
        CHECK(r.errors == 0);  // every send in the workload goes over a declared link
        CHECK(r.hash == ref.hash);
        CHECK(r.events == ref.events);
        CHECK(r.cancels == ref.cancels);
        CHECK(r.cancel_failures == 0);
    }
}
