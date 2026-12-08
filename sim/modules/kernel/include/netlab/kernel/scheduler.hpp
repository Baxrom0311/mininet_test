#pragma once
// Single-queue deterministic scheduler (the building block of one partition).
//
// Queue: array-backed binary min-heap ordered by the total EventKey. Cancellation is lazy
// (O(1) mark, entry discarded when it surfaces) and handle-based via slot+generation, or
// key-based via tombstones (used for cross-partition cancellation). Binary heap chosen over
// a pairing heap: contiguous memory, no allocation per push, and since keys are unique the
// pop order is fully determined by the key, not the heap shape.
//
// SimTime::max() is the "never" sentinel: an event at exactly max() stays pending forever
// (it can be cancelled, it counts as pending, it is never executed).
#include <cstddef>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include "netlab/kernel/event.hpp"

namespace netlab::kernel {

class Scheduler {
public:
    // Schedule with an auto-generated key (seq from the per-source counter). `tag` is an
    // opaque value reported to the execution hook (the kernel stores the destination module).
    std::expected<EventHandle, Error> schedule(SimTime at, Priority prio, SourceId src, Callable fn, std::uint32_t tag = 0);
    // Insert with a caller-built key (used to merge cross-partition / external events).
    // The caller guarantees key uniqueness.
    std::expected<EventHandle, Error> insert(const EventKey& key, Callable fn, std::uint32_t tag = 0);
    // Draw the next key for `src` without scheduling (used for cross-partition outbox events).
    EventKey make_key(SimTime at, Priority prio, SourceId src);

    void set_owner(std::uint32_t o) { owner_ = o; }  // stamped into handles; cancel/pending ignore other owners
    bool cancel(EventHandle h);  // true iff the event was pending
    bool pending(EventHandle h) const;
    std::optional<EventKey> key(EventHandle h) const;  // key of a pending event, nullopt if stale
    // Key-based lazy cancellation: the event with this key (pending now or inserted later) is
    // dropped when it reaches the head of the queue. Returns false if a tombstone for the key
    // already exists. Tombstoned events count as live until they surface.
    bool cancel_key(const EventKey& key);
    std::size_t tombstones() const { return tomb_.size(); }

    SimTime now() const { return now_; }
    std::optional<SimTime> next_time();         // earliest live event (drops cancelled ones on top)
    std::size_t size() const { return live_; }  // live (not cancelled) events, tombstoned ones included
    std::size_t heap_entries() const { return heap_.size(); }  // live + not-yet-purged cancelled
    std::uint64_t executed() const { return executed_; }

    std::size_t run_until(SimTime t);       // runs events with time <= t, then now()==t (t==max: all with time < max)
    std::size_t run_before(SimTime limit);  // runs events with time < limit; now() = last event time
    void advance_to(SimTime t);             // moves the clock forward (never backwards)

    // Called right before each executed event with its key and tag (nullptr disables).
    using ExecHook = void (*)(void* ctx, const EventKey& key, std::uint32_t tag);
    void set_exec_hook(ExecHook hook, void* ctx) {
        hook_ = hook;
        hook_ctx_ = ctx;
    }

private:
    struct Slot {
        Callable fn;
        EventKey key;
        std::uint32_t tag = 0;
        std::uint32_t gen = 1;
        bool live = false;
    };
    struct Entry {
        EventKey key;
        std::uint32_t slot;
        std::uint32_t gen;
    };
    static bool later(const Entry& a, const Entry& b) { return a.key > b.key; }
    void release(std::uint32_t slot);
    void compact();  // drop cancelled entries when they dominate the heap
    bool pop_top_if_dead();  // drops a cancelled/tombstoned head entry; true if it dropped one
    std::uint64_t next_seq(SourceId src);

    std::vector<Entry> heap_;
    std::vector<Slot> slots_;
    std::vector<std::uint32_t> free_;
    std::vector<std::uint64_t> seq_;                // dense sources
    std::map<SourceId, std::uint64_t> seq_sparse_;  // huge ids (e.g. kExternalSource)
    std::set<EventKey> tomb_;                       // pending key-based cancellations
    std::uint32_t owner_ = 0;
    SimTime now_{};
    std::size_t live_ = 0;
    std::uint64_t executed_ = 0;
    ExecHook hook_ = nullptr;
    void* hook_ctx_ = nullptr;
};

}  // namespace netlab::kernel
