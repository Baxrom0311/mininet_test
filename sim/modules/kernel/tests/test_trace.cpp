// Deterministic event trace: hash and file independent of the thread count, file canonical
// comparison independent of the partitioning, first divergence reported, format validated.
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include <unistd.h>

#include "netlab/kernel/simulation.hpp"
#include "netlab/kernel/trace.hpp"
#include "workload.hpp"

using namespace netlab;
using namespace netlab::kernel;
using namespace netlab::kernel::testing;

namespace {
// The trace files of one test run live in a directory of their own. Several agents build and
// test this tree at the same time on a shared machine, and a single shared directory under
// /tmp made two concurrent runs overwrite each other's trace files: the comparison of two
// traces then failed for a reason that has nothing to do with the kernel. The directory is
// named after this process and removed when the process ends.
const std::filesystem::path& trace_dir() {
    struct Dir {
        std::filesystem::path path;
        Dir() {
            path = std::filesystem::temp_directory_path() /
                   ("netlab_kernel_trace_tests_" + std::to_string(static_cast<long>(::getpid())));
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
            std::filesystem::create_directories(path, ec);
        }
        ~Dir() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    };
    static const Dir d;
    return d.path;
}
std::filesystem::path tmp(const std::string& name) { return trace_dir() / name; }
std::vector<char> slurp(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}
SimTime us(std::int64_t v) { return SimTime::from_us(v); }
}  // namespace

TEST_CASE("trace hash and count identical for 1/2/4/8 threads and any partitioning") {
    RingConfig cfg;
    cfg.modules = 48;
    cfg.partitions = 6;
    cfg.end = SimTime::from_ms(3);
    cfg.trace = true;
    cfg.cancel_tokens = true;
    cfg.threads = 1;
    const RingResult ref = run_ring(cfg);
    REQUIRE(ref.errors == 0);
    REQUIRE(ref.trace_events == ref.events);
    REQUIRE(ref.trace_hash != 0);
    for (std::uint32_t t : {2u, 4u, 8u}) {
        cfg.threads = t;
        const RingResult r = run_ring(cfg);
        CHECK(r.trace_hash == ref.trace_hash);
        CHECK(r.trace_events == ref.trace_events);
    }
    for (std::uint32_t p : {1u, 3u, 12u}) {
        cfg.partitions = p;
        cfg.threads = p;
        const RingResult r = run_ring(cfg);
        CHECK(r.trace_hash == ref.trace_hash);
    }
    cfg.seed = 99;
    CHECK(run_ring(cfg).trace_hash != ref.trace_hash);
}

TEST_CASE("trace file: byte-identical across thread counts, canonical diff across partitionings") {
    RingConfig cfg;
    cfg.modules = 36;
    cfg.partitions = 4;
    cfg.end = SimTime::from_ms(2);
    cfg.trace = true;
    cfg.threads = 1;
    cfg.trace_file = tmp("ring_t1.nltrc");
    const RingResult a = run_ring(cfg);
    REQUIRE(a.errors == 0);
    cfg.threads = 4;
    cfg.trace_file = tmp("ring_t4.nltrc");
    const RingResult b = run_ring(cfg);
    REQUIRE(b.errors == 0);
    CHECK(slurp(tmp("ring_t1.nltrc")) == slurp(tmp("ring_t4.nltrc")));  // same windows, same order

    auto ra = read_trace(tmp("ring_t1.nltrc"));
    REQUIRE(ra);
    CHECK(ra->size() == a.trace_events);
    CHECK(ra->size() == a.events);
    // records inside a window are sorted by key; keys are unique
    std::vector<TraceRecord> sorted = *ra;
    std::sort(sorted.begin(), sorted.end(), [](const TraceRecord& x, const TraceRecord& y) { return x.key() < y.key(); });
    for (std::size_t i = 1; i < sorted.size(); ++i) CHECK(sorted[i - 1].key() < sorted[i].key());

    // different partitioning: the file order differs (window-major) but the canonical diff is empty
    cfg.partitions = 1;
    cfg.threads = 1;
    cfg.trace_file = tmp("ring_p1.nltrc");
    const RingResult c = run_ring(cfg);
    REQUIRE(c.errors == 0);
    auto d = trace_diff(tmp("ring_t1.nltrc"), tmp("ring_p1.nltrc"));
    REQUIRE(d);
    CHECK(d->identical);
    CHECK(d->count_a == d->count_b);
    // the hash agrees too
    CHECK(c.trace_hash == a.trace_hash);

    // a different seed diverges, and the first divergence is reported at a plausible index
    cfg.seed = 7;
    cfg.trace_file = tmp("ring_seed7.nltrc");
    REQUIRE(run_ring(cfg).errors == 0);
    auto d2 = trace_diff(tmp("ring_t1.nltrc"), tmp("ring_seed7.nltrc"));
    REQUIRE(d2);
    CHECK_FALSE(d2->identical);
    CHECK(d2->first_divergence < d2->count_a);
}

TEST_CASE("trace record contents and time window filter") {
    Simulation sim({2, 2});
    ModuleId b = 0;
    auto a = *sim.add_module(0, [&](Context& ctx, const Message& m) {
        if (m.kind == 0) {
            (void)ctx.send(b, us(10), Message{0, 1, 0, 0, nullptr}, -2);
            (void)ctx.schedule_self(us(1), Message{0, 2, 0, 0, nullptr});
        }
    });
    b = *sim.add_module(1, [](Context&, const Message&) {});
    REQUIRE(sim.connect(a, b, us(10)));
    REQUIRE(sim.set_trace(TraceConfig{tmp("small.nltrc"), us(1), us(11)}));  // excludes the t=0 event
    REQUIRE(sim.post(a, us(0), Message{}));
    REQUIRE(sim.run_until(us(100)));
    REQUIRE(sim.close_trace());
    CHECK(sim.events_executed() == 3);
    CHECK(sim.trace_events() == 2);
    auto r = read_trace(tmp("small.nltrc"));
    REQUIRE(r);
    REQUIRE(r->size() == 2);
    CHECK((*r)[0].time == us(1));
    CHECK((*r)[0].source == a);
    CHECK((*r)[0].dest == a);
    CHECK((*r)[0].priority == 0);
    CHECK((*r)[1].time == us(10));
    CHECK((*r)[1].source == a);
    CHECK((*r)[1].dest == b);
    CHECK((*r)[1].priority == -2);
    CHECK((*r)[1].seq == 0);  // a's first send
    CHECK((*r)[0].seq == 1);
    // hash is a function of exactly those two records
    std::uint64_t h0 = trace_hash_mix(kTraceHashSeed, (*r)[0]);
    CHECK(h0 != kTraceHashSeed);
    CHECK(trace_hash_mix(h0, (*r)[1]) != h0);
    CHECK(sim.trace_hash() != 0);
}

TEST_CASE("trace: disabled hash is 0, set_trace refused while running, i/o and format errors") {
    Simulation sim({1, 1});
    CHECK(sim.trace_hash() == 0);
    CHECK_FALSE(sim.trace_enabled());
    Simulation* sp = &sim;
    bool refused = false;
    auto m = *sim.add_module(0, [&](Context&, const Message&) {
        auto r = sp->set_trace(TraceConfig{});
        refused = !r && r.error() == Error::Running;
    });
    REQUIRE(sim.post(m, us(1), Message{}));
    REQUIRE(sim.run_until(us(2)));
    CHECK(refused);
    auto bad = sim.set_trace(TraceConfig{std::filesystem::path("/nonexistent_dir_xyz/trace.bin"), {}, SimTime::max()});
    REQUIRE_FALSE(bad);
    CHECK(bad.error() == Error::TraceIo);
    CHECK_FALSE(sim.trace_enabled());

    CHECK(read_trace(tmp("does_not_exist.nltrc")).error() == Error::TraceIo);
    // empty trace is valid
    REQUIRE(sim.set_trace(TraceConfig{tmp("empty.nltrc"), {}, SimTime::max()}));
    REQUIRE(sim.run_until(us(3)));
    REQUIRE(sim.close_trace());
    auto e = read_trace(tmp("empty.nltrc"));
    REQUIRE(e);
    CHECK(e->empty());
    // truncated / corrupted files are rejected
    auto bytes = slurp(tmp("ring_t1.nltrc"));
    if (bytes.size() > 100) {
        std::vector<char> trunc(bytes.begin(), bytes.end() - 5);
        std::ofstream(tmp("trunc.nltrc"), std::ios::binary).write(trunc.data(), static_cast<std::streamsize>(trunc.size()));
        CHECK(read_trace(tmp("trunc.nltrc")).error() == Error::TraceFormat);
        std::vector<char> corrupt = bytes;
        corrupt[40] = static_cast<char>(corrupt[40] ^ 0x5A);  // inside the first record -> crc mismatch
        std::ofstream(tmp("corrupt.nltrc"), std::ios::binary).write(corrupt.data(), static_cast<std::streamsize>(corrupt.size()));
        CHECK(read_trace(tmp("corrupt.nltrc")).error() == Error::TraceFormat);
        std::vector<char> badmagic = bytes;
        badmagic[0] = 'X';
        std::ofstream(tmp("badmagic.nltrc"), std::ios::binary).write(badmagic.data(), static_cast<std::streamsize>(badmagic.size()));
        CHECK(read_trace(tmp("badmagic.nltrc")).error() == Error::TraceFormat);
    }
}
