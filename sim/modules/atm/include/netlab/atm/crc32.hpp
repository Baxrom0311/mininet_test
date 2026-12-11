#pragma once
// CRC-32 as AAL5 uses it (ITU-T I.363.5): the generator polynomial
//   x^32+x^26+x^23+x^22+x^16+x^12+x^11+x^10+x^8+x^7+x^5+x^4+x^2+x+1  (0x04C11DB7)
// with an all-ones initial remainder and a complemented result - bit for bit the same function
// as the IEEE 802.3 frame check sequence, so the published check value 0xCBF43926 over the nine
// octets "123456789" pins this implementation.
#include <cstddef>
#include <cstdint>
#include <span>

namespace netlab::atm {

inline constexpr std::uint32_t kCrc32Init = 0xFFFFFFFFu;

// Feeds `data` into a running CRC. `crc` is the running value, which starts at kCrc32Init and is
// complemented once at the end by crc32_final().
std::uint32_t crc32_update(std::uint32_t crc, std::span<const std::byte> data);
inline std::uint32_t crc32_final(std::uint32_t crc) { return ~crc; }

// One-shot CRC-32 of `data`.
inline std::uint32_t crc32(std::span<const std::byte> data) {
    return crc32_final(crc32_update(kCrc32Init, data));
}

}  // namespace netlab::atm
