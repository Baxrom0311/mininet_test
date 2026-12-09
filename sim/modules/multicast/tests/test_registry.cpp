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

TEST_CASE("the signed and numeric address comparisons differ above 0x7fffffff") {
    // Real unicast interface addresses never reach that range, but the two relations must stay
    // distinguishable (spec 11.2, 16.3).
    const Ipv4Address low = a4("10.0.0.1");
    const Ipv4Address high = a4("200.0.0.1");  // 0xC8000001, negative as a signed int32
    CHECK(signed_address_compare(low, high) == 1);
    CHECK(address_greater(high, low));
    CHECK(signed_address_compare(low, a4("20.0.0.1")) == -1);
    CHECK(signed_address_compare(low, low) == 0);
}
