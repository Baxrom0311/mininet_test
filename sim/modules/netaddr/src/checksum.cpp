#include "netlab/netaddr/checksum.hpp"

namespace netlab::netaddr {
namespace {

// CRC-32 check value from the CRC catalogue (input "123456789").
constexpr std::array<std::byte, 9> k_check = {std::byte{'1'}, std::byte{'2'}, std::byte{'3'}, std::byte{'4'},
                                              std::byte{'5'}, std::byte{'6'}, std::byte{'7'}, std::byte{'8'},
                                              std::byte{'9'}};
static_assert(crc32_ieee(std::span<const std::byte>{k_check}) == 0xCBF43926u);
static_assert(crc32_ieee(std::span<const std::byte>{}) == 0);

// Ones' complement sum of 0x0001 0xf203 0xf4f5 0xf6f7 (RFC 1071 section 3 example) is 0xddf2;
// the checksum is its complement.
constexpr std::array<std::byte, 8> k_rfc1071 = {std::byte{0x00}, std::byte{0x01}, std::byte{0xf2}, std::byte{0x03},
                                                std::byte{0xf4}, std::byte{0xf5}, std::byte{0xf6}, std::byte{0xf7}};
static_assert(internet_checksum(std::span<const std::byte>{k_rfc1071}) == static_cast<std::uint16_t>(~0xddf2u));

}  // namespace
}  // namespace netlab::netaddr
