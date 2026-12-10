// spec-bgp.md 20.6, 20.7, 20.10 and 20.11: real topologies, teardown and determinism, driven
// through the two process models over the real TCP module.
//
// An UPDATE's prefixes and path attributes are a field of the packet (7.4), so a message dropped
// by the network, by a dead transport or by a teardown cannot lose them: the leak check these
// tests used to make by hand (`update_payload_live_count() == 0`) is now the sanitizer's job, and
// the partition tests below are the cases that would have failed it.
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "bgpnet.hpp"

using netlab::SimTime;
using namespace netlab::bgp;
using namespace netlab::bgp::testing;

namespace {

// A chain r1 -- r2 -- r3, one AS per router, r1 originating one network.
struct Chain {
    BgpNet net;
    explicit Chain(double start = 1.0) {
        BgpSetup s1 = speaker_setup(65001, {"192.168.0.0/16"});
        s1.config.router.start_time = start;
        s1.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
        BgpSetup s2 = speaker_setup(65002);
        s2.config.router.start_time = start;
        s2.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
        s2.config.neighbors.push_back(peer_row("10.0.0.3", 65003));
        BgpSetup s3 = speaker_setup(65003);
        s3.config.router.start_time = start;
        s3.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
        net.add("r1", "10.0.0.1", std::move(s1));
        net.add("r2", "10.0.0.2", std::move(s2));
        net.add("r3", "10.0.0.3", std::move(s3));
        net.link("r1", "r2", SimTime::from_ms(10));
        net.link("r2", "r3", SimTime::from_ms(10));
        net.link("r1", "r3", SimTime::from_ms(10));  // the relay is a shared medium
        net.wake_all();
    }
};

const RteEntryPtr* find(const LocalSystemInfo& l, std::string_view prefix) {
    for (const RteEntryPtr& e : l.loc_rib.routes()) {
        if (e->dest_prefix == mp(std::string(prefix))) return &e;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("a three-AS chain propagates the originated prefix with the AS path growing by one hop") {
    Chain c;
    REQUIRE(c.net.run(90.0));
    CHECK(c.net.established("r1") == 1);
    CHECK(c.net.established("r2") == 2);
    CHECK(c.net.established("r3") == 1);

    LocalSystemInfo* l2 = c.net.local("r2");
    LocalSystemInfo* l3 = c.net.local("r3");
    REQUIRE(l2 != nullptr);
    REQUIRE(l3 != nullptr);
    // r2 learned the prefix with a one-hop path and r1's address as the next hop.
    const RteEntryPtr* at_r2 = find(*l2, "192.168.0.0/16");
    REQUIRE(at_r2 != nullptr);
    CHECK((*at_r2)->attrs().as_path_length == 1);
    CHECK(as_path_str_create((*at_r2)->attrs()) == "65001");
    CHECK((*at_r2)->attrs().next_hop == nh("10.0.0.1"));
    CHECK((*at_r2)->admin == 20);
    CHECK((*at_r2)->attrs().local_pref == 100);  // never crosses an AS
    // r3 learned it through r2, so the path is two hops and the next hop is r2.
    const RteEntryPtr* at_r3 = find(*l3, "192.168.0.0/16");
    REQUIRE(at_r3 != nullptr);
    CHECK((*at_r3)->attrs().as_path_length == 2);
    CHECK(as_path_str_create((*at_r3)->attrs()) == "65002 65001");
    CHECK((*at_r3)->attrs().next_hop == nh("10.0.0.2"));
    // And r1 never hears its own prefix back: the AS-path loop check drops it.
    LocalSystemInfo* l1 = c.net.local("r1");
    REQUIRE(l1 != nullptr);
    CHECK(l1->loc_rib.size() == 1);
    CHECK(find(*l1, "192.168.0.0/16") != nullptr);
    CHECK((*find(*l1, "192.168.0.0/16"))->local_adv_receive_peer_id == -1);
    CHECK(c.net.net().errors().empty());
}

TEST_CASE("20.7 route reflection carries an iBGP route between two clients") {
    BgpNet net;
    // One AS: r2 is the reflector with r1 and r3 as clients. r1 originates a prefix.
    const auto client_row = [](std::string_view addr, AsNumber as) {
        NeighborConfig n = peer_row(addr, as);
        n.families.front().rr_client = true;
        return n;
    };
    BgpSetup s1 = speaker_setup(65001, {"192.168.0.0/16"});
    s1.config.router.start_time = 1.0;
    s1.config.neighbors.push_back(peer_row("10.0.0.2", 65001));
    BgpSetup s2 = speaker_setup(65001);
    s2.config.router.start_time = 1.0;
    s2.config.router.cluster_id = a4("9.9.9.9");
    s2.config.neighbors.push_back(client_row("10.0.0.1", 65001));
    s2.config.neighbors.push_back(client_row("10.0.0.3", 65001));
    BgpSetup s3 = speaker_setup(65001);
    s3.config.router.start_time = 1.0;
    s3.config.neighbors.push_back(peer_row("10.0.0.2", 65001));
    net.add("r1", "10.0.0.1", std::move(s1));
    net.add("r2", "10.0.0.2", std::move(s2));
    net.add("r3", "10.0.0.3", std::move(s3));
    net.link("r1", "r2", SimTime::from_ms(10));
    net.link("r2", "r3", SimTime::from_ms(10));
    net.link("r1", "r3", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(90.0));
    CHECK(net.established("r2") == 2);

    LocalSystemInfo* l3 = net.local("r3");
    REQUIRE(l3 != nullptr);
    const RteEntryPtr* at_r3 = find(*l3, "192.168.0.0/16");
    REQUIRE(at_r3 != nullptr);
    // Reflected to a client: ORIGINATOR_ID is set, the cluster list is NOT grown, and the AS
    // path is untouched because it never left the AS.
    CHECK((*at_r3)->attrs().originator_id == a4("10.0.0.2"));
    CHECK((*at_r3)->attrs().cluster_list.empty());
    CHECK((*at_r3)->attrs().as_path_length == 0);
    // LOCAL_PREF passes through on iBGP.
    CHECK((*at_r3)->attrs().local_pref == 100);
    // A reflected route keeps its next hop: r1's address, not the reflector's.
    CHECK((*at_r3)->attrs().next_hop == nh("10.0.0.1"));
    CHECK((*at_r3)->admin == 200);  // the iBGP administrative distance
}

TEST_CASE("11.2 step 2 without a cluster id an iBGP route is not passed between iBGP peers") {
    BgpNet net;
    BgpSetup s1 = speaker_setup(65001, {"192.168.0.0/16"});
    s1.config.router.start_time = 1.0;
    s1.config.neighbors.push_back(peer_row("10.0.0.2", 65001));
    BgpSetup s2 = speaker_setup(65001);  // no cluster id: not a reflector
    s2.config.router.start_time = 1.0;
    s2.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
    s2.config.neighbors.push_back(peer_row("10.0.0.3", 65001));
    BgpSetup s3 = speaker_setup(65001);
    s3.config.router.start_time = 1.0;
    s3.config.neighbors.push_back(peer_row("10.0.0.2", 65001));
    net.add("r1", "10.0.0.1", std::move(s1));
    net.add("r2", "10.0.0.2", std::move(s2));
    net.add("r3", "10.0.0.3", std::move(s3));
    net.link("r1", "r2", SimTime::from_ms(10));
    net.link("r2", "r3", SimTime::from_ms(10));
    net.link("r1", "r3", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(90.0));
    CHECK(net.established("r2") == 2);
    LocalSystemInfo* l2 = net.local("r2");
    LocalSystemInfo* l3 = net.local("r3");
    REQUIRE(l2 != nullptr);
    REQUIRE(l3 != nullptr);
    // r2 has the route, r3 never hears it.
    CHECK(find(*l2, "192.168.0.0/16") != nullptr);
    CHECK(find(*l3, "192.168.0.0/16") == nullptr);
}

TEST_CASE("20.10 test 63 a hold-timer expiry sends one NOTIFICATION with error code 3") {
    BgpNet net;
    // A hold time of 3 s (the attribute minimum) with the default 60 s keepalive: no keepalive
    // can arrive in time, so both ends tear the session down on the hold timer.
    for (const auto& row : std::vector<std::tuple<std::string, std::string, AsNumber, std::string, AsNumber,
                                                  std::string>>{
             {"r1", "10.0.0.1", 65001, "10.0.0.2", 65002, "192.168.0.0/16"},
             {"r2", "10.0.0.2", 65002, "10.0.0.1", 65001, "172.16.0.0/16"}}) {
        BgpSetup s = speaker_setup(std::get<2>(row), {std::get<5>(row)});
        s.config.router.start_time = 1.0;
        s.config.router.hold_timer = 3.0;
        s.config.neighbors.push_back(peer_row(std::get<3>(row), std::get<4>(row)));
        net.add(std::get<0>(row), std::get<1>(row), std::move(s));
    }
    net.link("r1", "r2", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(30.0));
    LocalSystemInfo* l1 = net.local("r1");
    REQUIRE(l1 != nullptr);
    // At least one NOTIFICATION with error code 3 went out, and the routes the session carried
    // are gone from the Loc-RIB again.
    CHECK(net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_NOTIFS) >= 1);
    bool saw_hold_expiry = false;
    for (const ConnInfoPtr& c : l1->conn_list) {
        if (c->error_code == ErrorCode::HoldTimeExpiry) saw_hold_expiry = true;
    }
    CHECK(saw_hold_expiry);
    // Only the locally originated prefix is left.
    CHECK(l1->loc_rib.size() == 1);
    CHECK((*find(*l1, "192.168.0.0/16"))->local_adv_receive_peer_id == -1);
}

TEST_CASE("20.10 test 65 a transport abort records Tcp_Abort and sends no NOTIFICATION") {
    BgpNet net;
    for (const auto& row : std::vector<std::tuple<std::string, std::string, AsNumber, std::string, AsNumber,
                                                  std::string>>{
             {"r1", "10.0.0.1", 65001, "10.0.0.2", 65002, "192.168.0.0/16"},
             {"r2", "10.0.0.2", 65002, "10.0.0.1", 65001, "172.16.0.0/16"}}) {
        BgpSetup s = speaker_setup(std::get<2>(row), {std::get<5>(row)});
        s.config.router.start_time = 1.0;
        // A long hold time, so the transport's own give-up is unambiguously the first event:
        // this test is about the TCP-abort teardown branch, not the hold timer.
        s.config.router.hold_timer = 1200.0;
        s.config.neighbors.push_back(peer_row(std::get<3>(row), std::get<4>(row)));
        net.add(std::get<0>(row), std::get<1>(row), std::move(s));
    }
    net.link("r1", "r2", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(40.0, /*final=*/false));
    REQUIRE(net.established("r1") == 1);
    LocalSystemInfo* l1 = net.local("r1");
    REQUIRE(l1 != nullptr);
    CHECK(l1->loc_rib.size() == 2);  // its own prefix plus the peer's
    const std::size_t notifs_before =
        net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_NOTIFS);

    // The link goes away: the keepalive cannot get through, so TCP gives up and aborts.
    net.relay()->down.push_back(a4("10.0.0.2").value());
    REQUIRE(net.run(600.0));
    bool saw_abort = false;
    for (const ConnInfoPtr& c : l1->conn_list) {
        if (c->error_code == ErrorCode::TcpAbort) saw_abort = true;
    }
    CHECK(saw_abort);
    // No NOTIFICATION is sent on a transport abort.
    CHECK(net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_NOTIFS) ==
          notifs_before);
    // Every route the session carried is withdrawn, so only the local prefix is left.
    CHECK(l1->loc_rib.size() == 1);
}

TEST_CASE("20.10 test 64 fast external fallover tears the session down without a NOTIFICATION") {
    BgpNet net;
    for (const auto& row : std::vector<std::tuple<std::string, std::string, AsNumber, std::string, AsNumber,
                                                  std::string>>{
             {"r1", "10.0.0.1", 65001, "10.0.0.2", 65002, "192.168.0.0/16"},
             {"r2", "10.0.0.2", 65002, "10.0.0.1", 65001, "172.16.0.0/16"}}) {
        BgpSetup s = speaker_setup(std::get<2>(row), {std::get<5>(row)});
        s.config.router.start_time = 1.0;
        s.config.neighbors.push_back(peer_row(std::get<3>(row), std::get<4>(row)));
        net.add(std::get<0>(row), std::get<1>(row), std::move(s));
    }
    net.link("r1", "r2", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(40.0, /*final=*/false));
    REQUIRE(net.established("r1") == 1);
    LocalSystemInfo* l1 = net.local("r1");
    REQUIRE(l1 != nullptr);
    CHECK(l1->loc_rib.size() == 2);
    const std::size_t notifs_before =
        net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_NOTIFS);
    // Fallover is on by default (15.1), and the observer's link-failure code is what drives it.
    REQUIRE(net.net().post_remote(net.node("r1").bgp, SimTime::from_seconds(41.0),
                                  IPC_INTRPT_TYPE_LINK_FAIL));
    REQUIRE(net.run(60.0));
    bool saw_fallover = false;
    for (const ConnInfoPtr& c : l1->conn_list) {
        if (c->error_code == ErrorCode::FastFallover) saw_fallover = true;
    }
    CHECK(saw_fallover);
    CHECK(net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_NOTIFS) ==
          notifs_before);
    CHECK(l1->loc_rib.size() == 1);
    // A recovery notification is ignored, so nothing else happens on -9002.
}

TEST_CASE("20.10 test 67 a message for a connection the speaker no longer has is dropped") {
    BgpNet net;
    BgpSetup s = speaker_setup(65001);
    s.config.router.start_time = 1.0;
    s.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
    net.add("r1", "10.0.0.1", std::move(s));
    BgpSetup s2 = speaker_setup(65002);
    s2.config.router.start_time = 1.0;
    s2.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
    net.add("r2", "10.0.0.2", std::move(s2));
    net.link("r1", "r2", SimTime::from_ms(10));
    HalfClosedInjector::at() = 30.0;
    HalfClosedInjector::claim_conn_id() = 9999;
    net.add_injector("r1");
    net.wake_all();
    REQUIRE(net.run(60.0));
    SpeakerRuntime* r1 = net.speaker("r1");
    REQUIRE(r1 != nullptr);
    // The packet was destroyed, no fatal error was raised, and the session is untouched.
    CHECK(r1->half_closed_drops == 1);
    CHECK(net.established("r1") == 1);
    CHECK(net.net().errors().empty());
}

TEST_CASE("20.11 test 73 the result is identical for 1, 2 and 4 partitions and 1, 2, 4 and 8 threads") {
    const auto run_once = [](std::uint32_t partitions, std::uint32_t threads) {
        process::NetworkConfig cfg;
        cfg.seed = 7;
        cfg.partitions = partitions;
        cfg.threads = threads;
        BgpNet net(cfg);
        // Four routers: two in AS 65001 (one of them a reflector with one client), two single-AS
        // neighbours, and inbound and outbound policies on one session.
        BgpSetup s1 = speaker_setup(65001, {"192.168.0.0/16"});
        s1.config.router.start_time = 1.0;
        s1.config.neighbors.push_back(peer_row("10.0.0.2", 65001));
        s1.config.neighbors.push_back(peer_row("10.0.0.3", 65002));
        BgpSetup s2 = speaker_setup(65001, {"172.16.0.0/16"});
        s2.config.router.start_time = 1.0;
        s2.config.router.cluster_id = a4("9.9.9.9");
        NeighborConfig client = peer_row("10.0.0.1", 65001);
        client.families.front().rr_client = true;
        s2.config.neighbors.push_back(client);
        s2.config.neighbors.push_back(peer_row("10.0.0.4", 65003));
        BgpSetup s3 = speaker_setup(65002, {"10.8.0.0/16"});
        s3.config.router.start_time = 1.0;
        s3.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
        BgpSetup s4 = speaker_setup(65003, {"10.9.0.0/16"});
        s4.config.router.start_time = 1.0;
        s4.config.neighbors.push_back(peer_row("10.0.0.2", 65001));
        net.add("r1", "10.0.0.1", std::move(s1), 0);
        net.add("r2", "10.0.0.2", std::move(s2), partitions > 1 ? 1 : 0);
        net.add("r3", "10.0.0.3", std::move(s3), partitions > 2 ? 2 : 0);
        net.add("r4", "10.0.0.4", std::move(s4), partitions > 3 ? 3 : 0);
        for (const char* a : {"r1", "r2", "r3", "r4"}) {
            for (const char* b : {"r1", "r2", "r3", "r4"}) {
                if (std::string(a) < std::string(b)) net.link(a, b, SimTime::from_ms(10));
            }
        }
        net.wake_all();
        (void)net.run(120.0);
        return net.digest();
    };
    const std::string reference = run_once(1, 1);
    CHECK_FALSE(reference.empty());
    for (std::uint32_t partitions : {1u, 2u, 4u}) {
        for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
            INFO("partitions=" << partitions << " threads=" << threads);
            CHECK(run_once(partitions, threads) == reference);
        }
    }
}

TEST_CASE("20.11 test 74 the converged tables do not depend on the seed") {
    const auto run_with_seed = [](std::uint64_t seed) {
        process::NetworkConfig cfg;
        cfg.seed = seed;
        BgpNet net(cfg);
        BgpSetup s1 = speaker_setup(65001, {"192.168.0.0/16"});
        s1.config.router.start_time = 1.0;
        s1.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
        BgpSetup s2 = speaker_setup(65002, {"172.16.0.0/16"});
        s2.config.router.start_time = 1.0;
        s2.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
        s2.config.neighbors.push_back(peer_row("10.0.0.3", 65003));
        BgpSetup s3 = speaker_setup(65003, {"10.8.0.0/16"});
        s3.config.router.start_time = 1.0;
        s3.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
        net.add("r1", "10.0.0.1", std::move(s1));
        net.add("r2", "10.0.0.2", std::move(s2));
        net.add("r3", "10.0.0.3", std::move(s3));
        net.link("r1", "r2", SimTime::from_ms(10));
        net.link("r2", "r3", SimTime::from_ms(10));
        net.link("r1", "r3", SimTime::from_ms(10));
        net.wake_all();
        (void)net.run(300.0);
        // Only the converged Loc-RIB contents, not the timing: the jitters move the keepalive
        // and MRAI events, and nothing else.
        std::string out;
        for (const char* name : {"r1", "r2", "r3"}) {
            LocalSystemInfo* l = net.local(name);
            out += std::string(name) + ":";
            if (l == nullptr) continue;
            for (const RteEntryPtr& e : l->loc_rib.routes()) {
                out += " " + e->dest_prefix.to_string() + "/" + as_path_str_create(e->attrs()) + "/" +
                       e->attrs().next_hop.to_string();
            }
            out += "\n";
        }
        return out;
    };
    const std::string reference = run_with_seed(1);
    CHECK_FALSE(reference.empty());
    for (std::uint64_t seed = 2; seed <= 21; ++seed) {
        INFO("seed=" << seed);
        CHECK(run_with_seed(seed) == reference);
    }
}

TEST_CASE("11.5 a confederation hides its member ASes and shows the confederation id outside") {
    // Confederation 100 holds member ASes 65001 (r1) and 65002 (r2); r3 is a true eBGP peer in
    // AS 65009. r1 originates the prefix.
    BgpNet net;
    const std::vector<AsNumber> members = {65001, 65002};
    BgpSetup s1 = speaker_setup(65001, {"192.168.0.0/16"});
    s1.config.router.start_time = 1.0;
    s1.config.router.confed_id = 100;
    s1.config.router.confed_peers = members;
    s1.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
    BgpSetup s2 = speaker_setup(65002);
    s2.config.router.start_time = 1.0;
    s2.config.router.confed_id = 100;
    s2.config.router.confed_peers = members;
    s2.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
    s2.config.neighbors.push_back(peer_row("10.0.0.3", 65009));
    BgpSetup s3 = speaker_setup(65009);
    s3.config.router.start_time = 1.0;
    s3.config.neighbors.push_back(peer_row("10.0.0.2", 100));  // r2 announces the confed id
    net.add("r1", "10.0.0.1", std::move(s1));
    net.add("r2", "10.0.0.2", std::move(s2));
    net.add("r3", "10.0.0.3", std::move(s3));
    net.link("r1", "r2", SimTime::from_ms(10));
    net.link("r2", "r3", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(90.0));

    CHECK(net.conn("r2", "10.0.0.1")->bgp_connection_type == ConnType::ConfedEbgp);
    CHECK(net.conn("r2", "10.0.0.3")->bgp_connection_type == ConnType::Ebgp);
    CHECK(net.established("r2") == 2);

    // Inside the confederation: two segments, the empty leading As_Sequence and the member AS as
    // an As_Confed_Sequence, and the cached length still 0 -- which is why `first_as` reports 0
    // and MEDs are compared across member ASes (10.3).
    LocalSystemInfo* l2 = net.local("r2");
    REQUIRE(l2 != nullptr);
    const RteEntryPtr* at_r2 = find(*l2, "192.168.0.0/16");
    REQUIRE(at_r2 != nullptr);
    REQUIRE((*at_r2)->attrs().as_path_list.size() == 2);
    CHECK((*at_r2)->attrs().as_path_list.front().segment_type == PathSegType::AsSequence);
    CHECK((*at_r2)->attrs().as_path_list.front().segment_length() == 0);
    CHECK((*at_r2)->attrs().as_path_list.back().segment_type == PathSegType::AsConfedSequence);
    CHECK((*at_r2)->attrs().as_path_list.back().segment_value_array == std::vector<AsNumber>{65001});
    CHECK((*at_r2)->attrs().as_path_length == 0);
    CHECK(first_as_in_path_get((*at_r2)->attrs()) == 0);
    CHECK((*at_r2)->attrs().local_pref == 100);  // preserved across a member-AS edge
    // The advertiser counts as iBGP for decision step 7 (10.4).
    CHECK(neighbor_type_determine(**at_r2, 65002) == ConnType::ConfedEbgp);

    // Outside: the confederation segments are gone and the confederation id is the only AS.
    LocalSystemInfo* l3 = net.local("r3");
    REQUIRE(l3 != nullptr);
    const RteEntryPtr* at_r3 = find(*l3, "192.168.0.0/16");
    REQUIRE(at_r3 != nullptr);
    REQUIRE((*at_r3)->attrs().as_path_list.size() == 1);
    CHECK((*at_r3)->attrs().as_path_list.front().segment_type == PathSegType::AsSequence);
    CHECK((*at_r3)->attrs().as_path_list.front().segment_value_array == std::vector<AsNumber>{100});
    CHECK((*at_r3)->attrs().as_path_length == 1);
    CHECK(as_path_str_create((*at_r3)->attrs()) == "100");
    // One segment, so step 7 classifies it as a true eBGP route at the receiver.
    CHECK(neighbor_type_determine(**at_r3, 65009) == ConnType::Ebgp);
}

TEST_CASE("13.2 an outbound prefix list on a live session suppresses one prefix of two") {
    BgpNet net;
    BgpSetup s1 = speaker_setup(65001, {"192.168.0.0/16", "172.16.0.0/16"});
    // The start time is pushed out so the filter tables can be installed before the session
    // comes up: they live in the speaker's own policy engine, which exists once `Init` has run.
    s1.config.router.start_time = 5.0;
    NeighborConfig row = peer_row("10.0.0.2", 65002);
    // Outbound the prefix list comes FIRST, so it decides even though a route map is configured
    // too (13.2). It permits 192.168/16 and denies everything else by having no other entry.
    row.families.front().filters.pre_filter_out = "only_192";
    row.families.front().filters.outgoing_update_pib = "permit_all";
    s1.config.neighbors.push_back(row);
    rtesupport::PrefixList only_192;
    only_192.name = "only_192";
    only_192.entries.push_back(rtesupport::PrefixListEntry{a4("192.168.0.0"), 16,
                                                           rtesupport::AclMatch::Permit, {}, {},
                                                           rtesupport::OverrideAction::None});
    BgpSetup s2 = speaker_setup(65002);
    s2.config.router.start_time = 5.0;
    s2.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
    net.add("r1", "10.0.0.1", std::move(s1));
    net.add("r2", "10.0.0.2", std::move(s2));
    net.link("r1", "r2", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(1.0, /*final=*/false));
    SpeakerRuntime* r1 = net.speaker("r1");
    REQUIRE(r1 != nullptr);
    r1->policy.filters().prefix_lists["only_192"] = std::move(only_192);
    rtesupport::RouteMapEntry permit_all;
    permit_all.label = "permit_all";
    rtesupport::RouteMapTerm term;
    term.term_name = "1";
    term.match_info.push_back(rtesupport::MatchInfo{rtesupport::MatchProperty::None,
                                                    rtesupport::MatchCondition::Equals, 0, "", {}, {}});
    term.action = rtesupport::TermAction::Permit;
    permit_all.term_array.push_back(std::move(term));
    r1->policy.maps().add(std::move(permit_all));

    REQUIRE(net.run(90.0));
    CHECK(net.established("r1") == 1);
    LocalSystemInfo* l2 = net.local("r2");
    REQUIRE(l2 != nullptr);
    // Only the permitted prefix arrived, and the suppressed one was counted as a policy discard.
    CHECK(find(*l2, "192.168.0.0/16") != nullptr);
    CHECK(find(*l2, "172.16.0.0/16") == nullptr);
    CHECK(l2->loc_rib.size() == 1);
    CHECK(net.stat_events("r1", "BGP.Policy Discards") >= 1);
    CHECK(net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES) == 1);
}

TEST_CASE("3.8 a node failure takes every session down and a recovery brings them back") {
    BgpNet net;
    for (const auto& row : std::vector<std::tuple<std::string, std::string, AsNumber, std::string, AsNumber,
                                                  std::string>>{
             {"r1", "10.0.0.1", 65001, "10.0.0.2", 65002, "192.168.0.0/16"},
             {"r2", "10.0.0.2", 65002, "10.0.0.1", 65001, "172.16.0.0/16"}}) {
        BgpSetup s = speaker_setup(std::get<2>(row), {std::get<5>(row)});
        s.config.router.start_time = 1.0;
        // A short hold time with a shorter keepalive, so the recovery dwell (the router hold
        // time) is short too and the session still stays up while nothing is failing.
        s.config.router.hold_timer = 20.0;
        s.config.router.keep_alive_timer = 5.0;
        s.config.neighbors.push_back(peer_row(std::get<3>(row), std::get<4>(row)));
        net.add(std::get<0>(row), std::get<1>(row), std::move(s));
    }
    net.link("r1", "r2", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(29.0, /*final=*/false));
    REQUIRE(net.established("r1") == 1);
    SpeakerRuntime* r1 = net.speaker("r1");
    REQUIRE(r1 != nullptr);
    CHECK(r1->state == SpeakerState::Active);

    CHECK(r1->local.loc_rib.size() == 2);  // its own prefix and the peer's

    // The node fails. The child's own failure branch (4.4) withdraws nothing, but the speaker's
    // enter executives do the purging (3.8): every route a peer advertised leaves the Loc-RIB and
    // IP, because the peer will advertise it again once the session is back, and both of every
    // connection's own tables are cleared.
    REQUIRE(net.net().fail(net.node("r1").node, SimTime::from_seconds(30.0)));
    REQUIRE(net.run(34.0, false));
    CHECK(net.established("r1") == 0);
    CHECK(r1->state == SpeakerState::NodeFailure);
    for (const ConnInfoPtr& c : r1->local.conn_list) {
        CHECK(c->bgp_connection_state == ConnState::Idle);
        CHECK(c->error_code == ErrorCode::MessageHeader);  // the failure branch records nothing
        CHECK(c->adj_rib_in.empty());
        CHECK(c->adj_rib_out.empty());
    }
    // Only the locally generated route is left: a `network` statement carries peer id -1.
    REQUIRE(r1->local.loc_rib.size() == 1);
    CHECK(find(r1->local, "192.168.0.0/16") != nullptr);
    CHECK(r1->local.loc_rib.at(0)->local_adv_receive_peer_id == BGPC_NETWORK_REACHABILITY_PEER_ID);

    // The node recovers at 35 s. The dwell is MAX(failure_time + router hold time, now + 70 s) =
    // MAX(30 + 20, 35 + 70) = 105 s: the 70 s term is the IGP's reconvergence allowance, and
    // without it the sessions would re-open at 50 s, 55 s too early.
    REQUIRE(net.net().recover(net.node("r1").node, SimTime::from_seconds(35.0)));
    REQUIRE(net.run(104.0, false));
    BgpConn* child = net.child("r1", "10.0.0.2");
    REQUIRE(child != nullptr);
    CHECK(child->active_opens() == 0);
    CHECK(r1->state == SpeakerState::NodeFailure);
    REQUIRE(net.run(106.0, false));
    CHECK(r1->state == SpeakerState::Active);
    CHECK(child->active_opens() == 1);
    // The record the recovery restarted is the one the PEER opened before the failure (the
    // collision of 3.7 reaped this node's own configured record). `bgp_node_recovery_handle`
    // gives every Idle connection a fresh identity -- no transport, no learned BGP identifier --
    // and marks it locally initiated, which is what lets it open at all and what keeps a later
    // collision from resolving against it for ever (3.8).
    const ConnInfoPtr& restarted = r1->local.conn_list.front();
    CHECK(restarted->locally_initiated);

    // And the session comes back and stays up.
    REQUIRE(net.run(600.0));
    CHECK(r1->state == SpeakerState::Active);
    CHECK(net.established("r1") == 1);
    LocalSystemInfo* l1 = &r1->local;
    REQUIRE(l1->loc_rib.size() == 2);  // its own prefix and the peer's, re-advertised
    CHECK(find(*l1, "192.168.0.0/16") != nullptr);
    CHECK(find(*l1, "172.16.0.0/16") != nullptr);
    SpeakerRuntime* r2 = net.speaker("r2");
    REQUIRE(r2 != nullptr);
    CHECK(net.established("r2") == 1);
    CHECK(r2->scan_passes > 0);
    CHECK(net.net().errors().empty());
}

TEST_CASE("a four-router line converges one hop per link delay, with a hand-computed time") {
    // r1 -- r2 -- r3 -- r4, one AS each, every link 10 ms, and ONLY r1 originates a prefix. Each
    // router therefore sends exactly one UPDATE in its whole life -- the one that carries that
    // prefix onwards -- and each downstream router receives exactly one, so the propagation time
    // per hop is observable without ambiguity.
    //
    // Hand-computed: the prefix needs three hops to reach r4, so the convergence time from r1's
    // UPDATE to r4's is 3 x 10 ms = 30 ms, and the AS path grows by exactly one hop per link.
    BgpNet net;
    const std::vector<std::tuple<std::string, std::string, AsNumber>> rows = {
        {"r1", "10.0.0.1", 65001}, {"r2", "10.0.0.2", 65002},
        {"r3", "10.0.0.3", 65003}, {"r4", "10.0.0.4", 65004},
    };
    for (std::size_t i = 0; i < rows.size(); ++i) {
        BgpSetup s = speaker_setup(std::get<2>(rows[i]),
                                   i == 0 ? std::vector<std::string>{"192.168.0.0/16"}
                                          : std::vector<std::string>{});
        s.config.router.start_time = 1.0;
        if (i > 0) {
            s.config.neighbors.push_back(peer_row(std::get<1>(rows[i - 1]), std::get<2>(rows[i - 1])));
        }
        if (i + 1 < rows.size()) {
            s.config.neighbors.push_back(peer_row(std::get<1>(rows[i + 1]), std::get<2>(rows[i + 1])));
        }
        net.add(std::get<0>(rows[i]), std::get<1>(rows[i]), std::move(s));
    }
    for (std::size_t i = 0; i + 1 < rows.size(); ++i) {
        net.link(std::get<0>(rows[i]), std::get<0>(rows[i + 1]), SimTime::from_ms(10));
    }
    net.wake_all();
    REQUIRE(net.run(120.0));

    // Every session is up: the two middle routers have two each.
    CHECK(net.established("r1") == 1);
    CHECK(net.established("r2") == 2);
    CHECK(net.established("r3") == 2);
    CHECK(net.established("r4") == 1);

    // The hand-computed routing table: one entry per router, the AS path growing by one hop and
    // the next hop always the upstream neighbour.
    const std::vector<std::tuple<std::string, std::string, std::string, int>> expected = {
        {"r2", "65001", "10.0.0.1", 1},
        {"r3", "65002 65001", "10.0.0.2", 2},
        {"r4", "65003 65002 65001", "10.0.0.3", 3},
    };
    for (const auto& [name, path, hop, length] : expected) {
        INFO("at " << name);
        LocalSystemInfo* l = net.local(name);
        REQUIRE(l != nullptr);
        REQUIRE(l->loc_rib.size() == 1);
        const RteEntryPtr* e = find(*l, "192.168.0.0/16");
        REQUIRE(e != nullptr);
        CHECK(as_path_str_create((*e)->attrs()) == path);
        CHECK((*e)->attrs().next_hop == nh(hop));
        CHECK((*e)->attrs().as_path_length == length);
        CHECK((*e)->admin == 20);
    }
    // r1 keeps only its own `network` route and never hears the prefix back.
    LocalSystemInfo* l1 = net.local("r1");
    REQUIRE(l1 != nullptr);
    CHECK(l1->loc_rib.size() == 1);
    CHECK((*find(*l1, "192.168.0.0/16"))->local_adv_receive_peer_id == -1);

    // Exactly one UPDATE sent per router that has something to pass on, and exactly one received
    // per downstream router.
    for (const char* name : {"r1", "r2", "r3"}) {
        INFO("sent at " << name);
        CHECK(net.stat_events(name, "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES) == 1);
    }
    CHECK(net.stat_events("r4", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES) == 0);
    for (const char* name : {"r2", "r3", "r4"}) {
        INFO("received at " << name);
        CHECK(net.stat_events(name, "BGP.Traffic Received (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES) == 1);
    }
    CHECK(net.stat_events("r1", "BGP.Traffic Received (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES) == 0);

    // The hand-computed hop time: each UPDATE is received exactly one link delay after it was
    // sent, and the whole three-hop convergence takes 30 ms.
    const auto first_nonzero = [&net](const char* name, std::string_view stat, int index) {
        for (const process::Sample& s : net.stat(name, stat, index)) {
            if (s.value != 0.0) return s.time;
        }
        return SimTime::max();
    };
    const SimTime sent1 = first_nonzero("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES);
    const SimTime recv2 = first_nonzero("r2", "BGP.Traffic Received (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES);
    const SimTime sent2 = first_nonzero("r2", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES);
    const SimTime recv3 = first_nonzero("r3", "BGP.Traffic Received (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES);
    const SimTime sent3 = first_nonzero("r3", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES);
    const SimTime recv4 = first_nonzero("r4", "BGP.Traffic Received (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES);
    CHECK(recv2 - sent1 == SimTime::from_ms(10));
    CHECK(recv3 - sent2 == SimTime::from_ms(10));
    CHECK(recv4 - sent3 == SimTime::from_ms(10));
    // Each router forwards inside the event that delivered the UPDATE, so there is no processing
    // time to add and the whole convergence is three link delays.
    CHECK(sent2 == recv2);
    CHECK(sent3 == recv3);
    CHECK(recv4 - sent1 == SimTime::from_ms(30));
}

TEST_CASE("an UPDATE lost in a partition takes its payload with it, and the line heals") {
    // Four routers in a line, r1 -- r2 -- r3 -- r4, with r3 cut off while an UPDATE is in flight
    // towards it and another is in flight from it. Both messages are destroyed by the relay, and
    // the path attributes they carry are a field of those packets, so nothing is lost.
    BgpNet net;
    const auto mk = [](AsNumber as, std::vector<std::string> nets, std::vector<NeighborConfig> peers) {
        BgpSetup s = speaker_setup(as, std::move(nets));
        s.config.router.start_time = 1.0;
        s.config.router.hold_timer = 60.0;
        for (const NeighborConfig& p : peers) s.config.neighbors.push_back(p);
        return s;
    };
    net.add("r1", "10.0.0.1", mk(65001, {"192.168.1.0/24"}, {peer_row("10.0.0.2", 65002)}));
    net.add("r2", "10.0.0.2", mk(65002, {}, {peer_row("10.0.0.1", 65001), peer_row("10.0.0.3", 65003)}));
    net.add("r3", "10.0.0.3", mk(65003, {}, {peer_row("10.0.0.2", 65002), peer_row("10.0.0.4", 65004)}));
    net.add("r4", "10.0.0.4", mk(65004, {"192.168.4.0/24"}, {peer_row("10.0.0.3", 65003)}));
    net.link("r1", "r2", SimTime::from_ms(10));
    net.link("r2", "r3", SimTime::from_ms(10));
    net.link("r3", "r4", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(90.0, /*final=*/false));
    LocalSystemInfo* l1 = net.local("r1");
    LocalSystemInfo* l4 = net.local("r4");
    REQUIRE(l1 != nullptr);
    REQUIRE(l4 != nullptr);
    REQUIRE(find(*l1, "192.168.4.0/24") != nullptr);
    REQUIRE(find(*l4, "192.168.1.0/24") != nullptr);

    // r3 is cut off: every datagram to or from it is dropped, so the withdrawals r2 and r4 send
    // towards it, and the UPDATEs r3 sends out as its own sessions die, are all lost in flight.
    net.relay()->down.push_back(a4("10.0.0.3").value());
    REQUIRE(net.run(400.0, /*final=*/false));
    CHECK(find(*l1, "192.168.4.0/24") == nullptr);
    CHECK(find(*l4, "192.168.1.0/24") == nullptr);
    CHECK(net.net().errors().empty());

    // And it heals: both prefixes come back over the re-established sessions.
    net.relay()->down.clear();
    REQUIRE(net.run(1600.0));
    CHECK(net.net().errors().empty());
    CHECK(find(*l1, "192.168.4.0/24") != nullptr);
    CHECK(find(*l4, "192.168.1.0/24") != nullptr);
}

TEST_CASE("5.5 an MRAI deadline that falls while the session is down wakes nothing") {
    // r1 -- r2 -- r3, and r2's neighbour row towards r1 carries a 900 s MRAI. r3's prefix is
    // withdrawn (which resets that prefix's deadline), re-advertised and then held back by the
    // MRAI, and r1 is cut off for good, so r2's child for r1 cycles CONNECT/ACTIVE while the
    // deadline arrives. The child must not be invoked: CONNECT, ACTIVE, OPEN_SENT and
    // OPEN_CONFIRM have no transition for a bare procedure interrupt (4.2), so an invocation
    // there is an FSM error that also leaves the connection with no ConnectRetry timer.
    BgpNet net;
    BgpSetup s1 = speaker_setup(65001);
    s1.config.router.start_time = 1.0;
    s1.config.router.hold_timer = 60.0;
    s1.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
    BgpSetup s2 = speaker_setup(65002);
    s2.config.router.start_time = 1.0;
    s2.config.router.hold_timer = 60.0;
    {
        NeighborConfig n = peer_row("10.0.0.1", 65001);
        n.families.front().mrai = 900.0;
        s2.config.neighbors.push_back(n);
    }
    s2.config.neighbors.push_back(peer_row("10.0.0.3", 65003));
    BgpSetup s3 = speaker_setup(65003, {"172.16.0.0/16"});
    s3.config.router.start_time = 1.0;
    s3.config.router.hold_timer = 60.0;
    s3.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
    net.add("r1", "10.0.0.1", std::move(s1));
    net.add("r2", "10.0.0.2", std::move(s2));
    net.add("r3", "10.0.0.3", std::move(s3));
    net.link("r1", "r2", SimTime::from_ms(10));
    net.link("r2", "r3", SimTime::from_ms(10));
    net.link("r1", "r3", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(60.0, /*final=*/false));
    REQUIRE(net.local("r1")->loc_rib.size() == 1);

    // r3 goes away, so r2 withdraws the prefix from r1 and resets its MRAI deadline.
    net.relay()->down.push_back(a4("10.0.0.3").value());
    REQUIRE(net.run(150.0, /*final=*/false));
    // r3 comes back: the prefix is re-advertised to r2 and held for the whole MRAI interval.
    net.relay()->down.clear();
    REQUIRE(net.run(540.0, /*final=*/false));
    ConnInfo* towards_r1 = net.conn("r2", "10.0.0.1");
    REQUIRE(towards_r1 != nullptr);
    const ConnAddrFamilyInfo* af = towards_r1->af(AddrFamily::Ipv4);
    REQUIRE(af != nullptr);
    REQUIRE(af->mrai.next_deadline().has_value());
    const SimTime deadline = *af->mrai.next_deadline();
    CHECK(deadline > SimTime::from_seconds(540.0));

    // r1 goes away for good, well before the deadline.
    net.relay()->down.push_back(a4("10.0.0.1").value());
    REQUIRE(net.run(deadline.seconds() + 400.0));
    // No FSM error, and the connection is still retrying its transport rather than wedged in
    // ACTIVE with no timer armed.
    CHECK(net.net().errors().empty());
    const ConnState st = towards_r1->bgp_connection_state;
    CHECK((st == ConnState::Connect || st == ConnState::Active || st == ConnState::Idle));
    BgpConn* child = net.child("r2", "10.0.0.1");
    REQUIRE(child != nullptr);
    if (st == ConnState::Active || st == ConnState::Connect) CHECK(child->connect_retry_timer_set());
}

TEST_CASE("3.8 a second failure cancels the pending recovery wait and keeps the first failure time") {
    // Fail at 30, recover at 40 (which arms the wait for MAX(30 + 200, 40 + 70) = 230), then fail
    // again at 60. The pending wait event must be cancelled: were it left pending it would drag
    // the speaker back to `Active` at 230 while the node is still down. And `failure_time` must
    // stay at 30, so the wait a later recovery computes still measures from the moment the peers
    // first lost this router.
    BgpNet net;
    for (const auto& row : std::vector<std::tuple<std::string, std::string, AsNumber, std::string, AsNumber,
                                                  std::string>>{
             {"r1", "10.0.0.1", 65001, "10.0.0.2", 65002, "192.168.0.0/16"},
             {"r2", "10.0.0.2", 65002, "10.0.0.1", 65001, "172.16.0.0/16"}}) {
        BgpSetup s = speaker_setup(std::get<2>(row), {std::get<5>(row)});
        s.config.router.start_time = 1.0;
        s.config.router.hold_timer = 200.0;  // so failure_time + hold, not now + 70, decides
        s.config.router.keep_alive_timer = 5.0;
        s.config.neighbors.push_back(peer_row(std::get<3>(row), std::get<4>(row)));
        net.add(std::get<0>(row), std::get<1>(row), std::move(s));
    }
    net.link("r1", "r2", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(29.0, /*final=*/false));
    REQUIRE(net.established("r1") == 1);
    SpeakerRuntime* r1 = net.speaker("r1");
    REQUIRE(r1 != nullptr);

    REQUIRE(net.net().fail(net.node("r1").node, SimTime::from_seconds(30.0)));
    REQUIRE(net.run(35.0, false));
    CHECK(r1->state == SpeakerState::NodeFailure);
    REQUIRE(net.net().recover(net.node("r1").node, SimTime::from_seconds(40.0)));
    REQUIRE(net.run(50.0, false));
    CHECK(r1->state == SpeakerState::NodeFailure);  // still waiting out the dwell
    REQUIRE(net.net().fail(net.node("r1").node, SimTime::from_seconds(60.0)));
    // Past 230 (the cancelled event's time) and past 60 + 200 as well: the speaker stays down,
    // because nothing has armed a new wait.
    REQUIRE(net.run(300.0, false));
    CHECK(r1->state == SpeakerState::NodeFailure);
    CHECK(net.established("r1") == 0);

    // A recovery at 300 arms the wait from the FIRST failure: MAX(30 + 200, 300 + 70) = 370.
    REQUIRE(net.net().recover(net.node("r1").node, SimTime::from_seconds(300.0)));
    REQUIRE(net.run(369.0, false));
    CHECK(r1->state == SpeakerState::NodeFailure);
    REQUIRE(net.run(371.0));
    CHECK(r1->state == SpeakerState::Active);
    CHECK(net.net().errors().empty());
}

TEST_CASE("12.4 a quiet FIB means the scan does nothing at all") {
    // The scan's early-out is "the IP route table's last update is within one scan period". The
    // guard has to come from the real quantity: with it hard-wired to "changed", every period
    // re-reads every `network` route's IGP metric and revives every Idle, locally initiated
    // session, which is observable -- it decides when a session that fell to Idle on a hold-timer
    // expiry comes back, with no route-table change anywhere.
    BgpNet net;
    BgpSetup s = speaker_setup(65001, {"192.168.0.0/16"});
    s.config.router.start_time = 1.0;
    s.config.router.scan_time = 20.0;
    // A neighbour nothing answers for, so its child ends up Idle and the scan is the thing that
    // could revive it.
    s.config.neighbors.push_back(peer_row("10.0.0.9", 65009));
    net.add("r1", "10.0.0.1", std::move(s));
    net.wake_all();
    REQUIRE(net.run(130.0, /*final=*/false));
    SpeakerRuntime* r1 = net.speaker("r1");
    REQUIRE(r1 != nullptr);
    // With no FIB attached the body runs every period, which is what a node with no route table
    // does in the reference too (its `last_update_time` is the table's, and there is no table).
    REQUIRE(r1->scan_passes >= 6);
    CHECK(r1->scan_bodies == r1->scan_passes);

    // Now give the speaker a route table whose last update is in the distant past. Every later
    // pass must take the early-out.
    r1->local.fib_last_update = [] { return SimTime::from_seconds(5.0); };
    const std::size_t passes_before = r1->scan_passes;
    const std::size_t bodies_before = r1->scan_bodies;
    REQUIRE(net.run(300.0, false));
    CHECK(r1->scan_passes > passes_before);  // it still reschedules itself unconditionally
    CHECK(r1->scan_bodies == bodies_before);

    // A table that changed inside the last period puts the body back.
    r1->local.fib_last_update = [&net] { return net.net().now(); };
    const std::size_t passes_quiet = r1->scan_passes;
    REQUIRE(net.run(400.0));
    CHECK(r1->scan_bodies > bodies_before);
    CHECK(r1->scan_passes > passes_quiet);
    CHECK(net.net().errors().empty());
}

TEST_CASE("3.8 a message that arrives while the node is down is destroyed and logged") {
    // The reference's Node failure exit executives pull a stream interrupt's packet off the
    // stream, destroy it and write the "packet being ignored" log entry. Leaving it queued would
    // hand it to the FSM as if it were fresh once the node is back, with the ICI of a connection
    // that no longer exists.
    BgpNet net;
    BgpSetup s = speaker_setup(65001, {"192.168.0.0/16"});
    s.config.router.start_time = 1.0;
    s.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
    net.add("r1", "10.0.0.1", std::move(s));
    net.add_injector("r1");
    HalfClosedInjector::at() = 40.0;  // while the node is down
    HalfClosedInjector::claim_conn_id() = 4242;
    net.wake_all();
    REQUIRE(net.run(30.0, /*final=*/false));
    SpeakerRuntime* rt = net.speaker("r1");
    REQUIRE(rt != nullptr);
    REQUIRE(net.net().fail(net.node("r1").node, SimTime::from_seconds(35.0)));
    REQUIRE(net.run(50.0));
    CHECK(rt->state == SpeakerState::NodeFailure);
    const auto ignored = std::count_if(rt->local.logs.begin(), rt->local.logs.end(),
                                       [](const LogEntry& e) { return e.kind == LogKind::PktBeingIgnored; });
    CHECK(ignored == 1);
    CHECK(net.net().errors().empty());
}
