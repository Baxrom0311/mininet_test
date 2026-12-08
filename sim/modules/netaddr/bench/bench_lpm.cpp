// Manual benchmark: LPM lookups per second. Not a ctest. Build Release with sanitizers off.
#include <chrono>
#include <cstdio>
#include <random>
#include <vector>

#include "netlab/netaddr/lpm.hpp"

using namespace netlab::netaddr;

namespace {
template <class A, class MakePrefix>
void run(const char* name, std::size_t n_prefixes, std::size_t n_lookups, MakePrefix make) {
    std::mt19937_64 g(12345);
    LpmTable<A, std::uint32_t> t;
    for (std::size_t i = 0; i < n_prefixes; ++i) t.insert(make(g), static_cast<std::uint32_t>(i));
    std::vector<A> probes;
    probes.reserve(n_lookups);
    for (std::size_t i = 0; i < n_lookups; ++i) {
        if constexpr (A::bits == 32) probes.push_back(A{static_cast<std::uint32_t>(g())});
        else probes.push_back(A::from_u64(g(), g()));
    }
    std::uint64_t sink = 0, hits = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (const auto& a : probes) {
        auto m = t.lookup(a);
        if (m) {
            sink += *m->value;
            ++hits;
        }
    }
    auto t1 = std::chrono::steady_clock::now();
    double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(n_lookups);
    std::printf("%-28s entries=%zu nodes=%zu lookups=%zu  %.1f ns/lookup  (%.2f M/s) hits=%zu sink=%llu\n", name, t.size(),
                t.node_count(), n_lookups, ns, 1e3 / ns, static_cast<std::size_t>(hits), static_cast<unsigned long long>(sink));
}
}  // namespace

int main() {
    const std::size_t lookups = 1'000'000;
    // IPv4 "internet-like": lengths concentrated at /16../24 plus a default route.
    run<Ipv4Address>("ipv4 500k /16-/24 + default", 500'000, lookups, [](std::mt19937_64& g) {
        static bool first = true;
        if (first) {
            first = false;
            return Ipv4Prefix::default_route();
        }
        return Ipv4Prefix{Ipv4Address{static_cast<std::uint32_t>(g())}, static_cast<unsigned>(16 + g() % 9)};
    });
    run<Ipv4Address>("ipv4 100k /8-/32", 100'000, lookups, [](std::mt19937_64& g) {
        return Ipv4Prefix{Ipv4Address{static_cast<std::uint32_t>(g())}, static_cast<unsigned>(8 + g() % 25)};
    });
    run<Ipv4Address>("ipv4 1k (enterprise FIB)", 1'000, lookups, [](std::mt19937_64& g) {
        return Ipv4Prefix{Ipv4Address{static_cast<std::uint32_t>(g())}, static_cast<unsigned>(8 + g() % 17)};
    });
    // IPv6: /32../64 under 2000::/3 so probes mostly miss unless we add a default.
    run<Ipv6Address>("ipv6 200k /32-/64 + default", 200'000, lookups, [](std::mt19937_64& g) {
        static bool first = true;
        if (first) {
            first = false;
            return Ipv6Prefix::default_route();
        }
        std::uint64_t hi = (g() & 0x1fffffffffffffffULL) | 0x2000000000000000ULL;
        return Ipv6Prefix{Ipv6Address::from_u64(hi, 0), static_cast<unsigned>(32 + g() % 33)};
    });
    return 0;
}
