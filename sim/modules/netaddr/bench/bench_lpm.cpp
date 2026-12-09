// Manual benchmark: longest-prefix-match lookups on the path-compressed trie versus a
// "one ordered map, probe every length" baseline. Wall-clock timing is fine here: this is a
// tool, not part of a simulation. Build Release with sanitizers off for meaningful numbers.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <vector>

#include "netlab/netaddr/lpm.hpp"

using namespace netlab::netaddr;

namespace {

struct Rng {
    std::uint64_t s;
    std::uint64_t next() {
        std::uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
    std::uint32_t below(std::uint32_t n) { return static_cast<std::uint32_t>(next() % n); }
};

// Roughly the shape of a public BGP table: mostly /24, then /22-/23, /19-/21, a few short ones.
unsigned pick_len4(Rng& rng) {
    const std::uint32_t r = rng.below(100);
    if (r < 55) return 24;
    if (r < 70) return 22 + rng.below(2);
    if (r < 85) return 19 + rng.below(3);
    if (r < 93) return 16 + rng.below(3);
    if (r < 97) return 25 + rng.below(8);
    return 8 + rng.below(8);
}
unsigned pick_len6(Rng& rng) {
    const std::uint32_t r = rng.below(100);
    if (r < 45) return 48;
    if (r < 65) return 32;
    if (r < 80) return 40 + rng.below(8);
    if (r < 92) return 29 + rng.below(3);
    if (r < 97) return 64;
    return 128;
}

double now_ns() {
    return static_cast<double>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

template <class Table, class Addr>
double time_lookups(const Table& t, const std::vector<Addr>& q, std::size_t& hits) {
    hits = 0;
    const double t0 = now_ns();
    for (const auto& a : q) {
        if (t.lookup(a)) ++hits;
    }
    return (now_ns() - t0) / static_cast<double>(q.size());
}

void bench_ipv4(std::size_t n_prefixes, std::size_t n_lookups) {
    Rng rng{1};
    Ipv4PrefixTable<std::uint32_t> t;
    std::map<Ipv4Prefix, std::uint32_t> baseline;
    const double b0 = now_ns();
    for (std::uint32_t i = 0; i < n_prefixes; ++i) {
        // Spread prefixes over the unicast space (1.0.0.0 .. 223.255.255.255) like a global table.
        const std::uint32_t addr = 0x01000000u + static_cast<std::uint32_t>(rng.next() % 0xDEFFFFFFu);
        const Ipv4Prefix p{Ipv4Address{addr}, pick_len4(rng)};
        t.insert(p, i);
        baseline[p] = i;
    }
    t.insert(Ipv4Prefix::default_route(), 0);
    baseline[Ipv4Prefix::default_route()] = 0;
    const double build_ms = (now_ns() - b0) / 1e6;

    std::vector<Ipv4Address> q;
    q.reserve(n_lookups);
    for (std::size_t i = 0; i < n_lookups; ++i) q.emplace_back(static_cast<std::uint32_t>(rng.next()));

    std::size_t hits = 0;
    const double trie_ns = time_lookups(t, q, hits);

    // Baseline: probe the ordered map once per candidate length, longest first.
    std::size_t base_hits = 0;
    const double m0 = now_ns();
    for (const auto& a : q) {
        for (int len = 32; len >= 0; --len) {
            if (baseline.find(Ipv4Prefix{a, static_cast<unsigned>(len)}) != baseline.end()) {
                ++base_hits;
                break;
            }
        }
    }
    const double map_ns = (now_ns() - m0) / static_cast<double>(q.size());

    std::printf("IPv4: %zu prefixes (%zu trie nodes), build %.1f ms\n", t.size(), t.node_count(), build_ms);
    std::printf("  trie lookup: %.1f ns/lookup over %zu lookups (%zu matched)\n", trie_ns, q.size(), hits);
    std::printf("  map-per-length baseline: %.1f ns/lookup (%zu matched)\n", map_ns, base_hits);
}

void bench_ipv6(std::size_t n_prefixes, std::size_t n_lookups) {
    Rng rng{2};
    Ipv6PrefixTable<std::uint32_t> t;
    const double b0 = now_ns();
    for (std::uint32_t i = 0; i < n_prefixes; ++i) {
        const std::uint64_t hi = 0x2000000000000000ULL | (rng.next() >> 3);  // 2000::/3 global unicast
        const Ipv6Prefix p{Ipv6Address{hi, rng.next()}, pick_len6(rng)};
        t.insert(p, i);
    }
    t.insert(Ipv6Prefix::default_route(), 0);
    const double build_ms = (now_ns() - b0) / 1e6;
    std::vector<Ipv6Address> q;
    q.reserve(n_lookups);
    for (std::size_t i = 0; i < n_lookups; ++i) q.emplace_back(0x2000000000000000ULL | (rng.next() >> 3), rng.next());
    std::size_t hits = 0;
    const double trie_ns = time_lookups(t, q, hits);
    std::printf("IPv6: %zu prefixes (%zu trie nodes), build %.1f ms\n", t.size(), t.node_count(), build_ms);
    std::printf("  trie lookup: %.1f ns/lookup over %zu lookups (%zu matched)\n", trie_ns, q.size(), hits);
}

}  // namespace

int main() {
    bench_ipv4(1000, 1'000'000);
    bench_ipv4(100'000, 1'000'000);
    bench_ipv4(900'000, 1'000'000);
    bench_ipv6(100'000, 1'000'000);
    return 0;
}
