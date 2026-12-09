// spec-bgp.md 20.6, 20.7, 20.10 and 20.11: real topologies, teardown and determinism, driven
// through the two process models over the real TCP module.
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
    CHECK(update_payload_live_count() == 0);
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
    CHECK(update_payload_live_count() == 0);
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
    CHECK(update_payload_live_count() == 0);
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
    CHECK(update_payload_live_count() == 0);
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
    CHECK(update_payload_live_count() == 0);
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
    CHECK(update_payload_live_count() == 0);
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
    CHECK(update_payload_live_count() == 0);
}
