// Prints kernel throughput (events/sec) for 1..8 threads on synthetic ring workloads.
// Not a pass/fail test. Build in Release for meaningful numbers:
//   cmake -S sim -B sim/build-rel -DCMAKE_BUILD_TYPE=Release -DNETLAB_SANITIZE=OFF
// Usage: netlab_kernel_bench [-b N] [scenario ...]   scenarios: work raw hetero cancel (default: all)
//   -b N  override Config::max_events_per_window (0 = unlimited)
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "workload.hpp"

using namespace netlab;
using namespace netlab::kernel::testing;

namespace {
struct Scenario {
    const char* name;
    const char* what;
    RingConfig cfg;
};

void run_scenario(const Scenario& sc) {
    RingConfig cfg = sc.cfg;
    std::printf("== %s: %s\n", sc.name, sc.what);
    std::printf("   %u modules, %u partitions, %u tokens/module, work=%u, lookahead=%s%s%s\n", cfg.modules, cfg.partitions,
                cfg.tokens_per_module, cfg.work, to_string(cfg.lookahead).c_str(), cfg.hetero_lookahead ? " (x1..5 per link)" : "",
                cfg.cancel_tokens ? ", with cancellations" : "");
    std::printf("%8s %12s %10s %14s %8s %9s  %s\n", "threads", "events", "sec", "events/sec", "speedup", "windows", "trace hash");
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
        std::printf("%8u %12llu %10.3f %14.0f %8.2f %9llu  %016llx%s%s\n", t, static_cast<unsigned long long>(r.events), sec, eps,
                    eps / base, static_cast<unsigned long long>(r.windows), static_cast<unsigned long long>(r.hash),
                    r.hash == ref_hash ? "" : "  MISMATCH!", r.errors ? "  ERRORS!" : "");
    }
}
}  // namespace

int main(int argc, char** argv) {
    std::uint64_t budget = netlab::kernel::Config{}.max_events_per_window;
    bool budget_set = false;
    for (int i = 1; i + 1 < argc; ++i)
        if (std::strcmp(argv[i], "-b") == 0) {
            budget = std::strtoull(argv[i + 1], nullptr, 10);
            budget_set = true;
        }
    RingConfig work;
    work.modules = 2048;
    work.partitions = 64;
    work.tokens_per_module = 16;
    work.end = SimTime::from_ms(4);
    work.lookahead = SimTime::from_us(10);
    work.work = 200;

    RingConfig raw = work;  // kernel overhead only: no busy work
    raw.work = 0;

    RingConfig hetero = work;  // per-link lookahead 10..50us: per-partition bounds matter
    hetero.hetero_lookahead = true;
    hetero.work = 50;

    RingConfig cancel = work;  // remote handles kept and cancelled
    cancel.cancel_tokens = true;
    cancel.work = 50;

    const std::vector<Scenario> all{
        {"work", "busy handlers (200 hash steps per event), homogeneous lookahead", work},
        {"raw", "empty handlers: pure kernel overhead", raw},
        {"hetero", "heterogeneous lookaheads (1x..5x), light handlers", hetero},
        {"cancel", "held remote handles, cancellations and replacement tokens", cancel},
    };
    bool named = false;
    for (int i = 1; i < argc; ++i)
        for (const Scenario& sc : all)
            if (std::strcmp(argv[i], sc.name) == 0) named = true;
    bool any = false;
    for (const Scenario& sc : all) {
        bool wanted = !named;
        for (int i = 1; i < argc; ++i)
            if (std::strcmp(argv[i], sc.name) == 0) wanted = true;
        if (!wanted) continue;
        any = true;
        Scenario s2 = sc;
        s2.cfg.max_events_per_window = budget;
        if (budget_set) std::printf("   (max_events_per_window = %llu)\n", static_cast<unsigned long long>(budget));
        run_scenario(s2);
    }
    if (!any) std::printf("unknown scenario; choose from: work raw hetero cancel\n");
    return 0;
}
