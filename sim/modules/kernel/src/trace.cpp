#include "netlab/kernel/trace.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace netlab::kernel {

namespace {

constexpr std::array<char, 4> kMagic{'N', 'L', 'T', 'R'};
constexpr std::uint32_t kVersion = 1;
constexpr std::size_t kRecordBytes = 32;

void put_u64(unsigned char* p, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<unsigned char>((v >> (8 * i)) & 0xFF);
}
void put_u32(unsigned char* p, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<unsigned char>((v >> (8 * i)) & 0xFF);
}
std::uint64_t get_u64(const unsigned char* p) {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(p[i]) << (8 * i);
    return v;
}
std::uint32_t get_u32(const unsigned char* p) {
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(p[i]) << (8 * i);
    return v;
}

void encode(const TraceRecord& r, unsigned char* out) {
    put_u64(out, static_cast<std::uint64_t>(r.key.time.ps()));
    put_u32(out + 8, static_cast<std::uint32_t>(r.key.priority));
    put_u32(out + 12, r.key.source);
    put_u64(out + 16, r.key.seq);
    put_u32(out + 24, r.dest);
    out[28] = static_cast<unsigned char>(r.kind);
    out[29] = out[30] = out[31] = 0;
}

TraceRecord decode(const unsigned char* in) {
    TraceRecord r;
    r.key.time = SimTime::from_ps(static_cast<std::int64_t>(get_u64(in)));
    r.key.priority = static_cast<Priority>(get_u32(in + 8));
    r.key.source = get_u32(in + 12);
    r.key.seq = get_u64(in + 16);
    r.dest = get_u32(in + 24);
    r.kind = static_cast<TraceKind>(in[28]);
    return r;
}

struct FileCloser {
    void operator()(std::FILE* f) const {
        if (f) std::fclose(f);
    }
};

}  // namespace

EventTrace::EventTrace(TraceOptions opts, std::uint32_t partitions) : opts_(opts), per_part_(partitions == 0 ? 1 : partitions) {}

std::size_t EventTrace::size() const {
    std::size_t n = 0;
    for (const auto& v : per_part_) n += v.size();
    return n;
}

void EventTrace::clear() {
    for (auto& v : per_part_) v.clear();
}

void EventTrace::record(std::uint32_t partition, const TraceRecord& r) {
    if (!wants(r.kind)) return;
    if (r.key.time < opts_.start || r.key.time > opts_.end) return;
    if (partition >= per_part_.size()) partition = 0;
    per_part_[partition].push_back(r);
}

std::vector<TraceRecord> EventTrace::records() const {
    std::vector<TraceRecord> all;
    all.reserve(size());
    for (const auto& v : per_part_) all.insert(all.end(), v.begin(), v.end());
    std::sort(all.begin(), all.end());
    return all;
}

std::uint64_t EventTrace::hash_of(const std::vector<TraceRecord>& canonical) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    unsigned char buf[kRecordBytes];
    for (const TraceRecord& r : canonical) {
        encode(r, buf);
        for (unsigned char c : buf) {
            h ^= c;
            h *= 0x100000001B3ull;
        }
    }
    return h;
}

std::uint64_t EventTrace::hash() const { return hash_of(records()); }

std::optional<std::size_t> EventTrace::first_divergence(const std::vector<TraceRecord>& a, const std::vector<TraceRecord>& b) {
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i)
        if (a[i] != b[i]) return i;
    if (a.size() != b.size()) return n;
    return std::nullopt;
}

std::expected<void, Error> EventTrace::write(const std::string& path) const {
    std::unique_ptr<std::FILE, FileCloser> f(std::fopen(path.c_str(), "wb"));
    if (!f) return std::unexpected(Error::IoError);
    const auto recs = records();
    unsigned char hdr[16];
    std::memcpy(hdr, kMagic.data(), 4);
    put_u32(hdr + 4, kVersion);
    put_u64(hdr + 8, recs.size());
    if (std::fwrite(hdr, 1, sizeof hdr, f.get()) != sizeof hdr) return std::unexpected(Error::IoError);
    unsigned char buf[kRecordBytes];
    for (const TraceRecord& r : recs) {
        encode(r, buf);
        if (std::fwrite(buf, 1, kRecordBytes, f.get()) != kRecordBytes) return std::unexpected(Error::IoError);
    }
    if (std::fflush(f.get()) != 0) return std::unexpected(Error::IoError);
    return {};
}

std::expected<std::vector<TraceRecord>, Error> EventTrace::read(const std::string& path) {
    std::unique_ptr<std::FILE, FileCloser> f(std::fopen(path.c_str(), "rb"));
    if (!f) return std::unexpected(Error::IoError);
    unsigned char hdr[16];
    if (std::fread(hdr, 1, sizeof hdr, f.get()) != sizeof hdr) return std::unexpected(Error::IoError);
    if (std::memcmp(hdr, kMagic.data(), 4) != 0 || get_u32(hdr + 4) != kVersion) return std::unexpected(Error::IoError);
    const std::uint64_t n = get_u64(hdr + 8);
    std::vector<TraceRecord> out;
    out.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(n, 1u << 24)));
    unsigned char buf[kRecordBytes];
    for (std::uint64_t i = 0; i < n; ++i) {
        if (std::fread(buf, 1, kRecordBytes, f.get()) != kRecordBytes) return std::unexpected(Error::IoError);
        out.push_back(decode(buf));
    }
    return out;
}

}  // namespace netlab::kernel
