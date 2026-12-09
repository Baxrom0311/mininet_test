#pragma once
// Synthetic ring/ping-pong workload shared by the determinism tests and the benchmark.
// Tokens hop between modules (next, previous, a "chord" neighbour, or self) with delays
// quantised so that many events collide on the same timestamp (stress for tie-breaking).
// Each module folds every event it handles into a private hash; the final trace hash
// combines the per-module hashes in module-id order, so it is independent of how partitions
// are scheduled onto threads.
#include <atomic>
#include <cstdint>
#include <filesystem>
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
    std::uint64_t max_events_per_window = Config{}.max_events_per_window;
    bool strict_link_cancel = false;
    SimTime max_run_ahead = Config{}.max_run_ahead;  // window run-ahead cap (off by default)
    SimTime end = SimTime::from_ms(5);
    std::uint64_t seed = 1;
    SimTime lookahead = SimTime::from_us(10);
    std::uint32_t work = 0;  // extra per-event busy work (benchmark)
    bool hetero_lookahead = false;  // per-link lookahead = lookahead * (1 + (7i + 13j) % 5)
    bool cancel_tokens = false;     // hold some token handles and cancel them later (remote cancellation)
    bool trace = false;             // enable the kernel event trace (hash; file if trace_file is set)
    std::filesystem::path trace_file;
};

inline SimTime ring_link_lookahead(const RingConfig& cfg, std::uint32_t i, std::uint32_t j) {
    if (!cfg.hetero_lookahead) return cfg.lookahead;
    return SimTime::from_ps(cfg.lookahead.ps() * static_cast<std::int64_t>(1 + (i * 7u + j * 13u) % 5));
}

struct RingResult {
    std::uint64_t hash = 0;
    std::uint64_t events = 0;
    std::uint64_t windows = 0;
    std::uint32_t errors = 0;  // unexpected API failures inside handlers
    std::uint64_t trace_hash = 0;
    std::uint64_t trace_events = 0;
    std::uint64_t remote_cancels = 0;
    std::uint64_t cancel_failures = 0;
    std::uint64_t cancels = 0;  // successful token cancellations (any partition)
    std::int64_t run_ahead_ps = 0;  // Simulation::observed_run_ahead()
};

inline RingResult run_ring(const RingConfig& cfg) {
    struct alignas(64) ModState {
        SplitMix rng{0};
        std::uint64_t hash = 0xCBF29CE484222325ull;
        std::uint64_t count = 0;
        std::uint64_t cancels = 0;
        EventHandle held{};
        SimTime held_time{}, held_la{};
        bool holding = false;
    };
    const std::uint32_t M = cfg.modules;
    std::vector<ModState> st(M);
    std::atomic<std::uint32_t> errors{0};
    Simulation sim({cfg.partitions, cfg.threads, cfg.max_events_per_window, cfg.strict_link_cancel, cfg.max_run_ahead});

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
            if (msg.kind == 2) {  // cancellation timer: cancel the held token if the lookahead rule allows it
                if (s.holding) {
                    s.holding = false;
                    if (ctx.now() + s.held_la <= s.held_time) {
                        s.hash = fnv_mix(s.hash, ctx.pending(s.held) ? 1u : 0u);
                        const bool c = ctx.cancel(s.held);
                        s.hash = fnv_mix(s.hash, c ? 3u : 2u);
                        s.hash = fnv_mix(s.hash, ctx.pending(s.held) ? 1u : 0u);
                        if (c) {  // replacement token so the population stays constant
                            ++s.cancels;
                            const std::uint64_t r2 = s.rng.next();
                            const ModuleId t2 = (i + 1 + static_cast<std::uint32_t>(r2 % 2)) % M;
                            const SimTime la2 = ring_link_lookahead(cfg, i, t2);
                            if (!ctx.send(t2, la2 + SimTime::from_ps(quantum.ps() * static_cast<std::int64_t>((r2 >> 8) % 4)),
                                          Message{0, 0, msg.a, msg.b + 1, nullptr}))
                                errors++;
                        }
                    }
                }
                return;
            }
            if (msg.kind != 0) return;  // decoy timers just fire
            const std::uint64_t r = s.rng.next();
            ModuleId target;
            switch (r % 4) {
                case 0: target = (i + 1) % M; break;
                case 1: target = (i + M - 1) % M; break;
                case 2: target = (i + M / 3) % M; break;
                default: target = i; break;
            }
            const SimTime la = ring_link_lookahead(cfg, i, target);
            const SimTime delay = la + SimTime::from_ps(quantum.ps() * static_cast<std::int64_t>((r >> 8) % 4));
            const Priority prio = static_cast<Priority>((r >> 16) % 3) - 1;
            auto sent = ctx.send(target, delay, Message{0, 0, msg.a, msg.b + 1, nullptr}, prio);
            if (!sent) errors++;
            else if (cfg.cancel_tokens && !s.holding && target != i && (r >> 28) % 3 == 0) {
                s.holding = true;
                s.held = *sent;
                s.held_time = ctx.now() + delay;
                s.held_la = la;
                if (!ctx.schedule_self(SimTime::from_ps(quantum.ps() * static_cast<std::int64_t>((r >> 32) % 6)), Message{0, 2, msg.a, 0, nullptr}))
                    errors++;
            }
            if ((r >> 20) % 5 == 0) {  // decoy timer, cancelled half the time
                auto h = ctx.schedule_self(SimTime::from_ps(cfg.lookahead.ps() * 3), Message{0, 1, msg.a, 0, nullptr});
                if (!h) errors++;
                else if (((r >> 24) & 1) && !ctx.cancel(*h)) errors++;
            }
        });
        if (!id || *id != i) errors++;
    }
    for (std::uint32_t i = 0; i < M; ++i) {
        for (std::uint32_t d : {1u, 2u, M - 1, M / 3}) {
            const ModuleId j = (i + d) % M;
            if (!sim.connect(i, j, ring_link_lookahead(cfg, i, j))) errors++;
        }
    }
    for (std::uint32_t i = 0; i < M; ++i) {
        SplitMix r{cfg.seed + 1000 + i};
        for (std::uint32_t t = 0; t < cfg.tokens_per_module; ++t) {
            const SimTime at = SimTime::from_ps(quantum.ps() * static_cast<std::int64_t>(1 + r.next() % 4));
            if (!sim.post(i, at, Message{0, 0, static_cast<std::uint64_t>(i) * 1000 + t, 0, nullptr})) errors++;
        }
    }
    if (cfg.trace && !sim.set_trace(TraceConfig{cfg.trace_file, SimTime{}, SimTime::max()})) errors++;
    if (!sim.run_until(cfg.end)) errors++;

    RingResult res;
    if (cfg.trace) {
        res.trace_hash = sim.trace_hash();
        res.trace_events = sim.trace_events();
        if (!sim.close_trace()) errors++;
    }
    res.remote_cancels = sim.remote_cancels();
    res.cancel_failures = sim.remote_cancel_failures();
    res.hash = 0xCBF29CE484222325ull;
    for (std::uint32_t i = 0; i < M; ++i) {
        res.hash = fnv_mix(res.hash, i);
        res.hash = fnv_mix(res.hash, st[i].hash);
        res.hash = fnv_mix(res.hash, st[i].count);
        res.cancels += st[i].cancels;
    }
    res.events = sim.events_executed();
    res.windows = sim.windows_executed();
    res.run_ahead_ps = sim.observed_run_ahead().ps();
    res.errors = errors.load();
    return res;
}

}  // namespace netlab::kernel::testing
