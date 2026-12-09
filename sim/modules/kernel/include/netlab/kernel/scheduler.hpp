#pragma once
// Single-queue deterministic scheduler (the building block of one partition).
//
// Queue: array-backed binary min-heap ordered by the total EventKey. Cancellation is lazy
// (O(1) mark, entry discarded when it surfaces) and handle-based via slot+generation.
// Binary heap chosen over a pairing heap: contiguous memory, no allocation per push, and
// since keys are unique the pop order is fully determined by the key, not the heap shape.
#include <cstddef>
#include <expected>
#include <map>
#include <optional>
#include <vector>

#include "netlab/kernel/event.hpp"

namespace netlab::kernel {

class Scheduler {
public:
    // Schedule with an auto-generated key (seq from the per-source counter).
    std::expected<EventHandle, Error> schedule(SimTime at, Priority prio, SourceId src, Callable fn);
    // Insert with a caller-built key (used to merge cross-partition / external events).
    // The caller guarantees key uniqueness.
    std::expected<EventHandle, Error> insert(const EventKey& key, Callable fn);
    // Draw the next key for `src` without scheduling (used for cross-partition outbox events).
    EventKey make_key(SimTime at, Priority prio, SourceId src);

    void set_owner(std::uint32_t o) { owner_ = o; }  // stamped into handles; cancel/pending ignore other owners
    bool cancel(EventHandle h);  // true iff the event was pending
    bool pending(EventHandle h) const;

    SimTime now() const { return now_; }
    // Key of the event currently executing (valid inside a callable run by run_until/run_before).
    const EventKey& current_key() const { return cur_; }
    std::optional<SimTime> next_time();         // earliest live event (drops cancelled ones on top)
    std::size_t size() const { return live_; }  // live (non-cancelled) pending events
    std::size_t heap_entries() const { return heap_.size(); }  // live + not-yet-purged cancelled
    std::uint64_t executed() const { return executed_; }

    std::size_t run_until(SimTime t);       // runs events with time <= t, then now()==t
    // Runs events with time < limit; now() = last event time. `max_events` caps how many are run
    // in this call (0 = no cap); stopping early is always safe, the rest stays queued in key order.
    std::size_t run_before(SimTime limit, std::size_t max_events = 0);
    void advance_to(SimTime t);             // moves the clock forward (never backwards)

private:
    struct Slot {
        Callable fn;
        std::uint32_t gen = 1;
        bool live = false;
    };
    struct Entry {
        EventKey key;
        std::uint32_t slot;
        std::uint32_t gen;
    };
    static bool later(const Entry& a, const Entry& b) { return a.key > b.key; }
    const Entry* top_live();  // live top entry, purging cancelled ones; nullptr if empty
    void release(std::uint32_t slot);
    void compact();  // drop cancelled entries when they dominate the heap
    std::uint64_t next_seq(SourceId src);

    std::vector<Entry> heap_;
    std::vector<Slot> slots_;
    std::vector<std::uint32_t> free_;
    std::vector<std::uint64_t> seq_;                // dense sources
    std::map<SourceId, std::uint64_t> seq_sparse_;  // huge ids (e.g. kExternalSource)
    std::uint32_t owner_ = 0;
    EventKey cur_{};
    SimTime now_{};
    std::size_t live_ = 0;
    std::uint64_t executed_ = 0;
};

}  // namespace netlab::kernel
