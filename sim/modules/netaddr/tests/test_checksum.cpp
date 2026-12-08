#include <catch2/catch_test_macros.hpp>
#include <string_view>
#include <vector>

#include "netlab/netaddr/checksum.hpp"

using namespace netlab::netaddr;

namespace {
std::vector<std::byte> bytes(std::initializer_list<unsigned> v) {
    std::vector<std::byte> b;
    for (auto x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}
std::vector<std::byte> ascii(std::string_view s) {
    std::vector<std::byte> b;
    for (char c : s) b.push_back(static_cast<std::byte>(c));
    return b;
}
}  // namespace

TEST_CASE("internet checksum: RFC 1071 worked example") {
    // RFC 1071 section 3: bytes 00 01 f2 03 f4 f5 f6 f7 -> sum ddf2 -> checksum 220d.
    auto d = bytes({0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7});
    CHECK(internet_checksum(d) == 0x220d);
    // Storing the checksum in the data makes it verify (sum to 0xffff -> complement 0).
    auto with = d;
    with.push_back(std::byte{0x22});
    with.push_back(std::byte{0x0d});
    CHECK(internet_checksum(with) == 0);
    CHECK(InternetChecksum{}.add(with).verifies());
}

TEST_CASE("internet checksum: classic IPv4 header example") {
    // 20-byte header with checksum field zeroed; expected 0xb861 (widely published example).
    auto h = bytes({0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11, 0x00, 0x00, 0xc0, 0xa8, 0x00, 0x01, 0xc0, 0xa8,
                    0x00, 0xc7});
    CHECK(internet_checksum(h) == 0xb861);
}

TEST_CASE("internet checksum: odd lengths and chunking are equivalent") {
    auto d = ascii("abcdefghijk");  // 11 bytes
    auto whole = internet_checksum(d);
    // Split at every position, feeding two pieces (odd-length first pieces included).
    for (std::size_t k = 0; k <= d.size(); ++k) {
        InternetChecksum c;
        c.add(std::span(d).first(k));
        c.add(std::span(d).subspan(k));
        CHECK(c.finish() == whole);
    }
    // Odd final byte is padded on the right with zero: "a" == {'a', 0}.
    CHECK(internet_checksum(ascii("a")) == internet_checksum(bytes({'a', 0})));
    // add_u16/u32 equal the byte forms.
    CHECK(InternetChecksum{}.add_u32(0xc0a80001u).finish() == internet_checksum(bytes({0xc0, 0xa8, 0x00, 0x01})));
    CHECK(InternetChecksum{}.add_u16(0x1234).add_u8(0x56).finish() == internet_checksum(bytes({0x12, 0x34, 0x56})));
    // Empty input -> 0xffff.
    CHECK(internet_checksum({}) == 0xffff);
    static_assert(InternetChecksum{}.add_u16(0xffff).finish() == 0);
}

TEST_CASE("crc32: known answers") {
    CHECK(crc32_ieee({}) == 0x00000000u);
    CHECK(crc32_ieee(ascii("a")) == 0xe8b7be43u);
    CHECK(crc32_ieee(ascii("123456789")) == 0xcbf43926u);  // the standard CRC-32 check value
    CHECK(crc32_ieee(ascii("The quick brown fox jumps over the lazy dog")) == 0x414fa339u);
    // Streaming equals one-shot.
    Crc32 c;
    c.update(ascii("1234"));
    c.update(ascii("56789"));
    CHECK(c.value() == 0xcbf43926u);
    Crc32 c2;
    for (char ch : std::string_view("123456789")) c2.update_u8(static_cast<std::uint8_t>(ch));
    CHECK(c2.value() == 0xcbf43926u);
}

TEST_CASE("crc32: Ethernet FCS residue") {
    auto frame = ascii("123456789");
    auto crc = crc32_ieee(frame);
    CHECK(fcs_bytes(crc) == std::array<std::uint8_t, 4>{0x26, 0x39, 0xf4, 0xcb});  // LSB first
    for (auto b : fcs_bytes(crc)) frame.push_back(static_cast<std::byte>(b));
    CHECK(crc32_ieee(frame) == crc32_residue);
    frame[3] ^= std::byte{1};
    CHECK(crc32_ieee(frame) != crc32_residue);
}
