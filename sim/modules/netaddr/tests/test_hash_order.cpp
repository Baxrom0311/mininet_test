// Stable hashing and total ordering. The hash pins below were produced by an independent
// Python implementation of FNV-1a 64 + the SplitMix64 finaliser over the documented byte
// sequence (domain tag, then big-endian value bytes), so they verify the algorithm, not the
// code against itself.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <set>
#include <unordered_set>
#include <vector>

#include "netlab/netaddr/hash.hpp"
#include "netlab/netaddr/ids.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"
#include "netlab/netaddr/mac.hpp"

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
};

// Checks the three-way comparison is a strict total order consistent with == on a sample.
template <class T>
void check_total_order(std::vector<T> v) {
    std::sort(v.begin(), v.end());
    CHECK(std::is_sorted(v.begin(), v.end()));
    for (std::size_t i = 0; i + 1 < v.size(); ++i) {
        const auto c = v[i] <=> v[i + 1];
        CHECK(c != std::strong_ordering::greater);
        CHECK((c == std::strong_ordering::equal) == (v[i] == v[i + 1]));
        CHECK((v[i] == v[i + 1]) == (v[i].stable_hash() == v[i + 1].stable_hash()));
    }
    for (std::size_t i = 0; i < v.size(); ++i) {
        CHECK((v[i] <=> v[i]) == std::strong_ordering::equal);
        const std::size_t j = (i * 31 + 7) % v.size();
        const bool lt = v[i] < v[j], gt = v[j] < v[i], eq = v[i] == v[j];
        CHECK((lt ? 1 : 0) + (gt ? 1 : 0) + (eq ? 1 : 0) == 1);
    }
}
}  // namespace

TEST_CASE("stable hash: pinned values from an independent implementation") {
    static_assert(MacAddress{0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E}.stable_hash() == 0x4543fd92ed697235ULL);
    static_assert(Ipv4Address{192, 0, 2, 1}.stable_hash() == 0x6dd98c23c5f52cadULL);
    static_assert(Ipv4Prefix{Ipv4Address{10, 1, 2, 0}, 24}.stable_hash() == 0x4eddcba8c75e72f3ULL);
    static_assert(Ipv6Address{0x20010db800000000ULL, 1}.stable_hash() == 0x725218b6b5b120c5ULL);
    static_assert(Ipv6Prefix{Ipv6Address{0x20010db800000000ULL, 0}, 32}.stable_hash() == 0x26a9cd231c9679f0ULL);
    static_assert(Port{80}.stable_hash() == 0x7fdc86a2f2a5dde0ULL);
    static_assert(VlanId{100}.stable_hash() == 0xbf33c9d3d60c5841ULL);
    static_assert(Asn{65546}.stable_hash() == 0x26636f2e676e80a8ULL);
    static_assert(RouterId{0x01010101u}.stable_hash() == 0x6e578a976749b482ULL);
    CHECK(Ipv4Address{192, 0, 2, 1}.stable_hash() == 0x6dd98c23c5f52cadULL);  // also at run time

    // Host bits do not take part in a prefix's identity or hash.
    CHECK(Ipv4Prefix{Ipv4Address{10, 1, 2, 77}, 24}.stable_hash() == 0x4eddcba8c75e72f3ULL);
    // Domain tags separate equal bit patterns of different types.
    CHECK(Ipv4Address{0x01010101u}.stable_hash() != RouterId{0x01010101u}.stable_hash());
    CHECK(Port{80}.stable_hash() != VlanId{80}.stable_hash());
    CHECK(Ipv4Address{0}.stable_hash() != Ipv6Address{}.stable_hash());
    CHECK(Ipv4Prefix{Ipv4Address{10, 0, 0, 0}, 8}.stable_hash() != Ipv4Prefix{Ipv4Address{10, 0, 0, 0}, 9}.stable_hash());
}

TEST_CASE("stable hash: builder primitives") {
    // u16/u32/u64 feed the same bytes as the explicit big-endian byte sequence.
    CHECK(StableHash{}.u32(0x01020304u).finish() == StableHash{}.byte(1).byte(2).byte(3).byte(4).finish());
    CHECK(StableHash{}.u64(0x0102030405060708ULL).finish() ==
          StableHash{}.u32(0x01020304u).u32(0x05060708u).finish());
    CHECK(StableHash{'x'}.finish() != StableHash{'y'}.finish());
    CHECK(StableHash{}.finish() != 0);
    const std::array<std::uint8_t, 3> a{1, 2, 3};
    CHECK(StableHash{}.bytes(a).finish() == StableHash{}.byte(1).byte(2).byte(3).finish());
}

TEST_CASE("stable hash: no collisions on a large random sample and usable in unordered containers") {
    Rng rng{7};
    std::unordered_set<Ipv4Address, StableHasher<Ipv4Address>> seen;
    std::set<std::uint64_t> hashes;
    for (int i = 0; i < 20000; ++i) {
        const Ipv4Address a{static_cast<std::uint32_t>(rng.next())};
        seen.insert(a);
        hashes.insert(a.stable_hash());
    }
    CHECK(hashes.size() == seen.size());
    // Sequential addresses hash far apart (no structure leaks through).
    std::set<std::uint64_t> seq;
    for (std::uint32_t i = 0; i < 65536; ++i) seq.insert(Ipv4Address{0x0A000000u + i}.stable_hash());
    CHECK(seq.size() == 65536);
    std::set<std::uint64_t> seq6;
    for (std::uint64_t i = 0; i < 65536; ++i) seq6.insert(Ipv6Address{0x20010db800000000ULL, i}.stable_hash());
    CHECK(seq6.size() == 65536);
    std::unordered_set<Ipv6Prefix, StableHasher<Ipv6Prefix>> p6;
    p6.insert(Ipv6Prefix{Ipv6Address{0x20010db800000000ULL, 0}, 32});
    p6.insert(Ipv6Prefix{Ipv6Address{0x20010db800000000ULL, 5}, 32});  // same prefix once host bits go
    CHECK(p6.size() == 1);
}

TEST_CASE("ordering: every value type is strictly totally ordered") {
    Rng rng{11};
    std::vector<MacAddress> macs;
    std::vector<Ipv4Address> a4;
    std::vector<Ipv4Prefix> p4;
    std::vector<Ipv6Address> a6;
    std::vector<Ipv6Prefix> p6;
    std::vector<Port> ports;
    std::vector<VlanId> vlans;
    std::vector<Asn> asns;
    std::vector<RouterId> rids;
    for (int i = 0; i < 2000; ++i) {
        macs.push_back(MacAddress::from_uint64(rng.next() & (i % 3 ? 0xFFFFFFFFFFFFULL : 0xFF00000000FFULL)));
        a4.emplace_back(static_cast<std::uint32_t>(rng.next() & (i % 2 ? 0xFFFFFFFFu : 0x0000FFFFu)));
        p4.emplace_back(Ipv4Address{static_cast<std::uint32_t>(rng.next() & 0xFF0000FFu)}, static_cast<unsigned>(rng.next() % 33));
        a6.emplace_back(rng.next() & (i % 2 ? ~0ULL : 0xFFULL), rng.next() & 0xF);
        p6.emplace_back(Ipv6Address{rng.next() & 0xFF00000000000000ULL, rng.next() & 0xFF}, static_cast<unsigned>(rng.next() % 129));
        ports.emplace_back(static_cast<std::uint16_t>(rng.next() & 0x3FF));
        vlans.emplace_back(static_cast<std::uint16_t>(rng.next() & 0xFFF));
        asns.emplace_back(static_cast<std::uint32_t>(rng.next() & (i % 2 ? 0xFFFFFFFFu : 0xFFFFu)));
        rids.emplace_back(static_cast<std::uint32_t>(rng.next() & 0xFFFF));
    }
    check_total_order(macs);
    check_total_order(a4);
    check_total_order(p4);
    check_total_order(a6);
    check_total_order(p6);
    check_total_order(ports);
    check_total_order(vlans);
    check_total_order(asns);
    check_total_order(rids);
}

TEST_CASE("ordering: prefixes sort by network then length, matching a manual tuple compare") {
    Rng rng{13};
    std::vector<Ipv4Prefix> v;
    for (int i = 0; i < 3000; ++i) {
        v.emplace_back(Ipv4Address{static_cast<std::uint32_t>(rng.next() & 0xFF0F00FFu)}, static_cast<unsigned>(rng.next() % 33));
    }
    auto manual = v;
    std::sort(manual.begin(), manual.end(), [](const Ipv4Prefix& x, const Ipv4Prefix& y) {
        if (x.network().value() != y.network().value()) return x.network().value() < y.network().value();
        return x.length() < y.length();
    });
    std::sort(v.begin(), v.end());
    CHECK(v == manual);

    std::vector<Ipv6Prefix> w;
    for (int i = 0; i < 3000; ++i) {
        w.emplace_back(Ipv6Address{rng.next() & 0xFF000000000000FFULL, rng.next() & 0xF00FULL}, static_cast<unsigned>(rng.next() % 129));
    }
    auto manual6 = w;
    std::sort(manual6.begin(), manual6.end(), [](const Ipv6Prefix& x, const Ipv6Prefix& y) {
        if (x.network().bytes() != y.network().bytes()) return x.network().bytes() < y.network().bytes();
        return x.length() < y.length();
    });
    std::sort(w.begin(), w.end());
    CHECK(w == manual6);
}
