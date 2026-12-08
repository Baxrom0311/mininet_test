#pragma once
// Deterministic event trace (off by default).
//
// When enabled on a Simulation, the kernel records one TraceRecord per executed event (and
// optionally per scheduled / cancelled event). Records are collected per partition without
// locking and are presented in a *canonical* order: sorted by (EventKey, kind). Because the
// EventKey is a total order and every partition executes its events in key order, the
// canonical sequence of executions is exactly the sequence a sequential run would produce, so
// `hash()`/`records()` are independent of thread count, partition-to-thread mapping and OS
// scheduling. Higher modules use it to prove the same property for their own models, e.g.
//   sim.enable_trace(); ... run ...; auto h1 = sim.trace()->hash();   (repeat with 8 threads)
// Traces can be written to / read from a small binary file and compared with
// `first_divergence`, mirroring the dump/diff workflow of the reference simulator's execution
// trace (see sim/docs/kernel.md).
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include "netlab/kernel/event.hpp"

namespace netlab::kernel {

enum class TraceKind : std::uint8_t { Execute = 0, Schedule = 1, Cancel = 2 };

struct TraceRecord {
    EventKey key;          // (time, priority, source, seq) of the event
    ModuleId dest = 0;     // module that receives the event (0xFFFFFFFF if unknown)
    TraceKind kind = TraceKind::Execute;
    constexpr auto operator<=>(const TraceRecord&) const = default;
};

struct TraceOptions {
    bool executions = true;
    bool schedules = false;
    bool cancels = false;
    SimTime start{};              // records with key.time < start are dropped
    SimTime end = SimTime::max();  // records with key.time > end are dropped
};

class EventTrace {
public:
    explicit EventTrace(TraceOptions opts = {}, std::uint32_t partitions = 1);

    const TraceOptions& options() const { return opts_; }
    // Total number of records collected so far.
    std::size_t size() const;
    // Records in canonical order (sorted by key, then kind).
    std::vector<TraceRecord> records() const;
    // 64-bit FNV-1a over the canonical records (0xCBF29CE484222325 for an empty trace).
    std::uint64_t hash() const;
    // Index of the first record that differs (or the shorter length if one is a prefix).
    static std::optional<std::size_t> first_divergence(const std::vector<TraceRecord>& a, const std::vector<TraceRecord>& b);
    std::optional<std::size_t> first_divergence(const EventTrace& other) const {
        return first_divergence(records(), other.records());
    }
    // Binary file: magic "NLTR", version, count, fixed 32-byte little-endian records.
    std::expected<void, Error> write(const std::string& path) const;
    static std::expected<std::vector<TraceRecord>, Error> read(const std::string& path);
    static std::uint64_t hash_of(const std::vector<TraceRecord>& canonical);

    void clear();

    // Kernel-side entry points (one writer per partition index while running).
    void record(std::uint32_t partition, const TraceRecord& r);
    bool wants(TraceKind k) const {
        return k == TraceKind::Execute ? opts_.executions : k == TraceKind::Schedule ? opts_.schedules : opts_.cancels;
    }

private:
    TraceOptions opts_;
    std::vector<std::vector<TraceRecord>> per_part_;
};

}  // namespace netlab::kernel
