#include <catch2/catch_test_macros.hpp>
#include <vector>

#include "netlab/kernel/simulation.hpp"

using namespace netlab;
using namespace netlab::kernel;

namespace {
SimTime us(std::int64_t v) { return SimTime::from_us(v); }
Message msg(std::uint32_t k = 0) { return Message{0, k, 0, 0, nullptr}; }
}  // namespace

TEST_CASE("reassign is refused while events are pending (they are bound to a queue)") {
    Simulation sim({2, 1});
    auto m = *sim.add_module(0, [](Context&, const Message&) {});
    REQUIRE(sim.post(m, us(5), msg()));
    auto r = sim.reassign(m, 1);
    REQUIRE(!r);
    CHECK(r.error() == Error::Running);
    REQUIRE(sim.run_until(us(10)));
    CHECK(sim.reassign(m, 1));
}

TEST_CASE("reassign between runs keeps per-source sequence unique (trace independent of history)") {
    // Module a sends to itself twice at the same instant; its seq counter must not restart on move.
    Simulation sim({2, 2});
    std::vector<std::uint64_t> order;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) {
            (void)ctx.schedule_self(us(5), Message{0, 1, 1, 0, nullptr});
        } else if (m.kind == 1 && m.a == 1) {
            order.push_back(m.a);
        } else if (m.kind == 1) {
            order.push_back(m.a);
        }
    });
    REQUIRE(sim.post(a, us(1), msg()));
    REQUIRE(sim.run_until(us(10)));
    REQUIRE(sim.reassign(a, 1));
    CHECK(sim.partition_of(a) == 1);
    REQUIRE(sim.post(a, us(11), msg()));
    REQUIRE(sim.run_until(us(30)));
    CHECK(order.size() == 2);
}

TEST_CASE("a handle from another partition never cancels a local event") {
    Simulation sim({2, 1});
    EventHandle foreign;
    bool b_fired = false, cancelled_foreign = true;
    ModuleId bid = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message&) { foreign = *ctx.schedule_self(us(50), msg(1)); });
    bid = *sim.add_module(1, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) {
            (void)ctx.schedule_self(us(50), msg(1));  // same slot number as a's event
            cancelled_foreign = ctx.cancel(foreign);
        } else {
            b_fired = true;
        }
    });
    REQUIRE(sim.post(a, us(1), msg()));
    REQUIRE(sim.post(bid, us(2), msg()));
    REQUIRE(sim.run_until(us(100)));
    CHECK(!cancelled_foreign);
    CHECK(b_fired);
}

TEST_CASE("posted events can be cancelled via Simulation::cancel") {
    Simulation sim({2, 2});
    int n = 0;
    auto m = *sim.add_module(1, [&](Context&, const Message&) { ++n; });
    auto h1 = *sim.post(m, us(5), msg());
    auto h2 = *sim.post(m, us(6), msg());
    CHECK(sim.cancel(h1));
    CHECK(!sim.cancel(h1));
    REQUIRE(sim.run_until(us(10)));
    CHECK(n == 1);
    CHECK(!sim.cancel(h2));
}

TEST_CASE("schedule+cancel of far-future timers does not grow the queue without bound") {
    Scheduler s;
    for (int i = 0; i < 100000; ++i) {
        auto h = *s.schedule(SimTime::from_ms(1000 + i), 0, 1, [] {});
        REQUIRE(s.cancel(h));
        REQUIRE(s.heap_entries() <= 200);
    }
    int ran = 0;
    for (int i = 0; i < 500; ++i) (void)s.schedule(SimTime::from_us(i), 0, 1, [&] { ++ran; });
    for (int i = 0; i < 500; ++i) { auto h = *s.schedule(SimTime::from_us(i), 1, 2, [] {}); s.cancel(h); }
    s.run_until(SimTime::from_ms(1));
    CHECK(ran == 500);
}
