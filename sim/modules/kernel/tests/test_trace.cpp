// (g) deterministic event trace: canonical order, hash, file round trip, divergence detection.
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <string>
#include <vector>

#include "netlab/kernel/simulation.hpp"
#include "netlab/kernel/trace.hpp"
#include "workload.hpp"

using namespace netlab;
using namespace netlab::kernel;
using namespace netlab::kernel::testing;

namespace {
SimTime us(std::int64_t v) { return SimTime::from_us(v); }

struct RingTrace {
    std::uint64_t hash;
    std::vector<TraceRecord> recs;
};

RingTrace traced_ring(std::uint32_t threads, std::uint32_t partitions, TraceOptions opts = {}) {
    const std::uint32_t M = 40;
    Simulation sim({partitions, threads});
    REQUIRE(sim.enable_trace(opts));
    std::vector<SplitMix> rng(M);
    for (std::uint32_t i = 0; i < M; ++i) {
        rng[i] = SplitMix{i + 3};
        (void)sim.add_module(i * partitions / M, [&, i](Context& ctx, const Message& m) {
            if (m.kind == 1) return;  // decoy timer: no new token
            const std::uint64_t r = rng[i].next();
            const ModuleId t = (r & 1) ? (i + 1) % M : (i + M - 1) % M;
            (void)ctx.send(t, us(10) + us(static_cast<std::int64_t>((r >> 4) % 3)), Message{0, 0, m.a + 1, 0, nullptr},
                           static_cast<Priority>((r >> 8) % 2));
            if ((r >> 12) % 4 == 0) {
                auto h = ctx.schedule_self(us(5), Message{0, 1, 0, 0, nullptr});
                if (h && ((r >> 16) & 1)) (void)ctx.cancel(*h);
            }
        });
    }
    for (std::uint32_t i = 0; i < M; ++i) {
        REQUIRE(sim.connect(i, (i + 1) % M, us(10)));
        REQUIRE(sim.connect(i, (i + M - 1) % M, us(10)));
    }
    for (std::uint32_t i = 0; i < M; ++i) REQUIRE(sim.post(i, us(static_cast<std::int64_t>(i % 7)), Message{0, 0, i, 0, nullptr}));
    REQUIRE(sim.run_until(SimTime::from_ms(3)));
    REQUIRE(sim.trace() != nullptr);
    return RingTrace{sim.trace()->hash(), sim.trace()->records()};
}
}  // namespace

TEST_CASE("empty trace hash is the FNV offset basis; records are sorted canonically") {
    EventTrace t;
    CHECK(t.hash() == 0xCBF29CE484222325ull);
    CHECK(t.size() == 0);
    t.record(0, TraceRecord{EventKey{us(2), 0, 1, 0}, 5, TraceKind::Execute});
    t.record(0, TraceRecord{EventKey{us(1), 0, 1, 0}, 5, TraceKind::Execute});
    t.record(0, TraceRecord{EventKey{us(1), 0, 1, 0}, 5, TraceKind::Schedule});  // dropped: schedules off by default
    auto r = t.records();
    REQUIRE(r.size() == 2);
    CHECK(r[0].key.time == us(1));
    CHECK(r[1].key.time == us(2));
    t.clear();
    CHECK(t.size() == 0);
}

TEST_CASE("execution trace is identical for 1/2/4/8 threads and across partitionings") {
    const RingTrace ref = traced_ring(1, 1);
    REQUIRE(ref.recs.size() > 1000);
    for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
        const RingTrace r = traced_ring(threads, 5);
        CHECK(r.hash == ref.hash);
        CHECK(!EventTrace::first_divergence(r.recs, ref.recs));
    }
    CHECK(traced_ring(3, 8).hash == ref.hash);
    // every record is an execution with a real destination, in strictly increasing key order
    for (std::size_t i = 1; i < ref.recs.size(); ++i) {
        REQUIRE(ref.recs[i - 1].key < ref.recs[i].key);
        REQUIRE(ref.recs[i].kind == TraceKind::Execute);
        REQUIRE(ref.recs[i].dest < 40);
    }
}

TEST_CASE("schedule and cancel records are thread-count independent too") {
    TraceOptions opts;
    opts.schedules = true;
    opts.cancels = true;
    const RingTrace ref = traced_ring(1, 1, opts);
    std::size_t sched = 0, canc = 0, exec = 0;
    for (const auto& r : ref.recs) {
        if (r.kind == TraceKind::Schedule) ++sched;
        else if (r.kind == TraceKind::Cancel) ++canc;
        else ++exec;
    }
    CHECK(sched > exec);  // events scheduled but not run before the end, plus cancelled ones
    CHECK(canc > 0);
    CHECK(exec + canc <= sched + 40);  // posts count as schedules as well
    for (std::uint32_t threads : {2u, 8u}) CHECK(traced_ring(threads, 4, opts).hash == ref.hash);
}

TEST_CASE("trace time window filters records") {
    TraceOptions opts;
    opts.start = us(500);
    opts.end = us(1500);
    const RingTrace r = traced_ring(2, 2, opts);
    REQUIRE(!r.recs.empty());
    for (const auto& rec : r.recs) {
        REQUIRE(rec.key.time >= us(500));
        REQUIRE(rec.key.time <= us(1500));
    }
    const RingTrace full = traced_ring(1, 1);
    CHECK(r.recs.size() < full.recs.size());
}

TEST_CASE("trace file round trip and first divergence (etrace dump/diff workflow)") {
    const RingTrace a = traced_ring(1, 2);
    EventTrace t;
    // rebuild a trace object from the records to exercise write()
    for (const auto& rec : a.recs) t.record(0, rec);
    const std::string path = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") + "/netlab_kernel_trace_test.nltr";
    REQUIRE(t.write(path));
    auto back = EventTrace::read(path);
    REQUIRE(back);
    CHECK(*back == a.recs);
    CHECK(EventTrace::hash_of(*back) == a.hash);
    CHECK(!EventTrace::first_divergence(*back, a.recs));
    // a different seed/model diverges at a well-defined index
    std::vector<TraceRecord> b = a.recs;
    b[17].dest ^= 1;
    auto d = EventTrace::first_divergence(a.recs, b);
    REQUIRE(d);
    CHECK(*d == 17);
    b.resize(10);
    d = EventTrace::first_divergence(a.recs, b);
    REQUIRE(d);
    CHECK(*d == 10);
    CHECK(!EventTrace::read(path + ".missing"));
    std::remove(path.c_str());
}

TEST_CASE("enable_trace is refused while running and disable_trace stops recording") {
    Simulation sim({1, 1});
    bool refused = false;
    Simulation* sp = &sim;
    auto m = *sim.add_module(0, [&](Context&, const Message&) {
        auto r = sp->enable_trace();
        refused = !r && r.error() == Error::Running;
    });
    REQUIRE(sim.enable_trace());
    REQUIRE(sim.post(m, us(1), Message{}));
    REQUIRE(sim.run_until(us(2)));
    CHECK(refused);
    CHECK(sim.trace()->size() == 1);
    sim.disable_trace();
    CHECK(sim.trace() == nullptr);
    REQUIRE(sim.post(m, us(3), Message{}));
    REQUIRE(sim.run_until(us(4)));
    CHECK(sim.events_executed() == 2);
}
