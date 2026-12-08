// run_to_completion and the SimTime::max() edge of run_until.
#include <catch2/catch_test_macros.hpp>
#include <cstdint>

#include "netlab/kernel/simulation.hpp"

using namespace netlab;
using namespace netlab::kernel;

namespace {
SimTime us(std::int64_t v) { return SimTime::from_us(v); }
Message msg(std::uint32_t kind = 0, std::uint64_t a = 0) { return Message{0, kind, a, 0, nullptr}; }
}  // namespace

TEST_CASE("run_to_completion stops at the last event and reports its time") {
    Simulation sim({3, 3});
    int n = 0;
    ModuleId m[3];
    for (PartitionId p = 0; p < 3; ++p)
        m[p] = *sim.add_module(p, [&, p](Context& ctx, const Message& in) {
            ++n;
            if (in.a < 10) (void)ctx.send(m[(p + 1) % 3], us(7), msg(0, in.a + 1));
        });
    for (int i = 0; i < 3; ++i) REQUIRE(sim.connect(m[i], m[(i + 1) % 3], us(7)));
    // nothing scheduled: completes immediately, clock unchanged
    auto r0 = sim.run_to_completion();
    REQUIRE(r0);
    CHECK(*r0 == SimTime{});
    CHECK(sim.now() == SimTime{});
    REQUIRE(sim.post(m[0], us(3), msg()));
    auto r = sim.run_to_completion();
    REQUIRE(r);
    CHECK(n == 11);
    CHECK(*r == us(3 + 10 * 7));
    CHECK(sim.now() == *r);
    CHECK(sim.events_executed() == 11);
    // the simulation is still usable afterwards
    REQUIRE(sim.post(m[1], us(500), msg(0, 10)));
    auto r2 = sim.run_to_completion();
    REQUIRE(r2);
    CHECK(*r2 == us(500));
    CHECK(n == 12);
    auto back = sim.post(m[1], us(400), msg());
    REQUIRE_FALSE(back);
    CHECK(back.error() == Error::PastTime);
}

TEST_CASE("run_to_completion equals run_until(far future) event for event") {
    auto build = [](Simulation& sim, std::uint64_t& hash, ModuleId& b) {
        auto a = *sim.add_module(0, [&](Context& ctx, const Message& in) {
            hash = hash * 1000003u + static_cast<std::uint64_t>(ctx.now().ps());
            if (in.a < 200) (void)ctx.send(b, us(1) + SimTime::from_ns(static_cast<std::int64_t>(in.a)), msg(0, in.a + 1));
        });
        b = *sim.add_module(1, [&, a](Context& ctx, const Message& in) {
            hash = hash * 1000003u + static_cast<std::uint64_t>(ctx.now().ps()) + 1;
            if (in.a < 200) (void)ctx.send(a, us(1), msg(0, in.a + 1));
        });
        REQUIRE(sim.connect(a, b, us(1)));
        REQUIRE(sim.connect(b, a, us(1)));
        REQUIRE(sim.post(a, us(0), msg()));
    };
    std::uint64_t h1 = 0, h2 = 0;
    ModuleId b1 = 0, b2 = 0;
    Simulation s1({2, 2}), s2({2, 2});
    build(s1, h1, b1);
    build(s2, h2, b2);
    REQUIRE(s1.run_to_completion());
    REQUIRE(s2.run_until(SimTime::from_seconds(10)));
    CHECK(h1 == h2);
    CHECK(s1.events_executed() == s2.events_executed());
    CHECK(s1.now() < s2.now());
}

TEST_CASE("SimTime::max() means never: such events are unreachable, run_until(max) runs the rest") {
    Simulation sim({2, 2});
    int ran = 0, never = 0;
    ModuleId b = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& in) {
        if (in.kind == 0) {
            ++ran;
            auto h = ctx.schedule_self(SimTime::max(), msg(9));  // saturates at max: "never"
            REQUIRE(h);
            REQUIRE(ctx.pending(*h));
            (void)ctx.send(b, SimTime::max(), msg(9));  // remote never-event too
            (void)ctx.schedule_self(us(5), msg(1));
        } else if (in.kind == 1) {
            ++ran;
        } else {
            ++never;
        }
    });
    b = *sim.add_module(1, [&](Context&, const Message&) { ++never; });
    REQUIRE(sim.connect(a, b, us(1)));
    REQUIRE(sim.post(a, us(1), msg()));
    REQUIRE(sim.run_until(SimTime::max()));
    CHECK(ran == 2);
    CHECK(never == 0);
    CHECK(sim.now() == SimTime::max());
    // completion with only never-events pending: returns immediately, nothing runs
    auto r = sim.run_to_completion();
    REQUIRE(r);
    CHECK(*r == SimTime::max());
    CHECK(never == 0);
    // scheduling at exactly max from outside is accepted but also never runs
    REQUIRE(sim.post(b, SimTime::max(), msg()));
    REQUIRE(sim.run_until(SimTime::max()));
    CHECK(never == 0);
    CHECK(sim.events_executed() == 2);
}

TEST_CASE("run_until at an event instant is inclusive; run_to_completion after a partial run") {
    Simulation sim({1, 1});
    int n = 0;
    auto m = *sim.add_module(0, [&](Context& ctx, const Message& in) {
        ++n;
        if (in.a < 5) (void)ctx.schedule_self(us(10), msg(0, in.a + 1));
    });
    REQUIRE(sim.post(m, us(10), msg()));
    REQUIRE(sim.run_until(us(20)));  // events at 10 and 20
    CHECK(n == 2);
    auto r = sim.run_to_completion();  // 30, 40, 50, 60
    REQUIRE(r);
    CHECK(n == 6);
    CHECK(*r == us(60));
}
