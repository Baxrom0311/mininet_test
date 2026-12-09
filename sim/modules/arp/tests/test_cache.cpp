// The cache on its own: ageing, retry sequences, queue limits, the two replacement rules and
// the sentinel quirks of the entry-update procedure (spec-ethernet-arp.md 13.4, 13.5 and
// acceptance tests 29-32, 40).
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include "netlab/arp/cache.hpp"

using namespace netlab;
using namespace netlab::arp;

namespace {

netaddr::Ipv4Address ip(const char* s) { return *netaddr::Ipv4Address::parse(s); }

// A cache with counting callbacks and its own packet source, so no kernel is needed.
struct Harness {
    packet::PacketIdGenerator ids{0};
    ArpCache cache;
    std::size_t dropped = 0;
    std::vector<std::pair<std::uint32_t, std::int32_t>> requests;

    explicit Harness(CacheConfig cfg = {}) : cache(cfg) {
        cache.set_drop_handler([this](packet::Packet& pk) {
            ++dropped;
            pk = packet::Packet{};
        });
        cache.set_request_handler([this](netaddr::Ipv4Address a, std::int32_t s) {
            requests.emplace_back(a.value(), s);
        });
    }
    packet::Packet pk(std::uint64_t bits = 800) { return packet::Packet::abstract(ids, SimTime{}, bits); }

    // The "a packet for an unresolved next hop arrives" path of the process, so that the cache
    // tests exercise the same sequence the model drives.
    std::size_t start_pending(netaddr::Ipv4Address target, std::int32_t subintf = kSubintfPhysIntf) {
        auto idx = cache.create();
        REQUIRE(idx);
        (void)cache.update(*idx, ArpCache::Update{.state = EntryState::Pending,
                                                  .ip_addr = target,
                                                  .phys_addr = std::nullopt,
                                                  .age = cache.pending_age(),
                                                  .bump_attempts = true,
                                                  .enqueue = QueuedPacket{pk(), subintf}});
        requests.emplace_back(target.value(), subintf);
        return *idx;
    }
    std::size_t add_resolved(netaddr::Ipv4Address target, std::int64_t mac) {
        auto idx = cache.create();
        REQUIRE(idx);
        (void)cache.update(*idx, ArpCache::Update{.state = EntryState::Resolved,
                                                  .ip_addr = target,
                                                  .phys_addr = mac,
                                                  .age = cache.resolved_age(),
                                                  .bump_attempts = false,
                                                  .enqueue = std::nullopt});
        return *idx;
    }
};

}  // namespace

TEST_CASE("to_int_seconds truncates towards zero and saturates", "[arp][cache]") {
    CHECK(to_int_seconds(600.0) == 600);
    CHECK(to_int_seconds(5.9) == 5);
    CHECK(to_int_seconds(-5.9) == -5);
    CHECK(to_int_seconds(0.0) == 0);
    // The model's own C conversion would be undefined here; ours saturates.
    CHECK(to_int_seconds(1e100) == 2147483647);
    CHECK(to_int_seconds(-1e100) == -2147483648);
}

TEST_CASE("a fresh entry starts Free with the invalid address and no attempts", "[arp][cache]") {
    Harness h;
    auto idx = h.cache.create();
    REQUIRE(idx);
    CHECK(*idx == 0);
    const CacheEntry& e = h.cache.at(0);
    CHECK(e.state == EntryState::Free);
    CHECK(e.ip_addr.value() == kIpAddrInvalid);
    CHECK(e.phys_addr == kMacInvalid);
    CHECK(e.age == 0);
    CHECK(e.num_attempts == 0);
    CHECK(e.queue.empty());
}

TEST_CASE("the entry-update sentinels cannot be written", "[arp][cache]") {
    Harness h;
    auto idx = h.cache.create();
    REQUIRE(idx);
    // 0.0.0.0 is the "leave the address alone" sentinel, so an entry can never carry it.
    (void)h.cache.update(*idx, ArpCache::Update{.state = EntryState::Pending,
                                                .ip_addr = netaddr::Ipv4Address{0},
                                                .phys_addr = std::nullopt,
                                                .age = 5,
                                                .bump_attempts = true,
                                                .enqueue = std::nullopt});
    CHECK(h.cache.at(0).ip_addr.value() == kIpAddrInvalid);
    CHECK(h.cache.at(0).num_attempts == 1);
    // -2 is both "no address" and "leave the address alone", so a learnt MAC never resets.
    (void)h.cache.update(*idx, ArpCache::Update{.state = std::nullopt,
                                                .ip_addr = ip("10.0.0.5"),
                                                .phys_addr = 42,
                                                .age = std::nullopt,
                                                .bump_attempts = false,
                                                .enqueue = std::nullopt});
    CHECK(h.cache.at(0).phys_addr == 42);
    (void)h.cache.update(*idx, ArpCache::Update{.state = std::nullopt,
                                                .ip_addr = std::nullopt,
                                                .phys_addr = kMacInvalid,
                                                .age = std::nullopt,
                                                .bump_attempts = false,
                                                .enqueue = std::nullopt});
    CHECK(h.cache.at(0).phys_addr == 42);
    // bump_attempts adds one; it never assigns.
    (void)h.cache.update(*idx, ArpCache::Update{.state = std::nullopt,
                                                .ip_addr = std::nullopt,
                                                .phys_addr = std::nullopt,
                                                .age = std::nullopt,
                                                .bump_attempts = true,
                                                .enqueue = std::nullopt});
    CHECK(h.cache.at(0).num_attempts == 2);
}

TEST_CASE("a resolved entry is removed on the sweep where its age reaches zero", "[arp][cache]") {
    // Age timeout 600, granularity 5: the entry survives 119 sweeps and goes on the 120th.
    Harness h;
    h.add_resolved(ip("10.0.0.2"), 2);
    for (int i = 1; i < 120; ++i) {
        const auto r = h.cache.sweep();
        CHECK(r.resolved_expired == 0);
        CHECK(h.cache.at(0).age == 600 - 5 * i);
    }
    const auto last = h.cache.sweep();
    CHECK(last.resolved_expired == 1);
    CHECK(h.cache.empty());
}

TEST_CASE("any use refreshes a resolved entry's age", "[arp][cache]") {
    Harness h;
    h.add_resolved(ip("10.0.0.2"), 2);
    for (int i = 0; i < 100; ++i) (void)h.cache.sweep();
    CHECK(h.cache.at(0).age == 100);
    (void)h.cache.update(0, ArpCache::Update{.state = std::nullopt,
                                             .ip_addr = std::nullopt,
                                             .phys_addr = std::nullopt,
                                             .age = h.cache.resolved_age(),
                                             .bump_attempts = false,
                                             .enqueue = std::nullopt});
    CHECK(h.cache.at(0).age == 600);
}

TEST_CASE("a pending entry is retried up to the limit and then given up", "[arp][cache]") {
    // Wait time 5 and granularity 5: every sweep expires the wait, so retries 2, 3 and 4 go out
    // on the first three sweeps and the fourth sweep destroys the entry and its packets.
    Harness h;
    h.start_pending(ip("10.0.0.9"));
    REQUIRE(h.requests.size() == 1);
    CHECK(h.cache.at(0).num_attempts == 1);
    for (int attempt = 2; attempt <= 4; ++attempt) {
        const auto r = h.cache.sweep();
        CHECK(r.pending_retried == 1);
        CHECK(r.pending_failed == 0);
        CHECK(h.cache.at(0).num_attempts == attempt);
        CHECK(h.cache.at(0).age == 5);
        CHECK(h.requests.size() == static_cast<std::size_t>(attempt));
    }
    const auto last = h.cache.sweep();
    CHECK(last.pending_retried == 0);
    CHECK(last.pending_failed == 1);
    CHECK(last.packets_dropped == 1);
    // The address is reported so the caller can name it in the "can not be reached" message.
    REQUIRE(last.failed.size() == 1);
    CHECK(last.failed[0] == ip("10.0.0.9"));
    CHECK(h.dropped == 1);
    CHECK(h.cache.empty());
    CHECK(h.requests.size() == 4);  // the retry limit counts the first request
}

TEST_CASE("the retry uses the sub-interface of the packet at the head of the queue", "[arp][cache]") {
    CacheConfig cfg;
    cfg.maximum_queue_size = 3;
    Harness h(cfg);
    h.start_pending(ip("10.0.0.9"), 2);
    (void)h.cache.update(0, ArpCache::Update{.state = std::nullopt,
                                             .ip_addr = std::nullopt,
                                             .phys_addr = std::nullopt,
                                             .age = std::nullopt,
                                             .bump_attempts = false,
                                             .enqueue = QueuedPacket{h.pk(), 7}});
    (void)h.cache.sweep();
    REQUIRE(h.requests.size() == 2);
    CHECK(h.requests[1].second == 2);
}

TEST_CASE("a pending entry with an empty queue still retries", "[arp][cache]") {
    // Only reachable with a maximum queue size of zero, where the real model would dereference a
    // null pointer; we fall back to the physical interface.
    CacheConfig cfg;
    cfg.maximum_queue_size = 0;
    Harness h(cfg);
    h.start_pending(ip("10.0.0.9"), 4);
    CHECK(h.dropped == 1);
    CHECK(h.cache.at(0).queue.empty());
    const auto r = h.cache.sweep();
    CHECK(r.pending_retried == 1);
    REQUIRE(h.requests.size() == 2);
    CHECK(h.requests[1].second == kSubintfPhysIntf);
}

TEST_CASE("the queue holds at most Maximum Queue Size packets", "[arp][cache]") {
    // Acceptance test 29: twelve packets with a limit of ten; the eleventh and twelfth are
    // destroyed at once and the ten survivors leave in FIFO order.
    CacheConfig cfg;
    cfg.maximum_queue_size = 10;
    Harness h(cfg);
    std::vector<packet::PacketId> order;
    const std::size_t idx = h.start_pending(ip("10.0.0.9"));
    order.push_back(h.cache.at(idx).queue.front().pk.id());
    for (int i = 1; i < 12; ++i) {
        auto p = h.pk();
        const auto id = p.id();
        const bool kept = h.cache.update(idx, ArpCache::Update{.state = std::nullopt,
                                                               .ip_addr = std::nullopt,
                                                               .phys_addr = std::nullopt,
                                                               .age = std::nullopt,
                                                               .bump_attempts = false,
                                                               .enqueue = QueuedPacket{std::move(p), 0}});
        CHECK(kept == (i < 10));
        if (kept) order.push_back(id);
    }
    CHECK(h.dropped == 2);
    CHECK(h.cache.at(idx).queue.size() == 10);
    auto queued = h.cache.take_queue(idx);
    REQUIRE(queued.size() == 10);
    for (std::size_t i = 0; i < queued.size(); ++i) CHECK(queued[i].pk.id() == order[i]);
    CHECK(h.cache.at(idx).queue.empty());
}

TEST_CASE("replacement evicts the resolved entry closest to expiry", "[arp][cache]") {
    // Acceptance test 32: cache size 2, X resolved first then Y, then a third next hop arrives.
    CacheConfig cfg;
    cfg.cache_size = 2;
    Harness h(cfg);
    h.add_resolved(ip("10.0.0.2"), 2);
    (void)h.cache.sweep();  // X loses 5 seconds, Y does not exist yet
    h.add_resolved(ip("10.0.0.3"), 3);
    CHECK(h.cache.at(0).age == 595);
    CHECK(h.cache.at(1).age == 600);
    CHECK(h.cache.oldest_resolved() == std::optional<std::size_t>{0});
    const std::size_t z = h.start_pending(ip("10.0.0.4"));
    CHECK(h.cache.size() == 2);
    CHECK(z == 1);
    CHECK(h.cache.at(0).ip_addr == ip("10.0.0.3"));
    CHECK(h.cache.at(1).ip_addr == ip("10.0.0.4"));
}

TEST_CASE("equal ages make the last resolved entry the victim", "[arp][cache]") {
    CacheConfig cfg;
    cfg.cache_size = 3;
    Harness h(cfg);
    h.add_resolved(ip("10.0.0.2"), 2);
    h.add_resolved(ip("10.0.0.3"), 3);
    h.add_resolved(ip("10.0.0.4"), 4);
    CHECK(h.cache.oldest_resolved() == std::optional<std::size_t>{2});
    h.start_pending(ip("10.0.0.5"));
    CHECK(h.cache.at(0).ip_addr == ip("10.0.0.2"));
    CHECK(h.cache.at(1).ip_addr == ip("10.0.0.3"));
    CHECK(h.cache.at(2).ip_addr == ip("10.0.0.5"));
}

TEST_CASE("with no resolved entry the most-tried pending one is evicted", "[arp][cache]") {
    // Acceptance test 40: X with one attempt, Y with three, then a packet for Z.
    CacheConfig cfg;
    cfg.cache_size = 2;
    Harness h(cfg);
    h.start_pending(ip("10.0.0.2"));
    h.start_pending(ip("10.0.0.3"));
    (void)h.cache.sweep();  // both reach attempt 2
    (void)h.cache.update(1, ArpCache::Update{.state = std::nullopt,
                                             .ip_addr = std::nullopt,
                                             .phys_addr = std::nullopt,
                                             .age = std::nullopt,
                                             .bump_attempts = true,
                                             .enqueue = std::nullopt});
    CHECK(h.cache.at(0).num_attempts == 2);
    CHECK(h.cache.at(1).num_attempts == 3);
    CHECK(h.cache.most_tried_pending() == std::optional<std::size_t>{1});
    const std::size_t before = h.dropped;
    h.start_pending(ip("10.0.0.4"));
    CHECK(h.dropped == before + 1);  // Y's queued packet goes with it
    CHECK(h.cache.at(0).ip_addr == ip("10.0.0.2"));
    CHECK(h.cache.at(1).ip_addr == ip("10.0.0.4"));
    CHECK(h.cache.at(1).num_attempts == 1);
}

TEST_CASE("a resolved entry is always preferred over a pending one", "[arp][cache]") {
    CacheConfig cfg;
    cfg.cache_size = 2;
    Harness h(cfg);
    h.add_resolved(ip("10.0.0.2"), 2);  // full age
    h.start_pending(ip("10.0.0.3"));    // several attempts
    (void)h.cache.sweep();
    (void)h.cache.sweep();
    CHECK(h.cache.at(1).num_attempts == 3);
    h.start_pending(ip("10.0.0.4"));
    CHECK(h.cache.at(0).ip_addr == ip("10.0.0.3"));
    CHECK(h.cache.at(1).ip_addr == ip("10.0.0.4"));
}

TEST_CASE("a pending entry with no attempt is never a victim", "[arp][cache]") {
    CacheConfig cfg;
    cfg.cache_size = 1;
    Harness h(cfg);
    auto idx = h.cache.create();
    REQUIRE(idx);
    (void)h.cache.update(*idx, ArpCache::Update{.state = EntryState::Pending,
                                                .ip_addr = ip("10.0.0.2"),
                                                .phys_addr = std::nullopt,
                                                .age = 5,
                                                .bump_attempts = false,
                                                .enqueue = std::nullopt});
    CHECK(h.cache.at(0).num_attempts == 0);
    CHECK(!h.cache.most_tried_pending().has_value());
    CHECK(!h.cache.oldest_resolved().has_value());
    CHECK(!h.cache.create().has_value());  // the model ends the simulation here
    CHECK(h.cache.size() == 1);
}

TEST_CASE("a permanent entry never ages", "[arp][cache]") {
    Harness h;
    auto idx = h.cache.create();
    REQUIRE(idx);
    (void)h.cache.update(*idx, ArpCache::Update{.state = EntryState::Permanent,
                                                .ip_addr = ip("10.0.0.2"),
                                                .phys_addr = 2,
                                                .age = 10,
                                                .bump_attempts = false,
                                                .enqueue = std::nullopt});
    for (int i = 0; i < 50; ++i) {
        const auto r = h.cache.sweep();
        CHECK(r.resolved_expired == 0);
        CHECK(r.pending_failed == 0);
    }
    CHECK(h.cache.size() == 1);
    CHECK(h.cache.at(0).age == 10);
}

TEST_CASE("a sweep that removes an entry still visits the rest", "[arp][cache]") {
    CacheConfig cfg;
    cfg.cache_size = 4;
    cfg.age_timeout = 5.0;  // every resolved entry dies on the first sweep
    Harness h(cfg);
    h.add_resolved(ip("10.0.0.2"), 2);
    h.add_resolved(ip("10.0.0.3"), 3);
    h.add_resolved(ip("10.0.0.4"), 4);
    h.add_resolved(ip("10.0.0.5"), 5);
    const auto r = h.cache.sweep();
    CHECK(r.resolved_expired == 4);
    CHECK(h.cache.empty());
}

TEST_CASE("find is a linear scan by IP address", "[arp][cache]") {
    Harness h;
    h.add_resolved(ip("10.0.0.2"), 2);
    h.add_resolved(ip("10.0.0.3"), 3);
    CHECK(h.cache.find(ip("10.0.0.2")) == std::optional<std::size_t>{0});
    CHECK(h.cache.find(ip("10.0.0.3")) == std::optional<std::size_t>{1});
    CHECK(!h.cache.find(ip("10.0.0.4")).has_value());
    h.cache.erase(0);
    CHECK(h.cache.find(ip("10.0.0.3")) == std::optional<std::size_t>{0});
}

TEST_CASE("truncating ages reproduce the model's integer arithmetic", "[arp][cache]") {
    // The three timer attributes are doubles while the age is a whole number of seconds, so a
    // fractional granularity truncates on every decrement.
    CacheConfig cfg;
    cfg.age_timeout = 600.7;
    cfg.timer_granularity = 2.5;
    Harness h(cfg);
    h.add_resolved(ip("10.0.0.2"), 2);
    CHECK(h.cache.at(0).age == 600);  // 600.7 truncated on assignment
    (void)h.cache.sweep();
    CHECK(h.cache.at(0).age == 597);  // 600 - 2.5 = 597.5, truncated
    (void)h.cache.sweep();
    CHECK(h.cache.at(0).age == 594);  // 597 - 2.5 = 594.5, truncated
}
