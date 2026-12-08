// Prints kernel throughput (events/sec) for 1..8 threads on the synthetic ring workload.
// Not a pass/fail test. Build in Release for meaningful numbers:
//   cmake -S sim -B sim/build-rel -DCMAKE_BUILD_TYPE=Release -DNETLAB_SANITIZE=OFF
#include <chrono>
#include <cstdio>

#include "workload.hpp"

using namespace netlab;
using namespace netlab::kernel::testing;

int main() {
    RingConfig cfg;
    cfg.modules = 2048;
    cfg.partitions = 64;
    cfg.tokens_per_module = 16;
    cfg.end = SimTime::from_ms(4);
    cfg.lookahead = SimTime::from_us(10);
    cfg.work = 200;  // per-event busy work so that parallelism has something to chew on
    std::printf("ring workload: %u modules, %u partitions, %u tokens/module, work=%u\n", cfg.modules, cfg.partitions,
                cfg.tokens_per_module, cfg.work);
    std::printf("%8s %12s %10s %14s %8s  %s\n", "threads", "events", "sec", "events/sec", "speedup", "trace hash");
    double base = 0;
    std::uint64_t ref_hash = 0;
    for (std::uint32_t t = 1; t <= 8; ++t) {
        cfg.threads = t;
        auto t0 = std::chrono::steady_clock::now();
        RingResult r = run_ring(cfg);
        double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        double eps = static_cast<double>(r.events) / sec;
        if (t == 1) {
            base = eps;
            ref_hash = r.hash;
        }
        std::printf("%8u %12llu %10.3f %14.0f %8.2f  %016llx%s\n", t, static_cast<unsigned long long>(r.events), sec, eps,
                    eps / base, static_cast<unsigned long long>(r.hash), r.hash == ref_hash ? "" : "  MISMATCH!");
    }
    return 0;
}
