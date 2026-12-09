// FIB tests: longest-prefix match against a brute-force reference, administrative distance and
// backup promotion, multipath next-hop choice, default-route preference, the recursion limit and
// the Route Table statistics. Spec sections 13 and acceptance tests 7, 8, 20, 21, 22, 23, 39.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <random>
#include <vector>

#include "netlab/ip/fib.hpp"

using namespace netlab::ip;
using netlab::SimTime;
using netlab::netaddr::Ipv4Address;
using netlab::netaddr::Ipv4Prefix;

namespace {

Ipv4Prefix p(const char* s) { return Ipv4Prefix::parse(s).value(); }
Ipv4Address a(const char* s) { return Ipv4Address::parse(s).value(); }

// A lookup that always takes the first next hop.
Uniform01 first_hop() {
    return Uniform01{[] { return 0.0; }};
}

NextHop hop(const char* address, std::int32_t iface, double metric = 0) {
    NextHop h;
    h.addr = a(address);
    h.port = PortInfo{iface, 0};
    h.metric = metric;
    return h;
}

Fib make_fib(std::int32_t threshold = -1) {
    Fib f;
    f.set_usage_threshold(threshold);
    // Packet-based load balancing, so every lookup draws again; the destination-based cache has
    // a test of its own at the end of this file.
    f.set_load_type(0);
    // Every address is "on a local network" so that port verification never gets in the way;
    // the interface is taken from the hop the caller supplies.
    f.set_port_resolver([](Ipv4Address) { return PortInfo{}; });
    return f;
}

}  // namespace

TEST_CASE("longest prefix match agrees with a brute-force reference") {
    Fib fib = make_fib();
    std::mt19937_64 rng(20261209);
    std::vector<std::pair<Ipv4Prefix, std::int32_t>> reference;
    for (int k = 0; k < 400; ++k) {
        const auto raw = static_cast<std::uint32_t>(rng());
        const auto len = static_cast<unsigned>(rng() % 32) + 1;  // keep /0 out of the tree
        const Ipv4Prefix prefix{Ipv4Address{raw}, len};
        const auto iface = static_cast<std::int32_t>(k % 7);
        AddOptions opt;
        opt.indirect_next_hop = true;
        NextHop h;
        h.addr = prefix.network();
        h.port = PortInfo{iface, 0};
        if (fib.add(prefix, h, RouteProto::Static, 1, 0, opt).outcome == AddOutcome::Created) {
            reference.emplace_back(prefix, iface);
        } else {
            // The prefix already existed: the reference keeps the first owner.
        }
    }
    REQUIRE(reference.size() > 300);

    for (int k = 0; k < 5000; ++k) {
        const Ipv4Address target{static_cast<std::uint32_t>(rng())};
        // Brute force: the longest prefix that contains the address.
        const Ipv4Prefix* best = nullptr;
        std::int32_t best_iface = kIfaceInvalid;
        for (const auto& [prefix, iface] : reference) {
            if (!prefix.contains(target)) continue;
            if (best == nullptr || prefix.length() > best->length()) {
                best = &prefix;
                best_iface = iface;
            }
        }
        const LookupResult r = fib.lookup(target, first_hop());
        if (best == nullptr) {
            CHECK_FALSE(r.found);
        } else {
            REQUIRE(r.found);
            CHECK(r.matched == *best);
            CHECK(r.port.iface == best_iface);
        }
    }
}

TEST_CASE("administrative distance decides the owner and keeps the loser as a backup") {
    Fib fib = make_fib();
    AddOptions opt;
    opt.indirect_next_hop = true;
    // Acceptance test 20: OSPF (110) then RIP (120).
    CHECK(fib.add(p("10.0.0.0/8"), hop("192.168.0.2", 1, 5), RouteProto::Ospf, 110, 0, opt).outcome ==
          AddOutcome::Created);
    CHECK(fib.add(p("10.0.0.0/8"), hop("192.168.1.2", 2, 3), RouteProto::Rip, 120, 0, opt).outcome ==
          AddOutcome::Backed);
    const RouteEntry* e = fib.find(p("10.0.0.0/8"));
    REQUIRE(e != nullptr);
    CHECK(e->proto == RouteProto::Ospf);
    REQUIRE(e->backups.size() == 1);
    CHECK(e->backups.front().proto == RouteProto::Rip);

    // A better distance replaces the owner and pushes it onto the backup list.
    CHECK(fib.add(p("10.0.0.0/8"), hop("192.168.2.2", 3), RouteProto::Eigrp, 90, 0, opt).outcome ==
          AddOutcome::Replaced);
    e = fib.find(p("10.0.0.0/8"));
    REQUIRE(e != nullptr);
    CHECK(e->proto == RouteProto::Eigrp);
    REQUIRE(e->backups.size() == 2);
    CHECK(e->backups[0].proto == RouteProto::Ospf);
    CHECK(e->backups[1].proto == RouteProto::Rip);

    // When the owner withdraws, the head backup's install hook is called.
    int ospf_installs = 0;
    fib.register_install_hook(RouteProto::Ospf, 0, [&](Ipv4Prefix prefix) {
        ++ospf_installs;
        AddOptions o;
        o.indirect_next_hop = true;
        return fib.add(prefix, hop("192.168.0.2", 1, 5), RouteProto::Ospf, 110, 0, o).outcome !=
               AddOutcome::Rejected;
    });
    CHECK(fib.route_delete(p("10.0.0.0/8"), RouteProto::Eigrp, 0));
    CHECK(ospf_installs == 1);
    e = fib.find(p("10.0.0.0/8"));
    REQUIRE(e != nullptr);
    CHECK(e->proto == RouteProto::Ospf);
    // The remaining backup survived the promotion.
    REQUIRE(e->backups.size() == 1);
    CHECK(e->backups.front().proto == RouteProto::Rip);
}

TEST_CASE("equal distance from the same protocol is multipath, from another protocol a backup") {
    Fib fib = make_fib();
    AddOptions opt;
    opt.indirect_next_hop = true;
    CHECK(fib.add(p("10.0.0.0/8"), hop("1.1.1.1", 1), RouteProto::Ospf, 110, 0, opt).outcome == AddOutcome::Created);
    CHECK(fib.add(p("10.0.0.0/8"), hop("2.2.2.2", 2), RouteProto::Ospf, 110, 0, opt).outcome == AddOutcome::HopAdded);
    CHECK(fib.find(p("10.0.0.0/8"))->hops.size() == 2);
    // Spec 20.13: the same distance from a different protocol is not multipath.
    CHECK(fib.add(p("10.0.0.0/8"), hop("3.3.3.3", 3), RouteProto::Rip, 110, 0, opt).outcome == AddOutcome::Backed);
    CHECK(fib.find(p("10.0.0.0/8"))->hops.size() == 2);
}

TEST_CASE("multipath next-hop choice is proportional to 1/metric") {
    AddOptions opt;
    opt.indirect_next_hop = true;
    SECTION("equal metrics spread uniformly") {
        Fib fib = make_fib(-1);
        (void)fib.add(p("10.0.0.0/8"), hop("1.1.1.1", 1), RouteProto::Ospf, 110, 0, opt);
        (void)fib.add(p("10.0.0.0/8"), hop("2.2.2.2", 2), RouteProto::Ospf, 110, 0, opt);
        // u < 0.5 -> hop 0, u >= 0.5 -> hop 1 (weights 1 and 1, total 2, draw = u*2).
        double u = 0;
        Uniform01 draw{[&u] { return u; }};
        u = 0.25;
        CHECK(fib.lookup(a("10.1.2.3"), draw).port.iface == 1);
        u = 0.75;
        CHECK(fib.lookup(a("10.1.2.3"), draw).port.iface == 2);
    }
    SECTION("metrics 10 and 20 give 2/3 and 1/3") {
        Fib fib = make_fib(-1);
        (void)fib.add(p("10.0.0.0/8"), hop("1.1.1.1", 1, 10), RouteProto::Ospf, 110, 0, opt);
        (void)fib.add(p("10.0.0.0/8"), hop("2.2.2.2", 2, 20), RouteProto::Ospf, 110, 0, opt);
        // total = 1/10 + 1/20 = 0.15; hop 0 wins while u*0.15 < 0.1, i.e. u < 2/3.
        double u = 0;
        Uniform01 draw{[&u] { return u; }};
        u = 0.66;
        CHECK(fib.lookup(a("10.1.2.3"), draw).port.iface == 1);
        u = 0.67;
        CHECK(fib.lookup(a("10.1.2.3"), draw).port.iface == 2);
    }
    SECTION("Multipath Routes Threshold 1 always uses the first hop") {
        Fib fib = make_fib(1);
        (void)fib.add(p("10.0.0.0/8"), hop("1.1.1.1", 1), RouteProto::Ospf, 110, 0, opt);
        (void)fib.add(p("10.0.0.0/8"), hop("2.2.2.2", 2), RouteProto::Ospf, 110, 0, opt);
        double u = 0.99;
        Uniform01 draw{[&u] { return u; }};
        CHECK(fib.lookup(a("10.1.2.3"), draw).port.iface == 1);
    }
}

TEST_CASE("the gateway of last resort follows the default-route preference rules") {
    Fib fib = make_fib();
    // Resolution needs the next hop to be reachable: make 192.168.x.y directly connected.
    fib.set_port_resolver([](Ipv4Address address) {
        if (Ipv4Prefix::parse("192.168.0.0/16")->contains(address)) return PortInfo{1, 0};
        return PortInfo{};
    });
    AddOptions opt;
    CHECK(fib.add(Ipv4Prefix::default_route(), hop("192.168.0.1", kIfaceInvalid, 5), RouteProto::Rip, 120, 0, opt)
              .outcome == AddOutcome::DefaultStored);
    REQUIRE(fib.gateway_of_last_resort().has_value());
    CHECK(fib.gateway_of_last_resort()->addr == a("192.168.0.1"));
    // Rule (1): the lower administrative distance wins.
    (void)fib.add(Ipv4Prefix::default_route(), hop("192.168.0.2", kIfaceInvalid, 50), RouteProto::Ospf, 110, 0, opt);
    CHECK(fib.gateway_of_last_resort()->addr == a("192.168.0.2"));
    // An unresolvable candidate is ignored.
    (void)fib.add(Ipv4Prefix::default_route(), hop("172.16.0.1", kIfaceInvalid), RouteProto::Static, 1, 0, opt);
    CHECK(fib.gateway_of_last_resort()->addr == a("192.168.0.2"));
    // A lookup with no matching prefix falls back on it; "ignore defaults" does not.
    CHECK(fib.lookup(a("8.8.8.8"), first_hop()).via_default);
    CHECK_FALSE(fib.lookup(a("8.8.8.8"), first_hop(), /*ignore_defaults=*/true).found);
    // Withdrawing the best candidate promotes the next one.
    CHECK(fib.route_delete(Ipv4Prefix::default_route(), RouteProto::Ospf, 0));
    CHECK(fib.gateway_of_last_resort()->addr == a("192.168.0.1"));
}

TEST_CASE("a static route stays unresolved until a non-default route to its next hop appears") {
    Fib fib;
    fib.set_usage_threshold(-1);
    fib.set_port_resolver([](Ipv4Address address) {
        if (Ipv4Prefix::parse("192.168.0.0/24")->contains(address)) return PortInfo{1, 0};
        return PortInfo{};
    });
    AddOptions opt;
    // 10.0.0.0/8 via 172.16.5.5, which is reachable through nothing yet.
    CHECK(fib.add(p("10.0.0.0/8"), hop("172.16.5.5", kIfaceInvalid), RouteProto::Static, 1, 0, opt).outcome ==
          AddOutcome::Rejected);
    CHECK(fib.find(p("10.0.0.0/8")) == nullptr);
    CHECK(fib.unresolved_count() == 1);
    // A default route does not resolve it.
    (void)fib.add(Ipv4Prefix::default_route(), hop("192.168.0.1", kIfaceInvalid), RouteProto::Static, 1, 0, opt);
    CHECK(fib.find(p("10.0.0.0/8")) == nullptr);
    // A specific route to the next hop does.
    (void)fib.add(p("172.16.0.0/16"), hop("192.168.0.1", 1), RouteProto::Ospf, 110, 0, opt);
    REQUIRE(fib.find(p("10.0.0.0/8")) != nullptr);
    CHECK(fib.find(p("10.0.0.0/8"))->proto == RouteProto::Static);
    // The resolving route is flagged.
    CHECK(fib.find(p("172.16.0.0/16"))->resolves_static);
}

TEST_CASE("Null0 next hop and an invalid output interface are reported to the caller") {
    Fib fib = make_fib();
    AddOptions opt;
    opt.indirect_next_hop = true;
    NextHop null0;
    null0.port = PortInfo{kIfaceNull0, 0};
    (void)fib.add(p("10.0.0.0/8"), null0, RouteProto::Static, 1, 0, opt);
    const LookupResult r = fib.lookup(a("10.1.1.1"), first_hop());
    REQUIRE(r.found);
    CHECK(r.port.iface == kIfaceNull0);
}

TEST_CASE("recursive resolution resolves a chain of 15 and fails on 16 or on a loop") {
    AddOptions opt;
    opt.indirect_next_hop = true;
    auto build_chain = [&opt](int length) {
        Fib fib;
        fib.set_usage_threshold(-1);
        fib.set_port_resolver([](Ipv4Address) { return PortInfo{}; });
        // 10.k.0.0/16 -> next hop 10.(k+1).0.1, the last one directly connected.
        for (int k = 0; k < length; ++k) {
            NextHop h;
            h.addr = Ipv4Address{static_cast<std::uint8_t>(10), static_cast<std::uint8_t>(k + 1), 0, 1};
            if (k == length - 1) h.port = PortInfo{1, 0};
            const Ipv4Prefix prefix{Ipv4Address{static_cast<std::uint8_t>(10), static_cast<std::uint8_t>(k), 0, 0},
                                    16};
            (void)fib.add(prefix, h, RouteProto::Static, 1, 0, opt);
        }
        return fib;
    };
    SECTION("15 steps resolve") {
        Fib fib = build_chain(15);
        const LookupResult r = fib.lookup(a("10.0.5.5"), first_hop());
        CHECK(r.found);
        CHECK(r.port.iface == 1);
        CHECK(r.steps == 15);
    }
    SECTION("16 steps fail") {
        Fib fib = build_chain(16);
        const LookupResult r = fib.lookup(a("10.0.5.5"), first_hop());
        CHECK_FALSE(r.found);
        CHECK(r.loop);
    }
    SECTION("a two-route loop is detected, not walked to the limit") {
        Fib fib;
        fib.set_usage_threshold(-1);
        fib.set_port_resolver([](Ipv4Address) { return PortInfo{}; });
        (void)fib.add(p("10.0.0.0/16"), hop("10.1.0.1", kIfaceInvalid), RouteProto::Static, 1, 0, opt);
        (void)fib.add(p("10.1.0.0/16"), hop("10.0.0.1", kIfaceInvalid), RouteProto::Static, 1, 0, opt);
        const LookupResult r = fib.lookup(a("10.0.5.5"), first_hop());
        CHECK_FALSE(r.found);
        CHECK(r.loop);
        CHECK(r.steps <= 3);
    }
}

TEST_CASE("Route Table statistics count additions, deletions and the table size") {
    Fib fib = make_fib();
    std::map<FibStat, std::vector<double>> samples;
    fib.set_stat_sink([&samples](FibStat which, double value) { samples[which].push_back(value); });
    AddOptions opt;
    opt.indirect_next_hop = true;
    // Acceptance test 23: three additions give three samples and sizes 1, 2, 3.
    (void)fib.add(p("10.0.0.0/8"), hop("1.1.1.1", 1), RouteProto::Static, 1, 0, opt);
    (void)fib.add(p("11.0.0.0/8"), hop("1.1.1.1", 1), RouteProto::Static, 1, 0, opt);
    (void)fib.add(p("12.0.0.0/8"), hop("1.1.1.1", 1), RouteProto::Static, 1, 0, opt);
    CHECK(samples[FibStat::RouteAdditions].size() == 3);
    CHECK(samples[FibStat::Size] == std::vector<double>{1, 2, 3});
    // A `Local` /32 route writes no sample, but it does count as a table entry: only the
    // statistic write is suppressed, not the entry count (spec 13.8, correction 20.34).
    (void)fib.add(p("192.168.1.1/32"), hop("192.168.1.1", 1), RouteProto::Local, 0, 0, opt);
    CHECK(samples[FibStat::Size].size() == 3);
    CHECK(fib.size() == 4);
    // Deleting one writes a deletion and the new size (10.0.0.0/8, 12.0.0.0/8 and the Local /32).
    CHECK(fib.route_delete(p("11.0.0.0/8"), RouteProto::Static, 0));
    CHECK(samples[FibStat::RouteDeletions].size() == 1);
    CHECK(samples[FibStat::Size].back() == 3.0);
    // Deleting the hidden `Local` route writes too, and the count comes back down.
    CHECK(fib.route_delete(p("192.168.1.1/32"), RouteProto::Local, 0));
    CHECK(samples[FibStat::RouteDeletions].size() == 2);
    CHECK(samples[FibStat::Size].back() == 2.0);
    CHECK(fib.size() == 2);
    // Removing one next hop of a two-hop entry writes a next-hop update and keeps the entry.
    (void)fib.add(p("10.0.0.0/8"), hop("2.2.2.2", 2), RouteProto::Static, 1, 0, opt);
    CHECK(fib.entry_delete(p("10.0.0.0/8"), a("2.2.2.2"), RouteProto::Static, 0));
    CHECK(samples[FibStat::NextHopUpdates].size() == 1);
    CHECK(fib.find(p("10.0.0.0/8")) != nullptr);
}

TEST_CASE("a non-owner's withdrawal only touches the backup list") {
    Fib fib = make_fib();
    AddOptions opt;
    opt.indirect_next_hop = true;
    (void)fib.add(p("10.0.0.0/8"), hop("1.1.1.1", 1), RouteProto::Ospf, 110, 0, opt);
    (void)fib.add(p("10.0.0.0/8"), hop("2.2.2.2", 2), RouteProto::Rip, 120, 0, opt);
    CHECK(fib.route_delete(p("10.0.0.0/8"), RouteProto::Rip, 0));
    const RouteEntry* e = fib.find(p("10.0.0.0/8"));
    REQUIRE(e != nullptr);
    CHECK(e->proto == RouteProto::Ospf);
    CHECK(e->backups.empty());
    // `entry_delete` from a non-owner is a silent success.
    CHECK(fib.entry_delete(p("10.0.0.0/8"), a("2.2.2.2"), RouteProto::Rip, 0));
    CHECK(fib.find(p("10.0.0.0/8"))->hops.size() == 1);
}

TEST_CASE("entries() is ordered by (network, length), never by insertion order") {
    Fib fib = make_fib();
    AddOptions opt;
    opt.indirect_next_hop = true;
    const char* prefixes[] = {"10.1.0.0/16", "10.0.0.0/8", "10.1.2.0/24", "9.0.0.0/8"};
    for (const char* s : prefixes) (void)fib.add(p(s), hop("1.1.1.1", 1), RouteProto::Static, 1, 0, opt);
    std::vector<std::string> got;
    for (const RouteEntry& e : fib.entries()) got.push_back(e.prefix.to_string());
    const std::vector<std::string> want = {"9.0.0.0/8", "10.0.0.0/8", "10.1.0.0/16", "10.1.2.0/24"};
    CHECK(got == want);
}

TEST_CASE("destination-based load balancing keeps a flow on one hop until the table changes") {
    // Acceptance test 20, last clause. The default `Load Balancing Options` is
    // Destination-Based, so a given (source, destination) pair always takes the same next hop.
    Fib fib = make_fib(-1);
    fib.set_load_type(1);
    SimTime now_value{};
    fib.set_clock([&now_value] { return now_value; });
    AddOptions opt;
    opt.indirect_next_hop = true;
    (void)fib.add(p("10.0.0.0/8"), hop("1.1.1.1", 1), RouteProto::Ospf, 110, 0, opt);
    (void)fib.add(p("10.0.0.0/8"), hop("2.2.2.2", 2), RouteProto::Ospf, 110, 0, opt);

    double u = 0.9;  // the draw that selects the second hop
    Uniform01 draw{[&u] { return u; }};
    const Ipv4Address src = a("192.168.0.1");
    const std::int32_t first = fib.lookup(a("10.1.2.3"), draw, false, src).port.iface;
    CHECK(first == 2);
    // A draw that would pick the other hop changes nothing: the flow is cached.
    u = 0.1;
    for (int k = 0; k < 10; ++k) {
        CHECK(fib.lookup(a("10.1.2.3"), draw, false, src).port.iface == first);
    }
    // Another source is a different flow and draws for itself.
    CHECK(fib.lookup(a("10.1.2.3"), draw, false, a("192.168.0.2")).port.iface == 1);
    // A table change invalidates the cache.
    now_value = now_value + SimTime::from_seconds(1);
    (void)fib.add(p("11.0.0.0/8"), hop("1.1.1.1", 1), RouteProto::Ospf, 110, 0, opt);
    CHECK(fib.lookup(a("10.1.2.3"), draw, false, src).port.iface == 1);

    SECTION("packet-based balancing draws for every packet") {
        Fib per_packet = make_fib(-1);
        per_packet.set_load_type(0);
        (void)per_packet.add(p("10.0.0.0/8"), hop("1.1.1.1", 1), RouteProto::Ospf, 110, 0, opt);
        (void)per_packet.add(p("10.0.0.0/8"), hop("2.2.2.2", 2), RouteProto::Ospf, 110, 0, opt);
        double v = 0.9;
        Uniform01 d2{[&v] { return v; }};
        CHECK(per_packet.lookup(a("10.1.2.3"), d2, false, src).port.iface == 2);
        v = 0.1;
        CHECK(per_packet.lookup(a("10.1.2.3"), d2, false, src).port.iface == 1);
    }
}

TEST_CASE("the entry count survives a visibility change for the same prefix") {
    // Regression: `Fib::add`'s replace branch used to leave the counter alone, so a hidden
    // `Local` route replacing a visible route (or the other way round) made `Route Table.Size`
    // drift for the rest of the run.
    AddOptions opt;
    opt.indirect_next_hop = true;
    SECTION("a hidden Local route replaces a visible protocol route") {
        Fib fib = make_fib();
        (void)fib.add(p("192.168.1.1/32"), hop("10.0.0.1", 1), RouteProto::Ospf, 110, 0, opt);
        CHECK(fib.size() == 1);
        (void)fib.add(p("192.168.1.1/32"), hop("192.168.1.1", 1), RouteProto::Local, 0, 0, opt);
        REQUIRE(fib.find(p("192.168.1.1/32")) != nullptr);
        CHECK(fib.find(p("192.168.1.1/32"))->hidden);
        CHECK(fib.size() == 1);          // one entry, whatever its visibility
        CHECK(fib.entry_count() == 1);
    }
    SECTION("a visible protocol route replaces a hidden Local route") {
        Fib fib = make_fib();
        (void)fib.add(p("192.168.1.1/32"), hop("192.168.1.1", 1), RouteProto::Local, 10, 0, opt);
        CHECK(fib.size() == 1);
        (void)fib.add(p("192.168.1.1/32"), hop("10.0.0.1", 1), RouteProto::Ospf, 5, 0, opt);
        REQUIRE(fib.find(p("192.168.1.1/32")) != nullptr);
        CHECK_FALSE(fib.find(p("192.168.1.1/32"))->hidden);
        CHECK(fib.size() == 1);
        CHECK(fib.entry_count() == 1);
    }
}

TEST_CASE("a protocol can install and withdraw equal-cost default routes one hop at a time") {
    // Regression: a second /0 next hop used to overwrite the first, and withdrawing one hop
    // erased the whole gateway of last resort (spec 13.5).
    Fib fib = make_fib();
    fib.set_usage_threshold(-1);
    AddOptions opt;
    opt.indirect_next_hop = true;
    const Ipv4Prefix dflt = Ipv4Prefix::default_route();
    (void)fib.add(dflt, hop("10.0.0.1", 1), RouteProto::Ospf, 110, 7, opt);
    (void)fib.add(dflt, hop("10.0.0.2", 2), RouteProto::Ospf, 110, 7, opt);
    REQUIRE(fib.default_candidates().size() == 1);
    CHECK(fib.default_candidates()[0].hops.size() == 2);
    REQUIRE(fib.gateway_of_last_resort().has_value());
    // Withdrawing one next hop leaves the other one as the gateway of last resort.
    CHECK(fib.entry_delete(dflt, a("10.0.0.2"), RouteProto::Ospf, 7));
    REQUIRE(fib.default_candidates().size() == 1);
    REQUIRE(fib.default_candidates()[0].hops.size() == 1);
    REQUIRE(fib.gateway_of_last_resort().has_value());
    CHECK(fib.gateway_of_last_resort()->addr == a("10.0.0.1"));
    // Withdrawing the last one removes the candidate and the gateway.
    CHECK(fib.entry_delete(dflt, a("10.0.0.1"), RouteProto::Ospf, 7));
    CHECK(fib.default_candidates().empty());
    CHECK_FALSE(fib.gateway_of_last_resort().has_value());
    // `route_delete` still erases the whole candidate in one step.
    (void)fib.add(dflt, hop("10.0.0.1", 1), RouteProto::Ospf, 110, 7, opt);
    (void)fib.add(dflt, hop("10.0.0.2", 2), RouteProto::Ospf, 110, 7, opt);
    CHECK(fib.route_delete(dflt, RouteProto::Ospf, 7));
    CHECK(fib.default_candidates().empty());
}

TEST_CASE("a long chain of recursive static routes resolves without recursion") {
    // Regression: `Fib::add` and `recheck_unresolved` called each other, one stack frame per
    // link of the chain, and re-walked the whole pending list on every resolution. 50k links
    // used to overflow the stack; now it is one flat loop (20.35).
    Fib fib = make_fib();
    AddOptions opt;
    constexpr std::uint32_t kLinks = 50000;
    auto addr_of = [](std::uint32_t k) {
        return Ipv4Address{0x0A000001u + (k << 8)};  // 10.0.k.1 and onwards
    };
    auto prefix_of = [](std::uint32_t k) { return Ipv4Prefix{Ipv4Address{0x0A000000u + (k << 8)}, 24}; };
    // Listed in reverse: route k's next hop lives in route (k-1)'s prefix, so every route stays
    // pending until the head arrives.
    for (std::uint32_t k = kLinks; k >= 1; --k) {
        NextHop h;
        h.addr = addr_of(k - 1);
        (void)fib.add(prefix_of(k), h, RouteProto::Static, 1, 0, opt);
    }
    CHECK(fib.unresolved_count() == kLinks);
    // The head carries its own port info, so it is accepted at once, and the whole chain
    // unwinds inside this single call.
    NextHop head;
    head.addr = addr_of(0);
    head.port = PortInfo{0, 0};
    (void)fib.add(prefix_of(0), head, RouteProto::Static, 1, 0, opt);
    CHECK(fib.unresolved_count() == 0);
    CHECK(fib.entry_count() == kLinks + 1);
}
