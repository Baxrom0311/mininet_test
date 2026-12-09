// spec-bgp.md 9.4-9.6, 4.4, 5.4 and acceptance tests 41-43: the import path.
#include <catch2/catch_test_macros.hpp>

#include "bgpfix.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;

namespace {

UpdateIn reach(std::string_view prefix, std::vector<AsNumber> path, std::string_view next_hop = "10.0.0.2") {
    UpdateIn in;
    in.nlri.push_back(mp(std::string(prefix)));
    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    a.as_path_list.assign(1, PathSegment{PathSegType::AsSequence, std::move(path)});
    a.as_path_length = static_cast<int>(a.as_path_list.front().segment_length());
    a.next_hop = nh(next_hop);
    in.attrs = a;
    return in;
}

}  // namespace

TEST_CASE("9.4 an UPDATE fills the Adj-RIB-In and the hand-off list") {
    SpeakerFixture f(65001, "1.1.1.1");
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2", .weight = 7});
    update_message_handle(f.local, peer, reach("192.168.0.0/16", {65002}));
    REQUIRE(peer.adj_rib_in.size() == 1);
    CHECK(peer.adj_rib_in.num_new_routes == 1);
    const RteEntryPtr e = peer.adj_rib_in.at(0);
    CHECK(e->local_adv_receive_peer_id == 0);
    CHECK(e->weight == 7);  // the peer's configured weight overwrites the 32768 default
    CHECK(e->advertising_rtr_as_number == 65002);
    CHECK(e->advertising_rtr_bgp_id == a4("10.0.0.2"));
    CHECK(e->advertising_neighbor_type == NeighborType::None);  // this node is no reflector
    // The hand-off entry is a COPY, not the Adj-RIB-In entry itself.
    REQUIRE(peer.adj_rib_in.new_routes().size() == 1);
    CHECK(peer.adj_rib_in.new_routes().front() != e);
    CHECK(peer.adj_rib_in.new_routes().front()->dest_prefix == e->dest_prefix);
}

TEST_CASE("8.4 LOCAL_PREF and MED are normalised, and eBGP discards the received LOCAL_PREF") {
    SpeakerFixture f(65001, "1.1.1.1");
    ConnInfo& ebgp = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& ibgp = f.add_peer({.remote_as = 65001, .address = "10.0.0.3"});

    UpdateIn in = reach("192.168.0.0/16", {65002});
    in.attrs->local_pref = 300;
    in.attrs->multi_exit_disc = BGPC_MULTI_EXIT_DISC_UNSET;
    update_message_handle(f.local, ebgp, in);
    REQUIRE(ebgp.adj_rib_in.size() == 1);
    CHECK(ebgp.adj_rib_in.at(0)->attrs().local_pref == 100);  // never crosses an AS
    CHECK(ebgp.adj_rib_in.at(0)->attrs().multi_exit_disc == 0);

    UpdateIn in2 = reach("192.168.0.0/16", {});
    in2.attrs->local_pref = 300;
    update_message_handle(f.local, ibgp, in2);
    REQUIRE(ibgp.adj_rib_in.size() == 1);
    CHECK(ibgp.adj_rib_in.at(0)->attrs().local_pref == 300);  // passes through on iBGP

    // An unset LOCAL_PREF becomes 100 on an iBGP session too.
    UpdateIn in3 = reach("172.16.0.0/16", {});
    in3.attrs->local_pref = BGPC_LOCAL_PREF_UNSET;
    update_message_handle(f.local, ibgp, in3);
    REQUIRE(ibgp.adj_rib_in.find(mp("172.16.0.0/16")) != nullptr);
    CHECK(ibgp.adj_rib_in.find(mp("172.16.0.0/16"))->attrs().local_pref == 100);
}

TEST_CASE("20.6 test 41 a route whose path contains the local AS is dropped") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    // First a clean advertisement, which the speaker absorbs so the hand-off list is drained.
    update_message_handle(f.local, peer, reach("192.168.0.0/16", {65002}));
    REQUIRE(peer.adj_rib_in.size() == 1);
    CHECK(absorb_new_routes(f.local, peer) == 1);
    REQUIRE(f.local.loc_rib.size() == 1);
    // Then the same prefix with our own AS in the path: the whole NLRI is discarded AND the
    // earlier advertisement becomes an implicit withdrawal.
    update_message_handle(f.local, peer, reach("192.168.0.0/16", {65002, 65001}));
    CHECK(peer.adj_rib_in.size() == 0);
    CHECK(peer.unreachable_rte_exists);
    REQUIRE(peer.unreachable_rte_list.has_value());
    CHECK(peer.unreachable_rte_list->size() == 1);
    // Nothing new was handed to the parent.
    CHECK(peer.adj_rib_in.num_new_routes == 0);
    // And the speaker drops the Loc-RIB entry when it processes the withdrawal.
    std::vector<MpPrefix> w = *peer.unreachable_rte_list;
    (void)unfeasible_routes_process(f.local, w, peer.peer_id);
    CHECK(f.local.loc_rib.empty());
}

TEST_CASE("9.5 the confederation id, the originator id and the cluster list are loop checks too") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.confed_id = 100;
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    a.as_path_list.assign(1, PathSegment{PathSegType::AsSequence, {100}});
    CHECK(update_loop_check(f.local, peer, a));

    // The reflector checks only fire when this node is a reflector.
    PathAttrs b = default_path_attrs_create(PathOrigin::Igp);
    b.originator_id = a4("1.1.1.1");
    CHECK_FALSE(update_loop_check(f.local, peer, b));
    f.local.cluster_id = a4("9.9.9.9");
    CHECK(update_loop_check(f.local, peer, b));
    PathAttrs c = default_path_attrs_create(PathOrigin::Igp);
    c.cluster_list = {a4("9.9.9.9")};
    CHECK(update_loop_check(f.local, peer, c));
    // An unset originator id never matches an unset identifier.
    SpeakerFixture g(65001, "0.0.0.0");
    g.local.cluster_id = a4("9.9.9.9");
    ConnInfo& p2 = g.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    PathAttrs d = default_path_attrs_create(PathOrigin::Igp);
    CHECK_FALSE(update_loop_check(g.local, p2, d));
}

TEST_CASE("20.6 test 42 allow-as-in disables all four checks") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.cluster_id = a4("9.9.9.9");
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    peer.flags |= BGPC_CONN_FLAG_ALLOW_AS_IN;
    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    a.as_path_list.assign(1, PathSegment{PathSegType::AsSequence, {65002, 65001}});
    a.originator_id = a4("1.1.1.1");
    a.cluster_list = {a4("9.9.9.9")};
    CHECK_FALSE(update_loop_check(f.local, peer, a));
    // With the deviation switched off, only the AS-path checks are relaxed.
    f.local.deviations.allow_as_in_disables_all_checks = false;
    CHECK(update_loop_check(f.local, peer, a));
}

TEST_CASE("20.6 test 43 an own-interface host route is ignored in both directions") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local_interfaces.push_back(p4("10.0.0.0/24"));
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});

    // Advertising our own /32.
    update_message_handle(f.local, peer, reach("10.0.0.1/32", {65002}));
    CHECK(peer.adj_rib_in.size() == 0);
    CHECK(peer.adj_rib_in.num_new_routes == 0);
    CHECK_FALSE(peer.unreachable_rte_exists);

    // Withdrawing it.
    UpdateIn w;
    w.withdrawn.push_back(mp("10.0.0.1/32"));
    update_message_handle(f.local, peer, w);
    CHECK_FALSE(peer.unreachable_rte_exists);
    CHECK_FALSE(peer.unreachable_rte_list.has_value());

    // The filter only catches a /32: an aggregate covering our interface passes through.
    update_message_handle(f.local, peer, reach("10.0.0.0/24", {65002}));
    CHECK(peer.adj_rib_in.size() == 1);
}

TEST_CASE("9.4 the own-interface filter never catches an IPv6 /128") {
    SpeakerFixture f(65001, "1.1.1.1");
    // The reference tests `mask length == 32`, so an IPv6 /128 is not a host route to it, and an
    // IPv6 /32 is -- although a /32 is an ordinary aggregate.
    std::vector<MpPrefix> prefixes = {
        MpPrefix::of_v6(netaddr::Ipv6Prefix{*netaddr::Ipv6Address::parse("2001:db8::1"), 128}),
        MpPrefix::of_v6(netaddr::Ipv6Prefix{*netaddr::Ipv6Address::parse("2001:db8::"), 32}),
    };
    std::size_t asked = 0;
    f.local.is_local_interface = [&asked](const MpPrefix&) {
        ++asked;
        return true;
    };
    CHECK(remove_local_intf_updates(f.local, prefixes) == 1);
    CHECK(asked == 1);  // only the /32 was even offered to the test
    REQUIRE(prefixes.size() == 1);
    CHECK(prefixes.front().mask_len == 128);
}

TEST_CASE("9.6 an inbound policy rejection is an implicit withdrawal and a policy discard") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.stats = &f.stats;
    rtesupport::PrefixList deny;
    deny.name = "deny";
    deny.entries.push_back(rtesupport::PrefixListEntry{a4("192.168.0.0"), 16, rtesupport::AclMatch::Deny,
                                                       {}, {}, rtesupport::OverrideAction::None});
    f.engine.filters().prefix_lists["deny"] = std::move(deny);
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    // First accepted, then the filter is turned on and the same prefix is re-advertised.
    update_message_handle(f.local, peer, reach("192.168.0.0/16", {65002}));
    REQUIRE(peer.adj_rib_in.size() == 1);
    peer.af(AddrFamily::Ipv4)->filters.pre_filter_in = "deny";
    update_message_handle(f.local, peer, reach("192.168.0.0/16", {65002}));
    CHECK(peer.adj_rib_in.size() == 0);
    CHECK(peer.unreachable_rte_exists);
    CHECK(peer.adj_rib_in.num_new_routes == 0);
}

TEST_CASE("9.3 a reflector stamps every imported route with the peer's client status") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.cluster_id = a4("9.9.9.9");
    ConnInfo& client = f.add_peer({.remote_as = 65001, .address = "10.0.0.3", .rr_client = true});
    ConnInfo& non_client = f.add_peer({.remote_as = 65001, .address = "10.0.0.4", .rr_client = false});
    update_message_handle(f.local, client, reach("192.168.0.0/16", {}));
    update_message_handle(f.local, non_client, reach("172.16.0.0/16", {}));
    REQUIRE(client.adj_rib_in.size() == 1);
    REQUIRE(non_client.adj_rib_in.size() == 1);
    CHECK(client.adj_rib_in.at(0)->advertising_neighbor_type == NeighborType::Client);
    CHECK(non_client.adj_rib_in.at(0)->advertising_neighbor_type == NeighborType::NonClient);
}

TEST_CASE("9.4 withdrawals remove the prefixes from the Adj-RIB-In and are handed to the parent") {
    SpeakerFixture f(65001, "1.1.1.1");
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    update_message_handle(f.local, peer, reach("192.168.0.0/16", {65002}));
    update_message_handle(f.local, peer, reach("172.16.0.0/16", {65002}));
    REQUIRE(peer.adj_rib_in.size() == 2);
    UpdateIn w;
    w.withdrawn.push_back(mp("192.168.0.0/16"));
    update_message_handle(f.local, peer, w);
    CHECK(peer.adj_rib_in.size() == 1);
    CHECK(peer.unreachable_rte_exists);
    REQUIRE(peer.unreachable_rte_list.has_value());
    CHECK(peer.unreachable_rte_list->front() == mp("192.168.0.0/16"));
}

TEST_CASE("4.4 the withdrawal list of a teardown is the reverse of the Adj-RIB-In order") {
    SpeakerFixture f(65001, "1.1.1.1");
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    // An empty Adj-RIB-In answers nullopt, NOT an empty list.
    CHECK_FALSE(all_exchanged_rte_withdraw(peer).has_value());
    for (const char* p : {"10.0.1.0/24", "10.0.0.0/8", "192.168.0.0/16"}) {
        update_message_handle(f.local, peer, reach(p, {65002}));
    }
    REQUIRE(peer.adj_rib_in.size() == 3);
    const auto w = all_exchanged_rte_withdraw(peer);
    REQUIRE(w.has_value());
    REQUIRE(w->size() == 3);
    // The prefix-sorted order is 10.0.0.0/8, 10.0.1.0/24, 192.168.0.0/16; the list is its
    // reverse, and that order reaches the wire.
    CHECK((*w)[0] == mp("192.168.0.0/16"));
    CHECK((*w)[1] == mp("10.0.1.0/24"));
    CHECK((*w)[2] == mp("10.0.0.0/8"));
    CHECK(peer.adj_rib_in.empty());
}

TEST_CASE("20.3 tests 15-17 hold-time negotiation") {
    SpeakerFixture f(65001, "1.1.1.1");
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    peer.hold_timer_value = 180.0;
    peer.keepalive_timer_sec = 60.0;

    // Test 15: the peer advertises a lower hold time.
    CHECK(neighbor_hold_time_value_set(peer, 90.0));
    CHECK(peer.hold_timer_value == 90.0);
    CHECK(peer.keepalive_timer_sec == 30.0);
    CHECK(f.local.count_log(LogKind::HoldTimerValueChanged) == 1);

    // Test 16: a higher hold time changes nothing at all.
    peer.hold_timer_value = 180.0;
    peer.keepalive_timer_sec = 60.0;
    CHECK_FALSE(neighbor_hold_time_value_set(peer, 240.0));
    CHECK(peer.hold_timer_value == 180.0);
    CHECK(peer.keepalive_timer_sec == 60.0);
    CHECK(f.local.count_log(LogKind::HoldTimerValueChanged) == 1);

    // Test 17: an equal hold time returns immediately, with no log.
    CHECK_FALSE(neighbor_hold_time_value_set(peer, 180.0));
    CHECK(f.local.count_log(LogKind::HoldTimerValueChanged) == 1);

    // 5.4: the keepalive is never RAISED. hold/3 = 60 but the configured keepalive is 15.
    peer.hold_timer_value = 240.0;
    peer.keepalive_timer_sec = 15.0;
    CHECK(neighbor_hold_time_value_set(peer, 180.0));
    CHECK(peer.keepalive_timer_sec == 15.0);
}

TEST_CASE("7.4.3 a received UPDATE's MP_REACH prefixes and next hop are merged back in") {
    UpdatePayload p;
    PathAttrsInPkt in_pkt;
    PathAttrs base = default_path_attrs_create(PathOrigin::Igp);
    base.next_hop = Addr::zero_v4();
    in_pkt.base = base;
    MpNlri reach_nlri;
    reach_nlri.afi = BGPC_AFI_IPV6;
    reach_nlri.safi = BGPC_SAFI_UNICAST;
    reach_nlri.nhop_address = nh("10.0.0.2");
    reach_nlri.prefixes.push_back(
        MpPrefix::of_v6(netaddr::Ipv6Prefix{*netaddr::Ipv6Address::parse("2001:db8::"), 32}));
    in_pkt.mp_reach = reach_nlri;
    MpNlri unreach;
    unreach.prefixes.push_back(
        MpPrefix::of_v6(netaddr::Ipv6Prefix{*netaddr::Ipv6Address::parse("2001:db9::"), 32}));
    in_pkt.mp_unreach = unreach;
    p.path_attributes = in_pkt;
    p.withdrawn_routes.push_back(mp("10.1.0.0/16"));

    const UpdateIn in = update_info_get(p);
    REQUIRE(in.nlri.size() == 1);
    CHECK(in.nlri.front().family == AddrFamily::Ipv6);
    REQUIRE(in.withdrawn.size() == 2);
    REQUIRE(in.attrs.has_value());
    CHECK(in.attrs->next_hop == nh("10.0.0.2"));
}
