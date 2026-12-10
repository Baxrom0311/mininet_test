// The node's multicast address registration list and the class-D test (spec 4.1, 4.2).
#include <catch2/catch_test_macros.hpp>

#include "netlab/multicast/registry.hpp"

using namespace netlab::multicast;
using netlab::netaddr::Ipv4Address;

namespace {
Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }
}  // namespace

TEST_CASE("the class-D test accepts 224..239 and nothing else") {
    CHECK_FALSE(is_group(a4("223.255.255.255")));
    CHECK(is_group(a4("224.0.0.0")));
    CHECK(is_group(a4("224.0.0.1")));
    CHECK(is_group(a4("239.255.255.255")));
    CHECK_FALSE(is_group(a4("240.0.0.0")));
    CHECK_FALSE(is_group(a4("10.0.0.1")));
    // The same predicate as netaddr's 224.0.0.0/4 test.
    CHECK(is_group(a4("230.1.2.3")) == a4("230.1.2.3").is_multicast());
}

TEST_CASE("registration refuses a non-multicast address") {
    McastAddrList l;
    CHECK(l.register_addr(a4("10.0.0.1"), 0, 5) == McastAddrList::RegisterResult::NotMulticast);
    CHECK(l.size() == 0);
}

TEST_CASE("registration appends in order and the list is linearly searched") {
    McastAddrList l;
    CHECK(l.register_addr(a4("225.1.1.1"), 0, 5) == McastAddrList::RegisterResult::Added);
    CHECK(l.register_addr(a4("225.1.1.1"), 1, 5) == McastAddrList::RegisterResult::Added);
    CHECK(l.register_addr(a4("225.2.2.2"), 0, 5) == McastAddrList::RegisterResult::Added);
    REQUIRE(l.size() == 3);
    CHECK(l.all()[0].group == a4("225.1.1.1"));
    CHECK(l.all()[0].intf == 0);
    CHECK(l.all()[1].intf == 1);
    CHECK(l.all()[2].group == a4("225.2.2.2"));
}

TEST_CASE("the guard is the asymmetric lookup, not an equality test (spec 4.2)") {
    McastAddrList l;
    REQUIRE(l.register_addr(a4("225.1.1.1"), 0, 5) == McastAddrList::RegisterResult::Added);
    // A queried port of -1 matches any stored port, so (G, 0, -1) adds nothing.
    CHECK(l.register_addr(a4("225.1.1.1"), 0, kNoPort) == McastAddrList::RegisterResult::AlreadyKnown);
    CHECK(l.size() == 1);
    // An exact duplicate is impossible.
    CHECK(l.register_addr(a4("225.1.1.1"), 0, 5) == McastAddrList::RegisterResult::AlreadyKnown);
    // A different port on the same interface is NOT blocked (the stored port 5 != 7 and the
    // query is not the wildcard).
    CHECK(l.register_addr(a4("225.1.1.1"), 0, 7) == McastAddrList::RegisterResult::Added);
    CHECK(l.size() == 2);
}

TEST_CASE("a wildcard interface is honoured only on the stored side") {
    McastAddrList l;
    REQUIRE(l.register_addr(a4("224.0.0.1"), kNoPort, kNoPort) == McastAddrList::RegisterResult::Added);
    // A stored interface of -1 matches any queried interface.
    CHECK(l.accept(a4("224.0.0.1"), 0, kNoPort));
    CHECK(l.accept(a4("224.0.0.1"), 3, kNoPort));
    // A queried interface of -1 does NOT match a stored interface of 0.
    McastAddrList m;
    REQUIRE(m.register_addr(a4("225.1.1.1"), 0, kNoPort) == McastAddrList::RegisterResult::Added);
    CHECK(m.accept(a4("225.1.1.1"), 0, kNoPort));
    CHECK_FALSE(m.accept(a4("225.1.1.1"), kNoPort, kNoPort));
}

TEST_CASE("acceptance 50: two application ports produce two records, one keeps the group joined") {
    McastAddrList l;
    REQUIRE(l.register_addr(a4("225.1.1.1"), 0, 1000) == McastAddrList::RegisterResult::Added);
    REQUIRE(l.register_addr(a4("225.1.1.1"), 0, 2000) == McastAddrList::RegisterResult::Added);
    CHECK(l.size() == 2);
    CHECK(l.dest_is_local(a4("225.1.1.1"), 0));
    REQUIRE(l.deregister(a4("225.1.1.1"), 0, 1000));
    CHECK(l.size() == 1);
    CHECK(l.dest_is_local(a4("225.1.1.1"), 0));
    CHECK(l.all()[0].port == 2000);
}

TEST_CASE("deregistration removes the first match and reports a miss") {
    McastAddrList l;
    REQUIRE(l.register_addr(a4("225.1.1.1"), 0, 1000) == McastAddrList::RegisterResult::Added);
    REQUIRE(l.register_addr(a4("225.1.1.1"), 0, 2000) == McastAddrList::RegisterResult::Added);
    // A wildcard port matches on (address, interface) only and removes the first record.
    REQUIRE(l.deregister(a4("225.1.1.1"), 0, kNoPort));
    CHECK(l.all()[0].port == 2000);
    CHECK_FALSE(l.deregister(a4("225.9.9.9"), 0, kNoPort));
    CHECK_FALSE(l.deregister(a4("225.1.1.1"), 1, kNoPort));
}

TEST_CASE("acceptance 49: the three well-known groups are plain registrations with port -1") {
    McastAddrList l;
    REQUIRE(l.register_addr(kAllSystems, 0, kNoPort) == McastAddrList::RegisterResult::Added);
    REQUIRE(l.register_addr(kAllRouters, 0, kNoPort) == McastAddrList::RegisterResult::Added);
    REQUIRE(l.register_addr(kAllPimRouters, 0, kNoPort) == McastAddrList::RegisterResult::Added);
    CHECK(l.size() == 3);
    CHECK(l.dest_is_local(kAllSystems, 0));
    CHECK(l.dest_is_local(kAllRouters, 0));
    CHECK(l.dest_is_local(kAllPimRouters, 0));
    CHECK_FALSE(l.dest_is_local(kAllSystems, 1));
    CHECK(kAllSystems == a4("224.0.0.1"));
    CHECK(kAllRouters == a4("224.0.0.2"));
    CHECK(kAllPimRouters == a4("224.0.0.13"));
}

// One relation for the querier election and the DR election, and it is the signed reading of the
// address DIFFERENCE -- not a signed comparison of the two values (which is what this module used
// in the querier election) and not an unsigned one (which it used in the DR election). Each of
// those two disagrees with it on a different pair, so neither can stand in for it.
TEST_CASE("compare_fast is the signed reading of the address difference (spec 11.2, 16.3)") {
    const auto signed_values = [](Ipv4Address a, Ipv4Address b) {
        const auto x = static_cast<std::int32_t>(a.value());
        const auto y = static_cast<std::int32_t>(b.value());
        return x < y ? -1 : (x > y ? 1 : 0);
    };
    const auto sign = [](std::int32_t v) { return v < 0 ? -1 : (v > 0 ? 1 : 0); };

    // Ordinary same-subnet addresses: all three relations agree, which is why nothing in a
    // normal scenario can tell them apart.
    CHECK(sign(compare_fast(a4("10.0.0.5"), a4("10.0.0.1"))) == 1);
    CHECK(sign(compare_fast(a4("10.0.0.1"), a4("10.0.0.5"))) == -1);
    CHECK(compare_fast(a4("10.0.0.1"), a4("10.0.0.1")) == 0);

    // 0x64000001 - 0xC8000001 = 0x9C000000, read signed: negative. A signed comparison of the
    // VALUES says the opposite, because 200.0.0.1 is negative as an int32.
    const Ipv4Address a = a4("100.0.0.1");
    const Ipv4Address b = a4("200.0.0.1");
    CHECK(sign(compare_fast(a, b)) == -1);
    CHECK(signed_values(a, b) == 1);

    // 0x10000000 - 0x90000001 = 0x7FFFFFFF, positive. An UNSIGNED comparison of the values says
    // the opposite.
    const Ipv4Address c = a4("16.0.0.0");
    const Ipv4Address d = a4("144.0.0.1");
    CHECK(sign(compare_fast(c, d)) == 1);
    CHECK(address_greater(d, c));

    // The relation is antisymmetric on every pair that is not 2^31 apart exactly.
    CHECK(sign(compare_fast(b, a)) == 1);
    CHECK(sign(compare_fast(d, c)) == -1);
}
