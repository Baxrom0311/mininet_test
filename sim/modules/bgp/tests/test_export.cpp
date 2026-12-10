// spec-bgp.md 11.2, 9.12, 7.4.1 and acceptance tests 22, 39-50, 76, 77: the export side.
#include <algorithm>
#include <catch2/catch_test_macros.hpp>

#include "bgpfix.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;

namespace {

// A route learned from peer `peer_id` of AS `advertiser_as`.
RteEntryPtr learned(std::string_view prefix, AsNumber advertiser_as, int peer_id,
                    std::vector<AsNumber> path = {65002}, std::string_view next_hop = "10.0.0.2") {
    auto e = entry({.prefix = std::string(prefix),
                    .attrs = attrs_with_path(std::move(path)),
                    .peer_id = peer_id,
                    .advertiser_id = "2.2.2.2",
                    .advertiser_as = advertiser_as});
    e->attrs().next_hop = nh(next_hop);
    e->weight = 0;
    return e;
}

// A `network`-statement route: peer id -1 and NEXT_HOP 0.0.0.0.
RteEntryPtr originated(std::string_view prefix) {
    auto attrs = attrs_of(PathOrigin::Igp);
    return rte_entry_create(mp(std::string(prefix)), attrs, BGPC_NETWORK_REACHABILITY_PEER_ID, 0);
}

}  // namespace

TEST_CASE("20.6 test 40 MED is reset towards an eBGP peer, kept towards iBGP and for local routes") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/24", 1);
    f.refresh_igp();
    ConnInfo& ebgp = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& ibgp = f.add_peer({.remote_as = 65001, .address = "10.0.0.3"});

    auto r = learned("192.168.0.0/16", 65002, 0);
    r->attrs().multi_exit_disc = 50;
    const auto out_e = route_send_preprocess(f.local, ebgp, r);
    REQUIRE(out_e.route);
    CHECK(out_e.route->attrs().multi_exit_disc == BGPC_MULTI_EXIT_DISC_UNSET);

    auto r2 = learned("192.168.0.0/16", 65002, 0);
    r2->attrs().multi_exit_disc = 50;
    const auto out_i = route_send_preprocess(f.local, ibgp, r2);
    REQUIRE(out_i.route);
    CHECK(out_i.route->attrs().multi_exit_disc == 50);

    // A `network`-statement route (peer id -1) keeps its MED even towards an eBGP peer.
    auto n = originated("172.16.0.0/16");
    n->attrs().multi_exit_disc = 7;
    const auto out_n = route_send_preprocess(f.local, ebgp, n);
    REQUIRE(out_n.route);
    CHECK(out_n.route->attrs().multi_exit_disc == 7);
}

TEST_CASE("20.6 test 39 LOCAL_PREF does not cross an AS, and survives a confederation edge") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.confed_id = 100;
    f.local.confed_peers = {65002};
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& ebgp = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    ConnInfo& confed = f.add_peer({.remote_as = 65002, .address = "10.0.0.3"});
    CHECK(ebgp.bgp_connection_type == ConnType::Ebgp);
    CHECK(confed.bgp_connection_type == ConnType::ConfedEbgp);

    auto r = learned("192.168.0.0/16", 65003, 0);
    r->attrs().local_pref = 300;
    const auto out_e = route_send_preprocess(f.local, ebgp, r);
    REQUIRE(out_e.route);
    CHECK(out_e.route->attrs().local_pref == BGPC_LOCAL_PREF_UNSET);

    auto r2 = learned("192.168.0.0/16", 65003, 0);
    r2->attrs().local_pref = 300;
    const auto out_c = route_send_preprocess(f.local, confed, r2);
    REQUIRE(out_c.route);
    CHECK(out_c.route->attrs().local_pref == 300);
    // The local MEMBER AS is prepended as a confederation sequence.
    REQUIRE(out_c.route->attrs().as_path_list.size() == 2);
    CHECK(out_c.route->attrs().as_path_list.back().segment_type == PathSegType::AsConfedSequence);
    CHECK(out_c.route->attrs().as_path_list.back().segment_value_array == std::vector<AsNumber>{65001});
}

TEST_CASE("11.2 step 11 a confederation member prepends the confederation id towards a true eBGP peer") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.confed_id = 100;
    f.local.confed_peers = {65002};
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& ebgp = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    auto r = learned("192.168.0.0/16", 65002, 0, {});
    local_as_add(r->attrs(), 65002, PathSegType::AsConfedSequence);
    REQUIRE(r->attrs().as_path_list.size() == 2);
    const auto out = route_send_preprocess(f.local, ebgp, r);
    REQUIRE(out.route);
    // The confederation segments are removed and the confederation id is prepended, so one
    // segment is left and the receiver classifies the route as eBGP (20.6 test 38).
    REQUIRE(out.route->attrs().as_path_list.size() == 1);
    CHECK(out.route->attrs().as_path_list.front().segment_type == PathSegType::AsSequence);
    CHECK(out.route->attrs().as_path_list.front().segment_value_array.front() == 100);
}

TEST_CASE("20.7 test 45 no reflection without a cluster id") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65001, .address = "10.0.0.3"});
    // The route came from inside the local AS and the outgoing session is iBGP.
    auto r = learned("192.168.0.0/16", 65001, 0, {});
    const auto out = route_send_preprocess(f.local, peer, r);
    CHECK_FALSE(out.route);
    CHECK(out.suppressed);
    CHECK_FALSE(out.reflected);
}

TEST_CASE("20.7 tests 46-48 the route-reflector rules and the cluster list") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.cluster_id = a4("9.9.9.9");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& client = f.add_peer({.remote_as = 65001, .address = "10.0.0.3", .rr_client = true});
    ConnInfo& non_client = f.add_peer({.remote_as = 65001, .address = "10.0.0.4", .rr_client = false});
    ConnInfo& client2 = f.add_peer({.remote_as = 65001, .address = "10.0.0.5", .rr_client = true,
                                    .cli_to_cli = false});

    // Test 46: from a client to a non-client -- ORIGINATOR_ID set and the cluster list grown by
    // exactly one entry, at the front.
    auto from_client = learned("192.168.0.0/16", 65001, 0, {});
    from_client->advertising_neighbor_type = NeighborType::Client;
    const auto to_non_client = route_send_preprocess(f.local, non_client, from_client);
    REQUIRE(to_non_client.route);
    CHECK(to_non_client.reflected);
    CHECK(to_non_client.route->attrs().originator_id == a4("1.1.1.1"));
    REQUIRE(to_non_client.route->attrs().cluster_list.size() == 1);
    CHECK(to_non_client.route->attrs().cluster_list.front() == a4("9.9.9.9"));

    // Test 47: client to client with reflection disabled -- suppressed.
    auto again = learned("192.168.0.0/16", 65001, 0, {});
    again->advertising_neighbor_type = NeighborType::Client;
    CHECK_FALSE(route_send_preprocess(f.local, client2, again).route);
    // With reflection enabled: one UPDATE, cluster list UNCHANGED, ORIGINATOR_ID set.
    auto again2 = learned("192.168.0.0/16", 65001, 0, {});
    again2->advertising_neighbor_type = NeighborType::Client;
    const auto to_client = route_send_preprocess(f.local, client, again2);
    REQUIRE(to_client.route);
    CHECK(to_client.route->attrs().cluster_list.empty());
    CHECK(to_client.route->attrs().originator_id == a4("1.1.1.1"));

    // Test 48: non-client to non-client -- suppressed.
    auto from_non_client = learned("172.16.0.0/16", 65001, 1, {});
    from_non_client->advertising_neighbor_type = NeighborType::NonClient;
    CHECK_FALSE(route_send_preprocess(f.local, non_client, from_non_client).route);
    // ... but a non-client route IS reflected to a client.
    auto from_non_client2 = learned("172.16.0.0/16", 65001, 1, {});
    from_non_client2->advertising_neighbor_type = NeighborType::NonClient;
    CHECK(route_send_preprocess(f.local, client, from_non_client2).route);
}

TEST_CASE("20.7 test 49 a reflected route keeps its next hop even with next-hop-self") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.cluster_id = a4("9.9.9.9");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65001, .address = "10.0.0.4", .next_hop_self = true});

    auto reflected = learned("192.168.0.0/16", 65001, 0, {}, "10.0.0.9");
    reflected->advertising_neighbor_type = NeighborType::Client;
    const auto out = route_send_preprocess(f.local, peer, reflected);
    REQUIRE(out.route);
    CHECK(out.reflected);
    CHECK(out.route->attrs().next_hop == nh("10.0.0.9"));

    // A non-reflected iBGP advertisement does take the update-source address.
    auto ebgp_learned = learned("172.16.0.0/16", 65002, 0, {65002}, "10.0.0.9");
    const auto out2 = route_send_preprocess(f.local, peer, ebgp_learned);
    REQUIRE(out2.route);
    CHECK_FALSE(out2.reflected);
    CHECK(out2.route->attrs().next_hop == nh("10.0.0.1"));
}

TEST_CASE("20.7 test 50 the cluster attributes are stripped towards an eBGP peer") {
    SpeakerFixture f(65001, "1.1.1.1");  // not a reflector
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& ebgp = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    auto r = learned("192.168.0.0/16", 65003, 0);
    r->attrs().originator_id = a4("5.5.5.5");
    r->attrs().cluster_list = {a4("7.7.7.7"), a4("8.8.8.8")};
    const auto out = route_send_preprocess(f.local, ebgp, r);
    REQUIRE(out.route);
    CHECK(out.route->attrs().originator_id.is_unspecified());
    CHECK(out.route->attrs().cluster_list.empty());
}

TEST_CASE("11.2 step 8 the NEXT_HOP rewrite rules") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& ebgp = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    ConnInfo& ibgp = f.add_peer({.remote_as = 65001, .address = "10.0.0.3"});
    ConnInfo& ibgp_nhs = f.add_peer({.remote_as = 65001, .address = "10.0.0.4", .next_hop_self = true});

    // Always rewritten on an eBGP session.
    auto a = learned("192.168.0.0/16", 65003, 0, {65003}, "10.0.0.9");
    CHECK(route_send_preprocess(f.local, ebgp, a).route->attrs().next_hop == nh("10.0.0.1"));
    // Not rewritten on an iBGP session without next-hop-self.
    auto b = learned("192.168.0.0/16", 65003, 0, {65003}, "10.0.0.9");
    CHECK(route_send_preprocess(f.local, ibgp, b).route->attrs().next_hop == nh("10.0.0.9"));
    // Rewritten with next-hop-self.
    auto c = learned("192.168.0.0/16", 65003, 0, {65003}, "10.0.0.9");
    CHECK(route_send_preprocess(f.local, ibgp_nhs, c).route->attrs().next_hop == nh("10.0.0.1"));
    // Always rewritten for a locally originated route, even towards iBGP without next-hop-self.
    auto d = originated("172.16.0.0/16");
    CHECK(route_send_preprocess(f.local, ibgp, d).route->attrs().next_hop == nh("10.0.0.1"));
    // And for a redistributed one.
    auto e = rte_entry_create(mp("172.17.0.0/16"), attrs_of(), BGPC_REDIST_ROUTE_PEER_ID, 200);
    CHECK(route_send_preprocess(f.local, ibgp, e).route->attrs().next_hop == nh("10.0.0.1"));
}

TEST_CASE("20.8 test 56 communities are stripped unless they are sent") {
    const auto run = [](SendCommunity sc) {
        SpeakerFixture f(65001, "1.1.1.1");
        f.igp.add("10.0.0.0/8", 1);
        f.refresh_igp();
        ConnInfo& peer = f.add_peer({.remote_as = 65009, .address = "10.0.0.2", .send_community = sc});
        auto r = learned("192.168.0.0/16", 65003, 0);
        r->attrs().community_set = {std_community(10), 0x0102030405060708ull};
        const auto out = route_send_preprocess(f.local, peer, r);
        return out.route ? out.route->attrs().community_set : std::vector<CommunityNumber>{};
    };
    CHECK(run(SendCommunity::None).empty());
    const auto std_only = run(SendCommunity::Standard);
    REQUIRE(std_only.size() == 1);
    CHECK_FALSE(ip_acl_comm_is_ext(std_only.front()));
    const auto ext_only = run(SendCommunity::Extended);
    REQUIRE(ext_only.size() == 1);
    CHECK(ip_acl_comm_is_ext(ext_only.front()));
    CHECK(run(SendCommunity::Both).size() == 2);
}

TEST_CASE("11.2 step 10 a reflected route's communities are never stripped") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.cluster_id = a4("9.9.9.9");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    // Send-community is off, which would normally remove the whole set.
    ConnInfo& peer = f.add_peer({.remote_as = 65001, .address = "10.0.0.4",
                                 .send_community = SendCommunity::None});
    auto r = learned("192.168.0.0/16", 65001, 0, {});
    r->advertising_neighbor_type = NeighborType::Client;
    r->attrs().community_set = {std_community(10)};
    const auto out = route_send_preprocess(f.local, peer, r);
    REQUIRE(out.route);
    CHECK(out.reflected);
    CHECK(out.route->attrs().community_set.size() == 1);
}

TEST_CASE("11.2 step 12 AS override rewrites the peer's AS out of the path") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    peer.flags |= BGPC_CONN_FLAG_AS_OVERRIDE;
    auto r = learned("192.168.0.0/16", 65003, 0, {65009, 65003});
    const auto out = route_send_preprocess(f.local, peer, r);
    REQUIRE(out.route);
    // The local AS is prepended first (step 11), then every occurrence of 65009 is replaced.
    CHECK(out.route->attrs().as_path_list.front().segment_value_array ==
          std::vector<AsNumber>{65001, 65001, 65003});
}

TEST_CASE("11.2 step 5 a family that is not enabled on the peer is suppressed") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    auto r = rte_entry_create(
        MpPrefix::of_v6(netaddr::Ipv6Prefix{*netaddr::Ipv6Address::parse("2001:db8::"), 32}),
        attrs_of(), 0, 20);
    r->advertising_rtr_as_number = 65009;
    const auto out = route_send_preprocess(f.local, peer, r);
    CHECK_FALSE(out.route);
    CHECK(out.suppressed);
}

TEST_CASE("20.8 test 53 a well-known community suppresses the route and counts as a policy discard") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.stats = &f.stats;
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& ebgp = f.add_peer({.remote_as = 65009, .address = "10.0.0.2",
                                 .send_community = SendCommunity::Standard});
    ConnInfo& ibgp = f.add_peer({.remote_as = 65001, .address = "10.0.0.3",
                                 .send_community = SendCommunity::Standard});
    auto no_export = learned("192.168.0.0/16", 65003, 0);
    no_export->attrs().community_set = {kNoExport};
    CHECK_FALSE(route_send_preprocess(f.local, ebgp, no_export).route);
    auto no_export2 = learned("192.168.0.0/16", 65003, 0);
    no_export2->attrs().community_set = {kNoExport};
    CHECK(route_send_preprocess(f.local, ibgp, no_export2).route);

    auto no_adv = learned("172.16.0.0/16", 65003, 0);
    no_adv->attrs().community_set = {kNoAdvertise};
    const auto r = route_send_preprocess(f.local, ibgp, no_adv);
    CHECK_FALSE(r.route);
    CHECK(r.suppressed_by_policy);
}

TEST_CASE("20.3 test 22 MRAI: the first advertisement is never delayed, a second one is") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65009, .address = "10.0.0.2", .mrai = 30.0});

    auto first = learned("192.168.0.0/16", 65003, 0);
    CHECK(rte_entry_advertise(f.local, peer, first).has_value());
    CHECK(f.mrai_events.empty());
    CHECK(peer.num_updates_sent == 1);

    // A second change one second later is held back, and a send event is scheduled for the
    // earliest compliant time, 30 seconds after the first advertisement.
    f.advance(1.0);
    auto second = learned("192.168.0.0/16", 65003, 0);
    second->attrs().origin = PathOrigin::Egp;
    const auto r2 = route_send_preprocess(f.local, peer, second);
    CHECK_FALSE(r2.route);
    CHECK(r2.delayed_by_mrai);
    REQUIRE(f.mrai_events.size() == 1);
    CHECK(f.mrai_events.front() == sec(30.0));

    // A third change before the expiry REPLACES the queued route; no second event.
    f.advance(1.0);
    auto third = learned("192.168.0.0/16", 65003, 0);
    third->attrs().origin = PathOrigin::Incomplete;
    CHECK_FALSE(route_send_preprocess(f.local, peer, third).route);
    CHECK(f.mrai_events.size() == 1);

    // At the deadline exactly one route is released, the newest one. (The MED cannot tell them
    // apart: export step 6 resets it to unset towards an eBGP peer, so the ORIGIN does.)
    f.clock = sec(30.0);
    CHECK(mrai_delayed_process(peer, f.clock) == 1);
    const auto updates = new_route_indication_handle(peer);
    REQUIRE(updates.size() == 1);
    REQUIRE(updates.front().attrs);
    CHECK(updates.front().attrs->origin == PathOrigin::Incomplete);
    // So exactly 2 UPDATEs went out for that prefix, not 3.
    CHECK(peer.num_updates_sent == 2);
}

TEST_CASE("5.5 a withdrawal purges a pending delayed advertisement") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65009, .address = "10.0.0.2", .mrai = 30.0});
    auto first = learned("192.168.0.0/16", 65003, 0);
    (void)route_send_preprocess(f.local, peer, first);
    f.advance(1.0);
    auto second = learned("192.168.0.0/16", 65003, 0);
    (void)route_send_preprocess(f.local, peer, second);
    ConnAddrFamilyInfo* af = peer.af(AddrFamily::Ipv4);
    REQUIRE(af != nullptr);
    CHECK(af->mrai.next_deadline().has_value());
    const std::vector<MpPrefix> w = {mp("192.168.0.0/16")};
    CHECK(af->mrai.purge(w) == 1);
    CHECK_FALSE(af->mrai.next_deadline().has_value());
    f.clock = sec(60);
    CHECK(mrai_delayed_process(peer, f.clock) == 0);
}

TEST_CASE("20.13 test 76 the withdrawals ride on the first UPDATE of a batch") {
    SpeakerFixture f(65001, "1.1.1.1");
    ConnInfo& peer = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    for (int i = 0; i < 3; ++i) {
        auto r = learned("192.168." + std::to_string(i) + ".0/24", 65003, 0);
        peer.adj_rib_out.new_routes().push_back(r);
        ++peer.adj_rib_out.num_new_routes;
    }
    peer.unreachable_rte_list = std::vector<MpPrefix>{mp("10.1.0.0/16"), mp("10.2.0.0/16")};
    peer.unreachable_rte_exists = true;

    const auto updates = new_route_indication_handle(peer);
    REQUIRE(updates.size() == 3);
    CHECK(updates[0].withdrawn.size() == 2);
    CHECK(updates[0].nlri.size() == 1);
    CHECK(updates[1].withdrawn.empty());
    CHECK(updates[1].nlri.size() == 1);
    CHECK(updates[2].withdrawn.empty());
    CHECK(updates[2].nlri.size() == 1);
    // Each UPDATE carries its own copy of the path attributes.
    CHECK(updates[0].attrs.has_value());
    CHECK(updates[2].attrs.has_value());
    CHECK(peer.adj_rib_out.num_new_routes == 0);
    CHECK(peer.adj_rib_out.new_routes().empty());
    CHECK_FALSE(peer.unreachable_rte_exists);
}

TEST_CASE("20.13 test 77 a withdrawal with no new routes is one attribute-free UPDATE") {
    SpeakerFixture f(65001, "1.1.1.1");
    ConnInfo& peer = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    peer.unreachable_rte_list = std::vector<MpPrefix>{mp("10.1.0.0/16"), mp("10.2.0.0/16")};
    peer.unreachable_rte_exists = true;
    const auto updates = new_route_indication_handle(peer);
    REQUIRE(updates.size() == 1);
    CHECK(updates.front().withdrawn.size() == 2);
    CHECK(updates.front().nlri.empty());
    CHECK_FALSE(updates.front().attrs.has_value());
    // Nothing at all to send is no UPDATE.
    CHECK(new_route_indication_handle(peer).empty());
}

TEST_CASE("20.4 test 29 the initial dump walks the Loc-RIB backwards") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    for (const char* p : {"10.0.0.0/8", "10.0.1.0/24", "192.168.0.0/16"}) {
        f.local.loc_rib.rte_entry_insert(originated(p));
    }
    const auto updates = local_tbl_advertise(f.local, peer);
    REQUIRE(updates.size() == 3);
    CHECK(updates[0].nlri.front() == mp("192.168.0.0/16"));
    CHECK(updates[1].nlri.front() == mp("10.0.1.0/24"));
    CHECK(updates[2].nlri.front() == mp("10.0.0.0/8"));
    // 20.4 test 28: N prefixes produce N UPDATEs, one per prefix.
    CHECK(peer.num_updates_sent == 3);
}

TEST_CASE("14.4 default-information-originate adds a default route after the dump") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    f.local.loc_rib.rte_entry_insert(originated("192.168.0.0/16"));
    const auto without = local_tbl_advertise(f.local, peer);
    CHECK(without.size() == 1);

    ConnInfo& dio = f.add_peer({.remote_as = 65009, .address = "10.0.0.3"});
    dio.af(AddrFamily::Ipv4)->flags |= BGPC_CONN_AF_FLAG_DIO;
    const auto with = local_tbl_advertise(f.local, dio);
    REQUIRE(with.size() == 2);
    CHECK(with.back().nlri.front() == mp("0.0.0.0/0"));
}

TEST_CASE("11.2 step 13 an unchanged route reuses the original entry") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    // An iBGP peer with no next-hop-self, no communities to strip and no policy: nothing in
    // steps 4-12 changes the route, so the original entry is reused.
    ConnInfo& peer = f.add_peer({.remote_as = 65001, .address = "10.0.0.3"});
    auto r = learned("192.168.0.0/16", 65002, 0, {65002}, "10.0.0.9");
    const auto out = route_send_preprocess(f.local, peer, r);
    REQUIRE(out.route);
    CHECK(out.route == r);

    // An eBGP peer rewrites the next hop and prepends the AS, so a copy is used.
    ConnInfo& ebgp = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    auto r2 = learned("172.16.0.0/16", 65002, 0, {65002}, "10.0.0.9");
    const auto out2 = route_send_preprocess(f.local, ebgp, r2);
    REQUIRE(out2.route);
    CHECK(out2.route != r2);
}

TEST_CASE("7.4.1 the initial dump installs its Adj-RIB-Out in one batch, in the same order") {
    // The dump walks the Loc-RIB backwards for wire order (test 29 above), so every exported
    // route sorts below everything already in the Adj-RIB-Out and each insert would move the
    // whole array: an n-prefix table costs n^2/2 element moves on every session bring-up. The
    // batch install must produce exactly the table the per-route path produces, and the same
    // UPDATE order. This test pins both by running the two paths side by side -- the second peer
    // starts with one entry in its Adj-RIB-Out, which is what takes the per-route path.
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& bulk = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    ConnInfo& one_by_one = f.add_peer({.remote_as = 65009, .address = "10.0.0.3"});
    // Inserted in an order that is neither ascending nor descending, so the Loc-RIB's own sort
    // decides the walk.
    std::vector<std::string> prefixes;
    for (int i = 0; i < 40; ++i) {
        prefixes.push_back("10." + std::to_string((i * 7) % 40) + ".0.0/16");
    }
    prefixes.push_back("192.168.0.0/16");
    prefixes.push_back("172.16.0.0/12");
    for (const std::string& p : prefixes) f.local.loc_rib.rte_entry_insert(originated(p));
    const std::size_t n = f.local.loc_rib.size();
    REQUIRE(n == prefixes.size());

    // The per-route path: one unrelated entry in the Adj-RIB-Out to start with.
    auto seed = originated("9.9.9.0/24");
    one_by_one.adj_rib_out.rte_entry_insert(seed);

    const auto bulk_updates = local_tbl_advertise(f.local, bulk);
    const auto slow_updates = local_tbl_advertise(f.local, one_by_one);

    // Same UPDATEs, in the same order: descending by prefix, one per route.
    REQUIRE(bulk_updates.size() == n);
    REQUIRE(slow_updates.size() == n);
    for (std::size_t i = 0; i < n; ++i) {
        INFO("update " << i);
        CHECK(bulk_updates[i].nlri.size() == 1);
        CHECK(bulk_updates[i].nlri.front() == slow_updates[i].nlri.front());
        if (i > 0) CHECK(bulk_updates[i].nlri.front() < bulk_updates[i - 1].nlri.front());
    }
    // Same Adj-RIB-Out: prefix-sorted, one entry per route, and the per-route table differs only
    // by the entry it started with.
    REQUIRE(bulk.adj_rib_out.size() == n);
    REQUIRE(one_by_one.adj_rib_out.size() == n + 1);
    std::vector<MpPrefix> from_bulk;
    for (const RteEntryPtr& e : bulk.adj_rib_out.routes()) from_bulk.push_back(e->dest_prefix);
    std::vector<MpPrefix> from_slow;
    for (const RteEntryPtr& e : one_by_one.adj_rib_out.routes()) {
        if (e == seed) continue;
        from_slow.push_back(e->dest_prefix);
    }
    CHECK(from_bulk == from_slow);
    CHECK(std::is_sorted(from_bulk.begin(), from_bulk.end()));
    // Every route is findable by prefix, which is what the binary search needs.
    for (const MpPrefix& p : from_bulk) CHECK(bulk.adj_rib_out.find(p) != nullptr);
    // And the MRAI store saw every prefix once, in the same order, on both paths.
    CHECK(bulk.af(AddrFamily::Ipv4)->mrai.size() == n);
    CHECK(one_by_one.af(AddrFamily::Ipv4)->mrai.size() == n);
    // An Adj-RIB-Out fires no convergence event, however its entries got there.
    CHECK(bulk.adj_rib_out.convergence_events() == 0);
    CHECK(one_by_one.adj_rib_out.convergence_events() == 0);
}

TEST_CASE("9.2 take_routes empties the table and returns its contents in order") {
    SpeakerFixture f(65001, "1.1.1.1");
    ConnInfo& peer = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    for (const char* p : {"10.0.0.0/8", "10.0.1.0/24", "192.168.0.0/16"}) {
        peer.adj_rib_in.rte_entry_insert(originated(p));
    }
    const std::vector<RteEntryPtr> gone = peer.adj_rib_in.take_routes();
    REQUIRE(gone.size() == 3);
    CHECK(gone[0]->dest_prefix == mp("10.0.0.0/8"));
    CHECK(gone[1]->dest_prefix == mp("10.0.1.0/24"));
    CHECK(gone[2]->dest_prefix == mp("192.168.0.0/16"));
    CHECK(peer.adj_rib_in.empty());
    CHECK(peer.adj_rib_in.find(mp("10.0.0.0/8")) == nullptr);
    CHECK(peer.adj_rib_in.convergence_events() == 0);
    // A Loc-RIB counts one convergence event per entry taken, exactly as deleting them one at a
    // time would.
    for (const char* p : {"10.0.0.0/8", "10.0.1.0/24"}) f.local.loc_rib.rte_entry_insert(originated(p));
    const std::size_t before = f.local.loc_rib.convergence_events();
    CHECK(f.local.loc_rib.take_routes().size() == 2);
    CHECK(f.local.loc_rib.convergence_events() == before + 2);
    CHECK(f.local.loc_rib.empty());
}
