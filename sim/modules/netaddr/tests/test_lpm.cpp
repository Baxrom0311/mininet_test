#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <map>
#include <optional>
#include <random>
#include <vector>

#include "netlab/netaddr/lpm.hpp"

using namespace netlab::netaddr;

namespace {

template <class A>
struct Gen;
template <>
struct Gen<Ipv4Address> {
    static Ipv4Address addr(std::mt19937_64& g) { return Ipv4Address{static_cast<std::uint32_t>(g())}; }
};
template <>
struct Gen<Ipv6Address> {
    static Ipv6Address addr(std::mt19937_64& g) { return Ipv6Address::from_u64(g(), g()); }
};

// Brute-force reference: ordered map keyed by prefix, scanned linearly.
template <class A>
struct Reference {
    std::map<Prefix<A>, int> m;
    std::optional<std::pair<Prefix<A>, int>> lookup(const A& a) const {
        std::optional<std::pair<Prefix<A>, int>> best;
        for (const auto& [p, v] : m)
            if (p.contains(a) && (!best || p.length() > best->first.length())) best = {p, v};
        return best;
    }
};

template <class A>
void random_cross_check(unsigned seed, std::size_t ops, unsigned max_len_bias) {
    std::mt19937_64 g(seed);
    LpmTable<A, int> t;
    Reference<A> ref;
    // Draw prefix lengths from a skewed distribution to produce many overlaps (short prefixes).
    auto rand_len = [&] {
        unsigned len = static_cast<unsigned>(g() % (A::bits + 1));
        if (g() % 3 == 0) len = len % (max_len_bias + 1);
        return len;
    };
    // Share a small pool of base addresses so prefixes nest.
    std::vector<A> pool;
    for (int i = 0; i < 64; ++i) pool.push_back(Gen<A>::addr(g));
    auto rand_prefix = [&] {
        A base = pool[g() % pool.size()];
        return Prefix<A>{base, rand_len()};
    };
    int value = 0;
    for (std::size_t i = 0; i < ops; ++i) {
        unsigned op = static_cast<unsigned>(g() % 10);
        if (op < 5) {
            auto p = rand_prefix();
            bool added = t.insert(p, ++value);
            bool ref_added = ref.m.insert_or_assign(p, value).second;
            REQUIRE(added == ref_added);
        } else if (op < 8) {
            auto p = rand_prefix();
            REQUIRE(t.erase(p) == (ref.m.erase(p) > 0));
        } else {
            // Lookup an address derived from the pool (so matches are common) or random.
            A a = (g() % 2) ? Gen<A>::addr(g) : Prefix<A>{pool[g() % pool.size()], rand_len()}.network();
            auto got = t.lookup(a);
            auto want = ref.lookup(a);
            REQUIRE(got.has_value() == want.has_value());
            if (got) {
                CHECK(got->prefix == want->first);
                CHECK(*got->value == want->second);
            }
            // lookup_all is every containing prefix, shortest first.
            auto all = t.lookup_all(a);
            std::vector<Prefix<A>> want_all;
            for (const auto& [p, v] : ref.m)
                if (p.contains(a)) want_all.push_back(p);
            std::sort(want_all.begin(), want_all.end(), [](auto& x, auto& y) { return x.length() < y.length(); });
            REQUIRE(all.size() == want_all.size());
            for (std::size_t k = 0; k < all.size(); ++k) CHECK(all[k].prefix == want_all[k]);
        }
        REQUIRE(t.size() == ref.m.size());
    }
    // Exact finds and iteration order (must equal the map's sorted order).
    for (const auto& [p, v] : ref.m) {
        auto* f = t.find(p);
        REQUIRE(f != nullptr);
        CHECK(*f == v);
    }
    auto entries = t.entries();
    REQUIRE(entries.size() == ref.m.size());
    std::size_t k = 0;
    for (const auto& [p, v] : ref.m) {
        CHECK(entries[k].prefix == p);
        CHECK(entries[k].value == v);
        ++k;
    }
    // After erasing everything the trie is empty with no leaked nodes.
    for (const auto& [p, v] : ref.m) REQUIRE(t.erase(p));
    CHECK(t.empty());
    CHECK(t.node_count() == 0);
}

}  // namespace

TEST_CASE("lpm: basic IPv4 routing table") {
    LpmTable<Ipv4Address, std::string> t;
    CHECK(t.insert(*Ipv4Prefix::parse("0.0.0.0/0"), "default"));
    CHECK(t.insert(*Ipv4Prefix::parse("10.0.0.0/8"), "ten"));
    CHECK(t.insert(*Ipv4Prefix::parse("10.1.0.0/16"), "ten-one"));
    CHECK(t.insert(*Ipv4Prefix::parse("10.1.2.0/24"), "ten-one-two"));
    CHECK(t.insert(*Ipv4Prefix::parse("192.168.0.0/16"), "home"));
    CHECK(t.insert(*Ipv4Prefix::parse("10.1.2.3/32"), "host"));
    CHECK(!t.insert(*Ipv4Prefix::parse("10.1.2.3/32"), "host2"));  // replace
    CHECK(t.size() == 6);

    auto look = [&](const char* a) { return *t.lookup(*Ipv4Address::parse(a))->value; };
    CHECK(look("10.1.2.3") == "host2");
    CHECK(look("10.1.2.4") == "ten-one-two");
    CHECK(look("10.1.3.4") == "ten-one");
    CHECK(look("10.2.3.4") == "ten");
    CHECK(look("192.168.5.5") == "home");
    CHECK(look("8.8.8.8") == "default");
    CHECK(t.lookup(*Ipv4Address::parse("8.8.8.8"))->prefix == Ipv4Prefix::default_route());

    auto all = t.lookup_all(*Ipv4Address::parse("10.1.2.3"));
    REQUIRE(all.size() == 5);
    CHECK(all.front().prefix.length() == 0);
    CHECK(all.back().prefix.length() == 32);

    CHECK(t.find(*Ipv4Prefix::parse("10.1.0.0/16")) != nullptr);
    CHECK(t.find(*Ipv4Prefix::parse("10.1.0.0/17")) == nullptr);  // not an entry even though covered
    CHECK(t.contains(*Ipv4Prefix::parse("10.0.0.0/8")));

    // Iteration is sorted by (network, length).
    std::vector<std::string> order;
    t.for_each([&](const Ipv4Prefix&, const std::string& v) { order.push_back(v); });
    CHECK(order == std::vector<std::string>{"default", "ten", "ten-one", "ten-one-two", "host2", "home"});

    CHECK(t.erase(*Ipv4Prefix::parse("10.1.0.0/16")));
    CHECK(!t.erase(*Ipv4Prefix::parse("10.1.0.0/16")));
    CHECK(look("10.1.3.4") == "ten");
    CHECK(t.erase(*Ipv4Prefix::parse("0.0.0.0/0")));
    CHECK(!t.lookup(*Ipv4Address::parse("8.8.8.8")));
    t.clear();
    CHECK(t.empty());
    CHECK(!t.lookup(*Ipv4Address::parse("10.1.2.3")));
}

TEST_CASE("lpm: empty table and single entries") {
    LpmTable<Ipv6Address, int> t;
    CHECK(!t.lookup(Ipv6Address::loopback()));
    CHECK(t.lookup_all(Ipv6Address::loopback()).empty());
    CHECK(!t.erase(Ipv6Prefix::default_route()));
    CHECK(t.insert(Ipv6Prefix::host(Ipv6Address::loopback()), 1));
    CHECK(t.lookup(Ipv6Address::loopback())->value != nullptr);
    CHECK(!t.lookup(Ipv6Address::unspecified()));
    CHECK(t.insert(Ipv6Prefix::default_route(), 0));
    CHECK(*t.lookup(Ipv6Address::unspecified())->value == 0);
    CHECK(*t.lookup(Ipv6Address::loopback())->value == 1);
}

TEST_CASE("lpm: deterministic iteration regardless of insertion order") {
    std::vector<Ipv4Prefix> ps;
    for (auto s : {"0.0.0.0/0", "10.0.0.0/8", "10.1.0.0/16", "10.1.2.0/24", "10.1.3.0/24", "10.128.0.0/9", "172.16.0.0/12",
                   "192.168.0.0/16", "192.168.1.0/24", "255.255.255.255/32"})
        ps.push_back(*Ipv4Prefix::parse(s));
    std::vector<Ipv4Prefix> first;
    std::mt19937_64 g(7);
    for (int round = 0; round < 20; ++round) {
        std::shuffle(ps.begin(), ps.end(), g);
        LpmTable<Ipv4Address, int> t;
        for (auto& p : ps) t.insert(p, 0);
        std::vector<Ipv4Prefix> order;
        t.for_each([&](const Ipv4Prefix& p, int) { order.push_back(p); });
        if (round == 0) first = order;
        CHECK(order == first);
        CHECK(std::is_sorted(order.begin(), order.end()));
    }
}

TEST_CASE("lpm: random cross-check vs brute force (IPv4)") {
    random_cross_check<Ipv4Address>(1, 4000, 16);
    random_cross_check<Ipv4Address>(2, 4000, 8);
}

TEST_CASE("lpm: random cross-check vs brute force (IPv6)") {
    random_cross_check<Ipv6Address>(3, 3000, 64);
    random_cross_check<Ipv6Address>(4, 3000, 16);
}

TEST_CASE("lpm: node count stays bounded by 2N-1 and frees on erase") {
    LpmTable<Ipv4Address, int> t;
    std::mt19937_64 g(99);
    std::vector<Ipv4Prefix> ps;
    for (int i = 0; i < 2000; ++i) {
        Ipv4Prefix p{Ipv4Address{static_cast<std::uint32_t>(g())}, static_cast<unsigned>(8 + g() % 25)};
        if (t.insert(p, i)) ps.push_back(p);
        CHECK(t.node_count() <= 2 * t.size() - 1);
    }
    for (auto& p : ps) t.erase(p);
    CHECK(t.node_count() == 0);
    CHECK(t.size() == 0);
}
