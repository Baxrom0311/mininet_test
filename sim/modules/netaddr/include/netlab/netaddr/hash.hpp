#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace netlab::netaddr {

// Platform-independent 64-bit hash: FNV-1a over an explicit byte sequence followed by the
// SplitMix64 finaliser. It hashes bytes the caller feeds in a defined order, never object
// memory, so the result is identical on every compiler, architecture and endianness.
// Not std::hash: std::hash is unspecified and may differ between standard libraries.
class StableHash {
public:
    constexpr StableHash() = default;
    constexpr explicit StableHash(std::uint8_t domain_tag) { byte(domain_tag); }

    constexpr StableHash& byte(std::uint8_t b) {
        h_ ^= b;
        h_ *= 0x100000001b3ULL;
        return *this;
    }
    constexpr StableHash& u16(std::uint16_t v) {
        return byte(static_cast<std::uint8_t>(v >> 8)).byte(static_cast<std::uint8_t>(v & 0xFF));
    }
    constexpr StableHash& u32(std::uint32_t v) {
        return u16(static_cast<std::uint16_t>(v >> 16)).u16(static_cast<std::uint16_t>(v & 0xFFFF));
    }
    constexpr StableHash& u64(std::uint64_t v) {
        return u32(static_cast<std::uint32_t>(v >> 32)).u32(static_cast<std::uint32_t>(v & 0xFFFFFFFFu));
    }
    template <std::size_t N>
    constexpr StableHash& bytes(const std::array<std::uint8_t, N>& a) {
        for (auto b : a) byte(b);
        return *this;
    }
    constexpr std::uint64_t finish() const {
        std::uint64_t z = h_;
        z ^= z >> 30;
        z *= 0xbf58476d1ce4e5b9ULL;
        z ^= z >> 27;
        z *= 0x94d049bb133111ebULL;
        z ^= z >> 31;
        return z;
    }

private:
    std::uint64_t h_ = 0xcbf29ce484222325ULL;
};

// Hasher usable with std::unordered_* when deterministic hashing is required. Note that
// iteration order of unordered containers still depends on the implementation; anything that
// affects results must iterate ordered containers or sort first.
template <class T>
struct StableHasher {
    constexpr std::size_t operator()(const T& t) const noexcept {
        return static_cast<std::size_t>(t.stable_hash());
    }
};

}  // namespace netlab::netaddr
