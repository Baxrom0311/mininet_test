// Total ordering and stable hashing. Hash constants were computed by an independent Python
// re-implementation of the documented algorithm (FNV-1a 64 over network-order bytes, seeded with the
// type tag, then the splitmix64 finaliser).
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <random>
#include <set>
#include <unordered_set>
#include <vector>

#include "netlab/netaddr/ids.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"
#include "netlab/netaddr/mac.hpp"
#include "netlab/netaddr/prefix.hpp"

using namespace netlab::netaddr;

TEST_CASE("hash: known values are platform independent") {
    static_assert(hash_value(MacAddress{0x00, 0x11, 0x22, 0x33, 0x44, 0x55}) == 0xde0d34852c33fda9ULL);
    static_assert(hash_value(Ipv4Address{192, 0, 2, 1}) == 0xb4e9d38f0f969dacULL);
    static_assert(hash_value(Ipv6Address::from_hextets({0x2001, 0xdb8, 0, 0, 0, 0, 0, 1})) == 0x6e2985e993719aeeULL);
    static_assert(hash_value(Port{80}) == 0x5eb0b3e183b034a9ULL);
    static_assert(hash_value(Asn{65000}) == 0xa7acd5d300902a41ULL);
    static_assert(hash_value(Ipv4Prefix{Ipv4Address{10, 0, 0, 0}, 8}) == 0xc673e5fbe98b9a9cULL);
    // Different prefix lengths of the same network hash differently.
    static_assert(hash_value(Ipv4Prefix{Ipv4Address{10, 0, 0, 0}, 8}) != hash_value(Ipv4Prefix{Ipv4Address{10, 0, 0, 0}, 9}));
    // StableHash functor is usable with unordered containers.
    std::unordered_set<Ipv4Address, StableHash<Ipv4Address>> s;
    s.insert(Ipv4Address{1, 2, 3, 4});
    s.insert(Ipv4Address{1, 2, 3, 4});
    CHECK(s.size() == 1);
    std::unordered_set<Ipv6Prefix, StableHash<Ipv6Prefix>> s6;
    s6.insert(Ipv6Prefix::default_route());
    CHECK(s6.count(Ipv6Prefix::default_route()) == 1);
}

TEST_CASE("hash: no trivial collisions over a random sample") {
    std::mt19937_64 g(5);
    std::set<std::uint64_t> seen;
    for (int i = 0; i < 20000; ++i) seen.insert(hash_value(Ipv4Address{static_cast<std::uint32_t>(g())}));
    CHECK(seen.size() == 20000);
    seen.clear();
    for (int i = 0; i < 20000; ++i) seen.insert(hash_value(Ipv6Address::from_u64(g(), g())));
    CHECK(seen.size() == 20000);
    seen.clear();
    for (int i = 0; i < 20000; ++i) seen.insert(hash_value(MacAddress::from_uint64(g())));
    CHECK(seen.size() == 20000);
}

namespace {
template <class T, class G>
void check_total_order(G gen, int n) {
    std::vector<T> v;
    for (int i = 0; i < n; ++i) v.push_back(gen());
    std::sort(v.begin(), v.end());
    for (std::size_t i = 1; i < v.size(); ++i) {
        CHECK(!(v[i] < v[i - 1]));
        CHECK((v[i - 1] < v[i]) == (v[i - 1] != v[i]));
        CHECK((v[i - 1] <=> v[i]) == (v[i] <=> v[i - 1] == std::strong_ordering::less ? std::strong_ordering::greater
                                      : v[i] == v[i - 1]                                 ? std::strong_ordering::equal
                                                                                         : std::strong_ordering::less));
    }
    // Sorting twice from different shuffles gives the same sequence.
    std::vector<T> w = v;
    std::mt19937_64 g(1);
    std::shuffle(w.begin(), w.end(), g);
    std::sort(w.begin(), w.end());
    CHECK(w == v);
}
}  // namespace

TEST_CASE("ordering: total and consistent for every value type") {
    std::mt19937_64 g(11);
    check_total_order<MacAddress>([&] { return MacAddress::from_uint64(g()); }, 500);
    check_total_order<Ipv4Address>([&] { return Ipv4Address{static_cast<std::uint32_t>(g())}; }, 500);
    check_total_order<Ipv6Address>([&] { return Ipv6Address::from_u64(g(), g()); }, 500);
    check_total_order<Ipv4Prefix>([&] { return Ipv4Prefix{Ipv4Address{static_cast<std::uint32_t>(g())}, static_cast<unsigned>(g() % 33)}; }, 500);
    check_total_order<Ipv6Prefix>([&] { return Ipv6Prefix{Ipv6Address::from_u64(g(), g()), static_cast<unsigned>(g() % 129)}; }, 500);
    check_total_order<Port>([&] { return Port{static_cast<std::uint16_t>(g())}; }, 500);
    check_total_order<VlanId>([&] { return VlanId{static_cast<std::uint16_t>(g())}; }, 500);
    check_total_order<Asn>([&] { return Asn{static_cast<std::uint32_t>(g())}; }, 500);
    check_total_order<RouterId>([&] { return RouterId{static_cast<std::uint32_t>(g())}; }, 500);
}

TEST_CASE("ordering: addresses sort numerically, prefixes by (network, length)") {
    static_assert(Ipv4Address{9, 255, 255, 255} < Ipv4Address{10, 0, 0, 0});
    static_assert(Ipv6Address::from_u64(0, ~0ULL) < Ipv6Address::from_u64(1, 0));
    static_assert(MacAddress{0, 0, 0, 0, 0, 1} < MacAddress{0, 0, 0, 0, 1, 0});
    static_assert(Ipv4Prefix{Ipv4Address{10, 0, 0, 0}, 8} < Ipv4Prefix{Ipv4Address{10, 0, 0, 0}, 16});
    static_assert(Ipv4Prefix{Ipv4Address{10, 0, 0, 0}, 16} < Ipv4Prefix{Ipv4Address{10, 0, 1, 0}, 24});
    static_assert(Ipv4Prefix{Ipv4Address{10, 0, 0, 0}, 16} < Ipv4Prefix{Ipv4Address{10, 1, 0, 0}, 8} == false);  // 10.1/8 normalises to 10/8
    static_assert(Ipv4Prefix{Ipv4Address{10, 1, 0, 0}, 8} == Ipv4Prefix{Ipv4Address{10, 0, 0, 0}, 8});
    static_assert(Ipv4Prefix::default_route() < Ipv4Prefix{Ipv4Address{0, 0, 0, 0}, 1});
}
