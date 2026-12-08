#pragma once
// Deterministic random number generation: xoshiro256** seeded via splitmix64.
// All integer outputs are bit-exact on every platform. Nothing here touches
// the standard library's random facilities.
#include <array>
#include <cstdint>

namespace netlab::rng {

// splitmix64 step: advances `state` and returns the next output.
[[nodiscard]] std::uint64_t splitmix64_next(std::uint64_t& state) noexcept;
// Stateless splitmix64 finalizer (strong 64-bit mixer).
[[nodiscard]] std::uint64_t mix64(std::uint64_t x) noexcept;

// High 64 bits of a*b (portable, no __int128 required).
[[nodiscard]] std::uint64_t mul_hi64(std::uint64_t a, std::uint64_t b) noexcept;

class Rng {
public:
    using result_type = std::uint64_t;
    static constexpr result_type min() noexcept { return 0; }
    static constexpr result_type max() noexcept { return ~result_type{0}; }

    // Default: same as Rng(0).
    Rng() noexcept;
    // Seed a single generator from a 64-bit value via splitmix64.
    explicit Rng(std::uint64_t seed) noexcept;
    // Independent, reproducible stream derived from (seed, stream_id, substream).
    // Distinct triples give statistically independent streams; the result does not
    // depend on creation order or on any other stream.
    Rng(std::uint64_t seed, std::uint64_t stream_id, std::uint64_t substream = 0) noexcept;
    // Build from raw state (an all-zero state is replaced by Rng(0)'s state).
    static Rng from_state(const std::array<std::uint64_t, 4>& s) noexcept;

    [[nodiscard]] std::uint64_t next_u64() noexcept;
    std::uint64_t operator()() noexcept { return next_u64(); }

    // Uniform in [0,1) with 53 random bits.
    [[nodiscard]] double uniform01() noexcept;
    // Uniform in (0,1]; safe argument for log().
    [[nodiscard]] double uniform_open() noexcept;
    // Uniform integer in [0, bound), unbiased (Lemire). bound==0 returns 0.
    [[nodiscard]] std::uint64_t below(std::uint64_t bound) noexcept;
    // Uniform integer in [lo, hi] inclusive. If hi <= lo returns lo.
    [[nodiscard]] std::int64_t uniform_int(std::int64_t lo, std::int64_t hi) noexcept;

    // Jump ahead 2^128 outputs (xoshiro256** jump polynomial).
    void jump() noexcept;

    [[nodiscard]] const std::array<std::uint64_t, 4>& state() const noexcept { return s_; }

private:
    std::array<std::uint64_t, 4> s_{};
};

}  // namespace netlab::rng
