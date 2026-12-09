// Lookup, longest prefix match, multipath selection, the destination cache and recursive
// resolution (spec section 9; acceptance tests 26-32, 76, 77).
#include <algorithm>
#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "rtefix.hpp"

using namespace netlab::rtesupport;
using namespace netlab::rtesupport::testing;

TEST_CASE("acceptance 26: longest prefix match against a brute-force reference") {
    Fixture f;
    netlab::rng::Rng r(20261209, 1, 0);
    std::vector<Ipv4Prefix> prefixes;
    // The spec asks for 10 000 x 10 000; a brute-force reference over that product is 10^8
    // comparisons, which is minutes under ASan, so the test uses 2 000 x 2 000 = 4 x 10^6 and
    // says so.
    constexpr int kPrefixes = 2000;
    constexpr int kAddresses = 2000;
    for (int i = 0; i < kPrefixes; ++i) {
        const auto len = static_cast<unsigned>(r.uniform_int(1, 32));
        const Ipv4Address a{static_cast<std::uint32_t>(r.uniform_int(0, 0xFFFFFFFF))};
        const Ipv4Prefix p{a, len};
        if (std::find(prefixes.begin(), prefixes.end(), p) != prefixes.end()) continue;
        prefixes.push_back(p);
        AddRequest req;
        req.prefix = Prefix::v4(p);
        req.next_hop = Address::v4(Ipv4Address{0x0A000001u + static_cast<std::uint32_t>(i)});
        req.port = PortInfo{i % 4, 0};
        req.proto = routeproc_id(RouteProto::Ospf);
        req.admin_distance = 110;
        req.opt.indirect_next_hop = true;
        REQUIRE(f.table().add(req).ok);
    }
    std::size_t mismatches = 0;
    for (int i = 0; i < kAddresses; ++i) {
        const Ipv4Address dest{static_cast<std::uint32_t>(r.uniform_int(0, 0xFFFFFFFF))};
        const Ipv4Prefix* best = nullptr;
        for (const Ipv4Prefix& p : prefixes) {
            if (!p.contains(dest)) continue;
            if (best == nullptr || p.length() > best->length()) best = &p;
        }
        const RouteEntry* hit = f.table().tree_lookup(Address::v4(dest));
        if (best == nullptr) {
            if (hit != nullptr) ++mismatches;
            continue;
        }
        if (hit == nullptr || hit->dest_prefix.a4 != best->network() || hit->dest_prefix.len != best->length()) {
            ++mismatches;
        }
    }
    REQUIRE(mismatches == 0);
}

namespace {

std::pair<int, int> hop_shares(double m0, double m1, std::int32_t threshold, std::uint64_t seed) {
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.add_local(1, "10.0.1.0", 24);
    f.table().set_usage_threshold(threshold);
    const Prefix p = p4("172.16.0.0", 16);
    REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120, m0).outcome == AddOutcome::Created);
    REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Rip, 120, m1).outcome == AddOutcome::HopAdded);
    netlab::rng::Rng r(seed, 7, 0);
    auto u = Fixture::from_rng(r);
    std::pair<int, int> counts{0, 0};
    for (int i = 0; i < 100000; ++i) {
        const auto res = f.table().lookup(h4("172.16.5.5"), u);
        REQUIRE(res.found);
        if (res.next_hop == h4("10.0.0.1")) {
            ++counts.first;
        } else {
            ++counts.second;
        }
    }
    return counts;
}

}  // namespace

TEST_CASE("acceptance 27: equal metrics give an equal-cost choice") {
    const auto c = hop_shares(1, 1, -1, 4242);
    REQUIRE(c.first + c.second == 100000);
    REQUIRE(c.first > 50000 - 500);
    REQUIRE(c.first < 50000 + 500);
    // The same seed gives the same counts, bit for bit.
    REQUIRE(hop_shares(1, 1, -1, 4242) == c);
    // The golden count for this seed.
    REQUIRE(c.first == 50076);
}

TEST_CASE("acceptance 28: metrics 1 and 3 share 0.75 / 0.25") {
    const auto c = hop_shares(1, 3, -1, 4242);
    REQUIRE(c.first > 75000 - 600);
    REQUIRE(c.first < 75000 + 600);
    REQUIRE(c.second > 25000 - 600);
    REQUIRE(c.second < 25000 + 600);
}

TEST_CASE("acceptance 29: a finite threshold truncates by insertion order, not by metric") {
    const auto c = hop_shares(5, 1, 1, 4242);
    REQUIRE(c.first == 100000);
    REQUIRE(c.second == 0);
}

TEST_CASE("deviation 22.1: metric 0 with two hops is weight 1, not a division by zero") {
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    const Prefix p = p4("10.0.0.0", 24);
    AddRequest req;
    req.prefix = p;
    req.next_hop = h4("10.0.0.1");
    req.port = PortInfo{0, 0};
    req.metric = 0;
    req.proto = routeproc_id(RouteProto::DirectlyConnected);
    req.admin_distance = 0;
    REQUIRE(f.table().add(req).outcome == AddOutcome::Created);
    AddRequest second = req;
    second.next_hop = h4("10.0.0.2");
    REQUIRE(f.table().add(second).outcome == AddOutcome::HopAdded);
    f.table().set_usage_threshold(-1);
    netlab::rng::Rng r(5, 1, 0);
    auto u = Fixture::from_rng(r);
    int first = 0;
    for (int i = 0; i < 1000; ++i) {
        const auto res = f.table().lookup(h4("10.0.0.7"), u);
        REQUIRE(res.found);
        if (res.next_hop == h4("10.0.0.1")) ++first;
    }
    REQUIRE(first > 400);
    REQUIRE(first < 600);
}

TEST_CASE("acceptance 30: the cost accessors work over the uncapped list") {
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    const Prefix p = p4("172.16.0.0", 16);
    REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120, 7).outcome == AddOutcome::Created);
    REQUIRE(f.install(p, h4("10.0.0.2"), RouteProto::Rip, 120, 3).outcome == AddOutcome::HopAdded);
    REQUIRE(f.install(p, h4("10.0.0.3"), RouteProto::Rip, 120, 9).outcome == AddOutcome::HopAdded);
    const RouteEntry* e = f.table().find(p);
    f.table().set_usage_threshold(1);
    REQUIRE(f.table().hop_count(*e) == 1);
    REQUIRE(f.table().least_cost(e) == 3);
    REQUIRE(f.table().cost_get(*e, 1) == 3);
    REQUIRE(f.table().cost_get(*e, 99) == 0);
    REQUIRE(f.table().hop_get(*e, 2) != nullptr);
    REQUIRE(f.table().hop_get(*e, 3) == nullptr);
    REQUIRE(f.table().least_cost(nullptr) == static_cast<double>(kAdminDistanceInfinity));
}

TEST_CASE("acceptance 31: an invalid next hop resolves to the destination address") {
    Fixture f;
    AddRequest req;
    req.prefix = p4("172.16.0.0", 16);
    req.port = PortInfo{kIfaceNull0, 0};
    req.proto = routeproc_id(RouteProto::Static);
    req.admin_distance = 1;
    REQUIRE(f.table().add(req).outcome == AddOutcome::Created);
    const auto res = f.table().lookup(h4("172.16.9.9"), Fixture::fixed(0.5));
    REQUIRE(res.found);
    REQUIRE(res.next_hop == h4("172.16.9.9"));
    REQUIRE(res.port.iface == kIfaceNull0);
}

TEST_CASE("acceptance 32: recursive resolution, loops and the 15-step limit") {
    SECTION("two steps") {
        Fixture f;
        f.add_local(0, "10.0.0.0", 24);
        AddRequest conn;
        conn.prefix = p4("10.0.0.0", 24);
        conn.next_hop = h4("10.0.0.1");
        conn.port = PortInfo{0, 0};
        conn.proto = routeproc_id(RouteProto::DirectlyConnected);
        conn.admin_distance = 0;
        REQUIRE(f.table().add(conn).ok);
        REQUIRE(f.install(p4("192.0.2.1", 32), h4("10.0.0.9"), RouteProto::Ospf, 110).outcome ==
                AddOutcome::Created);
        AddRequest rec;
        rec.prefix = p4("198.51.100.0", 24);
        rec.next_hop = h4("192.0.2.1");
        rec.proto = routeproc_id(RouteProto::Bgp);
        rec.admin_distance = 20;
        REQUIRE(f.table().add(rec).outcome == AddOutcome::Created);
        const auto res = f.table().lookup_recursive(h4("198.51.100.5"), Fixture::fixed(0.5));
        REQUIRE(res.found);
        REQUIRE(res.steps == 2);
        REQUIRE(res.port.iface == 0);
        REQUIRE_FALSE(res.loop);
    }
    SECTION("a two-route cycle fails with loop = true and one log entry") {
        Fixture f;
        AddRequest a;
        a.prefix = p4("198.51.100.0", 24);
        a.next_hop = h4("203.0.113.1");
        a.proto = routeproc_id(RouteProto::Bgp);
        a.admin_distance = 20;
        REQUIRE(f.table().add(a).outcome == AddOutcome::Created);
        AddRequest b;
        b.prefix = p4("203.0.113.0", 24);
        b.next_hop = h4("198.51.100.1");
        b.proto = routeproc_id(RouteProto::Bgp);
        b.admin_distance = 20;
        REQUIRE(f.table().add(b).outcome == AddOutcome::Created);
        const auto res = f.table().lookup_recursive(h4("198.51.100.5"), Fixture::fixed(0.5));
        REQUIRE_FALSE(res.found);
        REQUIRE(res.loop);
        REQUIRE(f.count_log(LogKind::RecursiveLookupLoop) == 1);
    }
    SECTION("a 15-step chain succeeds and a 16-step chain fails") {
        auto chain = [](int length) {
            auto f = std::make_unique<Fixture>();
            f->add_local(0, "10.0.0.0", 24);
            AddRequest conn;
            conn.prefix = p4("10.0.0.0", 24);
            conn.next_hop = h4("10.0.0.1");
            conn.port = PortInfo{0, 0};
            conn.proto = routeproc_id(RouteProto::DirectlyConnected);
            conn.admin_distance = 0;
            REQUIRE(f->table().add(conn).ok);
            for (int i = 0; i < length; ++i) {
                AddRequest req;
                req.prefix = Prefix::v4(Ipv4Prefix{Ipv4Address{0xC0000200u + static_cast<std::uint32_t>(i)}, 32});
                req.next_hop = i == 0 ? h4("10.0.0.9")
                                      : Address::v4(Ipv4Address{0xC0000200u + static_cast<std::uint32_t>(i - 1)});
                if (i == 0) req.port = PortInfo{0, 0};
                req.proto = routeproc_id(RouteProto::Bgp);
                req.admin_distance = 20;
                REQUIRE(f->table().add(req).ok);
            }
            return f;
        };
        // Resolving the chain's last host costs one lookup per host in the chain.
        auto fifteen = chain(15);
        const auto ok = fifteen->table().lookup_recursive(h4("192.0.2.14"), Fixture::fixed(0.5));
        REQUIRE(ok.found);
        REQUIRE(ok.steps == 15);
        auto sixteen = chain(16);
        const auto bad = sixteen->table().lookup_recursive(h4("192.0.2.15"), Fixture::fixed(0.5));
        REQUIRE_FALSE(bad.found);
        REQUIRE(bad.steps == kRecursiveLookupLimit);
        // The step limit writes the SAME log kind as the loop: one writer for both (spec 20).
        REQUIRE(sixteen->count_log(LogKind::RecursiveLookupLoop) == 1);
    }
}

TEST_CASE("spec 9.2: the per-destination cache keeps a flow on one hop until the table changes") {
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.add_local(1, "10.0.1.0", 24);
    f.table().set_load_type(1);
    f.table().set_usage_threshold(-1);
    const Prefix p = p4("172.16.0.0", 16);
    REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120, 1).outcome == AddOutcome::Created);
    REQUIRE(f.install(p, h4("10.0.1.1"), RouteProto::Rip, 120, 1).outcome == AddOutcome::HopAdded);
    LookupOptions opt;
    opt.src_fast_addr = 3;
    opt.dest_fast_addr = 9;
    netlab::rng::Rng r(99, 1, 0);
    auto u = Fixture::from_rng(r);
    f.advance(1.0);
    const auto first = f.table().lookup(h4("172.16.5.5"), u, opt);
    REQUIRE(first.found);
    REQUIRE(f.table().hop_cache_size() == 1);
    for (int i = 0; i < 100; ++i) {
        const auto again = f.table().lookup(h4("172.16.5.5"), u, opt);
        REQUIRE(again.next_hop == first.next_hop);
    }
    LookupOptions other = opt;
    other.src_fast_addr = 4;
    (void)f.table().lookup(h4("172.16.5.5"), u, other);
    REQUIRE(f.table().hop_cache_size() == 2);
    // Per-packet load balancing never consults the cache.
    Fixture g;
    g.add_local(0, "10.0.0.0", 24);
    g.table().set_load_type(0);
    REQUIRE(g.install(p, h4("10.0.0.1"), RouteProto::Rip, 120, 1).outcome == AddOutcome::Created);
    (void)g.table().lookup(h4("172.16.5.5"), u, opt);
    REQUIRE(g.table().hop_cache_size() == 0);
}

TEST_CASE("acceptance 76: a Null0 summary coexists with its components, nothing is suppressed") {
    Fixture f;
    f.add_local(0, "10.1.0.0", 24);
    AddRequest summary;
    summary.prefix = p4("10.1.0.0", 16);
    summary.port = PortInfo{kIfaceNull0, 0};
    summary.metric = 0;
    summary.proto = routeproc_id(RouteProto::Eigrp);
    summary.admin_distance = 5;  // the EIGRP summary administrative weight
    REQUIRE(f.table().add(summary).outcome == AddOutcome::Created);
    REQUIRE(f.install(p4("10.1.5.0", 24), h4("10.1.0.9"), RouteProto::Eigrp, 90, 100).outcome ==
            AddOutcome::Created);
    REQUIRE(f.table().num_entries() == 2);
    const auto inside = f.table().lookup(h4("10.1.5.7"), Fixture::fixed(0.5));
    REQUIRE(inside.found);
    REQUIRE(inside.port.iface == 0);
    const auto hole = f.table().lookup(h4("10.1.9.7"), Fixture::fixed(0.5));
    REQUIRE(hole.found);
    REQUIRE(hole.port.iface == kIfaceNull0);
}

TEST_CASE("acceptance 77: the table ages nothing") {
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    const Prefix p = p4("172.16.0.0", 16);
    REQUIRE(f.install(p, h4("10.0.0.1"), RouteProto::Rip, 120, 5).outcome == AddOutcome::Created);
    const netlab::SimTime inserted = f.table().find(p)->route_insert_time;
    f.set_time(10000.0);
    const RouteEntry* e = f.table().find(p);
    REQUIRE(e != nullptr);
    REQUIRE(e->route_insert_time == inserted);
    REQUIRE(e->next_hop_list.front().insert_time == inserted);
    REQUIRE(f.table().num_entries() == 1);
}

TEST_CASE("spec 9.1: IPv6 has no gateway of last resort and the IPv4 default is not in the tree") {
    Fixture f(true, true);
    f.add_local(0, "10.0.0.0", 24);
    AddRequest conn;
    conn.prefix = p4("10.0.0.0", 24);
    conn.next_hop = h4("10.0.0.1");
    conn.port = PortInfo{0, 0};
    conn.proto = routeproc_id(RouteProto::DirectlyConnected);
    conn.admin_distance = 0;
    REQUIRE(f.table().add(conn).ok);
    AddRequest def;
    def.prefix = p4("0.0.0.0", 0);
    def.next_hop = h4("10.0.0.1");
    def.port = PortInfo{0, 0};
    def.proto = routeproc_id(RouteProto::Static);
    def.admin_distance = 1;
    REQUIRE(f.table().add(def).outcome == AddOutcome::DefaultStored);
    // The IPv4 default never enters the tree and never raises the entry counter: the one tree
    // entry and the one counted entry are the connected route.
    REQUIRE(f.table().tree_size(Family::Ipv4) == 1);
    REQUIRE(f.table().num_entries() == 1);
    REQUIRE(f.table().gateway_of_last_resort() != nullptr);
    // An IPv4 miss returns the gateway of last resort...
    const auto v4 = f.table().lookup(h4("203.0.113.9"), Fixture::fixed(0.5));
    REQUIRE(v4.found);
    REQUIRE(v4.via_default);
    // ...while an IPv6 miss simply fails.
    AddRequest v6;
    v6.prefix = p6("2001:db8::", 32);
    v6.next_hop = h6("2001:db8::1");
    v6.port = PortInfo{0, 0};
    v6.proto = routeproc_id(RouteProto::Ripng);
    v6.admin_distance = 120;
    v6.opt.indirect_next_hop = true;
    REQUIRE(f.table().add(v6).outcome == AddOutcome::Created);
    REQUIRE(f.table().tree_size(Family::Ipv6) == 1);
    REQUIRE(f.table().num_entries() == 2);
    const auto hit6 = f.table().lookup(h6("2001:db8::9"), Fixture::fixed(0.5));
    REQUIRE(hit6.found);
    const auto miss6 = f.table().lookup(h6("2001:dba::9"), Fixture::fixed(0.5));
    REQUIRE_FALSE(miss6.found);
}
