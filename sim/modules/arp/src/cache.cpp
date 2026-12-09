#include "netlab/arp/cache.hpp"

#include <cmath>
#include <limits>
#include <utility>

namespace netlab::arp {

std::int32_t to_int_seconds(double v) {
    if (std::isnan(v)) return 0;
    const double t = std::trunc(v);
    constexpr double lo = static_cast<double>(std::numeric_limits<std::int32_t>::min());
    constexpr double hi = static_cast<double>(std::numeric_limits<std::int32_t>::max());
    if (t <= lo) return std::numeric_limits<std::int32_t>::min();
    if (t >= hi) return std::numeric_limits<std::int32_t>::max();
    return static_cast<std::int32_t>(t);
}

void ArpCache::drop(packet::Packet& pk) {
    if (on_drop_) on_drop_(pk);
}

std::optional<std::size_t> ArpCache::find(netaddr::Ipv4Address ip) const {
    for (std::size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].ip_addr == ip) return i;
    return std::nullopt;
}

std::optional<std::size_t> ArpCache::oldest_resolved() const {
    // The threshold starts at the configured age timeout and the comparison is <=, so the last
    // resolved entry of a group with equal ages wins and a resolved entry is always eligible.
    std::optional<std::size_t> best;
    std::int32_t best_age = resolved_age();
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].state != EntryState::Resolved) continue;
        if (entries_[i].age <= best_age) {
            best_age = entries_[i].age;
            best = i;
        }
    }
    return best;
}

std::optional<std::size_t> ArpCache::most_tried_pending() const {
    // Strict > starting from 0: a pending entry with no attempt yet is never chosen.
    std::optional<std::size_t> best;
    std::int32_t best_attempts = 0;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].state != EntryState::Pending) continue;
        if (entries_[i].num_attempts > best_attempts) {
            best_attempts = entries_[i].num_attempts;
            best = i;
        }
    }
    return best;
}

std::optional<std::size_t> ArpCache::create() {
    if (static_cast<std::int64_t>(entries_.size()) >= static_cast<std::int64_t>(cfg_.cache_size)) {
        auto victim = oldest_resolved();
        if (!victim) victim = most_tried_pending();
        if (!victim) return std::nullopt;  // the real model ends the simulation here
        erase(*victim);
    }
    entries_.emplace_back();
    return entries_.size() - 1;
}

bool ArpCache::update(std::size_t index, Update u) {
    if (index >= entries_.size()) return false;
    CacheEntry& e = entries_[index];
    if (u.state) e.state = *u.state;
    // 0.0.0.0 is the model's "leave the IP address alone" sentinel, so an entry can never be
    // given that address: a request for 0.0.0.0 keeps the entry's initial 254.254.254.254 and
    // therefore never matches a later lookup.
    if (u.ip_addr && u.ip_addr->value() != kIpAddrDefault) e.ip_addr = *u.ip_addr;
    // -2 is both "no physical address" and the model's "leave the physical address alone"
    // sentinel, so a learnt address can never be reset to unset.
    if (u.phys_addr && *u.phys_addr != kMacInvalid) e.phys_addr = *u.phys_addr;
    if (u.age) e.age = *u.age;
    if (u.bump_attempts) ++e.num_attempts;
    if (u.enqueue) {
        if (static_cast<std::int64_t>(e.queue.size()) < static_cast<std::int64_t>(cfg_.maximum_queue_size)) {
            e.queue.push_back(std::move(*u.enqueue));
            return true;
        }
        drop(u.enqueue->pk);
        return false;
    }
    return true;
}

void ArpCache::erase(std::size_t index) {
    if (index >= entries_.size()) return;
    CacheEntry& e = entries_[index];
    for (auto& q : e.queue) drop(q.pk);
    e.queue.clear();
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(index));
}

std::vector<QueuedPacket> ArpCache::take_queue(std::size_t index) {
    if (index >= entries_.size()) return {};
    return std::exchange(entries_[index].queue, {});
}

ArpCache::SweepReport ArpCache::sweep() {
    SweepReport r;
    // The age is a whole number of seconds and the granularity is a double, so the subtraction
    // happens in floating point and the result truncates: with a granularity of 2.5 an age of
    // 600 becomes 597, not 598.
    const auto decay = [gran = cfg_.timer_granularity](std::int32_t age) {
        return to_int_seconds(static_cast<double>(age) - gran);
    };
    std::size_t n = entries_.size();
    std::size_t i = 0;
    while (i < n) {
        CacheEntry& e = entries_[i];
        switch (e.state) {
            case EntryState::Permanent:
                // A permanent entry cannot age. No code path creates one today.
                ++i;
                continue;
            case EntryState::Resolved: {
                e.age = decay(e.age);
                if (e.age <= 0) {
                    r.packets_dropped += e.queue.size();
                    ++r.resolved_expired;
                    erase(i);
                    --n;
                    continue;
                }
                ++i;
                continue;
            }
            case EntryState::Pending: {
                e.age = decay(e.age);
                if (e.age > 0) {
                    ++i;
                    continue;
                }
                if (e.num_attempts < cfg_.request_retry_limit) {
                    // The retry goes out on the sub-interface of the packet at the head of the
                    // queue. A pending entry with an empty queue is unreachable unless the
                    // maximum queue size is zero (the real model dereferences a null pointer in
                    // that case); we fall back to the physical interface.
                    const std::int32_t subintf =
                        e.queue.empty() ? kSubintfPhysIntf : e.queue.front().subintf_index;
                    const netaddr::Ipv4Address target = e.ip_addr;
                    if (on_request_) on_request_(target, subintf);
                    ++r.pending_retried;
                    // The entry is re-read: the request callback must not resize the cache, and
                    // the process never does (it only creates and sends a packet).
                    update(i, Update{.state = std::nullopt,
                                     .ip_addr = std::nullopt,
                                     .phys_addr = std::nullopt,
                                     .age = pending_age(),
                                     .bump_attempts = true,
                                     .enqueue = std::nullopt});
                    ++i;
                    continue;
                }
                r.packets_dropped += e.queue.size();
                ++r.pending_failed;
                r.failed.push_back(e.ip_addr);
                erase(i);
                --n;
                continue;
            }
            case EntryState::Free:
            default:
                ++i;
                continue;
        }
    }
    return r;
}

void ArpCache::clear() {
    for (auto& e : entries_)
        for (auto& q : e.queue) drop(q.pk);
    entries_.clear();
}

}  // namespace netlab::arp
