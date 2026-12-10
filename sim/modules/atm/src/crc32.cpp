#include "netlab/atm/crc32.hpp"

#include <array>

namespace netlab::atm {

namespace {
// Reflected table for 0x04C11DB7 (reflected form 0xEDB88320), built once at compile time so no
// runtime initialisation order or shared mutable state is involved.
constexpr std::array<std::uint32_t, 256> make_table() {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1u) != 0u ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        t[i] = c;
    }
    return t;
}
constexpr std::array<std::uint32_t, 256> kTable = make_table();
}  // namespace

std::uint32_t crc32_update(std::uint32_t crc, std::span<const std::byte> data) {
    for (std::byte b : data) {
        crc = kTable[(crc ^ static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(b))) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

}  // namespace netlab::atm
