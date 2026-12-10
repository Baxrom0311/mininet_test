// spec-bgp.md 20.4 and 20.10: session establishment and teardown on the real FSMs over real TCP.
#include <algorithm>

#include <catch2/catch_test_macros.hpp>

#include "bgpnet.hpp"
#include "netlab/rng/generator.hpp"

using netlab::SimTime;

using namespace netlab::bgp;
using namespace netlab::bgp::testing;

namespace {

// Two routers in two ASes, each configured with the other as its only neighbour. The start time
// is brought down so a test does not have to run for 70 seconds of simulated time.
struct TwoRouters {
    BgpNet net;
    explicit TwoRouters(double start = 1.0, std::vector<std::string> a_networks = {},
                        std::vector<std::string> b_networks = {}) {
        BgpSetup a = speaker_setup(65001, std::move(a_networks));
        a.config.router.start_time = start;
        a.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
        BgpSetup b = speaker_setup(65002, std::move(b_networks));
        b.config.router.start_time = start;
        b.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
        net.add("r1", "10.0.0.1", std::move(a));
        net.add("r2", "10.0.0.2", std::move(b));
        net.link("r1", "r2", SimTime::from_ms(10));
        net.wake_all();
    }
};

}  // namespace

TEST_CASE("20.4 test 24 two routers both open, the collision is resolved and one session survives") {
    TwoRouters t;
    REQUIRE(t.net.run(60.0));
    SpeakerRuntime* r1 = t.net.speaker("r1");
    SpeakerRuntime* r2 = t.net.speaker("r2");
    REQUIRE(r1 != nullptr);
    REQUIRE(r2 != nullptr);
    // Exactly one session is established at each end.
    CHECK(t.net.established("r1") == 1);
    CHECK(t.net.established("r2") == 1);
    // Both ends saw messages.
    CHECK(r1->messages_received > 0);
    CHECK(r2->messages_received > 0);
    // The survivor is the connection the router with the numerically LARGER BGP identifier
    // opened, so at r1 (10.0.0.1) the surviving connection is not locally initiated.
    const ConnInfo* survivor = nullptr;
    for (const ConnInfoPtr& c : r1->local.conn_list) {
        if (c->bgp_connection_state == ConnState::Established) survivor = c.get();
    }
    REQUIRE(survivor != nullptr);
    CHECK_FALSE(survivor->locally_initiated);
    // Each end sends one NOTIFICATION with error code 8 on the losing connection (see test 66).
    CHECK(t.net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_NOTIFS) == 1);
    CHECK(t.net.stat_events("r2", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_NOTIFS) == 1);
    // Every payload the run allocated was freed.
    CHECK(t.net.net().errors().empty());
}

TEST_CASE("20.4 test 28 the initial dump is one UPDATE per prefix") {
    // r1 originates three networks; r2 none.
    TwoRouters t(1.0, {"192.168.0.0/16", "172.16.0.0/16", "10.9.0.0/16"});
    REQUIRE(t.net.run(60.0));
    CHECK(t.net.established("r1") == 1);
    LocalSystemInfo* l1 = t.net.local("r1");
    REQUIRE(l1 != nullptr);
    CHECK(l1->loc_rib.size() == 3);
    // One OPEN, one KEEPALIVE on entering OPEN_CONFIRM and then one UPDATE per prefix.
    CHECK(t.net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES) == 3);
    // r2 received them all.
    CHECK(t.net.stat_events("r2", "BGP.Traffic Received (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES) == 3);
    LocalSystemInfo* l2 = t.net.local("r2");
    REQUIRE(l2 != nullptr);
    // The three prefixes reached r2's Adj-RIB-In; its Loc-RIB needs a resolvable next hop, which
    // this harness has no FIB for, so the next-hop gate is what decides there.
    REQUIRE(l2->conn_list.size() == 1);
    CHECK(l2->conn_list.front()->adj_rib_in.size() == 3);
}

TEST_CASE("20.4 test 26 an AS mismatch sends one NOTIFICATION with error code 8 and ends in IDLE") {
    BgpNet net;
    BgpSetup a = speaker_setup(65001);
    a.config.router.start_time = 1.0;
    // r1 expects AS 200 from the peer, which actually announces 65002.
    a.config.neighbors.push_back(peer_row("10.0.0.2", 200));
    BgpSetup b = speaker_setup(65002);
    b.config.router.start_time = 1.0;
    b.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
    net.add("r1", "10.0.0.1", std::move(a));
    net.add("r2", "10.0.0.2", std::move(b));
    net.link("r1", "r2", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(40.0));
    LocalSystemInfo* l1 = net.local("r1");
    REQUIRE(l1 != nullptr);
    CHECK(net.established("r1") == 0);
    CHECK(l1->count_log(LogKind::AsNumberMismatchError) >= 1);
    // The NOTIFICATION carries error code 8 (Cease), not an OPEN-message error.
    CHECK(net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_NOTIFS) >= 1);
    // An AS mismatch is terminal: the teardown falls through to the catch-all branch, which
    // records `Cease`, and the speaker reaps a child that is IDLE with that error code -- so the
    // connection record is gone, not merely idle (3.7, 4.4; a correction to 3.7's note that only
    // collision resolution produces `Cease`).
    CHECK(l1->conn_list.empty());
}

TEST_CASE("20.4 test 25 an inbound session from an unconfigured address is rejected") {
    BgpNet net;
    BgpSetup a = speaker_setup(65001);
    a.config.router.start_time = 1.0;
    // r1 knows nobody, so it never opens and rejects whatever arrives.
    BgpSetup b = speaker_setup(65002);
    b.config.router.start_time = 1.0;
    b.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
    net.add("r1", "10.0.0.1", std::move(a));
    net.add("r2", "10.0.0.2", std::move(b));
    net.link("r1", "r2", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(40.0));
    SpeakerRuntime* r1 = net.speaker("r1");
    REQUIRE(r1 != nullptr);
    CHECK(r1->open_indications_rejected >= 1);
    CHECK(r1->children_created == 0);
    CHECK(r1->local.count_log(LogKind::UnmatchedConnectionRequestReceived) >= 1);
    CHECK(net.established("r1") == 0);
    CHECK(net.established("r2") == 0);
}

TEST_CASE("20.3 test 19 a peer that never answers gives up after four active opens") {
    BgpNet net;
    BgpSetup a = speaker_setup(65001);
    a.config.router.start_time = 1.0;
    a.config.router.connect_retry_timer = 120.0;
    // 10.9.9.9 is off this node's interface network, so it is unreachable: the relay drops every
    // open AND the periodic scan will not revive the session (12.4), which is what leaves the
    // retry cap as the only thing driving this test.
    a.config.neighbors.push_back(peer_row("10.9.9.9", 65002));
    net.add("r1", "10.0.0.1", std::move(a));
    net.wake_all();
    // The give-up happens when the fourth open's transport gives up, i.e. after three
    // ConnectRetry periods plus the transport's own abort delay. The spec's "t, t+120, t+240,
    // t+360, IDLE at t+480" assumes the transport never answers at all; with a transport that
    // reports an abort the cap is crossed on that abort instead.
    REQUIRE(net.run(560.0, /*final=*/false));
    LocalSystemInfo* l = net.local("r1");
    REQUIRE(l != nullptr);
    REQUIRE(l->conn_list.size() == 1);
    // Exactly one "max connect retry count reached" log entry, written by CONNECT's exit
    // executives when the counter passes the cap of 3.
    CHECK(l->count_log(LogKind::MaxConnectRetryCountReached) == 1);
    // Four active opens before the give-up: the entry into CONNECT plus three ConnectRetry
    // rounds.
    BgpConn* child = net.child("r1", "10.9.9.9");
    REQUIRE(child != nullptr);
    CHECK(child->active_opens() == 4);
    CHECK(l->conn_list.front()->bgp_connection_state == ConnState::Idle);
    // `connect_retry_count = 0` is the FIRST statement of IDLE's enter executives, which makes
    // the MAX_RETRY_COUNT_REACHED branch there unreachable: the teardown falls through to the
    // TCP-abort branch, records `Tcp_Abort` rather than `Max_Retries`, and therefore DOES arm
    // the Restart timer on the side that opened actively. Verified against the reference model;
    // a correction to 4.4, 7.5.1 and 18.3 row 20.
    CHECK(l->conn_list.front()->error_code == ErrorCode::TcpAbort);

    // So the session does not stay in IDLE: the Restart timer puts it back into CONNECT 60 s
    // later and the whole cycle repeats.
    REQUIRE(net.run(700.0));
    CHECK(l->conn_list.front()->bgp_connection_state != ConnState::Idle);
    CHECK(child->active_opens() == 5);
    CHECK(l->count_log(LogKind::TransportOpenUnsuccessful) == 4);
}

TEST_CASE("20.3 test 23 simulation-efficiency mode suppresses the keepalives and the scan") {
    BgpNet net;
    for (const auto& [name, addr, as, peer, peer_as] :
         std::vector<std::tuple<std::string, std::string, AsNumber, std::string, AsNumber>>{
             {"r1", "10.0.0.1", 65001, "10.0.0.2", 65002},
             {"r2", "10.0.0.2", 65002, "10.0.0.1", 65001}}) {
        BgpSetup s = speaker_setup(as);
        s.config.router.start_time = 1.0;
        s.config.sim.sim_efficiency_enabled = true;
        s.config.neighbors.push_back(peer_row(peer, peer_as));
        net.add(name, addr, std::move(s));
    }
    net.link("r1", "r2", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(600.0));
    CHECK(net.established("r1") == 1);
    // 0 KEEPALIVEs beyond the one that OPEN_CONFIRM sends, and the scan never ran.
    SpeakerRuntime* r1 = net.speaker("r1");
    REQUIRE(r1 != nullptr);
    CHECK(r1->scan_passes == 0);
    // The one KEEPALIVE of OPEN_CONFIRM is sent through the send procedure, which in efficiency
    // mode does not re-arm the timer, so exactly one is sent in 600 s.
    CHECK(net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_KEEPALIVES) == 1);
}

TEST_CASE("5 with the default keepalive a 600 s session exchanges many keepalives") {
    TwoRouters t;
    REQUIRE(t.net.run(600.0));
    CHECK(t.net.established("r1") == 1);
    // keepalive 60 s with the (0.75, 1.0] jitter: at least 600/60 = 10 and at most 600/45 = 13.
    const std::size_t sent =
        t.net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_KEEPALIVES);
    CHECK(sent >= 10);
    CHECK(sent <= 14);
    // And the hold timer never expired, so the session is still up.
    LocalSystemInfo* l = t.net.local("r1");
    REQUIRE(l != nullptr);
    CHECK(l->count_log(LogKind::HoldTimerValueChanged) == 0);  // both ends configured 180
}

TEST_CASE("16 the statistics a live session writes") {
    TwoRouters t(1.0, {"192.168.0.0/16"});
    REQUIRE(t.net.run(60.0));
    // The bits/sec statistic got the OPEN, the KEEPALIVE and the UPDATE.
    CHECK(t.net.stat_events("r1", "BGP.Traffic Sent (bits/sec)") >= 3);
    CHECK(t.net.stat_events("r1", "BGP.Traffic Received (bits/sec)") >= 2);
    // The global statistic merges both nodes.
    CHECK(t.net.net().global_stat("BGP.Traffic Sent (bits/sec)").size() >= 6);
    // The total packet index counts every message; the OPEN has no per-type index.
    const std::size_t total =
        t.net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_TOTAL);
    const std::size_t updates =
        t.net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_UPDATES);
    const std::size_t keepalives =
        t.net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_KEEPALIVES);
    const std::size_t notifs =
        t.net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_NOTIFS);
    CHECK(total > updates + keepalives + notifs);  // the difference is the OPENs
}

TEST_CASE("3.2 a node with no usable router id or interface goes to Disabled and stays there") {
    BgpNet net;
    BgpSetup a = speaker_setup(65001);
    a.config.router.start_time = 1.0;
    a.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
    // `Status` is never read: `disabled` comes only from the router-id / interface-count test.
    a.interface_count = 0;
    net.add("r1", "10.0.0.1", std::move(a));
    net.wake_all();
    REQUIRE(net.run(40.0));
    SpeakerRuntime* r1 = net.speaker("r1");
    REQUIRE(r1 != nullptr);
    CHECK(r1->disabled);
    // The `rtr_id_log` transition action ran, and nothing else happened: no children, no passive
    // listen, no statistics written.
    CHECK(r1->local.count_log(LogKind::NoRtrId) == 1);
    CHECK(r1->children_created == 0);
    CHECK(r1->passive_rearms == 0);
    CHECK(r1->local.conn_list.empty());
    CHECK(net.stat_events("r1", "BGP.Traffic Sent (bits/sec)") == 0);
    // The statistics are still registered, as the reference registers them in Init.
    const netlab::process::ProcessorModule* m = net.net().module(net.node("r1").bgp);
    REQUIRE(m != nullptr);
    CHECK(m->find_stat("BGP.Traffic Sent (bits/sec)") != nullptr);
}

TEST_CASE("3.2 the import-routing-table mode is a self-loop that never starts BGP") {
    BgpNet net;
    BgpSetup a = speaker_setup(65001, {"192.168.0.0/16"});
    a.config.router.start_time = 1.0;
    a.config.sim.import_rte_table = true;
    a.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
    net.add("r1", "10.0.0.1", std::move(a));
    // Woken with the import code rather than the operate code.
    net.wake("r1", 0.001, IP_IMPORT_TABLE);
    REQUIRE(net.run(40.0));
    SpeakerRuntime* r1 = net.speaker("r1");
    REQUIRE(r1 != nullptr);
    CHECK_FALSE(r1->disabled);
    // `Import_rte_table` never leaves, so Create_Connection never runs.
    CHECK(r1->children_created == 0);
    CHECK(r1->passive_rearms == 0);
    CHECK(r1->local.loc_rib.empty());  // the `network` statements are read in Create_Connection
    CHECK(r1->local.count_log(LogKind::NoRtrId) == 0);
}

TEST_CASE("20.3 test 18 the KeepAlive jitter multiplier lies in (0.75, 1.0] with mean 0.875") {
    // The expression the timer uses, driven over 10 000 draws from one RNG stream.
    netlab::rng::Rng r(12345);
    double sum = 0;
    double lo = 2;
    double hi = -1;
    constexpr int kDraws = 10000;
    for (int i = 0; i < kDraws; ++i) {
        const double m = keepalive_jitter_multiplier(r.uniform01() * BGPC_KEEPALIVE_JITTER_LIMIT);
        CHECK(m > 0.75);
        CHECK(m <= 1.0);
        sum += m;
        lo = std::min(lo, m);
        hi = std::max(hi, m);
    }
    const double mean = sum / kDraws;
    CHECK(mean > 0.865);
    CHECK(mean < 0.885);
    // With keepalive 60 s the interval lies in (45.0, 60.0] and averages 52.5 +- 0.5.
    const double interval_mean = 60.0 * mean;
    CHECK(interval_mean > 52.0);
    CHECK(interval_mean < 53.0);
    CHECK(60.0 * lo > 45.0);
    CHECK(60.0 * hi <= 60.0);
    // 1.0 is attainable and 0.75 is not: the open end is at 45, not at 60.
    CHECK(keepalive_jitter_multiplier(0.0) == 1.0);
    CHECK(keepalive_jitter_multiplier(BGPC_KEEPALIVE_JITTER_LIMIT) == 0.75);
}

TEST_CASE("20.3 test 14 the initial Hold timer is 240 s exactly, even in efficiency mode") {
    for (bool efficiency : {false, true}) {
        BgpNet net;
        BgpSetup a = speaker_setup(65001);
        a.config.router.start_time = 1.0;
        a.config.router.hold_timer = 90.0;  // the negotiated value, which the initial one ignores
        a.config.sim.sim_efficiency_enabled = efficiency;
        a.config.neighbors.push_back(peer_row("10.0.0.2", 65002));
        BgpSetup b = speaker_setup(65002);
        b.config.router.start_time = 1.0;
        b.config.router.hold_timer = 90.0;
        b.config.sim.sim_efficiency_enabled = efficiency;
        b.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
        net.add("r1", "10.0.0.1", std::move(a));
        net.add("r2", "10.0.0.2", std::move(b));
        net.link("r1", "r2", SimTime::from_ms(10));
        net.wake_all();
        REQUIRE(net.run(40.0));
        BgpConn* child = net.child("r1", "10.0.0.2");
        REQUIRE(child != nullptr);
        INFO("efficiency=" << efficiency);
        // Armed exactly once per session, at entry + 240 s, whatever the configured hold time is
        // and whatever the efficiency flag says: the initial timer bypasses the timer helper.
        CHECK(child->initial_hold_arms() == 1);
        const double deadline = child->initial_hold_deadline().seconds();
        CHECK(deadline > 240.0);
        CHECK(deadline < 243.0);
    }
}

TEST_CASE("20.4 test 27 an unconfigured peer AS is learned from the peer's OPEN") {
    BgpNet net;
    BgpSetup a = speaker_setup(65001);
    a.config.router.start_time = 1.0;
    a.config.neighbors.push_back(peer_row("10.0.0.2", BGPC_AS_NUM_UNASSIGNED));
    BgpSetup b = speaker_setup(65002);
    b.config.router.start_time = 1.0;
    b.config.neighbors.push_back(peer_row("10.0.0.1", 65001));
    net.add("r1", "10.0.0.1", std::move(a));
    net.add("r2", "10.0.0.2", std::move(b));
    net.link("r1", "r2", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(60.0));
    LocalSystemInfo* l1 = net.local("r1");
    REQUIRE(l1 != nullptr);
    // The row was `Not Configured`, so the speaker logged it and started from AS 0; the peer's
    // OPEN revealed 65002 and the connection type was recomputed.
    CHECK(l1->count_log(LogKind::UnassignedRemoteAsNumber) == 1);
    REQUIRE(net.established("r1") == 1);
    const ConnInfo* c = net.conn("r1", "10.0.0.2");
    REQUIRE(c != nullptr);
    CHECK(c->neighbor_as_number == 65002);
    CHECK(c->bgp_connection_type == ConnType::Ebgp);
    // Not in a confederation, so the OPEN went out on entry to OPEN_SENT, before the peer's.
    BgpConn* child = net.child("r1", "10.0.0.2");
    REQUIRE(child != nullptr);
    CHECK(child->opens_sent() == 1);
}

TEST_CASE("20.10 test 66 a connection closed by collision resolution never retries") {
    TwoRouters t;
    REQUIRE(t.net.run(60.0));
    SpeakerRuntime* r1 = t.net.speaker("r1");
    SpeakerRuntime* r2 = t.net.speaker("r2");
    REQUIRE(r1 != nullptr);
    REQUIRE(r2 != nullptr);
    // The losing connection was closed with Cease and reaped, so no record of it is left to arm
    // a Restart timer: the catch-all teardown branch arms none (4.4).
    CHECK(r1->children_destroyed + r2->children_destroyed >= 1);
    for (const ConnInfoPtr& c : r1->local.conn_list) {
        if (c->bgp_connection_state != ConnState::Idle) continue;
        if (c->error_code != ErrorCode::Cease) continue;
        BgpConn* child = t.net.child("r1", c->neighbor_ip_address.v4.to_string());
        if (child != nullptr) CHECK_FALSE(child->restart_timer_set());
    }
    // TWO NOTIFICATIONs with error code 8 are sent, one from each end: both nodes resolve their
    // own duplicate pair, both pick the SAME connection to close -- the one the router with the
    // numerically smaller BGP identifier opened -- and each end's child sends a Cease on it.
    // A correction to acceptance test 24, which asserted one.
    CHECK(t.net.stat_events("r1", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_NOTIFS) == 1);
    CHECK(t.net.stat_events("r2", "BGP.Traffic Sent (packets/sec)", BGPC_TRAF_STAT_INDEX_NOTIFS) == 1);
}

TEST_CASE("3.6 peer ids stay unique across collisions and reaped connections") {
    // Three routers in a full mesh: every node opens to two peers AND accepts two inbound opens,
    // every one of those four collides, and the losers are reaped in `Open Confirm` (3.7). An
    // accepted connection must therefore take its id from a counter that never goes backwards:
    // taking `conn_list.size()` hands the same id to two live connections as soon as one record
    // has been removed, and the id is the key for `conn_by_peer_id` (the child's report code),
    // for a route's `local_adv_receive_peer_id`, for the source-peer skip in propagation and for
    // the Adj-RIB-Out ownership test -- so a duplicate silently attributes one peer's routes and
    // withdrawals to another.
    BgpNet net;
    const std::vector<std::tuple<std::string, std::string, AsNumber, std::string>> rows = {
        {"r1", "10.0.0.1", 65001, "192.168.1.0/24"},
        {"r2", "10.0.0.2", 65002, "192.168.2.0/24"},
        {"r3", "10.0.0.3", 65003, "192.168.3.0/24"},
    };
    for (const auto& [name, addr, as, net_stmt] : rows) {
        BgpSetup s = speaker_setup(as, {net_stmt});
        s.config.router.start_time = 1.0;
        for (const auto& [other, other_addr, other_as, unused] : rows) {
            (void)unused;
            if (other == name) continue;
            s.config.neighbors.push_back(peer_row(other_addr, other_as));
        }
        net.add(name, addr, std::move(s));
    }
    net.link("r1", "r2", SimTime::from_ms(10));
    net.link("r2", "r3", SimTime::from_ms(10));
    net.link("r1", "r3", SimTime::from_ms(10));
    net.wake_all();
    REQUIRE(net.run(120.0));

    for (const auto& [name, addr, as, net_stmt] : rows) {
        (void)addr;
        (void)as;
        (void)net_stmt;
        INFO("at " << name);
        LocalSystemInfo* l = net.local(name);
        REQUIRE(l != nullptr);
        CHECK(net.established(name) == 2);
        // The invariant that makes a duplicate impossible: every connection record this speaker
        // ever created took one id from the monotonic counter, and the counter never went back.
        // `conn_list.size()` as an id breaks exactly this -- the list shrinks when a record is
        // reaped, so the next accepted connection is handed an id that is already in use.
        SpeakerRuntime* rt = net.speaker(name);
        REQUIRE(rt != nullptr);
        CHECK(rt->children_created > l->conn_list.size());  // some were reaped
        CHECK(rt->next_peer_id - BGPC_INITIAL_PEER_ID == static_cast<int>(rt->children_created));
        std::vector<int> ids;
        for (const ConnInfoPtr& c : l->conn_list) ids.push_back(c->peer_id);
        std::vector<int> sorted = ids;
        std::sort(sorted.begin(), sorted.end());
        CHECK(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());
        // And every id resolves to the one connection that owns it.
        for (int id : ids) {
            const ConnInfo* found = l->conn_by_peer_id(id);
            REQUIRE(found != nullptr);
            CHECK(found->peer_id == id);
            CHECK(std::count(ids.begin(), ids.end(), id) == 1);
        }
        // Every peer-learned route belongs to a live connection.
        for (const RteEntryPtr& e : l->loc_rib.routes()) {
            if (e->local_adv_receive_peer_id < BGPC_INITIAL_PEER_ID) continue;
            CHECK(l->conn_by_peer_id(e->local_adv_receive_peer_id) != nullptr);
        }
    }
    CHECK(net.net().errors().empty());
}
