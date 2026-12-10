// spec-bgp.md section 9.1-9.3, 9.8, 9.11: the route entry and the prefix-sorted route tables.
#include <catch2/catch_test_macros.hpp>

#include "bgpfix.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;

TEST_CASE("14.2.4 route-entry creation defaults") {
    auto e = rte_entry_create(mp("10.0.0.0/24"), attrs_of(), BGPC_NETWORK_REACHABILITY_PEER_ID, 0);
    CHECK(e->degree_of_preference == 100);
    CHECK(e->weight == 32768);
    CHECK(e->local_adv_receive_peer_id == -1);
    CHECK(e->admin == 0);
    CHECK(e->advertising_rtr_as_number == 0);
    CHECK(e->advertising_neighbor_type == NeighborType::None);
    CHECK(e->locally_originated());
    auto peer = rte_entry_create(mp("10.0.0.0/24"), attrs_of(), 0, 20);
    CHECK_FALSE(peer->locally_originated());
}

TEST_CASE("9.2 the route list is prefix-sorted and found by binary search") {
    RteTable t(RteTableType::LocRib);
    // Inserted out of order; the table keeps them sorted.
    t.rte_entry_insert(entry({.prefix = "192.168.0.0/16"}));
    t.rte_entry_insert(entry({.prefix = "10.0.1.0/24"}));
    t.rte_entry_insert(entry({.prefix = "10.0.0.0/8"}));
    REQUIRE(t.size() == 3);
    CHECK(t.at(0)->dest_prefix == mp("10.0.0.0/8"));
    CHECK(t.at(1)->dest_prefix == mp("10.0.1.0/24"));
    CHECK(t.at(2)->dest_prefix == mp("192.168.0.0/16"));

    std::size_t pos = 99;
    CHECK(t.find(mp("10.0.1.0/24"), &pos) != nullptr);
    CHECK(pos == 1);
    CHECK(t.find(mp("172.16.0.0/16"), &pos) == nullptr);
    CHECK(pos == 2);  // the insertion point
    CHECK(t.find(mp("0.0.0.0/0"), &pos) == nullptr);
    CHECK(pos == 0);
}

TEST_CASE("20.11 test 72 only Loc-RIB mutations fire a convergence event") {
    std::size_t events = 0;
    RteTable loc(RteTableType::LocRib);
    loc.set_convergence_hook([&events] { ++events; });
    for (int i = 0; i < 5; ++i) {
        loc.rte_entry_insert(entry({.prefix = "10.0." + std::to_string(i) + ".0/24"}));
    }
    CHECK(events == 5);
    (void)loc.ith_entry_delete(0);
    (void)loc.ith_entry_delete(0);
    CHECK(events == 7);
    // A replace is delete-then-raw-insert, so it fires exactly one event, not two.
    loc.ith_entry_replace(0, entry({.prefix = "10.0.2.0/24"}));
    CHECK(events == 8);
    CHECK(loc.convergence_events() == 8);

    std::size_t other = 0;
    for (RteTableType type : {RteTableType::RibIn, RteTableType::RibOut}) {
        RteTable t(type);
        t.set_convergence_hook([&other] { ++other; });
        t.rte_entry_insert(entry({.prefix = "10.0.0.0/24"}));
        t.ith_place_insert(0, entry({.prefix = "9.0.0.0/8"}));
        t.ith_entry_replace(0, entry({.prefix = "9.0.0.0/8"}));
        (void)t.ith_entry_delete(0);
    }
    CHECK(other == 0);
}

TEST_CASE("9.11 unreachable_routes_withdraw removes only the prefixes it holds") {
    RteTable t(RteTableType::RibIn);
    t.rte_entry_insert(entry({.prefix = "10.0.0.0/24"}));
    t.rte_entry_insert(entry({.prefix = "10.0.1.0/24"}));
    const std::vector<MpPrefix> w = {mp("10.0.1.0/24"), mp("10.0.2.0/24")};
    CHECK(t.unreachable_routes_withdraw(w) == 1);
    REQUIRE(t.size() == 1);
    CHECK(t.at(0)->dest_prefix == mp("10.0.0.0/24"));
}

TEST_CASE("8.1 the path-attribute block is shared, and a copy is deep") {
    auto shared = attrs_of();
    auto a = rte_entry_create(mp("10.0.0.0/24"), shared, 0, 20);
    auto b = rte_entry_create(mp("10.0.1.0/24"), shared, 0, 20);
    CHECK(a->path_attrs == b->path_attrs);
    a->attrs().local_pref = 300;
    CHECK(b->attrs().local_pref == 300);  // one block, two routes

    auto c = rte_entry_copy(*a);
    CHECK(c->path_attrs != a->path_attrs);
    c->attrs().local_pref = 50;
    CHECK(a->attrs().local_pref == 300);
    CHECK(c->dest_prefix == a->dest_prefix);
    CHECK(c->weight == a->weight);
}

TEST_CASE("9.2 the Loc-RIB order a backwards walk sees (20.4 test 29, table level)") {
    RteTable loc(RteTableType::LocRib);
    loc.rte_entry_insert(entry({.prefix = "10.0.0.0/8"}));
    loc.rte_entry_insert(entry({.prefix = "10.0.1.0/24"}));
    loc.rte_entry_insert(entry({.prefix = "192.168.0.0/16"}));
    std::vector<std::string> emitted;
    for (std::size_t i = loc.size(); i-- > 0;) emitted.push_back(loc.at(i)->dest_prefix.to_string());
    CHECK(emitted == std::vector<std::string>{"192.168.0.0/16", "10.0.1.0/24", "10.0.0.0/8"});
}
