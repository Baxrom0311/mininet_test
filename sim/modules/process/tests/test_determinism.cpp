// Same seed => bit-identical statistics for any partition / thread count; different seeds differ.
#include <catch2/catch_test_macros.hpp>

#include "mm1.hpp"

using namespace netlab;
using namespace netlab::process;
using namespace netlab::process::testing;

namespace {
bool same(const Mm1Result& a, const Mm1Result& b) {
    return a.delays == b.delays && a.arrivals == b.arrivals && a.departures == b.departures &&
           a.q_pksize_avg == b.q_pksize_avg && a.q_delay == b.q_delay && a.received == b.received;
}
}  // namespace

TEST_CASE("M/M/1 results are identical across 1/2 partitions and 1/2/4 threads", "[determinism]") {
    Mm1Config c;
    c.warmup = 0;
    c.horizon = 300;
    c.seed = 4242;
    const Mm1Result base = run_mm1(c);
    REQUIRE(base.errors == 0);
    REQUIRE(base.received > 1000);
    for (auto [parts, threads] : {std::pair{1u, 1u}, std::pair{2u, 1u}, std::pair{2u, 2u}, std::pair{2u, 4u}}) {
        Mm1Config d = c;
        d.partitions = parts;
        d.threads = threads;
        const Mm1Result r = run_mm1(d);
        INFO("partitions " << parts << " threads " << threads);
        CHECK(r.errors == 0);
        CHECK(same(base, r));
    }
    Mm1Config other = c;
    other.seed = 4243;
    CHECK(!same(base, run_mm1(other)));
}
