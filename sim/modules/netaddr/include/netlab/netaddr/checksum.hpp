#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace netlab::netaddr {

// RFC 1071 Internet checksum: ones' complement of the ones' complement sum of 16-bit big-endian
// words; an odd trailing byte is padded with a zero low byte. Streaming so a pseudo-header and the
// segment can be fed in pieces (odd-length pieces are handled correctly).
class InternetChecksum {
public:
    constexpr InternetChecksum() = default;

    constexpr InternetChecksum& add(std::span<const std::byte> data) {
        for (auto b : data) add_byte(static_cast<std::uint8_t>(b));
        return *this;
    }
    constexpr InternetChecksum& add_u8(std::uint8_t v) { add_byte(v); return *this; }
    constexpr InternetChecksum& add_u16(std::uint16_t v) {
        add_byte(static_cast<std::uint8_t>(v >> 8));
        add_byte(static_cast<std::uint8_t>(v));
        return *this;
    }
    constexpr InternetChecksum& add_u32(std::uint32_t v) {
        add_u16(static_cast<std::uint16_t>(v >> 16));
        return add_u16(static_cast<std::uint16_t>(v));
    }
    template <std::size_t N>
    constexpr InternetChecksum& add_bytes(const std::array<std::uint8_t, N>& a) {
        for (auto b : a) add_byte(b);
        return *this;
    }

    // The value to store in a checksum field (already complemented, host order).
    constexpr std::uint16_t finish() const {
        std::uint32_t s = sum_;
        if (odd_) s += static_cast<std::uint32_t>(pending_) << 8;
        while (s >> 16) s = (s & 0xffffu) + (s >> 16);
        return static_cast<std::uint16_t>(~s & 0xffffu);
    }
    // True when data that already contains its checksum field sums to all ones.
    constexpr bool verifies() const { return finish() == 0; }

private:
    constexpr void add_byte(std::uint8_t b) {
        if (odd_) {
            sum_ += (static_cast<std::uint32_t>(pending_) << 8) | b;
            odd_ = false;
        } else {
            pending_ = b;
            odd_ = true;
        }
    }
    std::uint32_t sum_ = 0;
    std::uint8_t pending_ = 0;
    bool odd_ = false;
};

constexpr std::uint16_t internet_checksum(std::span<const std::byte> data) {
    return InternetChecksum{}.add(data).finish();
}

// CRC-32 as used by Ethernet (IEEE 802.3 FCS), zlib and PNG: reflected polynomial 0xEDB88320,
// initial value 0xFFFFFFFF, final XOR 0xFFFFFFFF. The FCS is transmitted least significant byte first.
class Crc32 {
public:
    constexpr Crc32() = default;
    constexpr Crc32& update(std::span<const std::byte> data) {
        for (auto b : data) state_ = table()[(state_ ^ static_cast<std::uint8_t>(b)) & 0xffu] ^ (state_ >> 8);
        return *this;
    }
    constexpr Crc32& update_u8(std::uint8_t b) {
        state_ = table()[(state_ ^ b) & 0xffu] ^ (state_ >> 8);
        return *this;
    }
    constexpr std::uint32_t value() const { return state_ ^ 0xffffffffu; }

    static constexpr const std::array<std::uint32_t, 256>& table() {
        static constexpr std::array<std::uint32_t, 256> t = [] {
            std::array<std::uint32_t, 256> out{};
            for (std::uint32_t i = 0; i < 256; ++i) {
                std::uint32_t c = i;
                for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
                out[i] = c;
            }
            return out;
        }();
        return t;
    }

private:
    std::uint32_t state_ = 0xffffffffu;
};

constexpr std::uint32_t crc32_ieee(std::span<const std::byte> data) { return Crc32{}.update(data).value(); }

// Ethernet FCS byte order helpers: the 32-bit CRC is sent least-significant byte first.
constexpr std::array<std::uint8_t, 4> fcs_bytes(std::uint32_t crc) {
    return {static_cast<std::uint8_t>(crc), static_cast<std::uint8_t>(crc >> 8), static_cast<std::uint8_t>(crc >> 16),
            static_cast<std::uint8_t>(crc >> 24)};
}
// The CRC of a frame followed by its correct FCS is this constant (the "residue" check).
inline constexpr std::uint32_t crc32_residue = 0x2144DF1Cu;

}  // namespace netlab::netaddr
