#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <string>
#include <vector>

#include "netlab/kernel/simulation.hpp"

using namespace netlab;
using namespace netlab::kernel;

namespace {
SimTime us(std::int64_t v) { return SimTime::from_us(v); }
Message msg(std::uint32_t kind = 0, std::uint64_t a = 0) { return Message{0, kind, a, 0, nullptr}; }
}  // namespace

TEST_CASE("module ids are dense; invalid partitions rejected") {
    Simulation sim({2, 1});
    auto a = sim.add_module(0, [](Context&, const Message&) {});
    auto b = sim.add_module(1, [](Context&, const Message&) {});
    REQUIRE((a && b));
    CHECK(*a == 0);
    CHECK(*b == 1);
    auto bad = sim.add_module(2, [](Context&, const Message&) {});
    REQUIRE(!bad);
    CHECK(bad.error() == Error::InvalidPartition);
    CHECK(sim.partition_of(1) == 1);
}

TEST_CASE("zero-lookahead connections must live in one partition") {
    Simulation sim({2, 2});
    auto h = [](Context&, const Message&) {};
    auto a = *sim.add_module(0, h);
    auto b = *sim.add_module(1, h);
    auto c = *sim.add_module(0, h);
    auto r = sim.connect(a, b, SimTime{});
    REQUIRE(!r);
    CHECK(r.error() == Error::ZeroLookahead);
    CHECK(sim.connect(a, c, SimTime{}));  // same partition: fine
    CHECK(sim.connect(a, b, us(5)));
    CHECK(sim.connect(b, a, us(7)));
    auto neg = sim.connect(a, b, SimTime::from_ps(-1));
    REQUIRE(!neg);
    CHECK(neg.error() == Error::NegativeLookahead);
    CHECK(sim.min_cross_lookahead() == us(5));
    // moving c next to b would put the zero-lookahead a->c link across partitions
    auto re = sim.reassign(c, 1);
    REQUIRE(!re);
    CHECK(re.error() == Error::ZeroLookahead);
    CHECK(sim.partition_of(c) == 0);  // rolled back
    CHECK(sim.reassign(b, 0));        // b joins a: all links now intra-partition
    CHECK(sim.min_cross_lookahead() == SimTime::max());
}

TEST_CASE("cross-partition send validation") {
    Simulation sim({2, 1});
    std::vector<std::string> errs;
    ModuleId b_id = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) {
            auto r1 = ctx.send(b_id, us(100), msg());  // no link yet declared
            if (!r1) errs.emplace_back(to_string(r1.error()));
            auto r2 = ctx.send(b_id, us(1), msg());  // below lookahead
            if (!r2) errs.emplace_back(to_string(r2.error()));
            auto r3 = ctx.send(b_id, SimTime::from_ps(-1), msg());
            if (!r3) errs.emplace_back(to_string(r3.error()));
            auto r4 = ctx.send(99, us(10), msg());
            if (!r4) errs.emplace_back(to_string(r4.error()));
            auto r5 = ctx.send(b_id, us(10), msg());  // exactly the lookahead: ok
            if (r5) errs.emplace_back("ok");
        }
    });
    int got = 0;
    b_id = *sim.add_module(1, [&](Context&, const Message&) { ++got; });
    // before connect: NoLink
    REQUIRE(sim.post(a, us(1), msg()));
    REQUIRE(sim.run_until(us(2)));
    REQUIRE(errs.size() >= 1);
    CHECK(errs[0] == to_string(Error::NoLink));

    errs.clear();
    REQUIRE(sim.connect(a, b_id, us(10)));
    REQUIRE(sim.post(a, us(3), msg()));
    REQUIRE(sim.run_until(us(100)));
    CHECK(errs == std::vector<std::string>{std::string(to_string(Error::LookaheadViolation)),
                                           std::string(to_string(Error::NegativeDelay)),
                                           std::string(to_string(Error::InvalidModule)), "ok"});
    CHECK(got == 1);
}

TEST_CASE("cross-partition delivery time, sender id and ordering by source") {
    Simulation sim({3, 3});
    struct Rec {
        std::int64_t t;
        ModuleId from;
        std::uint64_t a;
    };
    std::vector<Rec> got;
    ModuleId sink = 0;
    auto make_sender = [&](PartitionId p, std::uint64_t tag) {
        return *sim.add_module(p, [&sink, tag](Context& ctx, const Message& m) {
            if (m.kind == 0) (void)ctx.send(sink, us(10), msg(1, tag));
        });
    };
    auto s0 = make_sender(0, 100);
    auto s1 = make_sender(1, 200);
    sink = *sim.add_module(2, [&](Context& ctx, const Message& m) {
        if (m.kind == 1) got.push_back({ctx.now().ps(), m.from, m.a});
    });
    REQUIRE(sim.connect(s0, sink, us(10)));
    REQUIRE(sim.connect(s1, sink, us(10)));
    // both senders fire at t=5us -> both arrive at t=15us; lower source id first
    REQUIRE(sim.post(s1, us(5), msg()));
    REQUIRE(sim.post(s0, us(5), msg()));
    REQUIRE(sim.run_until(us(50)));
    REQUIRE(got.size() == 2);
    CHECK(got[0].t == us(15).ps());
    CHECK(got[1].t == us(15).ps());
    CHECK(got[0].from == s0);
    CHECK(got[1].from == s1);
    CHECK(got[0].a == 100);
    CHECK(got[1].a == 200);
}

TEST_CASE("self-scheduling timers, cancellation through Context") {
    Simulation sim({1, 1});
    std::vector<std::pair<std::int64_t, std::uint32_t>> log;
    EventHandle timer;
    auto m = *sim.add_module(0, [&](Context& ctx, const Message& in) {
        log.emplace_back(ctx.now().ps(), in.kind);
        if (in.kind == 0) {
            timer = *ctx.schedule_self(us(5), msg(1));
            REQUIRE(ctx.schedule_self(us(3), msg(2)));
        } else if (in.kind == 2) {
            CHECK(ctx.cancel(timer));  // kill the 5us timer from the 3us one
        }
    });
    REQUIRE(sim.post(m, us(1), msg()));
    REQUIRE(sim.run_until(us(20)));
    REQUIRE(log.size() == 2);
    CHECK(log[0] == std::pair<std::int64_t, std::uint32_t>{us(1).ps(), 0});
    CHECK(log[1] == std::pair<std::int64_t, std::uint32_t>{us(4).ps(), 2});
    CHECK(sim.now() == us(20));
}

TEST_CASE("run_until can be resumed and rejects going backwards") {
    Simulation sim({2, 2});
    int n = 0;
    ModuleId b = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message&) {
        ++n;
        (void)ctx.send(b, us(10), msg());
    });
    b = *sim.add_module(1, [&](Context& ctx, const Message&) {
        ++n;
        (void)ctx.send(0, us(10), msg());
    });
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.connect(b, a, us(10)));
    REQUIRE(sim.post(a, us(0), msg()));
    REQUIRE(sim.run_until(us(95)));  // events at 0,10,...,90 -> 10 events
    CHECK(n == 10);
    REQUIRE(sim.run_until(us(100)));  // +event at 100
    CHECK(n == 11);
    auto back = sim.run_until(us(50));
    REQUIRE(!back);
    CHECK(back.error() == Error::PastTime);
    auto past = sim.post(a, us(50), msg());
    REQUIRE(!past);
    CHECK(past.error() == Error::PastTime);
    CHECK(sim.events_executed() == 11);
}

TEST_CASE("structural changes are rejected from inside a handler") {
    Simulation sim({1, 1});
    bool rejected = false;
    Simulation* sp = &sim;
    auto m = *sim.add_module(0, [&](Context&, const Message&) {
        auto r = sp->add_module(0, [](Context&, const Message&) {});
        rejected = !r && r.error() == Error::Running;
    });
    REQUIRE(sim.post(m, us(1), msg()));
    REQUIRE(sim.run_until(us(2)));
    CHECK(rejected);
}

TEST_CASE("Context::rebind acts for another module of the same partition") {
    Simulation sim({2, 1});
    std::vector<std::pair<ModuleId, std::uint32_t>> got;  // (from, kind) seen by the sink
    ModuleId b_id = 0, c_id = 0, sink_id = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message&) {
        auto other = ctx.rebind(b_id);
        REQUIRE(other);
        CHECK(other->self() == b_id);
        CHECK(other->partition() == ctx.partition());
        CHECK(other->now() == ctx.now());
        // b has a link to the sink in partition 1; a does not.
        auto direct = ctx.send(sink_id, us(10), msg(1));
        REQUIRE(!direct);
        CHECK(direct.error() == Error::NoLink);
        REQUIRE(other->send(sink_id, us(10), msg(2)));
        REQUIRE(other->schedule_self(us(1), msg(3)));  // lands at b, not at a
        CHECK(!ctx.rebind(c_id));  // other partition
        CHECK(!ctx.rebind(999));   // invalid id
    });
    b_id = *sim.add_module(0, [&](Context&, const Message& m) { got.emplace_back(m.from, m.kind); });
    c_id = *sim.add_module(1, [](Context&, const Message&) {});
    sink_id = *sim.add_module(1, [&](Context&, const Message& m) { got.emplace_back(m.from, m.kind); });
    REQUIRE(sim.connect(b_id, sink_id, us(10)));
    REQUIRE(sim.post(a, SimTime{}, msg(0)));
    REQUIRE(sim.run_until(us(100)));
    REQUIRE(got.size() == 2);
    CHECK(got[0] == std::pair<ModuleId, std::uint32_t>{b_id, 3u});
    CHECK(got[1] == std::pair<ModuleId, std::uint32_t>{b_id, 2u});
}
