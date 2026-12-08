#pragma once
// On-disk layout constants. Normative description: sim/docs/results.md. All integers little-endian.
#include <array>
#include <cstddef>
#include <cstdint>

namespace netlab::results::fmt {

inline constexpr std::array<char, 8> kMetaMagic{'N', 'L', 'R', 'M', 'E', 'T', 'A', '\0'};
inline constexpr std::array<char, 8> kScalarMagic{'N', 'L', 'R', 'S', 'C', 'A', 'L', '\0'};
inline constexpr std::array<char, 8> kVectorMagic{'N', 'L', 'R', 'V', 'E', 'C', '\0', '\0'};

inline constexpr std::size_t kMetaSize = 48;
inline constexpr std::size_t kScalarHeaderSize = 16;
inline constexpr std::size_t kScalarRecordHeader = 8;  // u32 payload_len + u32 crc
inline constexpr std::size_t kVectorHeaderSize = 512;
inline constexpr std::size_t kVectorNameArea = 480;    // owner + name bytes must fit here
inline constexpr std::size_t kChunkHeaderSize = 16;
inline constexpr std::uint32_t kChunkMagic = 0x4B4E4843U;  // "CHNK" little-endian
inline constexpr std::uint32_t kDefaultChunkCapacity = 65536;
inline constexpr std::uint32_t kMaxChunkCapacity = 1U << 24;

enum class ScalarKind : std::uint8_t { f64 = 0, i64 = 1, summary = 2, histogram = 3 };

}  // namespace netlab::results::fmt
