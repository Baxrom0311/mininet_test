#pragma once
// Shared types for the results module: error type, schema constants, CRC32.
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>

namespace netlab::results {

static_assert(std::endian::native == std::endian::little,
              "results on-disk format is little-endian; add byte swapping for big-endian hosts");

enum class Errc {
    io,
    not_found,
    bad_magic,
    bad_version,
    corrupt,
    truncated,
    invalid_argument,
};

struct Error {
    Errc code = Errc::io;
    std::string message;
};

template <class T>
using Result = std::expected<T, Error>;

inline constexpr std::uint32_t kSchemaVersion = 1;

// CRC-32 (IEEE 802.3, reflected, poly 0xEDB88320). `seed` allows incremental use:
// crc32(b, crc32(a)) == crc32(a ++ b).
std::uint32_t crc32(std::span<const std::byte> data, std::uint32_t seed = 0) noexcept;

// Maps (owner, name) to a file-system-safe base name "<owner>@<name>" with
// non [A-Za-z0-9_.-] bytes percent-escaped. Injective.
std::string escape_file_name(const std::string& owner, const std::string& name);

}  // namespace netlab::results
