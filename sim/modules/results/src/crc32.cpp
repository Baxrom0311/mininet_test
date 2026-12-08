#include <array>

#include "netlab/results/common.hpp"

namespace netlab::results {
namespace {
constexpr std::array<std::array<std::uint32_t, 256>, 4> make_tables() {
    std::array<std::array<std::uint32_t, 256>, 4> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1U) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
        t[0][i] = c;
    }
    for (std::uint32_t i = 0; i < 256; ++i)
        for (std::size_t s = 1; s < 4; ++s) t[s][i] = (t[s - 1][i] >> 8) ^ t[0][t[s - 1][i] & 0xFFU];
    return t;
}
constexpr auto kT = make_tables();
}  // namespace

std::uint32_t crc32(std::span<const std::byte> data, std::uint32_t seed) noexcept {
    std::uint32_t c = ~seed;
    const std::byte* p = data.data();
    std::size_t n = data.size();
    while (n >= 4) {  // slicing-by-4
        std::uint32_t w = static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                          (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
        c ^= w;
        c = kT[3][c & 0xFFU] ^ kT[2][(c >> 8) & 0xFFU] ^ kT[1][(c >> 16) & 0xFFU] ^ kT[0][c >> 24];
        p += 4;
        n -= 4;
    }
    while (n--) c = kT[0][(c ^ static_cast<std::uint32_t>(*p++)) & 0xFFU] ^ (c >> 8);
    return ~c;
}

std::string escape_file_name(const std::string& owner, const std::string& name) {
    auto esc = [](const std::string& s, std::string& out) {
        static const char* hex = "0123456789ABCDEF";
        for (char ch : s) {
            auto u = static_cast<unsigned char>(ch);
            // Upper-case letters are escaped too so names stay distinct on case-insensitive file systems.
            bool ok = (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || u == '_' || u == '-' || u == '.';
            if (ok) {
                out.push_back(ch);
            } else {
                out.push_back('%');
                out.push_back(hex[u >> 4]);
                out.push_back(hex[u & 0xF]);
            }
        }
    };
    std::string out;
    esc(owner, out);
    out.push_back('@');
    esc(name, out);
    // Keep well below NAME_MAX (255, minus ".bin"): long names are shortened and made unique with a
    // 64-bit FNV-1a hash of the (owner, name) pair. The real names live in the vector header.
    constexpr std::size_t kMaxBase = 200;
    if (out.size() > kMaxBase) {
        std::uint64_t h = 1469598103934665603ULL;
        auto mix = [&h](const std::string& s2) {
            for (char ch : s2) { h ^= static_cast<unsigned char>(ch); h *= 1099511628211ULL; }
            h ^= 0xFF; h *= 1099511628211ULL;
        };
        mix(owner);
        mix(name);
        static const char* hex = "0123456789abcdef";
        out.resize(kMaxBase - 17);
        out.push_back('~');
        for (int i = 60; i >= 0; i -= 4) out.push_back(hex[(h >> i) & 0xF]);
    }
    return out;
}

}  // namespace netlab::results
