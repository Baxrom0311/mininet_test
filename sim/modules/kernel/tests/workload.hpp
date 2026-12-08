#pragma once
// Synthetic ring/ping-pong workload shared by the determinism tests and the benchmark.
// Tokens hop between modules (next, previous, a "chord" neighbour, or self) with delays
// quantised so that many events collide on the same timestamp (stress for tie-breaking).
// Each module folds every event it handles into a private hash; the final trace hash
// combines the per-module hashes in module-id order, so it is independent of how partitions
// are scheduled onto threads.
#include <atomic>
#include <cstdint>
#include <vector>

#include "netlab/kernel/simulation.hpp"

namespace netlab::kernel::testing {

struct SplitMix {
    std::uint64_t s;
    std::uint64_t next() {
        std::uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
};

inline std::uint64_t fnv_mix(std::uint64_t h, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        h ^= (v >> (8 * i)) & 0xFF;
        h *= 0x100000001B3ull;
    }
    return h;
}

struct RingConfig {
    std::uint32_t modules = 64;
    std::uint32_t partitions = 4;
    std::uint32_t threads = 1;
    std::uint32_t tokens_per_module = 2;
    SimTime end = SimTime::from_ms(5);
    std::uint64_t seed = 1;
    SimTime lookahead = SimTime::from_us(10);
    std::uint32_t work = 0;  // extra per-event busy work (benchmark)
};

struct RingResult {
    std::uint64_t hash = 0;
    std::uint64_t events = 0;
    std::uint64_t windows = 0;
    std::uint32_t errors = 0;  // unexpected API failures inside handlers
};

inline RingResult run_ring(const RingConfig& cfg) {
    struct alignas(64) ModState {
        SplitMix rng{0};
        std::uint64_t hash = 0xCBF29CE484222325ull;
        std::uint64_t count = 0;
    };
    const std::uint32_t M = cfg.modules;
    std::vector<ModState> st(M);
    std::atomic<std::uint32_t> errors{0};
    Simulation sim({cfg.partitions, cfg.threads});

    const SimTime quantum = SimTime::from_us(2);
    for (std::uint32_t i = 0; i < M; ++i) {
        st[i].rng = SplitMix{cfg.seed * 0x1234567ull + i};
        auto id = sim.add_module(i * cfg.partitions / M, [&, i](Context& ctx, const Message& msg) {
            ModState& s = st[i];
            s.hash = fnv_mix(s.hash, static_cast<std::uint64_t>(ctx.now().ps()));
            s.hash = fnv_mix(s.hash, msg.from);
            s.hash = fnv_mix(s.hash, msg.kind);
            s.hash = fnv_mix(s.hash, msg.a);
            s.hash = fnv_mix(s.hash, msg.b);
            ++s.count;
            for (std::uint32_t w = 0; w < cfg.work; ++w) s.hash = s.hash * 6364136223846793005ull + w;
            if (msg.kind != 0) return;  // decoy timers just fire
            const std::uint64_t r = s.rng.next();
            ModuleId target;
            switch (r % 4) {
                case 0: target = (i + 1) % M; break;
                case 1: target = (i + M - 1) % M; break;
                case 2: target = (i + M / 3) % M; break;
                default: target = i; break;
            }
            const SimTime delay = cfg.lookahead + SimTime::from_ps(quantum.ps() * static_cast<std::int64_t>((r >> 8) % 4));
            const Priority prio = static_cast<Priority>((r >> 16) % 3) - 1;
            if (!ctx.send(target, delay, Message{0, 0, msg.a, msg.b + 1, nullptr}, prio)) errors++;
            if ((r >> 20) % 5 == 0) {  // decoy timer, cancelled half the time
                auto h = ctx.schedule_self(SimTime::from_ps(cfg.lookahead.ps() * 3), Message{0, 1, msg.a, 0, nullptr});
                if (!h) errors++;
                else if (((r >> 24) & 1) && !ctx.cancel(*h)) errors++;
            }
        });
        if (!id || *id != i) errors++;
    }
    for (std::uint32_t i = 0; i < M; ++i) {
        for (std::uint32_t d : {1u, M - 1, M / 3}) {
            if (!sim.connect(i, (i + d) % M, cfg.lookahead)) errors++;
        }
    }
    for (std::uint32_t i = 0; i < M; ++i) {
        SplitMix r{cfg.seed + 1000 + i};
        for (std::uint32_t t = 0; t < cfg.tokens_per_module; ++t) {
            const SimTime at = SimTime::from_ps(quantum.ps() * static_cast<std::int64_t>(1 + r.next() % 4));
            if (!sim.post(i, at, Message{0, 0, static_cast<std::uint64_t>(i) * 1000 + t, 0, nullptr})) errors++;
        }
    }
    if (!sim.run_until(cfg.end)) errors++;

    RingResult res;
    res.hash = 0xCBF29CE484222325ull;
    for (std::uint32_t i = 0; i < M; ++i) {
        res.hash = fnv_mix(res.hash, i);
        res.hash = fnv_mix(res.hash, st[i].hash);
        res.hash = fnv_mix(res.hash, st[i].count);
    }
    res.events = sim.events_executed();
    res.windows = sim.windows_executed();
    res.errors = errors.load();
    return res;
}

}  // namespace netlab::kernel::testing
