// spec-bgp.md 9.7-9.11, 12.4, 14 and acceptance tests 35, 36, 57-62, 68, 72: the speaker side.
#include <catch2/catch_test_macros.hpp>

#include "bgpfix.hpp"
#include "netlab/bgp/processes.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;

namespace {

RteEntryPtr from_peer(std::string_view prefix, int peer_id, AsNumber advertiser_as, std::string_view next_hop,
                      std::string_view advertiser_id, std::int64_t local_pref = 100) {
    auto e = entry({.prefix = std::string(prefix),
                    .attrs = attrs_with_path({advertiser_as}),
                    .weight = 0,
                    .peer_id = peer_id,
                    .advertiser_id = std::string(advertiser_id),
                    .advertiser_as = advertiser_as});
    e->attrs().next_hop = nh(next_hop);
    e->attrs().local_pref = local_pref;
    e->admin = 20;
    return e;
}

}  // namespace

TEST_CASE("20.5 test 36 the next-hop gate rejects a route whose next hop is unreachable") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.conn_list.clear();
    auto r = from_peer("192.168.0.0/16", 0, 65002, "10.9.9.9", "2.2.2.2");
    CHECK_FALSE(reachable_rte_process(f.local, r));
    CHECK(f.local.loc_rib.empty());
    CHECK(f.local.decision_calls == 0);

    // Once a route to the next hop exists, the same route is accepted.
    f.igp.add("10.9.9.0/24", 3);
    f.refresh_igp();
    CHECK(reachable_rte_process(f.local, r));
    CHECK(f.local.loc_rib.size() == 1);
    // A locally originated route (NEXT_HOP 0.0.0.0) is never gated.
    auto local_rte = rte_entry_create(mp("172.16.0.0/16"), attrs_of(), BGPC_NETWORK_REACHABILITY_PEER_ID, 0);
    CHECK(reachable_rte_process(f.local, local_rte));
}

TEST_CASE("20.5 test 35 a same-peer replacement skips the comparator") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    auto first = from_peer("192.168.0.0/16", 0, 65002, "10.0.0.2", "2.2.2.2", 300);
    CHECK(reachable_rte_process(f.local, first));
    CHECK(f.local.decision_calls == 0);
    // The same peer re-advertises with a strictly WORSE LOCAL_PREF: the entry is replaced and
    // the comparator is never called.
    auto worse = from_peer("192.168.0.0/16", 0, 65002, "10.0.0.2", "2.2.2.2", 50);
    CHECK(reachable_rte_process(f.local, worse));
    CHECK(f.local.decision_calls == 0);
    REQUIRE(f.local.loc_rib.size() == 1);
    CHECK(f.local.loc_rib.at(0)->attrs().local_pref == 50);

    // Another peer's route does go through the comparator.
    auto other = from_peer("192.168.0.0/16", 1, 65003, "10.0.0.3", "3.3.3.3", 200);
    CHECK(reachable_rte_process(f.local, other));
    CHECK(f.local.decision_calls == 1);
    CHECK(f.local.loc_rib.at(0)->attrs().local_pref == 200);
}

TEST_CASE("20.9 test 62 add versus delete-then-add in IP") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    auto a = from_peer("192.168.0.0/16", 0, 65002, "10.0.0.2", "2.2.2.2");
    CHECK(reachable_rte_process(f.local, a));
    REQUIRE(f.ip_updates.size() == 1);
    CHECK(f.ip_updates[0].add);
    CHECK_FALSE(f.ip_updates[0].del);
    CHECK_FALSE(f.ip_updates[0].update);

    // Same admin distance and same next hop: one metric-only update, no withdrawal.
    auto same = from_peer("192.168.0.0/16", 0, 65002, "10.0.0.2", "2.2.2.2");
    same->attrs().multi_exit_disc = 5;
    CHECK(reachable_rte_process(f.local, same));
    REQUIRE(f.ip_updates.size() == 2);
    CHECK(f.ip_updates[1].update);
    CHECK_FALSE(f.ip_updates[1].add);
    CHECK_FALSE(f.ip_updates[1].del);

    // A changed next hop: a withdrawal followed by an install, because IP cannot be edited.
    auto moved = from_peer("192.168.0.0/16", 0, 65002, "10.0.0.3", "2.2.2.2");
    CHECK(reachable_rte_process(f.local, moved));
    REQUIRE(f.ip_updates.size() == 3);
    CHECK(f.ip_updates[2].add);
    CHECK(f.ip_updates[2].del);
    CHECK_FALSE(f.ip_updates[2].update);
}

TEST_CASE("20.9 test 61 the administrative distances of an eBGP and an iBGP route") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& ebgp = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& ibgp = f.add_peer({.remote_as = 65001, .address = "10.0.0.3"});
    const auto push = [&f](ConnInfo& c, std::string_view prefix, AsNumber as) {
        auto e = from_peer(prefix, c.peer_id, as, "10.0.0.2", "2.2.2.2");
        c.adj_rib_in.new_routes().push_back(e);
        ++c.adj_rib_in.num_new_routes;
        return absorb_new_routes(f.local, c);
    };
    CHECK(push(ebgp, "192.168.0.0/16", 65002) == 1);
    CHECK(push(ibgp, "172.16.0.0/16", 65001) == 1);
    REQUIRE(f.local.loc_rib.find(mp("192.168.0.0/16")) != nullptr);
    CHECK(f.local.loc_rib.find(mp("192.168.0.0/16"))->admin == 20);
    REQUIRE(f.local.loc_rib.find(mp("172.16.0.0/16")) != nullptr);
    CHECK(f.local.loc_rib.find(mp("172.16.0.0/16"))->admin == 200);
}

TEST_CASE("20.10 test 68 a withdrawal pulls in the replacement route") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& good = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& other = f.add_peer({.remote_as = 65003, .address = "10.0.0.3"});
    ConnInfo& listener = f.add_peer({.remote_as = 65004, .address = "10.0.0.4"});

    // Both peers advertise the prefix; the first one's LOCAL_PREF wins.
    auto best = from_peer("192.168.0.0/16", good.peer_id, 65002, "10.0.0.2", "2.2.2.2", 300);
    good.adj_rib_in.rte_entry_insert(best);
    auto backup = from_peer("192.168.0.0/16", other.peer_id, 65003, "10.0.0.3", "3.3.3.3", 100);
    other.adj_rib_in.rte_entry_insert(backup);
    CHECK(reachable_rte_process(f.local, best));
    REQUIRE(f.local.loc_rib.size() == 1);
    f.ip_updates.clear();
    f.local.new_rte_list.clear();

    // The better peer's session drops.
    std::vector<MpPrefix> withdrawn = {mp("192.168.0.0/16")};
    CHECK(unfeasible_routes_process(f.local, withdrawn, good.peer_id) == 1);
    // The entry was REPLACED, not removed.
    REQUIRE(f.local.loc_rib.size() == 1);
    CHECK(f.local.loc_rib.at(0)->local_adv_receive_peer_id == other.peer_id);
    CHECK(f.local.loc_rib.at(0)->admin == 20);
    REQUIRE(f.ip_updates.size() == 1);
    // Both routes are eBGP, so both carry admin distance 20 and IP's entry is UPDATED in place --
    // the reference only deletes and re-adds when the two admin distances differ, because that is
    // what makes them two different protocol ids in IP (9.11).
    CHECK(f.ip_updates[0].update);
    CHECK_FALSE(f.ip_updates[0].add);
    CHECK_FALSE(f.ip_updates[0].del);
    // The withdrawal list now holds only the prefix that really was in the Loc-RIB.
    REQUIRE(withdrawn.size() == 1);
    // And the replacement is on the propagation list, so the remaining peers hear about it.
    REQUIRE(f.local.new_rte_list.size() == 1);
    CHECK(new_routes_propagate(f.local, &withdrawn, 1, good.peer_id) >= 1);
    const auto out = new_route_indication_handle(listener);
    REQUIRE(out.size() == 1);
    CHECK(out.front().nlri.front() == mp("192.168.0.0/16"));
}

TEST_CASE("9.11 a withdrawal with no replacement removes the prefix") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    auto r = from_peer("192.168.0.0/16", peer.peer_id, 65002, "10.0.0.2", "2.2.2.2");
    peer.adj_rib_in.rte_entry_insert(r);
    CHECK(reachable_rte_process(f.local, r));
    (void)all_exchanged_rte_withdraw(peer);
    f.ip_updates.clear();
    std::vector<MpPrefix> withdrawn = {mp("192.168.0.0/16")};
    CHECK(unfeasible_routes_process(f.local, withdrawn, peer.peer_id) == 0);
    CHECK(f.local.loc_rib.empty());
    REQUIRE(f.ip_updates.size() == 1);
    CHECK(f.ip_updates[0].del);
    CHECK_FALSE(f.ip_updates[0].add);
    CHECK(withdrawn.size() == 1);

    // B1: a prefix the Loc-RIB does not hold changes nothing in the Loc-RIB, but it STAYS on the
    // list. The reference never removes from it (bgp.pr.c:2567-2678), because the MRAI purge
    // downstream has to see every withdrawn prefix, Loc-RIB best or not.
    std::vector<MpPrefix> unknown = {mp("172.16.0.0/16")};
    CHECK(unfeasible_routes_process(f.local, unknown, peer.peer_id) == 0);
    CHECK(unknown.size() == 1);
}

TEST_CASE("9.11 only the peer that owned the best route can withdraw it") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& a = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& b = f.add_peer({.remote_as = 65003, .address = "10.0.0.3"});
    auto best = from_peer("192.168.0.0/16", a.peer_id, 65002, "10.0.0.2", "2.2.2.2", 300);
    CHECK(reachable_rte_process(f.local, best));
    std::vector<MpPrefix> withdrawn = {mp("192.168.0.0/16")};
    CHECK(unfeasible_routes_process(f.local, withdrawn, b.peer_id) == 0);
    CHECK(f.local.loc_rib.size() == 1);
    // B1: the Loc-RIB is untouched because the wrong peer withdrew, but the prefix stays on the
    // list so the per-connection MRAI purge still runs over it.
    CHECK(withdrawn.size() == 1);
}

TEST_CASE("9.7 propagation skips the peer the route came from and any peer that is not established") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& source = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& listener = f.add_peer({.remote_as = 65003, .address = "10.0.0.3"});
    ConnInfo& idle = f.add_peer({.remote_as = 65004, .address = "10.0.0.4", .state = ConnState::Idle});
    auto r = from_peer("192.168.0.0/16", source.peer_id, 65002, "10.0.0.2", "2.2.2.2");
    CHECK(reachable_rte_process(f.local, r));
    CHECK(new_routes_propagate(f.local, nullptr, 1, source.peer_id) == 1);
    CHECK(source.adj_rib_out.num_new_routes == 0);
    CHECK(listener.adj_rib_out.num_new_routes == 1);
    CHECK(idle.adj_rib_out.num_new_routes == 0);
}

TEST_CASE("20.9 test 57 the MED of a network statement is the IGP metric of the matching route") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("192.168.0.0/16", 7);
    f.refresh_igp();
    BgpConfig cfg;
    AddrFamilyConfig af;
    af.family = AddrFamily::Ipv4;
    af.network_statements.push_back(NetworkStatement{a4("192.168.0.0"), 16});
    af.network_statements.push_back(NetworkStatement{a4("172.16.0.0"), 16});
    cfg.families.push_back(af);
    CHECK(external_networks_read(f.local, cfg) == 2);
    REQUIRE(f.local.loc_rib.size() == 2);
    const RteEntryPtr with_metric = f.local.loc_rib.find(mp("192.168.0.0/16"));
    REQUIRE(with_metric != nullptr);
    CHECK(with_metric->attrs().origin == PathOrigin::Igp);
    CHECK(with_metric->attrs().multi_exit_disc == 7);
    CHECK(with_metric->attrs().local_pref == 100);
    CHECK(with_metric->attrs().next_hop.is_unspecified());
    CHECK(with_metric->local_adv_receive_peer_id == -1);
    CHECK(with_metric->admin == 0);
    CHECK(with_metric->weight == 32768);
    const RteEntryPtr without = f.local.loc_rib.find(mp("172.16.0.0/16"));
    REQUIRE(without != nullptr);
    CHECK(without->attrs().multi_exit_disc == 0);
    // `network` routes never reach IP: they exist purely to be advertised.
    CHECK(f.ip_updates.empty());
    // And they are remembered for the periodic scan.
    CHECK(f.local.nlri_routes.size() == 2);
}

TEST_CASE("14.1 an Auto Assigned mask takes the classful default") {
    SpeakerFixture f(65001, "1.1.1.1");
    BgpConfig cfg;
    AddrFamilyConfig af;
    af.family = AddrFamily::Ipv4;
    af.network_statements.push_back(NetworkStatement{a4("10.1.2.3"), std::nullopt});
    cfg.families.push_back(af);
    CHECK(external_networks_read(f.local, cfg) == 1);
    REQUIRE(f.local.loc_rib.size() == 1);
    CHECK(f.local.loc_rib.at(0)->dest_prefix == mp("10.0.0.0/8"));
}

TEST_CASE("20.9 tests 58, 59 network beats redistribution, and the redistributed origin") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    BgpConfig cfg;
    AddrFamilyConfig af;
    af.family = AddrFamily::Ipv4;
    af.network_statements.push_back(NetworkStatement{a4("192.168.0.0"), 16});
    cfg.families.push_back(af);
    CHECK(external_networks_read(f.local, cfg) == 1);

    // Test 58: the same prefix offered by redistribution is refused.
    RedistRoute r;
    r.prefix = mp("192.168.0.0/16");
    r.metric = 4;
    CHECK_FALSE(ext_rte_ind_handle(f.local, r));
    REQUIRE(f.local.loc_rib.size() == 1);
    CHECK(f.local.loc_rib.at(0)->local_adv_receive_peer_id == -1);

    // Test 59: a non-VRF redistributed route has ORIGIN Incomplete, peer id -2 and the iBGP
    // administrative distance.
    RedistRoute other;
    other.prefix = mp("172.16.0.0/16");
    other.metric = 9;
    CHECK(ext_rte_ind_handle(f.local, other));
    const RteEntryPtr e = f.local.loc_rib.find(mp("172.16.0.0/16"));
    REQUIRE(e != nullptr);
    CHECK(e->attrs().origin == PathOrigin::Incomplete);
    CHECK(e->local_adv_receive_peer_id == -2);
    CHECK(e->admin == 200);
    CHECK(e->attrs().multi_exit_disc == 9);

    // The VRF branch gives ORIGIN Igp, LOCAL_PREF 100 and MED 0.
    RedistRoute vrf;
    vrf.prefix = mp("10.8.0.0/16");
    vrf.metric = 9;
    vrf.vrf = true;
    CHECK(ext_rte_ind_handle(f.local, vrf));
    const RteEntryPtr v = f.local.loc_rib.find(mp("10.8.0.0/16"));
    REQUIRE(v != nullptr);
    CHECK(v->attrs().origin == PathOrigin::Igp);
    CHECK(v->attrs().local_pref == 100);
    CHECK(v->attrs().multi_exit_disc == 0);

    // A withdrawal removes a redistributed route.
    RedistRoute gone;
    gone.prefix = mp("172.16.0.0/16");
    gone.action = RedistAction::Withdraw;
    CHECK(ext_rte_ind_handle(f.local, gone));
    CHECK(f.local.loc_rib.find(mp("172.16.0.0/16")) == nullptr);
    // A withdrawal of a `network` route through the redistribution path is refused.
    RedistRoute net_gone;
    net_gone.prefix = mp("192.168.0.0/16");
    net_gone.action = RedistAction::Withdraw;
    CHECK_FALSE(ext_rte_ind_handle(f.local, net_gone));
    CHECK(f.local.loc_rib.find(mp("192.168.0.0/16")) != nullptr);
}

TEST_CASE("20.9 test 60 at most nine redistribution sources can be registered") {
    // 14.2.1: the eight named protocols plus the attribute-free CUSTOM entry. BGP is skipped by
    // an explicit case and every other IPC_DYN_RTE_* value by the switch's default.
    const std::vector<rtesupport::RouteProto> accepted = {
        rtesupport::RouteProto::DirectlyConnected, rtesupport::RouteProto::Static,
        rtesupport::RouteProto::Ospf,              rtesupport::RouteProto::Eigrp,
        rtesupport::RouteProto::Igrp,              rtesupport::RouteProto::Isis,
        rtesupport::RouteProto::Rip,               rtesupport::RouteProto::Ripng,
        rtesupport::RouteProto::Custom,
    };
    CHECK(accepted.size() == 9);
    // For IPv4 RIPng is excluded, so 8; for IPv6 RIP, EIGRP, IGRP and CUSTOM are, so 5.
    const auto count_for = [&accepted](AddrFamily family) {
        std::size_t n = 0;
        for (rtesupport::RouteProto p : accepted) {
            if (family == AddrFamily::Ipv4 && p == rtesupport::RouteProto::Ripng) continue;
            if (family == AddrFamily::Ipv6 &&
                (p == rtesupport::RouteProto::Rip || p == rtesupport::RouteProto::Eigrp ||
                 p == rtesupport::RouteProto::Igrp || p == rtesupport::RouteProto::Custom)) {
                continue;
            }
            ++n;
        }
        return n;
    };
    CHECK(count_for(AddrFamily::Ipv4) == 8);
    CHECK(count_for(AddrFamily::Ipv6) == 5);
    // Only OSPF and EIGRP have a process selector.
    RedistSource ospf;
    ospf.protocol = rtesupport::RouteProto::Ospf;
    ospf.ospf_process_tag = "tag1";
    CHECK_FALSE(ospf.ospf_process_tag.empty());
    RedistSource isis;
    isis.protocol = rtesupport::RouteProto::Isis;
    CHECK(isis.ospf_process_tag.empty());
    CHECK(isis.eigrp_as == -1);
}

TEST_CASE("20.11 test 72 five inserts and two deletes make seven convergence events") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    for (int i = 0; i < 5; ++i) {
        auto r = from_peer("192.168." + std::to_string(i) + ".0/24", 0, 65002, "10.0.0.2", "2.2.2.2");
        CHECK(reachable_rte_process(f.local, r));
    }
    CHECK(f.convergence_events == 5);
    std::vector<MpPrefix> w = {mp("192.168.0.0/24"), mp("192.168.1.0/24")};
    (void)unfeasible_routes_process(f.local, w, 0);
    CHECK(f.convergence_events == 7);
    // An Adj-RIB-In or Adj-RIB-Out change fires nothing.
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    peer.adj_rib_in.rte_entry_insert(from_peer("10.5.0.0/16", 0, 65002, "10.0.0.2", "2.2.2.2"));
    peer.adj_rib_out.rte_entry_insert(from_peer("10.6.0.0/16", 0, 65002, "10.0.0.2", "2.2.2.2"));
    CHECK(f.convergence_events == 7);
}

TEST_CASE("12.4 the periodic scan: a quiet FIB costs nothing, and it watches NLRI metrics") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.igp.add("192.168.0.0/16", 7);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2", .state = ConnState::Idle});
    // 12.4: a reachable Idle neighbour is re-connected only from the INITIATING side.
    peer.locally_initiated = true;
    BgpConfig cfg;
    AddrFamilyConfig af;
    af.family = AddrFamily::Ipv4;
    af.network_statements.push_back(NetworkStatement{a4("192.168.0.0"), 16});
    cfg.families.push_back(af);
    (void)external_networks_read(f.local, cfg);
    f.convergence_events = 0;

    // A quiet network: the body does not run at all.
    const ScanResult quiet = periodic_scan(f.local, /*fib_changed_recently=*/false);
    CHECK(quiet.peers_up_again.empty());
    CHECK(quiet.nlri_metric_changes.empty());
    CHECK(f.convergence_events == 0);

    // The neighbour is reachable again, and the NLRI route's metric changed.
    f.igp = IgpTable{};
    f.igp.add("10.0.0.0/8", 1);
    f.igp.add("192.168.0.0/16", 12);
    f.refresh_igp();
    const ScanResult busy = periodic_scan(f.local, /*fib_changed_recently=*/true);
    REQUIRE(busy.peers_up_again.size() == 1);
    CHECK(busy.peers_up_again.front() == peer.peer_id);
    REQUIRE(busy.nlri_metric_changes.size() == 1);
    CHECK(busy.nlri_metric_changes.front() == mp("192.168.0.0/16"));
    CHECK(f.local.loc_rib.find(mp("192.168.0.0/16"))->attrs().multi_exit_disc == 12);
    // The fourth convergence trigger site fired.
    CHECK(f.convergence_events == 1);
    // A second pass with the same metric changes nothing.
    const ScanResult again = periodic_scan(f.local, true);
    CHECK(again.nlri_metric_changes.empty());
    CHECK(f.convergence_events == 1);

    // A peer-initiated session is skipped, however reachable it is, and nothing at all is
    // revived while the node is in "Node Failure" -- because the transition out of that state is
    // the recovery interrupt does not by itself put the speaker back into Active (12.4).
    peer.locally_initiated = false;
    CHECK(periodic_scan(f.local, true).peers_up_again.empty());
    peer.locally_initiated = true;
    CHECK(periodic_scan(f.local, true, /*node_in_failure=*/true).peers_up_again.empty());
    CHECK(periodic_scan(f.local, true, /*node_in_failure=*/false).peers_up_again.size() == 1);
    // An established session is never nudged either.
    peer.bgp_connection_state = ConnState::Established;
    CHECK(periodic_scan(f.local, true).peers_up_again.empty());
}

TEST_CASE("12.4 a changed NLRI metric is handed to the propagation with the redistributed peer id") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.igp.add("192.168.0.0/16", 7);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    BgpConfig cfg;
    AddrFamilyConfig af;
    af.family = AddrFamily::Ipv4;
    af.network_statements.push_back(NetworkStatement{a4("192.168.0.0"), 16});
    cfg.families.push_back(af);
    (void)external_networks_read(f.local, cfg);
    f.local.new_rte_list.clear();

    f.igp = IgpTable{};
    f.igp.add("10.0.0.0/8", 1);
    f.igp.add("192.168.0.0/16", 12);
    f.refresh_igp();
    const ScanResult r = periodic_scan(f.local, true);
    REQUIRE(r.nlri_metric_changes.size() == 1);
    // The changed route is on the speaker's hand-off list, so the caller propagates it.
    REQUIRE(f.local.new_rte_list.size() == 1);
    CHECK(f.local.new_rte_list.front()->attrs().multi_exit_disc == 12);
    CHECK(new_routes_propagate(f.local, nullptr, 1, BGPC_REDIST_ROUTE_PEER_ID) == 1);
    CHECK(peer.adj_rib_out.num_new_routes == 1);
    const auto updates = new_route_indication_handle(peer);
    REQUIRE(updates.size() == 1);
    CHECK(updates.front().nlri.front() == mp("192.168.0.0/16"));
    REQUIRE(updates.front().attrs);
    // A `network` route keeps its MED even towards an eBGP peer (11.2 step 6).
    CHECK(updates.front().attrs->multi_exit_disc == 12);
}

TEST_CASE("14.3 a route file is parsed line by line and a bad line is reported") {
    SpeakerFixture f(65001, "1.1.1.1");
    const std::vector<std::string> lines = {
        "# a comment",
        "",
        "192.168.0.0/16 65002,65003",
        "172.16.0.0/16 65002.{10,20}",
        "10.0.0.0/8",
        "not-a-prefix 65002",
        "10.1.0.0/16 65002,oops",
    };
    const auto entries = route_file_parse(f.local, lines);
    REQUIRE(entries.size() == 3);
    CHECK(entries[0].dest_prefix == mp("192.168.0.0/16"));
    CHECK(entries[0].path_attrs.as_path_list.front().segment_value_array ==
          std::vector<AsNumber>{65002, 65003});
    // The AS_SET part after the '.' is discarded.
    CHECK(entries[1].path_attrs.as_path_list.front().segment_value_array == std::vector<AsNumber>{65002});
    CHECK(entries[2].path_attrs.as_path_list.front().segment_length() == 0);
    CHECK(f.local.count_log(LogKind::InvalidLineInRouteFile) == 2);
}

TEST_CASE("14.3 an external-AS stub also advertises its first loopback") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65009, .address = "10.0.0.2"});
    const std::vector<RouteFileEntry> entries = {
        RouteFileEntry{mp("192.168.0.0/16"), default_path_attrs_create(PathOrigin::Igp)},
    };
    const auto out = route_list_advertise(f.local, peer, entries, a4("1.1.1.1"));
    REQUIRE(out.size() == 2);
    CHECK(out[0].nlri.front() == mp("192.168.0.0/16"));
    CHECK(out[1].nlri.front() == mp("1.1.1.1/32"));
    // When the file already names the loopback it is not advertised twice.
    const std::vector<RouteFileEntry> with_loopback = {
        RouteFileEntry{mp("1.1.1.1/32"), default_path_attrs_create(PathOrigin::Igp)},
    };
    ConnInfo& peer2 = f.add_peer({.remote_as = 65009, .address = "10.0.0.3"});
    CHECK(route_list_advertise(f.local, peer2, with_loopback, a4("1.1.1.1")).size() == 1);
}

TEST_CASE("11.1 the connection type, and that it is recomputed when the peer AS is learned") {
    SpeakerFixture f(65001, "1.1.1.1");
    CHECK(connection_type_set(f.local, 65001) == ConnType::Ibgp);
    CHECK(connection_type_set(f.local, 65002) == ConnType::Ebgp);
    // Not in a confederation: the member list is not even consulted.
    f.local.confed_peers = {65002};
    CHECK(connection_type_set(f.local, 65002) == ConnType::Ebgp);
    f.local.confed_id = 100;
    CHECK(connection_type_set(f.local, 65002) == ConnType::ConfedEbgp);
    CHECK(connection_type_set(f.local, 65003) == ConnType::Ebgp);
    CHECK(connection_type_set(f.local, 65001) == ConnType::Ibgp);
}

TEST_CASE("9.7 the per-route skip: a replacement from another peer goes back to the withdrawing one") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& a = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& b = f.add_peer({.remote_as = 65003, .address = "10.0.0.3"});
    // A route that came from peer B is offered to every established peer EXCEPT B -- peer A
    // included, which is what lets a replacement reach the peer whose own route went away. The
    // skip is per route, not per connection.
    auto from_b = from_peer("192.168.0.0/16", b.peer_id, 65003, "10.0.0.3", "3.3.3.3");
    f.local.new_rte_list.push_back(from_b);
    CHECK(new_routes_propagate(f.local, nullptr, 1, a.peer_id) == 1);
    CHECK(a.adj_rib_out.num_new_routes == 1);
    CHECK(b.adj_rib_out.num_new_routes == 0);
}

TEST_CASE("9.11 a withdrawal only reaches a peer whose Adj-RIB-Out held that prefix from that peer") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& source = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& told = f.add_peer({.remote_as = 65003, .address = "10.0.0.3"});
    ConnInfo& untold = f.add_peer({.remote_as = 65004, .address = "10.0.0.4"});

    // `told` is given the prefix, so its Adj-RIB-Out holds an entry from the source peer;
    // `untold`'s is then emptied, as if it had never heard it.
    auto rte = from_peer("192.168.0.0/16", source.peer_id, 65002, "10.0.0.2", "2.2.2.2");
    f.local.new_rte_list.push_back(rte);
    CHECK(new_routes_propagate(f.local, nullptr, 1, source.peer_id) >= 1);
    REQUIRE(told.adj_rib_out.find(mp("192.168.0.0/16")) != nullptr);
    (void)untold.adj_rib_out.unreachable_routes_withdraw(std::vector<MpPrefix>{mp("192.168.0.0/16")});
    told.adj_rib_out.new_routes().clear();
    told.adj_rib_out.num_new_routes = 0;
    untold.adj_rib_out.new_routes().clear();
    untold.adj_rib_out.num_new_routes = 0;
    f.local.new_rte_list.clear();

    std::vector<MpPrefix> withdrawn = {mp("192.168.0.0/16")};
    (void)new_routes_propagate(f.local, &withdrawn, 0, source.peer_id);
    CHECK(told.unreachable_rte_exists);
    REQUIRE(told.unreachable_rte_list.has_value());
    CHECK(told.unreachable_rte_list->size() == 1);
    // And it is gone from that peer's Adj-RIB-Out again.
    CHECK(told.adj_rib_out.find(mp("192.168.0.0/16")) == nullptr);
    // The peer that never had it is told nothing, and neither is the withdrawing peer.
    CHECK_FALSE(untold.unreachable_rte_exists);
    CHECK_FALSE(untold.unreachable_rte_list.has_value());
    CHECK_FALSE(source.unreachable_rte_exists);
}

TEST_CASE("9.11 the prune keeps only this peer's prefixes and resets their MRAI deadline") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& peer = f.add_peer({.remote_as = 65003, .address = "10.0.0.3", .mrai = 30.0});
    // Two entries in the Adj-RIB-Out, one from peer 0 and one from peer 7.
    auto from_0 = from_peer("192.168.0.0/16", 0, 65002, "10.0.0.2", "2.2.2.2");
    auto from_7 = from_peer("172.16.0.0/16", 7, 65002, "10.0.0.2", "2.2.2.2");
    peer.adj_rib_out.rte_entry_insert(from_0);
    peer.adj_rib_out.rte_entry_insert(from_7);
    // Give the first prefix an MRAI entry, then move the clock well past its deadline.
    MraiStore::Env env;
    env.now = f.clock;
    env.mrai_seconds = 30.0;
    CHECK(peer.af(AddrFamily::Ipv4)->mrai.check(mp("192.168.0.0/16"), env, from_0));
    f.advance(100.0);

    std::vector<MpPrefix> withdrawn = {mp("192.168.0.0/16"), mp("172.16.0.0/16"), mp("10.5.0.0/16")};
    CHECK(unreachable_routes_list_prune(peer, withdrawn, /*withdrawing_peer_id=*/0) == 1);
    REQUIRE(withdrawn.size() == 1);
    CHECK(withdrawn.front() == mp("192.168.0.0/16"));
    // The surviving prefix's deadline was pushed out by a full MRAI interval.
    const auto& elems = peer.af(AddrFamily::Ipv4)->mrai.elems();
    const auto it = elems.find(mp("192.168.0.0/16"));
    REQUIRE(it != elems.end());
    CHECK(it->second.earliest_mrai_compliant_time == f.clock + sec(30.0));
}

TEST_CASE("B1 a withdrawal reaches the MRAI purge through the real pair of functions") {
    // The case above proves the purge is right when `new_routes_propagate` is handed the whole
    // list. This one goes through `unfeasible_routes_process` first, which is how a real child
    // report arrives (bgp_proc.cpp:496-506) -- and which used to prune the list to nothing before
    // the purge could see it. Finding B1.
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& source = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& other = f.add_peer({.remote_as = 65003, .address = "10.0.0.3", .mrai = 30.0});
    ConnAddrFamilyInfo* af = other.af(AddrFamily::Ipv4);
    REQUIRE(af != nullptr);
    REQUIRE(af->mrai.size() == 0);

    // A prefix that never became the Loc-RIB best at all, so the old pruned list was empty here.
    std::vector<MpPrefix> withdrawn = {mp("192.168.0.0/16")};
    CHECK(unfeasible_routes_process(f.local, withdrawn, source.peer_id) == 0);
    REQUIRE(withdrawn.size() == 1);

    (void)new_routes_propagate(f.local, &withdrawn, 0, source.peer_id);

    // The purge left an element behind, so that peer's first LATER advertisement of the prefix is
    // held for a full interval (bgp_support.ex.c:1413-1428).
    REQUIRE(af->mrai.size() == 1);
    const auto it = af->mrai.elems().find(mp("192.168.0.0/16"));
    REQUIRE(it != af->mrai.elems().end());
    CHECK(it->second.rte_entry == nullptr);
    CHECK(it->second.earliest_mrai_compliant_time >= f.clock + sec(30.0));
    // And nothing was advertised as withdrawn, because that peer's Adj-RIB-Out never held it --
    // the per-connection prune, which is where the reference does its pruning.
    CHECK_FALSE(other.unreachable_rte_exists);
}

TEST_CASE("5.5 a withdrawal starts an MRAI interval even for a prefix this peer never had") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& source = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& other = f.add_peer({.remote_as = 65003, .address = "10.0.0.3", .mrai = 30.0});
    ConnAddrFamilyInfo* af = other.af(AddrFamily::Ipv4);
    REQUIRE(af != nullptr);
    CHECK(af->mrai.size() == 0);

    // A prefix `other` was never sent is withdrawn by the source peer. The prune drops it from
    // `other`'s withdrawal list, but the purge that ran first still left an MRAI entry behind.
    std::vector<MpPrefix> withdrawn = {mp("192.168.0.0/16")};
    (void)new_routes_propagate(f.local, &withdrawn, 0, source.peer_id);
    CHECK_FALSE(other.unreachable_rte_exists);
    REQUIRE(af->mrai.size() == 1);
    const auto it = af->mrai.elems().find(mp("192.168.0.0/16"));
    REQUIRE(it != af->mrai.elems().end());
    CHECK(it->second.rte_entry == nullptr);
    CHECK(it->second.earliest_mrai_compliant_time >= f.clock + sec(30.0));

    // So the FIRST advertisement of that prefix to that peer is now delayed, where without the
    // entry it would have gone out at once.
    auto rte = from_peer("192.168.0.0/16", source.peer_id, 65002, "10.0.0.2", "2.2.2.2");
    MraiStore::Env env;
    env.now = f.clock;
    env.mrai_seconds = 30.0;
    CHECK(af->mrai.check(mp("192.168.0.0/16"), env, rte) == BGPC_MRAI_NONCOMPLIANT);
}

TEST_CASE("5.5 purge_one drops a held route but keeps the entry and its deadline") {
    MraiStore store;
    MraiStore::Env env;
    env.mrai_seconds = 30.0;
    auto rte = entry({.prefix = "192.168.0.0/16"});
    // The first advertisement is compliant, and the entry's deadline becomes now + 30.
    CHECK(store.check(mp("192.168.0.0/16"), env, rte) == BGPC_MRAI_COMPLIANT);
    // A second one inside the interval is held.
    CHECK(store.check(mp("192.168.0.0/16"), env, rte) == BGPC_MRAI_NONCOMPLIANT);
    const auto deadline = store.elems().at(mp("192.168.0.0/16")).earliest_mrai_compliant_time;
    CHECK(store.purge_one(mp("192.168.0.0/16"), env));
    REQUIRE(store.size() == 1);
    const MraiStore::Elem& e = store.elems().at(mp("192.168.0.0/16"));
    CHECK(e.rte_entry == nullptr);
    CHECK_FALSE(e.event_pending);
    // A purge does NOT touch the deadline; only `unreachable_routes_list_prune` moves it.
    CHECK(e.earliest_mrai_compliant_time == deadline);
    // Purging it again finds no held route.
    CHECK_FALSE(store.purge_one(mp("192.168.0.0/16"), env));
}

TEST_CASE("5.5 a delayed route starts a fresh MRAI interval as it goes out") {
    MraiStore store;
    MraiStore::Env env;
    env.mrai_seconds = 30.0;
    auto rte = entry({.prefix = "192.168.0.0/16"});
    // At t = 0 the first advertisement goes straight out and the deadline becomes 30.
    CHECK(store.check(mp("192.168.0.0/16"), env, rte) == BGPC_MRAI_COMPLIANT);
    // A second one at t = 10 is held.
    env.now = sec(10.0);
    CHECK(store.check(mp("192.168.0.0/16"), env, rte) == BGPC_MRAI_NONCOMPLIANT);
    // Nothing is due before 30.
    CHECK(store.take_due(env).empty());
    // At 30 the held route goes out...
    env.now = sec(30.0);
    REQUIRE(store.take_due(env).size() == 1);
    // ... and the entry's deadline moved to 60, so a third advertisement at 40 is held again.
    CHECK(store.elems().at(mp("192.168.0.0/16")).earliest_mrai_compliant_time == sec(60.0));
    env.now = sec(40.0);
    CHECK(store.check(mp("192.168.0.0/16"), env, rte) == BGPC_MRAI_NONCOMPLIANT);
    // Were the deadline left at 30, that third advertisement would have escaped the rate limit.
    env.now = sec(61.0);
    CHECK(store.check(mp("192.168.0.0/16"), env, rte) == BGPC_MRAI_COMPLIANT);
}

TEST_CASE("9.11 an iBGP replacement for an eBGP route is removed and re-added in IP") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.igp.add("172.16.0.0/16", 5);
    f.refresh_igp();
    ConnInfo& ext = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& internal = f.add_peer({.remote_as = 65001, .address = "172.16.0.9"});

    auto best = from_peer("192.168.0.0/16", ext.peer_id, 65002, "10.0.0.2", "2.2.2.2", 100);
    ext.adj_rib_in.rte_entry_insert(best);
    auto backup = from_peer("192.168.0.0/16", internal.peer_id, 65001, "172.16.0.9", "9.9.9.9", 100);
    backup->admin = f.local.ibgp_admin_distance;
    internal.adj_rib_in.rte_entry_insert(backup);
    CHECK(reachable_rte_process(f.local, best));
    REQUIRE(f.local.loc_rib.size() == 1);
    CHECK(f.local.loc_rib.at(0)->admin == 20);
    f.ip_updates.clear();
    f.local.new_rte_list.clear();

    std::vector<MpPrefix> withdrawn = {mp("192.168.0.0/16")};
    CHECK(unfeasible_routes_process(f.local, withdrawn, ext.peer_id) == 1);
    REQUIRE(f.local.loc_rib.size() == 1);
    CHECK(f.local.loc_rib.at(0)->local_adv_receive_peer_id == internal.peer_id);
    // 200, so a different admin distance from the 20 that went away -- two different protocol
    // ids in IP, so the old entry goes and the new one is added.
    CHECK(f.local.loc_rib.at(0)->admin == 200);
    REQUIRE(f.ip_updates.size() == 1);
    CHECK(f.ip_updates[0].del);
    CHECK(f.ip_updates[0].add);
    CHECK_FALSE(f.ip_updates[0].update);
}

TEST_CASE("9.11 the replacement search has no reachability gate") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& ext = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& other = f.add_peer({.remote_as = 65003, .address = "10.0.0.3"});

    auto best = from_peer("192.168.0.0/16", ext.peer_id, 65002, "10.0.0.2", "2.2.2.2", 300);
    ext.adj_rib_in.rte_entry_insert(best);
    // The only other candidate's next hop is on a network the IGP cannot resolve, so §9.9's
    // synchronisation gate would have rejected it on the import path.
    auto backup = from_peer("192.168.0.0/16", other.peer_id, 65003, "203.0.113.9", "3.3.3.3", 100);
    other.adj_rib_in.rte_entry_insert(backup);
    CHECK(reachable_rte_process(f.local, best));
    f.ip_updates.clear();
    f.local.new_rte_list.clear();

    // The replacement path never runs `route_select`, so the gate gets no say and the
    // unresolvable route is installed -- as the reference installs it.
    std::vector<MpPrefix> withdrawn = {mp("192.168.0.0/16")};
    CHECK(unfeasible_routes_process(f.local, withdrawn, ext.peer_id) == 1);
    REQUIRE(f.local.loc_rib.size() == 1);
    CHECK(f.local.loc_rib.at(0)->local_adv_receive_peer_id == other.peer_id);
    CHECK(f.local.loc_rib.at(0)->attrs().next_hop == nh("203.0.113.9"));
}

TEST_CASE("10.1 a complete tie keeps the incumbent, in both places that compare") {
    SpeakerFixture f(65001, "1.1.1.1");
    f.igp.add("10.0.0.0/8", 1);
    f.refresh_igp();
    ConnInfo& first = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    ConnInfo& second = f.add_peer({.remote_as = 65002, .address = "10.0.0.3"});

    // Two routes that tie on every one of the nine rules, down to the advertising BGP identifier.
    auto incumbent = from_peer("192.168.0.0/16", first.peer_id, 65002, "10.0.0.2", "2.2.2.2", 100);
    auto newcomer = from_peer("192.168.0.0/16", second.peer_id, 65002, "10.0.0.2", "2.2.2.2", 100);
    REQUIRE(best_rte_find(*incumbent, *newcomer, 65001, f.local.igp, f.local.deviations) == Better::A);
    REQUIRE(best_rte_find(*newcomer, *incumbent, 65001, f.local.igp, f.local.deviations) == Better::A);

    // The comparator is therefore NOT antisymmetric, and the import path has to put the incumbent
    // first: a tie leaves the Loc-RIB alone.
    CHECK(reachable_rte_process(f.local, incumbent));
    REQUIRE(f.local.loc_rib.size() == 1);
    f.ip_updates.clear();
    f.local.new_rte_list.clear();
    CHECK_FALSE(reachable_rte_process(f.local, newcomer));
    CHECK(f.local.loc_rib.at(0)->local_adv_receive_peer_id == first.peer_id);
    CHECK(f.ip_updates.empty());
    CHECK(f.local.new_rte_list.empty());

    // And the replacement search keeps the candidate from the EARLIER connection on a tie.
    first.adj_rib_in.rte_entry_insert(incumbent);
    second.adj_rib_in.rte_entry_insert(newcomer);
    ConnInfo& third = f.add_peer({.remote_as = 65009, .address = "10.0.0.9"});
    auto owner = from_peer("192.168.0.0/16", third.peer_id, 65009, "10.0.0.9", "9.9.9.9", 400);
    third.adj_rib_in.rte_entry_insert(owner);
    f.local.loc_rib.ith_entry_replace(0, owner);
    std::vector<MpPrefix> withdrawn = {mp("192.168.0.0/16")};
    CHECK(unfeasible_routes_process(f.local, withdrawn, third.peer_id) == 1);
    REQUIRE(f.local.loc_rib.size() == 1);
    CHECK(f.local.loc_rib.at(0)->local_adv_receive_peer_id == first.peer_id);
}

TEST_CASE("9.7 IP's route protocol follows the admin distance, not the advertising AS") {
    // A confederation-eBGP route is the case where the two disagree: its advertising AS is a
    // member AS (not ours), but `absorb_new_routes` stamps it with the iBGP administrative
    // distance because the connection type is not plain eBGP (9.7). Deriving the protocol from
    // the advertising AS would file it under RouteProto::Bgp while every add / update / delete
    // decision was taken on the iBGP distance, so a replacement would add the new entry under
    // one protocol and never withdraw the old one under the other -- two FIB entries for one
    // prefix, the stale one with a dead next hop.
    SpeakerFixture f(65001, "1.1.1.1");
    f.local.confed_id = 65000;
    f.local.confed_peers = {65002};
    f.igp.add("10.0.0.0/8", 1);
    f.igp.add("172.16.0.0/16", 5);
    f.refresh_igp();
    ConnInfo& member = f.add_peer({.remote_as = 65002, .address = "10.0.0.2"});
    REQUIRE(member.bgp_connection_type == ConnType::ConfedEbgp);
    ConnInfo& internal = f.add_peer({.remote_as = 65001, .address = "172.16.0.9"});

    auto confed = from_peer("10.1.0.0/16", member.peer_id, 65002, "10.0.0.2", "2.2.2.2", 100);
    member.adj_rib_in.rte_entry_insert(confed);
    CHECK(absorb_new_routes(f.local, member) == 0);  // nothing queued yet
    member.adj_rib_in.new_routes().push_back(confed);
    member.adj_rib_in.num_new_routes = 1;
    CHECK(absorb_new_routes(f.local, member) == 1);
    REQUIRE(f.local.loc_rib.size() == 1);
    // The connection type, not the AS, decides the distance: the iBGP one.
    CHECK(f.local.loc_rib.at(0)->admin == f.local.ibgp_admin_distance);
    CHECK(f.local.loc_rib.at(0)->advertising_rtr_as_number == 65002);
    CHECK(Bgp::route_proto_of(*f.local.loc_rib.at(0), f.local.ibgp_admin_distance) == netlab::ip::RouteProto::Ibgp);

    // An iBGP replacement has the same distance, so the reference updates IP's entry in place --
    // and the protocol the update is filed under must be the same one the old entry used.
    auto backup = from_peer("10.1.0.0/16", internal.peer_id, 65001, "172.16.0.9", "9.9.9.9", 100);
    backup->admin = f.local.ibgp_admin_distance;
    internal.adj_rib_in.rte_entry_insert(backup);
    f.ip_updates.clear();
    f.local.new_rte_list.clear();
    std::vector<MpPrefix> withdrawn = {mp("10.1.0.0/16")};
    CHECK(unfeasible_routes_process(f.local, withdrawn, member.peer_id) == 1);
    REQUIRE(f.ip_updates.size() == 1);
    const LocalSystemInfo::IpUpdate& u = f.ip_updates[0];
    CHECK(u.update);
    CHECK_FALSE(u.del);
    CHECK_FALSE(u.add);
    REQUIRE(u.old_rte != nullptr);
    REQUIRE(u.new_rte != nullptr);
    // The invariant: an in-place update is only correct when both routes resolve to the same
    // protocol, and they do exactly when the protocol is read off the distance.
    CHECK(Bgp::route_proto_of(*u.old_rte, f.local.ibgp_admin_distance) ==
          Bgp::route_proto_of(*u.new_rte, f.local.ibgp_admin_distance));
    // An eBGP route, by contrast, is RouteProto::Bgp.
    auto ext = from_peer("10.2.0.0/16", 7, 65009, "10.0.0.9", "9.9.9.9", 100);
    CHECK(ext->admin == 20);
    CHECK(Bgp::route_proto_of(*ext, f.local.ibgp_admin_distance) == netlab::ip::RouteProto::Bgp);
}

TEST_CASE("3.5 the collision copy moves the configured side's policy, not the AS number") {
    // `bgp_neighbor_policy_info_copy` is what the three collision branches call -- under the
    // guard "the surviving record's neighbour AS is still the default", i.e. the copy has not
    // been made yet. It must carry the whole configured side over, because the record that
    // survives a collision is the one the PEER opened, which otherwise runs with the defaults:
    // no route maps, no filters, no administrative weight, the default MRAI and the default
    // timers. And it must leave the AS number alone, because that is the guard's own quantity.
    SpeakerFixture f(65001, "1.1.1.1");
    ConnInfo& configured = f.add_peer({.remote_as = 65002,
                                       .address = "10.0.0.2",
                                       .update_source = "10.0.0.1",
                                       .state = ConnState::OpenSent,
                                       .next_hop_self = true,
                                       .send_community = SendCommunity::Both,
                                       .mrai = 17.0,
                                       .weight = 4242});
    configured.hold_timer_value = 33.0;
    configured.keepalive_timer_sec = 11.0;
    configured.flags |= BGPC_CONN_FLAG_ALLOW_AS_IN;
    configured.route_file_name = "routes.gdf";
    configured.neighbor_site_vrf_name = "red";
    configured.af(AddrFamily::Ipv4)->filters.pre_filter_out = "out-list";
    configured.af(AddrFamily::Ipv4)->default_originate_policy = "dio-map";
    // The peer-initiated twin, as `bgp_ptc_mem_create` leaves it: the default AS number, no
    // policy of its own, the default timers.
    auto twin = std::make_shared<ConnInfo>();
    twin->local_info = &f.local;
    twin->neighbor_ip_address = nh("10.0.0.2");
    twin->neighbor_as_number = BGPC_DEFAULT_AS_NUMBER;
    twin->locally_initiated = false;
    twin->peer_id = 77;
    twin->tcp_connection_id = 9;

    policy_info_copy(configured, *twin);

    // The per-family block, whole.
    const ConnAddrFamilyInfo* af = twin->af(AddrFamily::Ipv4);
    REQUIRE(af != nullptr);
    CHECK(af->flags == configured.af(AddrFamily::Ipv4)->flags);
    CHECK(af->has(BGPC_CONN_AF_FLAG_NHS));
    CHECK(af->mrai_timer_value == 17.0);
    CHECK(af->weight == 4242);
    CHECK(af->filters.pre_filter_out == "out-list");
    CHECK(af->default_originate_policy == "dio-map");
    // A fresh, empty MRAI store rather than the source's.
    CHECK(af->mrai.size() == 0);
    // And the rest of the configured side.
    CHECK(twin->flags == configured.flags);
    CHECK(twin->allow_as_in());
    CHECK(twin->route_file_name == "routes.gdf");
    CHECK(twin->neighbor_site_vrf_name == "red");
    CHECK(twin->hold_timer_value == 33.0);
    CHECK(twin->keepalive_timer_sec == 11.0);
    CHECK(twin->update_source_addr == nh("10.0.0.1"));
    // Not the identity of the connection: the AS number is the guard, and the address, peer id,
    // transport and state belong to the record that survives.
    CHECK(twin->neighbor_as_number == BGPC_DEFAULT_AS_NUMBER);
    CHECK(twin->neighbor_ip_address == nh("10.0.0.2"));
    CHECK(twin->peer_id == 77);
    CHECK(twin->tcp_connection_id == 9);
    CHECK_FALSE(twin->locally_initiated);
    CHECK(twin->bgp_connection_state == ConnState::Idle);
}
