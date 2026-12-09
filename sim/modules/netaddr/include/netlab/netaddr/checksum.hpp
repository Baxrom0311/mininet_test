#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace netlab::netaddr {

// RFC 1071 Internet checksum: ones' complement of the ones' complement sum of 16-bit
// big-endian words; an odd trailing byte is padded with zero. Data may be fed in any number
// of pieces of any length (an odd piece carries its half word into the next one).
class InternetChecksum {
public:
    constexpr void add_byte(std::uint8_t b) {
        sum_ += odd_ ? static_cast<std::uint32_t>(b) : (static_cast<std::uint32_t>(b) << 8);
        odd_ = !odd_;
    }
    constexpr void add(std::span<const std::byte> data) {
        for (std::byte b : data) add_byte(std::to_integer<std::uint8_t>(b));
    }
    constexpr void add_u8(std::uint8_t v) { add_byte(v); }
    constexpr void add_u16(std::uint16_t v) {
        add_byte(static_cast<std::uint8_t>(v >> 8));
        add_byte(static_cast<std::uint8_t>(v & 0xFF));
    }
    constexpr void add_u32(std::uint32_t v) {
        add_u16(static_cast<std::uint16_t>(v >> 16));
        add_u16(static_cast<std::uint16_t>(v & 0xFFFF));
    }
    // Folded ones' complement sum (the value to store in a checksum field).
    constexpr std::uint16_t finish() const {
        std::uint64_t s = sum_;
        while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
        return static_cast<std::uint16_t>(~s & 0xFFFF);
    }

private:
    std::uint64_t sum_ = 0;
    bool odd_ = false;
};

constexpr std::uint16_t internet_checksum(std::span<const std::byte> data) {
    InternetChecksum c;
    c.add(data);
    return c.finish();
}
// True when data that includes its own checksum field sums to all ones.
constexpr bool internet_checksum_valid(std::span<const std::byte> data) { return internet_checksum(data) == 0; }

// CRC-32 as used by Ethernet (IEEE 802.3), zlib and PNG: reflected polynomial 0xEDB88320,
// initial value and final XOR 0xFFFFFFFF.
class Crc32 {
public:
    constexpr void add(std::span<const std::byte> data) {
        for (std::byte b : data) {
            crc_ = table()[(crc_ ^ std::to_integer<std::uint8_t>(b)) & 0xFF] ^ (crc_ >> 8);
        }
    }
    constexpr void add_byte(std::uint8_t b) { crc_ = table()[(crc_ ^ b) & 0xFF] ^ (crc_ >> 8); }
    constexpr std::uint32_t value() const { return ~crc_; }

private:
    static constexpr std::array<std::uint32_t, 256> make_table() {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }
    static constexpr const std::array<std::uint32_t, 256>& table() {
        static constexpr std::array<std::uint32_t, 256> t = make_table();
        return t;
    }
    std::uint32_t crc_ = 0xFFFFFFFFu;
};

constexpr std::uint32_t crc32_ieee(std::span<const std::byte> data) {
    Crc32 c;
    c.add(data);
    return c.value();
}

// Ethernet frame check sequence over destination..payload (no preamble), transmitted least
// significant byte first.
constexpr std::array<std::byte, 4> ethernet_fcs(std::span<const std::byte> frame_without_fcs) {
    const std::uint32_t v = crc32_ieee(frame_without_fcs);
    return {std::byte{static_cast<std::uint8_t>(v & 0xFF)}, std::byte{static_cast<std::uint8_t>((v >> 8) & 0xFF)},
            std::byte{static_cast<std::uint8_t>((v >> 16) & 0xFF)}, std::byte{static_cast<std::uint8_t>(v >> 24)}};
}
// Validates a frame whose last four bytes are the FCS.
constexpr bool ethernet_fcs_valid(std::span<const std::byte> frame_with_fcs) {
    if (frame_with_fcs.size() < 4) return false;
    const auto body = frame_with_fcs.first(frame_with_fcs.size() - 4);
    const auto want = ethernet_fcs(body);
    const auto got = frame_with_fcs.last(4);
    for (std::size_t i = 0; i < 4; ++i) {
        if (want[i] != got[i]) return false;
    }
    return true;
}

}  // namespace netlab::netaddr
