#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

namespace netlab::netaddr {

// Stable, platform-independent 64-bit hash: FNV-1a over a defined byte sequence followed by a
// 64-bit finaliser (the splitmix64 mixer). Never changes between builds, compilers or endiannesses,
// unlike std::hash, so containers keyed on it iterate identically everywhere.
class StableHasher {
public:
    static constexpr std::uint64_t offset_basis = 0xcbf29ce484222325ULL;
    static constexpr std::uint64_t prime = 0x100000001b3ULL;

    constexpr StableHasher() = default;
    constexpr explicit StableHasher(std::uint64_t seed) : h_(offset_basis ^ seed) {}

    constexpr StableHasher& add_byte(std::uint8_t b) {
        h_ ^= b;
        h_ *= prime;
        return *this;
    }
    // Multi-byte integers are fed most-significant byte first (network order).
    constexpr StableHasher& add_u16(std::uint16_t v) {
        return add_byte(static_cast<std::uint8_t>(v >> 8)).add_byte(static_cast<std::uint8_t>(v));
    }
    constexpr StableHasher& add_u32(std::uint32_t v) {
        return add_u16(static_cast<std::uint16_t>(v >> 16)).add_u16(static_cast<std::uint16_t>(v));
    }
    constexpr StableHasher& add_u64(std::uint64_t v) {
        return add_u32(static_cast<std::uint32_t>(v >> 32)).add_u32(static_cast<std::uint32_t>(v));
    }
    constexpr StableHasher& add_bytes(std::span<const std::uint8_t> bytes) {
        for (auto b : bytes) add_byte(b);
        return *this;
    }

    constexpr std::uint64_t finish() const {
        std::uint64_t z = h_;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

private:
    std::uint64_t h_ = offset_basis;
};

// Functor for std::unordered_* and friends. Requires a constexpr-friendly `hash_value(const T&)`
// found by ADL (every netaddr value type provides one).
template <class T>
struct StableHash {
    std::size_t operator()(const T& v) const noexcept { return static_cast<std::size_t>(hash_value(v)); }
};

}  // namespace netlab::netaddr
