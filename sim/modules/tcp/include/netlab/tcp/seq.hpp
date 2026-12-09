#pragma once
// 32-bit sequence-number arithmetic, modulo 2^32: a < b iff 0 < (b - a) < 2^31 (unsigned),
// which is what every sequence test of the model does (sim/docs/spec-tcp.md section 2).
#include <cstdint>

namespace netlab::tcp {

using Seq = std::uint32_t;

constexpr bool seq_lt(Seq a, Seq b) {
    const std::uint32_t d = b - a;
    return d != 0 && d < 0x8000'0000u;
}
constexpr bool seq_gt(Seq a, Seq b) { return seq_lt(b, a); }
constexpr bool seq_leq(Seq a, Seq b) { return a == b || seq_lt(a, b); }
constexpr bool seq_geq(Seq a, Seq b) { return a == b || seq_lt(b, a); }
// Distance b -> a; only meaningful when a is at or ahead of b (the model's usage).
constexpr std::uint32_t seq_len(Seq a, Seq b) { return a - b; }
constexpr Seq seq_min(Seq a, Seq b) { return seq_lt(a, b) ? a : b; }
constexpr Seq seq_max(Seq a, Seq b) { return seq_lt(a, b) ? b : a; }

}  // namespace netlab::tcp
