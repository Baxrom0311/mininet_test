#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "netlab/netaddr/lpm.hpp"

using namespace netlab::netaddr;

namespace {

// Deterministic generator (SplitMix64) so every run exercises the same tables.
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

Ipv4Prefix p4(const char* s) { return Ipv4Prefix::parse(s).value(); }
Ipv4Address a4(const char* s) { return Ipv4Address::parse(s).value(); }
Ipv6Prefix p6(const char* s) { return Ipv6Prefix::parse(s).value(); }
Ipv6Address a6(const char* s) { return Ipv6Address::parse(s).value(); }

// Brute force reference: longest prefix among all that contain the address.
template <class Prefix, class Address>
std::optional<std::pair<Prefix, std::uint32_t>> brute(const std::vector<std::pair<Prefix, std::uint32_t>>& all,
                                                      const Address& a) {
    std::optional<std::pair<Prefix, std::uint32_t>> best;
    for (const auto& [p, v] : all) {
        if (p.contains(a) && (!best || p.length() > best->first.length())) best = std::pair{p, v};
    }
    return best;
}

// Random IPv4 prefixes drawn from a few overlapping aggregates so that nesting is common.
Ipv4Prefix random_prefix4(Rng& rng) {
    static constexpr unsigned lens[] = {0, 8, 10, 12, 16, 18, 20, 22, 24, 24, 24, 25, 26, 28, 30, 31, 32};
    const unsigned len = lens[rng.below(sizeof(lens) / sizeof(lens[0]))];
    std::uint32_t addr = static_cast<std::uint32_t>(rng.next());
    switch (rng.below(4)) {
        case 0: addr = 0x0A000000u | (addr & 0x00FFFFFFu); break;  // 10/8
        case 1: addr = 0xC0A80000u | (addr & 0x0000FFFFu); break;  // 192.168/16
        case 2: addr = 0xAC100000u | (addr & 0x000FFFFFu); break;  // 172.16/12
        default: break;
    }
    return Ipv4Prefix{Ipv4Address{addr}, len};
}
Ipv4Address random_query4(Rng& rng, const std::vector<std::pair<Ipv4Prefix, std::uint32_t>>& all) {
    if (rng.below(2) == 0 || all.empty()) return Ipv4Address{static_cast<std::uint32_t>(rng.next())};
    const auto& p = all[rng.below(static_cast<std::uint32_t>(all.size()))].first;
    const std::uint32_t host = static_cast<std::uint32_t>(rng.next()) & p.wildcard().value();
    return Ipv4Address{p.network().value() | host};
}

Ipv6Prefix random_prefix6(Rng& rng) {
    static constexpr unsigned lens[] = {0, 16, 29, 32, 32, 40, 44, 48, 48, 48, 56, 60, 63, 64, 64, 65, 96, 112, 127, 128};
    const unsigned len = lens[rng.below(sizeof(lens) / sizeof(lens[0]))];
    std::uint64_t hi = rng.next();
    std::uint64_t lo = rng.next();
    switch (rng.below(3)) {
        case 0: hi = 0x20010db800000000ULL | (hi & 0x00000000FFFFFFFFULL); break;  // 2001:db8::/32
        case 1: hi = 0xfd00000000000000ULL | (hi & 0x00FFFFFFFFFFFFFFULL); break;  // fd00::/8
        default: break;
    }
    return Ipv6Prefix{Ipv6Address{hi, lo}, len};
}
Ipv6Address random_query6(Rng& rng, const std::vector<std::pair<Ipv6Prefix, std::uint32_t>>& all) {
    if (rng.below(2) == 0 || all.empty()) return Ipv6Address{rng.next(), rng.next()};
    const auto& p = all[rng.below(static_cast<std::uint32_t>(all.size()))].first;
    const Ipv6Address m = p.mask();
    return Ipv6Address{p.network().hi() | (rng.next() & ~m.hi()), p.network().lo() | (rng.next() & ~m.lo())};
}

template <class Prefix, class Address>
void check_against_brute(const PrefixTable<Prefix, std::uint32_t>& t,
                         const std::vector<std::pair<Prefix, std::uint32_t>>& all, const std::vector<Address>& queries) {
    std::size_t mismatches = 0;
    for (const auto& q : queries) {
        auto got = t.lookup(q);
        auto want = brute(all, q);
        if (got.has_value() != want.has_value()) {
            ++mismatches;
            continue;
        }
        if (got && (got->prefix != want->first || *got->value != want->second)) ++mismatches;
    }
    CHECK(mismatches == 0);
}

template <class Prefix>
void check_iteration_sorted(const PrefixTable<Prefix, std::uint32_t>& t,
                            std::vector<std::pair<Prefix, std::uint32_t>> all) {
    std::sort(all.begin(), all.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    std::vector<std::pair<Prefix, std::uint32_t>> seen;
    for (auto e : t) seen.emplace_back(e.prefix, e.value);
    CHECK(seen == all);
    CHECK(t.size() == all.size());
    CHECK(t.node_count() <= 2 * all.size() + 1);
}

}  // namespace

TEST_CASE("lpm: basic insert, lookup, find, erase") {
    Ipv4PrefixTable<std::string> t;
    CHECK(t.empty());
    CHECK_FALSE(t.lookup(a4("10.1.2.3")));
    CHECK(t.insert(p4("10.0.0.0/8"), "ten"));
    CHECK(t.insert(p4("10.1.0.0/16"), "ten-one"));
    CHECK(t.insert(p4("10.1.2.0/24"), "ten-one-two"));
    CHECK(t.insert(p4("0.0.0.0/0"), "default"));
    CHECK_FALSE(t.insert(p4("10.1.0.0/16"), "replaced"));  // existing prefix: value replaced
    CHECK(t.size() == 4);
    CHECK(*t.find(p4("10.1.0.0/16")) == "replaced");
    CHECK(t.find(p4("10.1.0.0/17")) == nullptr);  // branching/absent prefixes are not entries
    CHECK(t.contains(p4("10.0.0.0/8")));
    CHECK_FALSE(t.contains(p4("10.0.0.0/9")));

    auto m = t.lookup(a4("10.1.2.3"));
    REQUIRE(m);
    CHECK(m->prefix == p4("10.1.2.0/24"));
    CHECK(*m->value == "ten-one-two");
    CHECK(*t.lookup(a4("10.1.3.3"))->value == "replaced");
    CHECK(*t.lookup(a4("10.2.0.1"))->value == "ten");
    CHECK(*t.lookup(a4("8.8.8.8"))->value == "default");
    CHECK(t.lookup(a4("8.8.8.8"))->prefix.is_default());

    CHECK(t.erase(p4("10.1.0.0/16")));
    CHECK_FALSE(t.erase(p4("10.1.0.0/16")));
    CHECK_FALSE(t.erase(p4("1.2.3.0/24")));
    CHECK(*t.lookup(a4("10.1.3.3"))->value == "ten");         // falls back to the covering prefix
    CHECK(*t.lookup(a4("10.1.2.3"))->value == "ten-one-two");  // deeper entry survives
    CHECK(t.erase(p4("0.0.0.0/0")));
    CHECK_FALSE(t.lookup(a4("8.8.8.8")));
    CHECK(t.size() == 2);
    t.clear();
    CHECK(t.empty());
    CHECK(t.node_count() == 1);
    CHECK_FALSE(t.lookup(a4("10.1.2.3")));
}

TEST_CASE("lpm: host routes, siblings and branching nodes") {
    Ipv4PrefixTable<int> t;
    t.insert(p4("10.0.0.0/9"), 1);
    t.insert(p4("10.128.0.0/9"), 2);
    // The two /9s share a value-less /8 branching node.
    CHECK(t.node_count() == 4);  // root + /8 branch + two leaves
    CHECK(t.find(p4("10.0.0.0/8")) == nullptr);
    CHECK(*t.lookup(a4("10.1.1.1"))->value == 1);
    CHECK(*t.lookup(a4("10.200.1.1"))->value == 2);
    CHECK_FALSE(t.lookup(a4("11.0.0.1")));
    t.insert(p4("10.0.0.0/8"), 3);  // gives the branching node a value
    CHECK(t.node_count() == 4);
    CHECK(*t.lookup(a4("10.1.1.1"))->value == 1);
    CHECK(t.erase(p4("10.0.0.0/9")));
    CHECK(*t.lookup(a4("10.1.1.1"))->value == 3);
    CHECK(t.erase(p4("10.0.0.0/8")));
    CHECK_FALSE(t.lookup(a4("10.1.1.1")));
    CHECK(*t.lookup(a4("10.200.1.1"))->value == 2);
    CHECK(t.node_count() == 2);  // path compressed back to root + one leaf

    t.insert(Ipv4Prefix::host(a4("10.200.1.1")), 9);
    CHECK(*t.lookup(a4("10.200.1.1"))->value == 9);
    CHECK(*t.lookup(a4("10.200.1.2"))->value == 2);
    t.insert(Ipv4Prefix::host(a4("10.200.1.0")), 8);
    CHECK(*t.lookup(a4("10.200.1.0"))->value == 8);
    CHECK(*t.lookup(a4("10.200.1.1"))->value == 9);
    CHECK(t.erase(Ipv4Prefix::host(a4("10.200.1.1"))));
    CHECK(*t.lookup(a4("10.200.1.1"))->value == 2);
    CHECK(*t.lookup(a4("10.200.1.0"))->value == 8);
}

TEST_CASE("lpm: move-only values") {
    Ipv4PrefixTable<std::unique_ptr<int>> t;
    t.insert(p4("10.0.0.0/8"), std::make_unique<int>(7));
    t.insert(p4("10.1.0.0/16"), std::make_unique<int>(8));
    for (int i = 0; i < 200; ++i) t.insert(Ipv4Prefix{Ipv4Address{0x0B000000u + static_cast<std::uint32_t>(i) * 256}, 24},
                                            std::make_unique<int>(i));
    CHECK(**t.lookup(a4("10.1.2.3"))->value == 8);
    CHECK(**t.lookup(a4("11.0.5.1"))->value == 5);
    CHECK(t.size() == 202);
}

TEST_CASE("lpm: IPv4 random tables agree with brute force") {
    Rng rng{0x4E45544C414231ULL};
    Ipv4PrefixTable<std::uint32_t> t;
    std::vector<std::pair<Ipv4Prefix, std::uint32_t>> all;
    for (std::uint32_t i = 0; all.size() < 4000; ++i) {
        const Ipv4Prefix p = random_prefix4(rng);
        auto it = std::find_if(all.begin(), all.end(), [&](const auto& e) { return e.first == p; });
        if (it != all.end()) {
            it->second = i;
            CHECK_FALSE(t.insert(p, i));
        } else {
            all.emplace_back(p, i);
            CHECK(t.insert(p, i));
        }
    }
    std::vector<Ipv4Address> queries;
    for (int i = 0; i < 20000; ++i) queries.push_back(random_query4(rng, all));
    check_against_brute(t, all, queries);
    check_iteration_sorted(t, all);
    for (const auto& [p, v] : all) {
        const std::uint32_t* f = t.find(p);
        REQUIRE(f != nullptr);
        CHECK(*f == v);
    }

    // Erase every other entry (in a scrambled order) and compare again.
    std::vector<std::pair<Ipv4Prefix, std::uint32_t>> kept;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const std::size_t j = (i * 7919) % all.size();
        if (j % 2 == 0) {
            CHECK(t.erase(all[j].first));
        }
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        const std::size_t j = (i * 7919) % all.size();
        if (j % 2 != 0) kept.push_back(all[j]);
    }
    CHECK(t.size() == kept.size());
    check_against_brute(t, kept, queries);
    check_iteration_sorted(t, kept);

    // Re-insert with new values; the table must end up identical to a freshly built one.
    for (const auto& [p, v] : all) t.insert(p, v + 1);
    Ipv4PrefixTable<std::uint32_t> fresh;
    for (auto it = all.rbegin(); it != all.rend(); ++it) fresh.insert(it->first, it->second + 1);
    std::vector<std::pair<Ipv4Prefix, std::uint32_t>> s1, s2;
    for (auto e : t) s1.emplace_back(e.prefix, e.value);
    for (auto e : fresh) s2.emplace_back(e.prefix, e.value);
    CHECK(s1 == s2);
    CHECK(s1.size() == all.size());
}

TEST_CASE("lpm: IPv6 random tables agree with brute force") {
    Rng rng{0x76362D7461626C65ULL};
    Ipv6PrefixTable<std::uint32_t> t;
    std::vector<std::pair<Ipv6Prefix, std::uint32_t>> all;
    for (std::uint32_t i = 0; all.size() < 2000; ++i) {
        const Ipv6Prefix p = random_prefix6(rng);
        auto it = std::find_if(all.begin(), all.end(), [&](const auto& e) { return e.first == p; });
        if (it != all.end()) {
            it->second = i;
            t.insert(p, i);
        } else {
            all.emplace_back(p, i);
            CHECK(t.insert(p, i));
        }
    }
    std::vector<Ipv6Address> queries;
    for (int i = 0; i < 10000; ++i) queries.push_back(random_query6(rng, all));
    check_against_brute(t, all, queries);
    check_iteration_sorted(t, all);

    std::vector<std::pair<Ipv6Prefix, std::uint32_t>> kept;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (i % 3 == 0) {
            CHECK(t.erase(all[i].first));
        } else {
            kept.push_back(all[i]);
        }
    }
    check_against_brute(t, kept, queries);
    check_iteration_sorted(t, kept);
}

TEST_CASE("lpm: iteration order is independent of insertion order") {
    const std::vector<Ipv4Prefix> set = {p4("0.0.0.0/0"), p4("10.0.0.0/8"), p4("10.0.0.0/9"), p4("10.128.0.0/9"),
                                         p4("10.1.0.0/16"), p4("10.1.2.0/24"), p4("10.1.2.128/25"),
                                         p4("192.168.0.0/16"), p4("192.168.1.1/32"), p4("172.16.0.0/12"),
                                         p4("255.255.255.255/32"), p4("128.0.0.0/1")};
    std::vector<std::vector<Ipv4Prefix>> orders;
    orders.push_back(set);
    orders.push_back(std::vector<Ipv4Prefix>(set.rbegin(), set.rend()));
    Rng rng{42};
    for (int k = 0; k < 5; ++k) {
        auto v = set;
        for (std::size_t i = v.size(); i > 1; --i) std::swap(v[i - 1], v[rng.below(static_cast<std::uint32_t>(i))]);
        orders.push_back(v);
    }
    std::vector<Ipv4Prefix> expected = set;
    std::sort(expected.begin(), expected.end());
    for (const auto& order : orders) {
        Ipv4PrefixTable<int> t;
        for (const auto& p : order) t.insert(p, 1);
        std::vector<Ipv4Prefix> seen;
        for (auto e : t) seen.push_back(e.prefix);
        CHECK(seen == expected);
    }
}

TEST_CASE("lpm: IPv6 basics") {
    Ipv6PrefixTable<int> t;
    t.insert(p6("::/0"), 0);
    t.insert(p6("2001:db8::/32"), 1);
    t.insert(p6("2001:db8:1::/48"), 2);
    t.insert(p6("2001:db8:1::/64"), 3);
    t.insert(Ipv6Prefix::host(a6("2001:db8:1::1")), 4);
    t.insert(p6("fe80::/10"), 5);
    CHECK(*t.lookup(a6("2001:db8:1::1"))->value == 4);
    CHECK(*t.lookup(a6("2001:db8:1::2"))->value == 3);
    CHECK(*t.lookup(a6("2001:db8:1:1::2"))->value == 2);
    CHECK(*t.lookup(a6("2001:db8:2::2"))->value == 1);
    CHECK(*t.lookup(a6("fe80::1"))->value == 5);
    CHECK(*t.lookup(a6("febf::1"))->value == 5);
    CHECK(*t.lookup(a6("fec0::1"))->value == 0);
    CHECK(*t.lookup(a6("::1"))->value == 0);
    CHECK(t.erase(p6("::/0")));
    CHECK_FALSE(t.lookup(a6("::1")));
    CHECK(t.lookup(a6("2001:db8:1::1"))->prefix.is_host());
}

// ------------------------------------------------------------------ pointer stability
TEST_CASE("lpm: pointers from find/lookup stay valid across inserts and unrelated erases") {
    Ipv4PrefixTable<int> t;
    t.insert(p4("10.0.0.0/8"), 1);
    t.insert(p4("0.0.0.0/0"), 0);
    const int* ten = t.find(p4("10.0.0.0/8"));
    REQUIRE(ten);
    auto m = t.lookup(a4("10.1.2.3"));
    REQUIRE(m);
    CHECK(m->value == ten);
    const int* dflt = t.lookup(a4("8.8.8.8"))->value;

    // Enough inserts to allocate many node blocks (and to have relocated a plain vector).
    for (std::uint32_t i = 0; i < 100000; ++i) t.insert(Ipv4Prefix{Ipv4Address{i * 256}, 24}, static_cast<int>(i));
    CHECK(t.find(p4("10.0.0.0/8")) == ten);
    // The /24s cover 0.0.0.0 .. 1.134.159.255 only, so 10/8 still answers for 10.x and the
    // default for the rest.
    CHECK(t.lookup(a4("10.1.2.3"))->value == ten);
    CHECK(*t.lookup(a4("1.2.3.4"))->value == 0x010203);
    CHECK(t.lookup(a4("10.255.255.1"))->value == ten);
    CHECK(t.lookup(a4("200.0.0.1"))->value == dflt);
    CHECK(*ten == 1);

    // Erasing other entries (which releases and compacts branching nodes) leaves ours alone.
    for (std::uint32_t i = 0; i < 100000; i += 2) REQUIRE(t.erase(Ipv4Prefix{Ipv4Address{i * 256}, 24}));
    CHECK(t.find(p4("10.0.0.0/8")) == ten);
    CHECK(*ten == 1);
    // Re-inserting recycles freed nodes; still no effect on live entries.
    for (std::uint32_t i = 0; i < 100000; i += 2) t.insert(Ipv4Prefix{Ipv4Address{i * 256}, 24}, -1);
    CHECK(t.find(p4("10.0.0.0/8")) == ten);

    // Replacing the value through insert() assigns in place: same address, new value.
    CHECK_FALSE(t.insert(p4("10.0.0.0/8"), 42));
    CHECK(t.find(p4("10.0.0.0/8")) == ten);
    CHECK(*ten == 42);

    // A prefix that currently is a value-less branching node gains its value in place too.
    Ipv4PrefixTable<std::string> b;
    b.insert(p4("10.1.0.0/16"), "a");
    b.insert(p4("10.2.0.0/16"), "b");
    const std::string* pa = b.find(p4("10.1.0.0/16"));
    REQUIRE(pa);
    CHECK(b.node_count() == 4);  // root, branching 10.0.0.0/14 (10.1 and 10.2 share 14 bits), two leaves
    CHECK(b.find(p4("10.0.0.0/14")) == nullptr);
    CHECK(b.insert(p4("10.0.0.0/14"), "branch"));
    CHECK(b.node_count() == 4);  // no new node: the branching node took the value
    CHECK(*b.find(p4("10.0.0.0/14")) == "branch");
    CHECK(b.find(p4("10.1.0.0/16")) == pa);
    CHECK(*pa == "a");
    // Iteration references point at the same objects as find().
    for (auto e : b) {
        if (e.prefix == p4("10.1.0.0/16")) CHECK(&e.value == pa);
    }
    // Erasing the entry itself is the one thing that ends a pointer's life.
    CHECK(b.erase(p4("10.1.0.0/16")));
    CHECK(b.find(p4("10.1.0.0/16")) == nullptr);
}

TEST_CASE("lpm: IPv6 pointer stability and value-count invariants across block boundaries") {
    Ipv6PrefixTable<std::uint64_t> t;
    struct Pin {
        Ipv6Prefix prefix;
        const std::uint64_t* ptr;
        std::uint64_t value;
    };
    std::vector<Pin> pinned;
    for (std::uint64_t i = 0; i < 5000; ++i) {
        const Ipv6Prefix p{Ipv6Address{0x20010db800000000ULL | (i * 0x9E3779B9ULL), i},
                           48 + static_cast<unsigned>(i % 81)};
        t.insert(p, i);
        if (i % 97 == 0) pinned.push_back(Pin{p, t.find(p), i});
    }
    for (const auto& pin : pinned) {
        REQUIRE(t.find(pin.prefix) == pin.ptr);
        CHECK(*pin.ptr == pin.value);
    }
    CHECK(t.size() == 5000);
    CHECK(t.node_count() <= 2 * t.size() + 1);
}

TEST_CASE("lpm: copies are independent and have their own nodes") {
    Ipv4PrefixTable<std::string> t;
    t.insert(p4("10.0.0.0/8"), "a");
    t.insert(p4("10.1.0.0/16"), "b");
    t.erase(p4("10.0.0.0/8"));  // leaves a recycled slot in the free list
    const std::string* b_in_t = t.find(p4("10.1.0.0/16"));
    Ipv4PrefixTable<std::string> c = t;
    CHECK(c.size() == 1);
    CHECK(c.find(p4("10.1.0.0/16")) != b_in_t);
    CHECK(*c.find(p4("10.1.0.0/16")) == "b");
    const std::string* b_in_c = c.find(p4("10.1.0.0/16"));
    t.insert(p4("10.2.0.0/16"), "c");
    for (std::uint32_t i = 0; i < 3000; ++i) c.insert(Ipv4Prefix{Ipv4Address{0xC0A80000u | (i << 5)}, 27}, "x");
    CHECK(c.find(p4("10.1.0.0/16")) == b_in_c);  // appends to the copy never relocate its nodes
    CHECK(t.find(p4("10.1.0.0/16")) == b_in_t);
    CHECK(c.size() == 3001);
    CHECK(*c.lookup(a4("10.1.2.3"))->value == "b");
    CHECK_FALSE(c.lookup(a4("10.2.2.3")));
    CHECK(*t.lookup(a4("10.2.2.3"))->value == "c");
    Ipv4PrefixTable<std::string> d;
    d.insert(p4("1.0.0.0/8"), "one");
    d = c;
    CHECK(d.size() == 3001);
    CHECK_FALSE(d.contains(p4("1.0.0.0/8")));
    const std::string* b_in_d = d.find(p4("10.1.0.0/16"));
    for (std::uint32_t i = 0; i < 3000; ++i) d.insert(Ipv4Prefix{Ipv4Address{0xAC100000u | (i << 5)}, 27}, "y");
    CHECK(d.find(p4("10.1.0.0/16")) == b_in_d);
    Ipv4PrefixTable<std::string> e = std::move(d);
    CHECK(e.find(p4("10.1.0.0/16")) == b_in_d);  // moving keeps the blocks, hence the addresses
    CHECK(e.size() == 6001);
}

TEST_CASE("lpm: interleaved insert/erase churn keeps lookup, iteration order and the node bound") {
    Rng rng{99};
    Ipv4PrefixTable<std::uint32_t> t;
    std::vector<std::pair<Ipv4Prefix, std::uint32_t>> all;
    std::size_t bad = 0;
    for (int step = 0; step < 20000; ++step) {
        const unsigned len = static_cast<unsigned>(rng.next() % 33);
        const Ipv4Prefix p{Ipv4Address{static_cast<std::uint32_t>(rng.next()) & 0x0A03FFFFu}, len};
        auto it = std::find_if(all.begin(), all.end(), [&](const auto& e) { return e.first == p; });
        if (rng.next() % 3 == 0) {
            const bool erased = t.erase(p);
            if (erased != (it != all.end())) ++bad;
            if (it != all.end()) all.erase(it);
        } else {
            const auto v = static_cast<std::uint32_t>(step);
            const bool fresh = t.insert(p, v);
            if (fresh != (it == all.end())) ++bad;
            if (it == all.end()) {
                all.emplace_back(p, v);
            } else {
                it->second = v;
            }
        }
        if (t.size() != all.size()) ++bad;
        if (t.node_count() > 2 * all.size() + 1) ++bad;
        if (step % 500 == 0) {
            for (int q = 0; q < 200; ++q) {
                const Ipv4Address a{static_cast<std::uint32_t>(rng.next()) & 0x0A03FFFFu};
                auto got = t.lookup(a);
                auto want = brute(all, a);
                if (got.has_value() != want.has_value()) ++bad;
                if (got && want && (got->prefix != want->first || *got->value != want->second)) ++bad;
            }
            std::vector<Ipv4Prefix> seen;
            for (auto e : t) seen.push_back(e.prefix);
            if (!std::is_sorted(seen.begin(), seen.end()) || seen.size() != all.size()) ++bad;
        }
    }
    CHECK(bad == 0);
}

TEST_CASE("lpm: erasing everything returns the table to a single root node") {
    Ipv6PrefixTable<int> t;
    std::vector<Ipv6Prefix> ps;
    for (std::uint64_t i = 0; i < 3000; ++i) {
        ps.emplace_back(Ipv6Address{0x20010db800000000ULL | (i * 0x9E3779B9ULL), i}, static_cast<unsigned>(i % 129));
    }
    for (const auto& p : ps) t.insert(p, 1);
    for (const auto& p : ps) t.erase(p);
    CHECK(t.size() == 0);
    CHECK(t.node_count() == 1);
    CHECK(t.begin() == t.end());
    CHECK_FALSE(t.lookup(a6("2001:db8::1")));
    t.insert(Ipv6Prefix::default_route(), 7);
    CHECK(*t.lookup(a6("::1"))->value == 7);
    t.clear();
    CHECK(t.node_count() == 1);
    CHECK(t.empty());
    CHECK_FALSE(t.lookup(a6("::1")));
}
