#include "netlab/rng/generator.hpp"

namespace netlab::rng {

namespace {
constexpr std::uint64_t rotl(std::uint64_t x, int k) noexcept { return (x << k) | (x >> (64 - k)); }
constexpr std::uint64_t kGolden = 0x9E3779B97F4A7C15ULL;
}  // namespace

std::uint64_t mix64(std::uint64_t z) noexcept {
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

std::uint64_t splitmix64_next(std::uint64_t& state) noexcept {
    state += kGolden;
    return mix64(state);
}

std::uint64_t mul_hi64(std::uint64_t a, std::uint64_t b) noexcept {
    const std::uint64_t a_lo = a & 0xFFFFFFFFULL, a_hi = a >> 32;
    const std::uint64_t b_lo = b & 0xFFFFFFFFULL, b_hi = b >> 32;
    const std::uint64_t p0 = a_lo * b_lo, p1 = a_lo * b_hi, p2 = a_hi * b_lo, p3 = a_hi * b_hi;
    const std::uint64_t mid = (p0 >> 32) + (p1 & 0xFFFFFFFFULL) + (p2 & 0xFFFFFFFFULL);
    return p3 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);
}

Rng::Rng() noexcept : Rng(0) {}

Rng::Rng(std::uint64_t seed) noexcept {
    std::uint64_t sm = seed;
    for (auto& w : s_) w = splitmix64_next(sm);
}

Rng::Rng(std::uint64_t seed, std::uint64_t stream_id, std::uint64_t substream) noexcept {
    // Hash-chain the three coordinates through the splitmix finalizer, with
    // distinct additive constants so coordinate permutations do not collide.
    std::uint64_t h = mix64(seed + kGolden);
    h = mix64(h ^ mix64(stream_id + 2 * kGolden));
    h = mix64(h ^ mix64(substream + 3 * kGolden));
    std::uint64_t sm = h;
    for (auto& w : s_) w = splitmix64_next(sm);
}

Rng Rng::from_state(const std::array<std::uint64_t, 4>& s) noexcept {
    Rng r(0);
    if ((s[0] | s[1] | s[2] | s[3]) != 0) r.s_ = s;
    return r;
}

std::uint64_t Rng::next_u64() noexcept {
    const std::uint64_t result = rotl(s_[1] * 5, 7) * 9;
    const std::uint64_t t = s_[1] << 17;
    s_[2] ^= s_[0];
    s_[3] ^= s_[1];
    s_[1] ^= s_[2];
    s_[0] ^= s_[3];
    s_[2] ^= t;
    s_[3] = rotl(s_[3], 45);
    return result;
}

double Rng::uniform01() noexcept {
    return static_cast<double>(next_u64() >> 11) * 0x1.0p-53;
}

double Rng::uniform_open() noexcept {
    return static_cast<double>((next_u64() >> 11) + 1) * 0x1.0p-53;
}

std::uint64_t Rng::below(std::uint64_t bound) noexcept {
    if (bound == 0) return 0;
    // Lemire's nearly-divisionless unbiased bounded integer.
    std::uint64_t x = next_u64();
    std::uint64_t lo = x * bound;
    std::uint64_t hi = mul_hi64(x, bound);
    if (lo < bound) {
        const std::uint64_t threshold = (0 - bound) % bound;
        while (lo < threshold) {
            x = next_u64();
            lo = x * bound;
            hi = mul_hi64(x, bound);
        }
    }
    return hi;
}

std::int64_t Rng::uniform_int(std::int64_t lo, std::int64_t hi) noexcept {
    if (hi <= lo) return lo;
    const std::uint64_t span = static_cast<std::uint64_t>(hi) - static_cast<std::uint64_t>(lo);
    if (span == ~std::uint64_t{0}) return static_cast<std::int64_t>(next_u64());
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(lo) + below(span + 1));
}

void Rng::jump() noexcept {
    static constexpr std::uint64_t kJump[] = {0x180ec6d33cfd0abaULL, 0xd5a61266f0c9392cULL,
                                              0xa9582618e03fc9aaULL, 0x39abdc4529b1661cULL};
    std::uint64_t s0 = 0, s1 = 0, s2 = 0, s3 = 0;
    for (std::uint64_t j : kJump) {
        for (int b = 0; b < 64; ++b) {
            if (j & (std::uint64_t{1} << b)) {
                s0 ^= s_[0]; s1 ^= s_[1]; s2 ^= s_[2]; s3 ^= s_[3];
            }
            (void)next_u64();
        }
    }
    s_ = {s0, s1, s2, s3};
}

}  // namespace netlab::rng
