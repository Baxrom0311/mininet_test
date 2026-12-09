// Same model, same seed => bit-identical results for 1, 2 and 4 partitions and for 1, 2, 4 and
// 8 threads. The scenario exercises every path that could leak an ordering dependency: three
// hosts resolving each other, a next hop that never answers (retries and the give-up), cache
// replacement, resolved-entry expiry and the queue behind a pending entry.
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

#include "arpnet.hpp"

using namespace netlab;
using namespace netlab::arp;
using namespace netlab::arp::testing;

namespace {

netaddr::Ipv4Address ip(const char* s) { return *netaddr::Ipv4Address::parse(s); }

// Everything a run is allowed to be compared on: frames on the medium, what reached IP, the
// final cache of every host and every counter.
struct Outcome {
    std::vector<std::tuple<std::int64_t, std::int64_t, std::int64_t, std::int32_t, std::int32_t,
                           std::uint64_t, std::string>>
        frames;  // (host, time_ps, dest, proto, vlan, size, format)
    std::vector<std::tuple<std::int64_t, std::int64_t, std::uint64_t, std::int32_t>> up;  // to IP
    std::vector<std::tuple<std::int64_t, std::uint32_t, std::int64_t, std::int32_t, std::int32_t,
                           std::int32_t, std::size_t>>
        cache;  // (host, ip, mac, state, age, attempts, queued)
    std::vector<std::uint64_t> counters;
    std::uint64_t trace_hash = 0;
    std::size_t errors = 0;
    bool ok = false;

    bool operator==(const Outcome&) const = default;
};

void push_counters(std::vector<std::uint64_t>& out, const ArpCounters& c) {
    for (std::uint64_t v : {c.from_ip, c.sent_to_mac, c.to_ip, c.broadcast_sends, c.requests_sent,
                            c.replies_sent, c.requests_received, c.replies_received, c.arp_not_for_us,
                            c.learned, c.resolutions, c.queued, c.queue_drops, c.entries_created,
                            c.entries_expired, c.entries_failed, c.sweeps, c.lookup_failures,
                            c.unknown_stream_drops, c.vlan_drops, c.ipv6_handoffs, c.ipv6_dropped})
        out.push_back(v);
}

Outcome run_scenario(std::uint32_t partitions, std::uint32_t threads, std::uint64_t seed = 7,
                     bool efficiency = false, SimTime lookahead = SimTime{}) {
    NetworkConfig cfg;
    cfg.seed = seed;
    cfg.partitions = partitions;
    cfg.threads = threads;
    cfg.end_lookahead = lookahead;
    Fixture fx(cfg);
    fx.set_sim_efficiency(efficiency);

    CacheConfig p;
    p.cache_size = 2;           // forces replacement
    p.age_timeout = 40.0;       // forces expiry inside the run
    p.maximum_queue_size = 3;   // forces queue overflow
    p.request_retry_limit = 3;  // forces the give-up

    const char* names[] = {"A", "B", "C"};
    const char* addrs[] = {"10.0.0.1", "10.0.0.2", "10.0.0.3"};
    for (int i = 0; i < 3; ++i) {
        HostSpec s;
        s.name = names[i];
        s.ip = ip(addrs[i]);
        s.mac = i + 1;
        s.arp_params = p;
        // One host per partition when there is more than one.
        s.partition = static_cast<kernel::PartitionId>(static_cast<std::uint32_t>(i) % partitions);
        (void)fx.add_host(s);
    }
    fx.connect_all(us(20));

    // A: resolve B, flood a pending entry for an address nobody owns, resolve C (which evicts),
    // then come back to B after its entry has expired.
    std::vector<IpRequest> a_script = {IpRequest{sec(1.0), ip("10.0.0.2"), 500}};
    for (int i = 0; i < 5; ++i)
        a_script.push_back(IpRequest{sec(2.0) + SimTime::from_ms(i), ip("10.0.0.77"), 600});
    a_script.push_back(IpRequest{sec(3.0), ip("10.0.0.3"), 700});
    a_script.push_back(IpRequest{sec(60.5), ip("10.0.0.2"), 800});
    fx.script(fx.host(0), a_script);
    fx.script(fx.host(1), {IpRequest{sec(1.5), ip("10.0.0.3"), 550},
                           IpRequest{sec(30.5), ip("10.0.0.1"), 650}});
    fx.script(fx.host(2), {IpRequest{sec(2.5), ip("10.0.0.1"), 450}});

    (void)fx.net().sim().set_trace(kernel::TraceConfig{});
    Outcome o;
    o.ok = fx.run(sec(90.0)).has_value();
    o.errors = fx.net().errors().size();
    o.trace_hash = fx.net().sim().trace_hash();

    for (std::size_t i = 0; i < fx.hosts().size(); ++i) {
        Host& h = fx.host(i);
        const auto host = static_cast<std::int64_t>(i);
        for (const auto& f : Fixture::canonical(h.mac_hooks->sent))
            o.frames.emplace_back(host, f.at.ps(), f.dest_addr, f.protocol_type, f.vlan_id, f.size_bits,
                                  f.format);
        for (const auto& u : h.ip_hooks->up)
            o.up.emplace_back(host, u.at.ps(), u.size_bits, u.minor_port);
        IpArpV4* arp = fx.arp_of(h);
        if (!arp) continue;
        for (const auto& e : arp->cache().entries())
            o.cache.emplace_back(host, e.ip_addr.value(), e.phys_addr, static_cast<std::int32_t>(e.state),
                                 e.age, e.num_attempts, e.queue.size());
        push_counters(o.counters, arp->counters());
    }
    return o;
}

}  // namespace

TEST_CASE("ARP results are identical for 1/2/4 partitions and 1/2/4/8 threads",
          "[arp][determinism]") {
    const Outcome base = run_scenario(1, 1);
    REQUIRE(base.ok);
    CHECK(base.errors == 0);
    // The scenario really did exercise everything it claims to, so that the comparisons below
    // cannot pass by comparing nothing. Host A's counters are the first block.
    REQUIRE(base.counters.size() >= 22);
    CHECK(base.counters[4] == 5);   // requests_sent: three resolutions plus two retries
    CHECK(base.counters[11] == 5);  // queued
    CHECK(base.counters[12] == 2);  // queue_drops (maximum queue size 3)
    CHECK(base.counters[13] == 4);  // entries_created with a cache of two: replacement happened
    CHECK(base.counters[14] == 1);  // entries_expired
    CHECK(base.counters[15] == 1);  // entries_failed: the next hop nobody owns was given up
    CHECK(base.counters[16] == 19);  // sweeps
    REQUIRE(!base.frames.empty());
    REQUIRE(!base.up.empty());
    REQUIRE(!base.cache.empty());
    CHECK(base.trace_hash != 0);

    for (auto [parts, threads] : {std::pair{1u, 1u}, std::pair{1u, 2u}, std::pair{2u, 1u},
                                  std::pair{2u, 2u}, std::pair{2u, 4u}, std::pair{3u, 1u},
                                  std::pair{3u, 4u}, std::pair{3u, 8u}, std::pair{4u, 2u},
                                  std::pair{4u, 8u}}) {
        INFO("partitions " << parts << " threads " << threads);
        const Outcome r = run_scenario(parts, threads);
        CHECK(r.ok);
        CHECK(r.errors == 0);
        CHECK(r.frames == base.frames);
        CHECK(r.up == base.up);
        CHECK(r.cache == base.cache);
        CHECK(r.counters == base.counters);
        // The kernel's own execution trace must match too, which proves the event order and not
        // only the end state is partition- and thread-independent.
        CHECK(r.trace_hash == base.trace_hash);
    }
}

TEST_CASE("the efficiency mode is deterministic across partitions and threads too",
          "[arp][determinism]") {
    const Outcome base = run_scenario(1, 1, 7, /*efficiency=*/true);
    REQUIRE(base.ok);
    CHECK(base.errors == 0);
    for (auto [parts, threads] : {std::pair{2u, 2u}, std::pair{3u, 4u}, std::pair{4u, 8u}}) {
        INFO("partitions " << parts << " threads " << threads);
        const Outcome r = run_scenario(parts, threads, 7, true);
        CHECK(r.frames == base.frames);
        CHECK(r.up == base.up);
        CHECK(r.counters == base.counters);
        CHECK(r.trace_hash == base.trace_hash);
    }
}

TEST_CASE("a non-zero end lookahead changes nothing with the cache",
          "[arp][determinism]") {
    // With a run-ahead the partitions no longer execute one simulation instant together, which
    // is exactly the setting that exposes shared state outside the event order. The cache mode
    // keeps none: everything ARP decides is in its own process state, so the whole run - frames,
    // indications, caches, counters and the kernel's own execution trace - is identical to the
    // lockstep baseline. (The efficiency mode does keep shared state and refuses this
    // configuration; see test_efficiency.cpp.)
    const Outcome base = run_scenario(1, 1);
    REQUIRE(base.ok);
    for (auto [parts, threads] : {std::pair{2u, 2u}, std::pair{3u, 4u}, std::pair{4u, 8u}}) {
        for (SimTime lookahead : {us(20), SimTime::from_ms(1)}) {
            INFO("partitions " << parts << " threads " << threads << " lookahead " << lookahead.ps());
            const Outcome r = run_scenario(parts, threads, 7, false, lookahead);
            CHECK(r.ok);
            CHECK(r.errors == 0);
            CHECK(r.frames == base.frames);
            CHECK(r.up == base.up);
            CHECK(r.cache == base.cache);
            CHECK(r.counters == base.counters);
            CHECK(r.trace_hash == base.trace_hash);
        }
    }
}

TEST_CASE("the seed does not change anything, because ARP draws no random numbers",
          "[arp][determinism]") {
    // ARP is fully deterministic given its inputs: no backoff, no jitter, no distribution. A
    // different seed must therefore give exactly the same run, which also guards against an
    // accidental dependence on the RNG stream.
    const Outcome a = run_scenario(1, 1, 7);
    const Outcome b = run_scenario(1, 1, 999999);
    CHECK(a.frames == b.frames);
    CHECK(a.up == b.up);
    CHECK(a.cache == b.cache);
    CHECK(a.counters == b.counters);
}

TEST_CASE("the cache never depends on container iteration order", "[arp][determinism]") {
    // The cache is a vector scanned forwards, so the entry a lookup finds and the entry a
    // replacement evicts are fixed by insertion order. Running the same replacement scenario
    // many times must give the same answer every time.
    const Outcome first = run_scenario(2, 4);
    for (int i = 0; i < 4; ++i) CHECK(run_scenario(2, 4).cache == first.cache);
}
