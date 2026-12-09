#pragma once
// The ARP cache: an ordered list of entries searched linearly by IP address, with the ageing,
// retry, queueing and replacement rules of OPNET's `ip_arp_v4`
// (sim/docs/spec-ethernet-arp.md sections 13.4 and 13.5).
//
// The class is pure state: it owns the entries and the packets waiting for resolution, and it
// never calls the simulation kernel. Everything with a side effect outside the cache is a
// callback the process installs: `on_drop` destroys a packet the cache gives up on, and
// `on_request` broadcasts a retry during an ageing sweep. That keeps the exact interleaving of
// the real sweep (entry order, request before the age update) while leaving the cache testable
// on its own.
//
// Determinism: the entry list is a vector in insertion order and every scan is a forward scan,
// so the result never depends on hashing, pointer values or thread scheduling.
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "netlab/arp/constants.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/packet/packet.hpp"

namespace netlab::arp {

// One packet held for an unresolved next hop, with the sub-interface it is to leave by.
struct QueuedPacket {
    packet::Packet pk;
    std::int32_t subintf_index = kSubintfPhysIntf;
};

struct CacheEntry {
    EntryState state = EntryState::Free;
    netaddr::Ipv4Address ip_addr{kIpAddrInvalid};
    std::int64_t phys_addr = kMacInvalid;
    // Whole seconds, counted down by the sweep. The real model holds the age in an `int` while
    // the three timer attributes are doubles, so every assignment and every decrement truncates
    // towards zero; we reproduce that exactly.
    std::int32_t age = 0;
    std::int32_t num_attempts = 0;
    std::vector<QueuedPacket> queue;
    std::int32_t protocol_type = 0;
    std::int32_t hardware_type = 0;
};

// The six `ARP Parameters` attributes. The three times stay doubles because that is what the
// attributes are; the cache truncates them where the model does.
struct CacheConfig {
    std::int32_t cache_size = kDefaultCacheSize;
    std::int32_t request_retry_limit = kDefaultRequestRetryLimit;
    double response_wait_time = kDefaultResponseWaitTime;
    double age_timeout = kDefaultAgeTimeout;
    double timer_granularity = kDefaultTimerGranularity;
    std::int32_t maximum_queue_size = kDefaultMaximumQueueSize;
};

// Truncation towards zero, saturating instead of overflowing (the C conversion the model relies
// on is undefined for out-of-range doubles; a cache size or timeout of 1e100 must not be UB).
std::int32_t to_int_seconds(double v);

class ArpCache {
public:
    // What a sweep did, for tracing and for tests.
    struct SweepReport {
        std::size_t resolved_expired = 0;  // resolved entries removed
        std::size_t pending_retried = 0;   // pending entries whose request was re-broadcast
        std::size_t pending_failed = 0;    // pending entries removed after the last retry
        std::size_t packets_dropped = 0;   // queued packets destroyed with those entries
        // Addresses of the pending entries that were given up, in sweep order, so the caller can
        // name them in the "can not be reached" message.
        std::vector<netaddr::Ipv4Address> failed;
    };

    ArpCache() = default;
    explicit ArpCache(CacheConfig cfg) : cfg_(cfg) {}

    void set_config(CacheConfig cfg) { cfg_ = cfg; }
    const CacheConfig& config() const { return cfg_; }

    // Destroys a packet the cache gives up on. Installed by the process as op_pk_destroy.
    void set_drop_handler(std::function<void(packet::Packet&)> f) { on_drop_ = std::move(f); }
    // Re-broadcasts a request for a pending entry during a sweep (ip, sub-interface index).
    void set_request_handler(std::function<void(netaddr::Ipv4Address, std::int32_t)> f) {
        on_request_ = std::move(f);
    }

    std::size_t size() const { return entries_.size(); }
    bool empty() const { return entries_.empty(); }
    const std::vector<CacheEntry>& entries() const { return entries_; }
    const CacheEntry& at(std::size_t i) const { return entries_[i]; }
    CacheEntry& at(std::size_t i) { return entries_[i]; }

    // Index of the entry for `ip`, searched linearly from the head.
    std::optional<std::size_t> find(netaddr::Ipv4Address ip) const;

    // Appends a fresh entry (state Free, no address, age 0, no attempts) and returns its index.
    // When the cache is already full it first evicts, in this order:
    //   1. the resolved entry with the smallest age; ties go to the last one scanned, and the
    //      initial threshold is the configured age timeout compared with <=, so a resolved entry
    //      is always eligible;
    //   2. otherwise the pending entry with the most attempts, compared with a strict > from 0,
    //      so a pending entry that has never been tried is never chosen.
    // If neither exists the cache is left untouched and nullopt is returned (the real model ends
    // the simulation at this point, which the process does for us).
    std::optional<std::size_t> create();

    // The entry-update procedure of the model: every argument is optional, and `bump_attempts`
    // *increments* the counter rather than assigning it (the real parameter is a sentinel that
    // means "add one"). A queued packet is appended only while the queue is shorter than the
    // maximum queue size; otherwise it is dropped straight away.
    struct Update {
        std::optional<EntryState> state;
        std::optional<netaddr::Ipv4Address> ip_addr;
        std::optional<std::int64_t> phys_addr;
        std::optional<std::int32_t> age;
        bool bump_attempts = false;
        std::optional<QueuedPacket> enqueue;
    };
    // Returns false when the packet in `enqueue` was dropped because the queue was full.
    bool update(std::size_t index, Update u);

    // Removes the entry and destroys every packet still queued on it.
    void erase(std::size_t index);

    // Hands over every queued packet of the entry in FIFO order (the queue is left empty).
    std::vector<QueuedPacket> take_queue(std::size_t index);

    std::optional<std::size_t> oldest_resolved() const;
    std::optional<std::size_t> most_tried_pending() const;

    // One ageing sweep over the whole cache, in entry order. Permanent entries are skipped;
    // resolved entries lose one granularity of age and are removed at zero or below; pending
    // entries lose one granularity too and, at zero or below, either re-broadcast their request
    // (sub-interface of the packet at the head of their queue) and restart their wait, or - once
    // the retry limit is reached - are removed with everything they hold.
    SweepReport sweep();

    // Age a resolved entry gets on creation and on every use, and the wait a pending entry gets.
    // Both truncate, because the attributes are doubles while an age is a whole second. The
    // granularity is deliberately not offered as an integer: the sweep subtracts the double and
    // truncates the difference, which is not the same as subtracting a truncated granularity.
    std::int32_t resolved_age() const { return to_int_seconds(cfg_.age_timeout); }
    std::int32_t pending_age() const { return to_int_seconds(cfg_.response_wait_time); }

    // Destroys everything the cache holds (used when the module is torn down).
    void clear();

private:
    void drop(packet::Packet& pk);

    CacheConfig cfg_{};
    std::vector<CacheEntry> entries_;
    std::function<void(packet::Packet&)> on_drop_;
    std::function<void(netaddr::Ipv4Address, std::int32_t)> on_request_;
};

}  // namespace netlab::arp
