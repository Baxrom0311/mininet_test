// Known answers: RFC 1071 section 3 worked example; CRC catalogue check value for CRC-32/ISO-HDLC
// ("123456789" -> 0xCBF43926); the remaining CRC and checksum values were computed independently
// with Python (zlib.crc32 and a straightforward ones'-complement sum).
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <vector>

#include "netlab/netaddr/checksum.hpp"

using namespace netlab::netaddr;

namespace {
std::vector<std::byte> bytes_of(std::initializer_list<unsigned> v) {
    std::vector<std::byte> out;
    for (unsigned x : v) out.push_back(std::byte{static_cast<std::uint8_t>(x)});
    return out;
}
std::vector<std::byte> ascii(const char* s) {
    std::vector<std::byte> out;
    for (; *s; ++s) out.push_back(std::byte{static_cast<std::uint8_t>(*s)});
    return out;
}
std::span<const std::byte> sp(const std::vector<std::byte>& v) { return std::span<const std::byte>{v}; }

struct Rng {
    std::uint64_t s;
    std::uint64_t next() {
        std::uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
};
}  // namespace

TEST_CASE("internet checksum: RFC 1071 worked example") {
    // Words 0001 f203 f4f5 f6f7: ones' complement sum ddf2, checksum = ~ddf2 = 220d.
    const auto data = bytes_of({0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7});
    CHECK(internet_checksum(sp(data)) == 0x220d);
    constexpr std::array<std::byte, 8> k = {std::byte{0x00}, std::byte{0x01}, std::byte{0xf2}, std::byte{0x03},
                                            std::byte{0xf4}, std::byte{0xf5}, std::byte{0xf6}, std::byte{0xf7}};
    static_assert(internet_checksum(std::span<const std::byte>{k}) == 0x220d);
}

TEST_CASE("internet checksum: edge cases") {
    CHECK(internet_checksum({}) == 0xFFFF);
    CHECK(internet_checksum(sp(bytes_of({0, 0, 0, 0}))) == 0xFFFF);
    CHECK(internet_checksum(sp(bytes_of({0xFF, 0xFF}))) == 0x0000);
    // An odd trailing byte is the high half of a zero-padded word.
    CHECK(internet_checksum(sp(bytes_of({0x01}))) == internet_checksum(sp(bytes_of({0x01, 0x00}))));
    CHECK(internet_checksum(sp(bytes_of({0xAB, 0xCD, 0x01}))) == internet_checksum(sp(bytes_of({0xAB, 0xCD, 0x01, 0x00}))));
    // Carry folding: ffff + 0001 wraps to 0001 (end-around carry), checksum fffe.
    CHECK(internet_checksum(sp(bytes_of({0xFF, 0xFF, 0x00, 0x01}))) == 0xFFFE);
}

TEST_CASE("internet checksum: incremental feeding equals one shot") {
    Rng rng{99};
    std::vector<std::byte> data(301);
    for (auto& b : data) b = std::byte{static_cast<std::uint8_t>(rng.next())};
    const std::uint16_t want = internet_checksum(sp(data));
    for (std::size_t cut1 : {std::size_t{0}, std::size_t{1}, std::size_t{7}, std::size_t{150}, std::size_t{300}}) {
        for (std::size_t cut2 : {cut1, cut1 + 1, std::size_t{200}, std::size_t{301}}) {
            if (cut2 < cut1 || cut2 > data.size()) continue;
            InternetChecksum c;
            c.add(sp(data).first(cut1));
            c.add(sp(data).subspan(cut1, cut2 - cut1));
            c.add(sp(data).subspan(cut2));
            CHECK(c.finish() == want);
        }
    }
    InternetChecksum byte_wise;
    for (auto b : data) byte_wise.add_byte(std::to_integer<std::uint8_t>(b));
    CHECK(byte_wise.finish() == want);

    InternetChecksum words;
    words.add_u16(0x0001);
    words.add_u32(0xf203f4f5u);
    words.add_u8(0xf6);
    words.add_u8(0xf7);
    CHECK(words.finish() == 0x220d);
}

TEST_CASE("internet checksum: verification of data carrying its own checksum") {
    const auto header = bytes_of({0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11, 0x00, 0x00, 0xc0, 0xa8,
                                  0x00, 0x01, 0xc0, 0xa8, 0x00, 0xc7});
    CHECK(internet_checksum(sp(header)) == 0xb861);  // published IPv4 header example
    auto filled = header;
    filled[10] = std::byte{0xb8};
    filled[11] = std::byte{0x61};
    CHECK(internet_checksum_valid(sp(filled)));
    filled[19] = std::byte{0xc8};
    CHECK_FALSE(internet_checksum_valid(sp(filled)));
}

TEST_CASE("crc32: catalogue and independently computed values") {
    CHECK(crc32_ieee({}) == 0u);
    CHECK(crc32_ieee(sp(ascii("123456789"))) == 0xCBF43926u);
    CHECK(crc32_ieee(sp(ascii("The quick brown fox jumps over the lazy dog"))) == 0x414fa339u);
    std::vector<std::byte> all;
    for (unsigned i = 0; i < 256; ++i) all.push_back(std::byte{static_cast<std::uint8_t>(i)});
    CHECK(crc32_ieee(sp(all)) == 0x29058c73u);
    CHECK(crc32_ieee(sp(bytes_of({0}))) == 0xD202EF8Du);  // single zero byte

    Crc32 inc;
    inc.add(sp(ascii("1234")));
    inc.add_byte('5');
    inc.add(sp(ascii("6789")));
    CHECK(inc.value() == 0xCBF43926u);
}

TEST_CASE("ethernet fcs: little-endian transmission order and validation") {
    // dst 00:1a:2b:3c:4d:5e, src 00:11:22:33:44:55, type 0800, "hello" padded to 46 bytes.
    std::vector<std::byte> frame = bytes_of({0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x08, 0x00});
    for (char c : {'h', 'e', 'l', 'l', 'o'}) frame.push_back(std::byte{static_cast<std::uint8_t>(c)});
    frame.resize(60, std::byte{0});
    const auto fcs = ethernet_fcs(sp(frame));
    CHECK(crc32_ieee(sp(frame)) == 0xcc18ddf4u);  // zlib.crc32 of the same 60 bytes
    CHECK(fcs == std::array<std::byte, 4>{std::byte{0xf4}, std::byte{0xdd}, std::byte{0x18}, std::byte{0xcc}});
    frame.insert(frame.end(), fcs.begin(), fcs.end());
    CHECK(frame.size() == 64);
    CHECK(ethernet_fcs_valid(sp(frame)));
    frame[20] ^= std::byte{0x01};
    CHECK_FALSE(ethernet_fcs_valid(sp(frame)));
    frame[20] ^= std::byte{0x01};
    frame[63] ^= std::byte{0x80};
    CHECK_FALSE(ethernet_fcs_valid(sp(frame)));
    CHECK_FALSE(ethernet_fcs_valid(sp(bytes_of({1, 2, 3}))));
    CHECK_FALSE(ethernet_fcs_valid({}));
    // An empty body has FCS 0 (CRC of nothing): the four zero bytes validate.
    CHECK(ethernet_fcs_valid(sp(bytes_of({0, 0, 0, 0}))));
}
