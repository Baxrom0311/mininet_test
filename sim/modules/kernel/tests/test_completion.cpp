// (f) SimTime::max() as "never", run_until(max) and run_to_completion().
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <vector>

#include "netlab/kernel/scheduler.hpp"
#include "netlab/kernel/simulation.hpp"

using namespace netlab;
using namespace netlab::kernel;

namespace {
SimTime us(std::int64_t v) { return SimTime::from_us(v); }
}  // namespace

TEST_CASE("Scheduler: run_until(max) runs everything before max; events at max stay pending") {
    Scheduler s;
    int ran = 0;
    REQUIRE(s.schedule(us(1), 0, 1, [&] { ++ran; }));
    REQUIRE(s.schedule(SimTime::from_ms(100000), 0, 1, [&] { ++ran; }));
    auto never = *s.schedule(SimTime::max(), 0, 1, [&] { ran += 100; });
    CHECK(s.run_until(SimTime::max()) == 2);
    CHECK(ran == 2);
    CHECK(s.now() == SimTime::max());
    CHECK(s.pending(never));
    CHECK(s.size() == 1);
    CHECK(s.run_until(SimTime::max()) == 0);  // idempotent
    CHECK(s.cancel(never));
    CHECK(s.size() == 0);
    // scheduling at now == max is still legal (and never runs)
    CHECK(s.schedule(SimTime::max(), 0, 1, [] {}));
}

TEST_CASE("Simulation::run_until(max) ends with now()==max and parks events at max") {
    Simulation sim({2, 2});
    int n = 0;
    ModuleId b = 0;
    EventHandle parked;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        ++n;
        if (m.kind == 0) {
            parked = *ctx.schedule_self(SimTime::max(), Message{0, 9, 0, 0, nullptr});  // saturates: never
            (void)ctx.send(b, us(10), Message{});
        }
    });
    b = *sim.add_module(1, [&](Context&, const Message&) { ++n; });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.post(a, us(1), Message{}));
    REQUIRE(sim.run_until(SimTime::max()));
    CHECK(n == 2);
    CHECK(sim.now() == SimTime::max());
    CHECK(sim.pending_events() == 1);
    CHECK(sim.pending(parked));
    CHECK(sim.cancel(parked));
    CHECK(sim.pending_events() == 0);
    auto again = sim.run_until(SimTime::max());
    CHECK(again);
    auto back = sim.run_until(us(5));
    REQUIRE(!back);
    CHECK(back.error() == Error::PastTime);
}

TEST_CASE("run_to_completion stops at the last event and reports its time") {
    Simulation sim({2, 2});
    std::vector<std::int64_t> times;
    ModuleId b = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        times.push_back(ctx.now().ps());
        if (m.a < 5) (void)ctx.send(b, us(7), Message{0, 0, m.a + 1, 0, nullptr});
    });
    b = *sim.add_module(1, [&](Context& ctx, const Message& m) {
        times.push_back(ctx.now().ps());
        (void)ctx.send(a, us(3), Message{0, 0, m.a, 0, nullptr});
    });
    REQUIRE(sim.connect(a, b, us(7)));
    REQUIRE(sim.connect(b, a, us(3)));
    REQUIRE(sim.post(a, us(2), Message{0, 0, 0, 0, nullptr}));
    auto end = sim.run_to_completion();
    REQUIRE(end);
    // a at 2, b at 9, a at 12, b at 19, a at 22, ... : 5 round trips then a stops at 2+5*10
    CHECK(*end == us(52));
    CHECK(sim.now() == us(52));
    CHECK(times.size() == 11);
    CHECK(times.back() == us(52).ps());
    CHECK(sim.pending_events() == 0);
    // nothing left: a second call is a no-op returning the same time
    auto again = sim.run_to_completion();
    REQUIRE(again);
    CHECK(*again == us(52));
    // the run can be resumed afterwards
    REQUIRE(sim.post(a, us(100), Message{0, 0, 9, 0, nullptr}));
    REQUIRE(sim.run_until(us(200)));
    CHECK(sim.now() == us(200));
    CHECK(times.size() == 12);
}

TEST_CASE("run_to_completion with nothing scheduled keeps now(); events at max do not block it") {
    Simulation sim({1, 1});
    auto m = *sim.add_module(0, [](Context&, const Message&) {});
    REQUIRE(sim.run_until(us(5)));
    auto r = sim.run_to_completion();
    REQUIRE(r);
    CHECK(*r == us(5));
    REQUIRE(sim.post(m, SimTime::max(), Message{}));
    REQUIRE(sim.post(m, us(6), Message{}));
    r = sim.run_to_completion();
    REQUIRE(r);
    CHECK(*r == us(6));
    CHECK(sim.pending_events() == 1);
    CHECK(sim.events_executed() == 1);
}

TEST_CASE("run_to_completion is thread-count independent (same final time, same trace)") {
    auto run = [](std::uint32_t threads) {
        Simulation sim({4, threads});
        REQUIRE(sim.enable_trace());
        std::vector<ModuleId> ids;
        for (std::uint32_t i = 0; i < 16; ++i)
            ids.push_back(*sim.add_module(i % 4, [i](Context& ctx, const Message& m) {
                if (m.a < 30) (void)ctx.send((i + 1) % 16, us(static_cast<std::int64_t>(5 + (m.a * 7 + i) % 11)), Message{0, 0, m.a + 1, 0, nullptr});
            }));
        for (std::uint32_t i = 0; i < 16; ++i) REQUIRE(sim.connect(i, (i + 1) % 16, us(5)));
        for (std::uint32_t i = 0; i < 16; i += 3) REQUIRE(sim.post(i, us(static_cast<std::int64_t>(i)), Message{0, 0, 0, 0, nullptr}));
        auto end = sim.run_to_completion();
        REQUIRE(end);
        return std::pair{end->ps(), sim.trace()->hash()};
    };
    const auto ref = run(1);
    CHECK(run(2) == ref);
    CHECK(run(4) == ref);
}
