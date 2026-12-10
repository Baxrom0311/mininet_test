// PIM-SM neighbours, the lazy expiry sweep and the DR election (spec 14.4, 14.5, 16.3, 16.4).
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/multicast/pim_nbr.hpp"

using namespace netlab::multicast;
using netlab::SimTime;
using netlab::netaddr::Ipv4Address;

namespace {

Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }

struct Fixture {
    PimNeighbours nbrs;
    DrArray drs;
    SimTime clock{};
    std::vector<std::pair<std::int32_t, SimTime>> scheduled;
    std::vector<std::int32_t> cancelled;

    Fixture() {
        PimNbrHooks h;
        h.clock = [this] { return clock; };
        h.schedule_dr_timeout = [this](std::int32_t i, const NbrEntry& n) {
            scheduled.emplace_back(i, n.expire_time());
        };
        h.cancel_dr_timeout = [this](std::int32_t i) { cancelled.push_back(i); };
        nbrs.set_hooks(h);
        drs.resize(4);
    }
    void at(double seconds) { clock = SimTime::from_seconds(seconds); }
};

}  // namespace

TEST_CASE("a DR slot exists only for a PIM-SM interface and starts as 'I am the DR'") {
    Fixture f;
    CHECK(f.drs.at(0) == nullptr);
    DrEntry* dr = f.drs.create(1, a4("10.0.1.1"));
    REQUIRE(dr != nullptr);
    CHECK(dr->present);
    CHECK(dr->i_am_dr_flag);
    CHECK(dr->dr_ip_addr == a4("10.0.1.1"));
    CHECK(dr->nbr_id == kNoNbr);
    CHECK(f.drs.at(1) == dr);
    CHECK(f.drs.at(0) == nullptr);
    CHECK(f.drs.at(99) == nullptr);
    CHECK(f.drs.create(-1, a4("10.0.1.1")) == nullptr);
}

TEST_CASE("acceptance 21: the DR is the numerically highest interface address") {
    Fixture f;
    (void)f.drs.create(0, a4("10.0.0.1"));
    f.at(5.0);
    f.nbrs.add(a4("10.0.0.2"), 0, 105.0);
    CHECK(perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), false));
    const DrEntry* dr = f.drs.at(0);
    REQUIRE(dr != nullptr);
    CHECK_FALSE(dr->i_am_dr_flag);
    CHECK(dr->dr_ip_addr == a4("10.0.0.2"));
    REQUIRE(f.nbrs.by_id(dr->nbr_id) != nullptr);
    CHECK(f.nbrs.by_id(dr->nbr_id)->dr_flag);
    // The DR's hold-time expiry is scheduled at last_update + hold_time.
    REQUIRE(f.scheduled.size() == 1);
    CHECK(f.scheduled[0].first == 0);
    CHECK(f.scheduled[0].second == SimTime::from_seconds(110.0));
}

// The election's relation is `ip_address_compare_fast`, the signed reading of the address
// difference, which the IGMP querier election uses too (spec 11.2, 16.3). This module compared
// the values as UNSIGNED here, which picks the other winner whenever the two addresses are more
// than 2^31 apart: with the router on 16.0.0.0 and a neighbour on 144.0.0.1 the difference is
// 0x7FFFFFFF, positive, so the reference keeps the router as DR, where an unsigned comparison
// hands the role to the neighbour. Reachable only with manual addressing on one segment.
TEST_CASE("16.3: the DR election uses the address difference, not an unsigned comparison") {
    Fixture f;
    (void)f.drs.create(0, a4("16.0.0.0"));
    f.at(5.0);
    f.nbrs.add(a4("144.0.0.1"), 0, 105.0);
    // 0x10000000 - 0x90000001 = 0x7FFFFFFF > 0: this router stays the DR.
    CHECK_FALSE(perform_dr_election(f.nbrs, f.drs, 0, a4("16.0.0.0"), false));
    const DrEntry* dr = f.drs.at(0);
    REQUIRE(dr != nullptr);
    CHECK(dr->i_am_dr_flag);
    CHECK(dr->dr_ip_addr == a4("16.0.0.0"));
    CHECK(dr->nbr_id == kNoNbr);
    CHECK(f.scheduled.empty());

    // The other side of the same pair: a router on 144.0.0.1 with a neighbour on 16.0.0.0 gives
    // the role away, although 16.0.0.0 is the numerically lower address.
    Fixture g;
    (void)g.drs.create(0, a4("144.0.0.1"));
    g.at(5.0);
    g.nbrs.add(a4("16.0.0.0"), 0, 105.0);
    CHECK(perform_dr_election(g.nbrs, g.drs, 0, a4("144.0.0.1"), false));
    REQUIRE(g.drs.at(0) != nullptr);
    CHECK_FALSE(g.drs.at(0)->i_am_dr_flag);
    CHECK(g.drs.at(0)->dr_ip_addr == a4("16.0.0.0"));
}

TEST_CASE("a lower-addressed neighbour leaves this router the DR") {
    Fixture f;
    (void)f.drs.create(0, a4("10.0.0.9"));
    f.nbrs.add(a4("10.0.0.2"), 0, 105.0);
    CHECK_FALSE(perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.9"), false));
    CHECK(f.drs.at(0)->i_am_dr_flag);
    CHECK(f.drs.at(0)->dr_ip_addr == a4("10.0.0.9"));
    CHECK(f.scheduled.empty());
}

TEST_CASE("neighbours on another interface are ignored by the election") {
    Fixture f;
    (void)f.drs.create(0, a4("10.0.0.1"));
    (void)f.drs.create(1, a4("10.0.1.1"));
    f.nbrs.add(a4("10.0.1.200"), 1, 105.0);
    CHECK_FALSE(perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), false));
    CHECK(f.drs.at(0)->i_am_dr_flag);
    CHECK(perform_dr_election(f.nbrs, f.drs, 1, a4("10.0.1.1"), false));
    CHECK_FALSE(f.drs.at(1)->i_am_dr_flag);
}

TEST_CASE("the lookup is by address only, so a moved neighbour keeps its interface") {
    Fixture f;
    f.nbrs.add(a4("10.0.0.2"), 0, 105.0);
    NbrEntry* e = f.nbrs.find(a4("10.0.0.2"));
    REQUIRE(e != nullptr);
    CHECK(e->intf_num == 0);
    // A refresh (the model's path) never updates the interface.
    e->last_update_time = SimTime::from_seconds(35.0);
    e->hold_time = 105.0;
    CHECK(f.nbrs.find(a4("10.0.0.2"))->intf_num == 0);
    CHECK(f.nbrs.find(a4("10.0.0.3")) == nullptr);
}

TEST_CASE("the sweep is the only neighbour expiry and uses a 1 ns tolerance") {
    Fixture f;
    (void)f.drs.create(0, a4("10.0.0.1"));
    f.at(0.0);
    f.nbrs.add(a4("10.0.0.5"), 0, 100.0);  // expires at t = 100
    f.at(99.0);
    (void)perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), false);
    CHECK(f.nbrs.size() == 1);
    // Exactly at the expiry time the neighbour IS expired (the 1 ns slack).
    f.at(100.0);
    (void)perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), false);
    CHECK(f.nbrs.size() == 0);
    CHECK(kDrExpiryTolerance == SimTime::from_ns(1));
}

TEST_CASE("an infinite holdtime never expires in the sweep") {
    Fixture f;
    (void)f.drs.create(0, a4("10.0.0.1"));
    f.nbrs.add(a4("10.0.0.5"), 0, kInfiniteHoldtime);
    f.at(1e6);
    (void)perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), false);
    CHECK(f.nbrs.size() == 1);
    // ... and its DR timeout is never scheduled (acceptance 23).
    CHECK(f.scheduled.empty());
    CHECK_FALSE(f.drs.at(0)->i_am_dr_flag);
}

TEST_CASE("acceptance 22: a DR timeout makes this router the DR and removes the timed-out one") {
    Fixture f;
    (void)f.drs.create(0, a4("10.0.0.1"));
    f.at(95.0);
    f.nbrs.add(a4("10.0.0.2"), 0, 105.0);
    REQUIRE(perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), false));
    CHECK_FALSE(f.drs.at(0)->i_am_dr_flag);
    // The timeout fires at 95 + 105 = 200.
    REQUIRE(f.scheduled.size() == 1);
    CHECK(f.scheduled[0].second == SimTime::from_seconds(200.0));
    f.at(200.0);
    CHECK(perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), true));
    CHECK(f.drs.at(0)->i_am_dr_flag);
    CHECK(f.drs.at(0)->dr_ip_addr == a4("10.0.0.1"));
    CHECK(f.drs.at(0)->nbr_id == kNoNbr);
    CHECK(f.nbrs.size() == 0);
}

TEST_CASE("a DR timeout lets a surviving higher-addressed neighbour take the role back") {
    Fixture f;
    (void)f.drs.create(0, a4("10.0.0.1"));
    f.at(0.0);
    f.nbrs.add(a4("10.0.0.9"), 0, 100.0);  // the DR, expires at 100
    f.at(90.0);
    f.nbrs.add(a4("10.0.0.5"), 0, 105.0);  // still alive at 100
    REQUIRE(perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), false));
    CHECK(f.drs.at(0)->dr_ip_addr == a4("10.0.0.9"));
    f.at(100.0);
    CHECK(perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), true));
    CHECK_FALSE(f.drs.at(0)->i_am_dr_flag);
    CHECK(f.drs.at(0)->dr_ip_addr == a4("10.0.0.5"));
    CHECK(f.nbrs.size() == 1);
}

TEST_CASE("deviation 26.4d: the displaced record loses its DR flag, not an unrelated one") {
    Fixture f;
    (void)f.drs.create(0, a4("10.0.0.1"));
    f.at(0.0);
    f.nbrs.add(a4("10.0.0.5"), 0, 1000.0);
    REQUIRE(perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), false));
    REQUIRE(f.nbrs.find(a4("10.0.0.5"))->dr_flag);
    // Two better neighbours arrive, so the best changes twice in one sweep.
    f.nbrs.add(a4("10.0.0.6"), 0, 1000.0);
    f.nbrs.add(a4("10.0.0.7"), 0, 1000.0);
    REQUIRE(perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), false));
    CHECK(f.drs.at(0)->dr_ip_addr == a4("10.0.0.7"));
    CHECK_FALSE(f.nbrs.find(a4("10.0.0.5"))->dr_flag);
    CHECK_FALSE(f.nbrs.find(a4("10.0.0.6"))->dr_flag);
    CHECK(f.nbrs.find(a4("10.0.0.7"))->dr_flag);
}

TEST_CASE("a link failure drops every neighbour on the interface range") {
    Fixture f;
    f.nbrs.add(a4("10.0.0.2"), 0, 105.0);
    f.nbrs.add(a4("10.0.1.2"), 1, 105.0);
    f.nbrs.add(a4("10.0.2.2"), 2, 105.0);
    CHECK(f.nbrs.remove_on_ifaces(1, 1) == 1);
    CHECK(f.nbrs.size() == 2);
    CHECK(f.nbrs.find(a4("10.0.1.2")) == nullptr);
    CHECK(f.nbrs.remove_on_ifaces(0, 2) == 2);
    CHECK(f.nbrs.size() == 0);
}

TEST_CASE("neighbour ids are dense and never reused") {
    Fixture f;
    const NbrId a = f.nbrs.add(a4("10.0.0.2"), 0, 105.0).id;
    const NbrId b = f.nbrs.add(a4("10.0.0.3"), 0, 105.0).id;
    CHECK(a == 1);
    CHECK(b == 2);
    REQUIRE(f.nbrs.remove_id(a));
    CHECK(f.nbrs.by_id(a) == nullptr);
    CHECK(f.nbrs.add(a4("10.0.0.4"), 0, 105.0).id == 3);
    CHECK(f.nbrs.by_id(kNoNbr) == nullptr);
}

TEST_CASE("an election on an absent DR slot changes nothing") {
    Fixture f;
    f.nbrs.add(a4("10.0.0.9"), 0, 105.0);
    CHECK_FALSE(perform_dr_election(f.nbrs, f.drs, 0, a4("10.0.0.1"), true));
    CHECK(f.nbrs.size() == 1);
}
