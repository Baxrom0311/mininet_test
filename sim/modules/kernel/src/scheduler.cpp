#include "netlab/kernel/scheduler.hpp"

#include <algorithm>
#include <utility>

namespace netlab::kernel {

std::string_view to_string(Error e) {
    switch (e) {
        case Error::PastTime: return "event time is in the past";
        case Error::NegativeDelay: return "negative delay";
        case Error::InvalidModule: return "invalid module id";
        case Error::InvalidPartition: return "invalid partition id";
        case Error::NegativeLookahead: return "negative lookahead";
        case Error::ZeroLookahead: return "zero lookahead across partitions";
        case Error::NoLink: return "no link declared between partitions";
        case Error::LookaheadViolation: return "delay below link lookahead";
        case Error::Running: return "operation not allowed while running";
        case Error::IoError: return "i/o error";
    }
    return "unknown";
}

namespace {
constexpr SourceId kDenseLimit = 1u << 20;
}

std::uint64_t Scheduler::next_seq(SourceId src) {
    if (src >= kDenseLimit) return seq_sparse_[src]++;
    if (src >= seq_.size()) seq_.resize(static_cast<std::size_t>(src) + 1, 0);
    return seq_[src]++;
}

EventKey Scheduler::make_key(SimTime at, Priority prio, SourceId src) {
    return EventKey{at, prio, src, next_seq(src)};
}

std::expected<EventHandle, Error> Scheduler::schedule(SimTime at, Priority prio, SourceId src, Callable fn, std::uint32_t tag) {
    if (at < now_) return std::unexpected(Error::PastTime);
    return insert(make_key(at, prio, src), std::move(fn), tag);
}

std::expected<EventHandle, Error> Scheduler::insert(const EventKey& key, Callable fn, std::uint32_t tag) {
    if (key.time < now_) return std::unexpected(Error::PastTime);
    std::uint32_t s;
    if (!free_.empty()) {
        s = free_.back();
        free_.pop_back();
    } else {
        s = static_cast<std::uint32_t>(slots_.size());
        slots_.emplace_back();
    }
    Slot& sl = slots_[s];
    sl.fn = std::move(fn);
    sl.key = key;
    sl.tag = tag;
    sl.live = true;
    heap_.push_back(Entry{key, s, sl.gen});
    std::push_heap(heap_.begin(), heap_.end(), later);
    ++live_;
    return EventHandle{s, sl.gen, owner_};
}

void Scheduler::release(std::uint32_t slot) {
    Slot& sl = slots_[slot];
    sl.fn = nullptr;
    sl.live = false;
    if (++sl.gen == 0) sl.gen = 1;  // 0 is reserved for "invalid"
    free_.push_back(slot);
}

bool Scheduler::pending(EventHandle h) const {
    return h.valid() && h.owner == owner_ && h.slot < slots_.size() && slots_[h.slot].gen == h.gen && slots_[h.slot].live;
}

std::optional<EventKey> Scheduler::key(EventHandle h) const {
    if (!pending(h)) return std::nullopt;
    return slots_[h.slot].key;
}

bool Scheduler::cancel(EventHandle h) {
    if (!pending(h)) return false;
    // Lazy: drop the callable now (frees captured state), keep the heap entry until it surfaces.
    Slot& sl = slots_[h.slot];
    sl.fn = nullptr;
    sl.live = false;
    --live_;
    if (heap_.size() > 64 && heap_.size() > 2 * live_) compact();
    return true;
}

bool Scheduler::cancel_key(const EventKey& key) { return tomb_.insert(key).second; }

void Scheduler::compact() {
    // Keys are unique, so the rebuilt heap pops in exactly the same order.
    std::size_t w = 0;
    for (const Entry& e : heap_) {
        if (slots_[e.slot].gen == e.gen && slots_[e.slot].live) heap_[w++] = e;
        else release(e.slot);
    }
    heap_.resize(w);
    std::make_heap(heap_.begin(), heap_.end(), later);
}

bool Scheduler::pop_top_if_dead() {
    const Entry top = heap_.front();
    const Slot& sl = slots_[top.slot];
    bool dead = !(sl.gen == top.gen && sl.live);
    if (!dead && !tomb_.empty()) {
        auto it = tomb_.find(top.key);
        if (it != tomb_.end()) {
            tomb_.erase(it);
            --live_;  // tombstoned events counted as live until now
            dead = true;
        }
    }
    if (!dead) return false;
    std::pop_heap(heap_.begin(), heap_.end(), later);
    heap_.pop_back();
    release(top.slot);  // recycle the slot (bumps generation)
    return true;
}

std::optional<SimTime> Scheduler::next_time() {
    while (!heap_.empty()) {
        if (!pop_top_if_dead()) return heap_.front().key.time;
    }
    return std::nullopt;
}

std::size_t Scheduler::run_before(SimTime limit) {
    std::size_t n = 0;
    for (;;) {
        auto t = next_time();
        if (!t || *t >= limit) break;
        Entry e = heap_.front();
        std::pop_heap(heap_.begin(), heap_.end(), later);
        heap_.pop_back();
        now_ = e.key.time;
        Slot& sl = slots_[e.slot];
        Callable fn = std::move(sl.fn);
        const std::uint32_t tag = sl.tag;
        --live_;
        release(e.slot);  // handle is stale while (and after) the event runs
        if (hook_) hook_(hook_ctx_, e.key, tag);
        fn();
        ++n;
        ++executed_;
    }
    return n;
}

std::size_t Scheduler::run_until(SimTime t) {
    // t == max() means "run everything strictly before max" (no representable exclusive bound);
    // events at exactly max() ("never") stay pending.
    std::size_t n = run_before(t == SimTime::max() ? t : t + SimTime::from_ps(1));
    advance_to(t);
    return n;
}

void Scheduler::advance_to(SimTime t) {
    if (t > now_) now_ = t;
}

}  // namespace netlab::kernel
