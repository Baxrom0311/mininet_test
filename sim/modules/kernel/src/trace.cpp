#include "netlab/kernel/trace.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

#include "trace_file.hpp"

namespace netlab::kernel {

namespace {

constexpr std::array<char, 8> kMagic{'N', 'L', 'E', 'T', 'R', 'C', '\0', '\0'};
constexpr std::array<char, 8> kEndMagic{'N', 'L', 'E', 'T', 'E', 'N', 'D', '\0'};
constexpr std::uint32_t kVersion = 1;
constexpr std::size_t kHeader = 32, kFooter = 16;

void put_u32(std::uint8_t* p, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}
void put_u64(std::uint8_t* p, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}
std::uint32_t get_u32(const std::uint8_t* p) {
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(p[i]) << (8 * i);
    return v;
}
std::uint64_t get_u64(const std::uint8_t* p) {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(p[i]) << (8 * i);
    return v;
}

void encode(const TraceRecord& r, std::uint8_t* p) {
    put_u64(p, static_cast<std::uint64_t>(r.time.ps()));
    put_u32(p + 8, static_cast<std::uint32_t>(r.priority));
    put_u32(p + 12, r.source);
    put_u64(p + 16, r.seq);
    put_u32(p + 24, r.dest);
    put_u32(p + 28, r.reserved);
}
TraceRecord decode(const std::uint8_t* p) {
    TraceRecord r;
    r.time = SimTime::from_ps(static_cast<std::int64_t>(get_u64(p)));
    r.priority = static_cast<Priority>(get_u32(p + 8));
    r.source = get_u32(p + 12);
    r.seq = get_u64(p + 16);
    r.dest = get_u32(p + 24);
    r.reserved = get_u32(p + 28);
    return r;
}

struct Crc32Table {
    std::array<std::uint32_t, 256> t{};
    constexpr Crc32Table() {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
    }
};
constexpr Crc32Table kCrc{};

}  // namespace

std::uint32_t trace_crc32(const std::uint8_t* data, std::size_t n, std::uint32_t crc) noexcept {
    crc = ~crc;
    for (std::size_t i = 0; i < n; ++i) crc = kCrc.t[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

std::uint64_t trace_hash_mix(std::uint64_t h, const TraceRecord& r) noexcept {
    std::uint8_t buf[32];
    encode(r, buf);
    for (std::uint8_t b : buf) {
        h ^= b;
        h *= 0x100000001B3ull;
    }
    return h;
}

// ---- writer ---------------------------------------------------------------------------

TraceFile::~TraceFile() { (void)close(); }

std::expected<void, Error> TraceFile::open(const std::filesystem::path& file) {
    (void)close();
    std::FILE* f = std::fopen(file.string().c_str(), "wb");
    if (!f) return std::unexpected(Error::TraceIo);
    f_.reset(f);
    count_ = 0;
    crc_ = 0;
    failed_ = false;
    std::uint8_t h[kHeader] = {};
    std::memcpy(h, kMagic.data(), 8);
    put_u32(h + 8, kVersion);
    put_u32(h + 12, static_cast<std::uint32_t>(sizeof(TraceRecord)));
    if (std::fwrite(h, 1, kHeader, f) != kHeader) failed_ = true;
    return failed_ ? std::unexpected(Error::TraceIo) : std::expected<void, Error>{};
}

void TraceFile::write(std::span<const TraceRecord> recs) {
    if (!f_ || failed_) return;
    std::uint8_t buf[32 * 64];
    std::size_t i = 0;
    while (i < recs.size()) {
        const std::size_t n = std::min<std::size_t>(64, recs.size() - i);
        for (std::size_t k = 0; k < n; ++k) encode(recs[i + k], buf + 32 * k);
        crc_ = trace_crc32(buf, 32 * n, crc_);
        if (std::fwrite(buf, 1, 32 * n, f_.get()) != 32 * n) {
            failed_ = true;
            return;
        }
        i += n;
    }
    count_ += recs.size();
}

std::expected<void, Error> TraceFile::close() {
    if (!f_) return {};
    std::FILE* f = f_.get();
    bool ok = !failed_;
    if (ok) {
        std::uint8_t ft[kFooter] = {};
        std::memcpy(ft, kEndMagic.data(), 8);
        put_u32(ft + 8, crc_);
        ok = std::fwrite(ft, 1, kFooter, f) == kFooter;
    }
    if (ok) {
        std::uint8_t cnt[8];
        put_u64(cnt, count_);
        ok = std::fseek(f, 16, SEEK_SET) == 0 && std::fwrite(cnt, 1, 8, f) == 8;
    }
    ok = (std::fclose(f) == 0) && ok;
    f_.release();
    failed_ = false;
    return ok ? std::expected<void, Error>{} : std::unexpected(Error::TraceIo);
}

// ---- reader / diff ----------------------------------------------------------------------

std::expected<std::vector<TraceRecord>, Error> read_trace(const std::filesystem::path& file) {
    std::FILE* f = std::fopen(file.string().c_str(), "rb");
    if (!f) return std::unexpected(Error::TraceIo);
    std::vector<std::uint8_t> bytes;
    std::uint8_t chunk[1 << 16];
    for (;;) {
        const std::size_t n = std::fread(chunk, 1, sizeof chunk, f);
        bytes.insert(bytes.end(), chunk, chunk + n);
        if (n < sizeof chunk) break;
    }
    const bool rd_err = std::ferror(f) != 0;
    std::fclose(f);
    if (rd_err) return std::unexpected(Error::TraceIo);
    if (bytes.size() < kHeader + kFooter) return std::unexpected(Error::TraceFormat);
    if (std::memcmp(bytes.data(), kMagic.data(), 8) != 0) return std::unexpected(Error::TraceFormat);
    if (get_u32(bytes.data() + 8) != kVersion || get_u32(bytes.data() + 12) != sizeof(TraceRecord))
        return std::unexpected(Error::TraceFormat);
    const std::uint64_t count = get_u64(bytes.data() + 16);
    if (count > (bytes.size() - kHeader - kFooter) / 32) return std::unexpected(Error::TraceFormat);
    if (bytes.size() != kHeader + kFooter + 32 * count) return std::unexpected(Error::TraceFormat);
    const std::uint8_t* ft = bytes.data() + kHeader + 32 * count;
    if (std::memcmp(ft, kEndMagic.data(), 8) != 0) return std::unexpected(Error::TraceFormat);
    if (trace_crc32(bytes.data() + kHeader, static_cast<std::size_t>(32 * count), 0) != get_u32(ft + 8))
        return std::unexpected(Error::TraceFormat);
    std::vector<TraceRecord> out;
    out.reserve(static_cast<std::size_t>(count));
    for (std::uint64_t i = 0; i < count; ++i) out.push_back(decode(bytes.data() + kHeader + 32 * i));
    return out;
}

TraceDiff trace_diff(std::span<const TraceRecord> a, std::span<const TraceRecord> b) {
    std::vector<TraceRecord> sa(a.begin(), a.end()), sb(b.begin(), b.end());
    auto by_key = [](const TraceRecord& x, const TraceRecord& y) { return x.key() < y.key(); };
    std::sort(sa.begin(), sa.end(), by_key);
    std::sort(sb.begin(), sb.end(), by_key);
    TraceDiff d;
    d.count_a = sa.size();
    d.count_b = sb.size();
    const std::size_t n = std::min(sa.size(), sb.size());
    std::size_t i = 0;
    while (i < n && sa[i] == sb[i]) ++i;
    d.first_divergence = i;
    d.identical = (i == n) && sa.size() == sb.size();
    return d;
}

std::expected<TraceDiff, Error> trace_diff(const std::filesystem::path& a, const std::filesystem::path& b) {
    auto ra = read_trace(a);
    if (!ra) return std::unexpected(ra.error());
    auto rb = read_trace(b);
    if (!rb) return std::unexpected(rb.error());
    return trace_diff(*ra, *rb);
}

}  // namespace netlab::kernel
