#pragma once
// Deterministic event trace: every executed event is reduced to (time, priority, source, seq,
// dest). Two facilities, both independent of the thread count:
//  * an in-memory hash (one chain per destination module, combined in module-id order), so a
//    higher layer can prove "same results for 1/2/4/8 threads (and any partitioning)" with one
//    64-bit comparison;
//  * an optional binary file ("NLETRC"), little-endian, fixed 32-byte records, CRC-32 footer.
//    Records are written window by window, sorted by key inside a window, so the file is identical
//    for any thread count. read_trace() / trace_diff() canonicalise by key, which also makes the
//    comparison independent of the partitioning, and report the first divergence (the kernel-level
//    counterpart of a "stop at first difference" execution-trace diff).
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <vector>

#include "netlab/kernel/event.hpp"

namespace netlab::kernel {

struct TraceRecord {
    SimTime time{};
    Priority priority = 0;
    SourceId source = 0;
    std::uint64_t seq = 0;
    ModuleId dest = 0;
    std::uint32_t reserved = 0;
    constexpr EventKey key() const { return EventKey{time, priority, source, seq}; }
    constexpr bool operator==(const TraceRecord&) const = default;
};
static_assert(sizeof(TraceRecord) == 32);

struct TraceConfig {
    std::filesystem::path file;  // empty: hash only
    SimTime start{};             // events with start <= time < end are traced
    SimTime end = SimTime::max();
};

inline constexpr std::uint64_t kTraceHashSeed = 0xCBF29CE484222325ull;  // FNV-1a offset basis

// FNV-1a over the record fields (byte-wise, platform independent).
std::uint64_t trace_hash_mix(std::uint64_t h, const TraceRecord& r) noexcept;

// On-disk layout: 32-byte header {magic "NLETRC\0\0", u32 version=1, u32 record_bytes=32,
// u64 count, u64 reserved}, `count` records, 16-byte footer {magic "NLETEND\0", u32 crc32 of
// all record bytes, u32 reserved}.
std::expected<std::vector<TraceRecord>, Error> read_trace(const std::filesystem::path& file);

struct TraceDiff {
    std::uint64_t count_a = 0, count_b = 0;
    bool identical = false;
    std::uint64_t first_divergence = 0;  // index (in key order) of the first differing record
};
// Sorts both traces by key and compares; identical iff same length and all records equal.
TraceDiff trace_diff(std::span<const TraceRecord> a, std::span<const TraceRecord> b);
std::expected<TraceDiff, Error> trace_diff(const std::filesystem::path& a, const std::filesystem::path& b);

}  // namespace netlab::kernel
