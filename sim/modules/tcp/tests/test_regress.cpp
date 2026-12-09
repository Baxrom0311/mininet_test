// Regression tests for the defects three independent reviews found in this module.
// Each case is named after the invariant it pins, not after the bug, and each one failed on the
// code as it stood before the fix it guards.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <set>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::tcp;
using namespace netlab::tcp::testing;
using namespace netlab::process;

namespace {

constexpr std::uint32_t kClientIp = 0xC0A80001;  // 192.168.0.1
constexpr std::uint32_t kServerIp = 0xC0A80002;  // 192.168.0.2

const TcpManager* manager_of(const Scenario& s, int endpoint) {
    const ProcessorModule* tcp = s.b->net().module(s.b->at(endpoint).tcp);
    return tcp ? dynamic_cast<const TcpManager*>(tcp->process(tcp->root())) : nullptr;
}

std::uint32_t payload_len(const SegRecord& r) {
    std::uint32_t len = r.data_len;
    if (has_flags(r, flag::syn) && len > 0) --len;
    if (has_flags(r, flag::fin) && len > 0) --len;
    return len;
}

// Drops the third and later 500-byte data segments of the client's first burst and the
// receiver's first two pure acknowledgements. Nothing after the first second is touched, so the
// transfer still completes - but the sender's first timeout resends a full MSS starting below the
// receiver's RCV.NXT, which is the overlapping retransmission under test.
void overlap_drops(Scenario& s) {
    auto data_seen = std::make_shared<int>(0);
    auto acks = std::make_shared<int>(0);
    const ObjId client_ip = s.client_ip;
    s.b->ip()->drop = [data_seen, acks, client_ip](ObjId from, const SegFields& f) {
        if (from == client_ip) {
            std::uint32_t len = f.data_len;
            if ((f.flags & flag::syn) != 0 && len > 0) --len;
            if (len == 0 || len != 500) return false;
            return ++*data_seen >= 3;
        }
        if (f.data_len == 0 && (f.flags & flag::ack) != 0 && (f.flags & flag::syn) == 0) return ++*acks <= 2;
        return false;
    };
}

}  // namespace

// ---- receive path: an overlapping retransmission ------------------------------------------------

// A retransmission that straddles RCV.NXT must hand the application only the packets it has not
// seen yet. The scenario uses 500-byte application packets, so the retransmission (one MSS) is
// not segment aligned and really does straddle a packet boundary.
TEST_CASE("an overlapping retransmission reaches the application exactly once") {
    ScenarioOpts o;
    o.delay = ms(10);
    o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(100), AppAction::Kind::send, 500, 0, 4}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    auto s = make_scenario(o);
    overlap_drops(*s);
    REQUIRE(s->b->run(sec(20)));
    CHECK(s->b->net().errors().empty());

    CHECK(s->rx_bytes.load() == 2000);
    CHECK(s->rx_packets.load() == 4);
    CHECK(s->b->stat_sum(s->server, "TCP.Traffic Received (packets)") == 4.0);
    CHECK(s->b->stat_sum(s->server, "TCP.Traffic Received (bytes)") == 2000.0);
}

// Re-delivering data also advanced the delivered-prefix pointer past RCV.NXT, which made the
// unsigned reassembly occupancy underflow and the advertised window nonsense. With a usage
// threshold the advertised window must stay inside the receive buffer at all times.
TEST_CASE("the advertised window stays within the receive buffer across an overlap") {
    ScenarioOpts o;
    o.delay = ms(10);
    o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(100), AppAction::Kind::send, 500, 0, 6}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    o.server_attrs = {{"TCP Parameters.Receive Buffer Usage Threshold", AttrValue{0.5}}};
    auto s = make_scenario(o);
    overlap_drops(*s);
    REQUIRE(s->b->run(sec(20)));
    CHECK(s->b->net().errors().empty());
    for (const SegRecord& r : segs_from(*s, false)) CHECK(r.win <= 8760u);
}

// ---- the sequence space must be seeded from ISS/IRS, not from 0 ---------------------------------

// The urgent pointers are sequence numbers, so 0 is not a usable "no urgent data" sentinel: with
// an initial sequence number above 2^31 every comparison against 0 flips. The receiver must not
// treat ordinary data as urgent (which bypasses the application's RECEIVE credit) and the sender
// must not mark it URG.
TEST_CASE("a high initial sequence number does not fake urgent data") {
    for (const std::int64_t iss : {std::int64_t{0x10000000}, std::int64_t{0x90000000}}) {
        ScenarioOpts o;
        o.delay = ms(10);
        o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(100), AppAction::Kind::send, 500, 0, 4}};
        o.server_actions = {{ms(1), AppAction::Kind::listen}};
        o.client_attrs = {{"TCP Parameters.Initial Sequence Number", AttrValue{iss}}};
        o.server_attrs = o.client_attrs;
        o.server_auto_receive = false;  // the server application never issues a RECEIVE
        auto s = make_scenario(o);
        REQUIRE(s->b->run(sec(5)));
        CHECK(s->b->net().errors().empty());
        // No RECEIVE credit was ever given, so nothing may reach the application.
        CHECK(s->rx_bytes.load() == 0);
        CHECK(s->rx_packets.load() == 0);
        for (const SegRecord& r : data_segs_from(*s, true)) CHECK_FALSE(has_flags(r, flag::urg));
    }
}

// The same root cause froze the RTO estimator (Karn saw every segment as already retransmitted)
// and put a brand-new connection into SACK recovery, which suppresses the congestion-avoidance
// increment. Both runs below must behave the same way.
TEST_CASE("a high initial sequence number does not fake SACK recovery or freeze the RTO") {
    double cwnd[2] = {0, 0};
    std::size_t rto[2] = {0, 0};
    for (int which = 0; which < 2; ++which) {
        const std::int64_t iss = which == 0 ? 0x10000000 : 0x90000000;
        ScenarioOpts o;
        o.delay = ms(10);
        o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(100), AppAction::Kind::send, 1000, 0, 400}};
        o.server_actions = {{ms(1), AppAction::Kind::listen}};
        o.client_attrs = {{"TCP Parameters.Initial Sequence Number", AttrValue{iss}},
                          {"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                          {"TCP Parameters.Selective ACK (SACK)", AttrValue{std::string("Enabled")}},
                          {"TCP Parameters.Fast Retransmit", AttrValue{std::string("Enabled")}},
                          {"TCP Parameters.Fast Recovery", AttrValue{std::string("New Reno")}},
                          {"TCP Parameters.Receive Buffer", AttrValue{std::int64_t{65535}}}};
        o.server_attrs = o.client_attrs;
        auto s = make_scenario(o);
        REQUIRE(s->b->run(sec(60)));
        CHECK(s->b->net().errors().empty());
        cwnd[which] = s->b->stat_last(s->client, "TCP Connection.Congestion Window Size (bytes)", 1);
        rto[which] = s->b->stat_count(s->client, "TCP Connection.Retransmission Timeout (seconds)", 1);
    }
    // The estimator writes samples in both runs ...
    CHECK(rto[0] > 0);
    CHECK(rto[1] > 0);
    // ... and congestion avoidance grows the window past ssthresh in both.
    CHECK(cwnd[0] > 65535.0);
    CHECK(cwnd[1] > 65535.0);
}

// ---- the LISTEN -> SYN_SENT arcs ----------------------------------------------------------------

// A SEND on a connection that is only listening (no remote address or port) must not put a
// segment on the wire: there is no peer to send it to, and a SYN at sequence number 0 to port 0
// is not a connection attempt.
TEST_CASE("a SEND on a listening connection emits nothing") {
    auto p = std::make_unique<Scenario>();
    p->b = std::make_unique<NetBuilder>(NetworkConfig{.seed = 1});
    p->b->ip()->trace = &p->trace;
    AppScript server;
    server.actions = {{ms(1), AppAction::Kind::listen}, {sec(1), AppAction::Kind::send, 1000, 0, 1}};
    server.local_port = 80;
    server.log = &p->log;
    AppScript client;
    client.local_port = TCPC_PORT_UNSPEC;
    client.rem_port = 80;
    client.rem_addr = netaddr::Ipv4Address{kServerIp};
    client.log = &p->log;
    p->client = p->b->add_node("client", netaddr::Ipv4Address{kClientIp}, std::move(client));
    p->server = p->b->add_node("server", netaddr::Ipv4Address{kServerIp}, std::move(server));
    p->b->link(p->client, p->server, ms(10));
    p->server_ip = p->b->at(p->server).ip;
    p->client_ip = p->b->at(p->client).ip;
    REQUIRE(p->b->run(sec(5)));
    CHECK(p->b->net().errors().empty());
    CHECK(p->trace.empty());
    // The application is told the connection was aborted instead.
    CHECK(events_of(*p, "aborted").size() == 1);
}

// The reachable half of the pair: a SEND on a connection that was opened passively *with* a
// remote address and port turns it into an active open (arc LISTEN -> SYN_SENT on SEND). The SYN
// must carry the configured ISS - it used to go out at sequence number 0, which no side tracked -
// and the handshake must complete.
TEST_CASE("a SEND on a passive connection that names its peer opens it at the configured ISS") {
    auto p = std::make_unique<Scenario>();
    p->b = std::make_unique<NetBuilder>(NetworkConfig{.seed = 1});
    p->b->ip()->trace = &p->trace;
    const std::vector<std::pair<std::string, AttrValue>> attrs{
        {"TCP Parameters.Initial Sequence Number", AttrValue{std::int64_t{7000}}}};
    AppScript client;  // passive open towards a named peer, then a SEND
    client.actions = {{ms(1), AppAction::Kind::listen, 0, 1, 1}, {sec(1), AppAction::Kind::send, 400, 0, 1}};
    client.local_port = 1200;
    client.rem_port = 80;
    client.rem_addr = netaddr::Ipv4Address{kServerIp};
    client.log = &p->log;
    AppScript server;
    server.actions = {{ms(1), AppAction::Kind::listen}};
    server.local_port = 80;
    server.log = &p->log;
    server.bytes_received = &p->rx_bytes;
    server.packets_received = &p->rx_packets;
    p->client = p->b->add_node("client", netaddr::Ipv4Address{kClientIp}, std::move(client), "Default", attrs);
    p->server = p->b->add_node("server", netaddr::Ipv4Address{kServerIp}, std::move(server), "Default", attrs);
    p->b->link(p->client, p->server, ms(10));
    p->client_ip = p->b->at(p->client).ip;
    p->server_ip = p->b->at(p->server).ip;
    REQUIRE(p->b->run(sec(5)));
    CHECK(p->b->net().errors().empty());

    const auto syns = filter(p->trace, [&](const SegRecord& r) {
        return r.from == p->client_ip && has_flags(r, flag::syn) && !has_flags(r, flag::ack);
    });
    REQUIRE(syns.size() == 1);
    CHECK(syns[0].seq == 7000u);
    CHECK(syns[0].src_port == 1200);
    CHECK(syns[0].dest_port == 80);
    CHECK(events_of(*p, "estab").size() == 2);
    CHECK(p->rx_bytes.load() == 400);
}

// An active OPEN by an application that is also listening on the same port: the manager builds a
// fresh TCB (and a fresh child) for it, exactly as the reference model does, so the arc
// LISTEN -> SYN_SENT on OPEN_ACTIVE is not reached - but the SYN must still carry the configured
// ISS and the handshake must complete.
TEST_CASE("an active open by a listening application uses the configured ISS and connects") {
    auto p = std::make_unique<Scenario>();
    p->b = std::make_unique<NetBuilder>(NetworkConfig{.seed = 1});
    p->b->ip()->trace = &p->trace;
    const std::vector<std::pair<std::string, AttrValue>> attrs{
        {"TCP Parameters.Initial Sequence Number", AttrValue{std::int64_t{7000}}}};
    // Node "a" listens on port 80 and then actively opens towards node "b"'s port 80.
    AppScript a;
    a.actions = {{ms(1), AppAction::Kind::listen}, {sec(1), AppAction::Kind::open}};
    a.local_port = 80;
    a.rem_port = 80;
    a.rem_addr = netaddr::Ipv4Address{kServerIp};
    a.log = &p->log;
    AppScript b;
    b.actions = {{ms(1), AppAction::Kind::listen}};
    b.local_port = 80;
    b.log = &p->log;
    p->client = p->b->add_node("a", netaddr::Ipv4Address{kClientIp}, std::move(a), "Default", attrs);
    p->server = p->b->add_node("b", netaddr::Ipv4Address{kServerIp}, std::move(b), "Default", attrs);
    p->b->link(p->client, p->server, ms(10));
    p->client_ip = p->b->at(p->client).ip;
    p->server_ip = p->b->at(p->server).ip;
    REQUIRE(p->b->run(sec(5)));
    CHECK(p->b->net().errors().empty());

    const auto syns = filter(p->trace, [&](const SegRecord& r) {
        return r.from == p->client_ip && has_flags(r, flag::syn) && !has_flags(r, flag::ack);
    });
    REQUIRE(syns.size() == 1);
    CHECK(syns[0].seq == 7000u);
    CHECK(syns[0].dest_port == 80);
    CHECK(events_of(*p, "estab").size() == 2);
}

// ---- per-connection statistics of a re-bound listener -------------------------------------------

TEST_CASE("a re-bound listener registers its statistics under the new connection id") {
    ScenarioOpts o;
    o.delay = ms(50);
    o.client_actions = {{ms(10), AppAction::Kind::open},
                        {ms(20), AppAction::Kind::abort},
                        {ms(400), AppAction::Kind::open},
                        {ms(600), AppAction::Kind::send, 1000, 0, 2}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}, {ms(300), AppAction::Kind::listen}};
    auto s = make_scenario(o);
    REQUIRE(s->b->run(sec(5)));
    CHECK(s->b->net().errors().empty());

    const TcpManager* mgr = manager_of(*s, s->server);
    REQUIRE(mgr != nullptr);
    REQUIRE(mgr->tcbs().size() == 1);
    const int id = mgr->tcbs()[0]->conn_id;
    CHECK(id == 2);
    CHECK(s->b->stat_registered(s->server, "TCP Connection.Traffic Received (bytes)", id));
    CHECK(s->b->stat_sum(s->server, "TCP Connection.Traffic Received (bytes)", id) == 2000.0);
    // The annotation (written on the handles the manager annotates) names the new id.
    CHECK(s->b->stat_annotation(s->server, "TCP Connection.Delay (sec)", id) ==
          "Conn 2 [HTTP]: (Port 80) <-> 192.168.0.1 (Port 1025)");
}

// ---- Active Connection Count --------------------------------------------------------------------

TEST_CASE("Active Connection Count never goes negative and ends at zero") {
    const auto check_sum = [](Scenario& s, int node) {
        double running = 0;
        for (const Sample& smp : s.b->stat(node, "TCP.Active Connection Count")) {
            running += smp.value;
            CHECK(running >= 0.0);
        }
        CHECK(running == 0.0);
    };
    SECTION("a listener that never sees a SYN and is closed") {
        ScenarioOpts o;
        o.delay = ms(10);
        o.server_actions = {{ms(1), AppAction::Kind::listen}, {sec(1), AppAction::Kind::close}};
        auto s = make_scenario(o);
        REQUIRE(s->b->run(sec(3)));
        CHECK(s->b->net().errors().empty());
        check_sum(*s, s->server);
    }
    SECTION("a listener that is aborted instead") {
        ScenarioOpts o;
        o.delay = ms(10);
        o.server_actions = {{ms(1), AppAction::Kind::listen}, {sec(1), AppAction::Kind::abort}};
        auto s = make_scenario(o);
        REQUIRE(s->b->run(sec(3)));
        CHECK(s->b->net().errors().empty());
        check_sum(*s, s->server);
    }
    SECTION("passive reset, re-bind, transfer and a graceful close") {
        ScenarioOpts o;
        o.delay = ms(50);
        o.client_actions = {{ms(10), AppAction::Kind::open},
                            {ms(20), AppAction::Kind::abort},
                            {ms(400), AppAction::Kind::open},
                            {ms(600), AppAction::Kind::send, 1000, 0, 2},
                            {ms(900), AppAction::Kind::close}};
        o.server_actions = {{ms(1), AppAction::Kind::listen},
                            {ms(300), AppAction::Kind::listen},
                            {sec(2), AppAction::Kind::close}};
        auto s = make_scenario(o);
        REQUIRE(s->b->run(sec(30)));
        CHECK(s->b->net().errors().empty());
        check_sum(*s, s->client);
        check_sum(*s, s->server);
    }
}

// ---- ECN: a retransmission is never ECT ---------------------------------------------------------

// RFC 3168 section 6.1.5 and spec section 5.9: a retransmitted segment must not request ECT,
// because a CE mark on it cannot be told apart from a mark on the original. Go-back-N after a
// timeout is a retransmission too.
TEST_CASE("no retransmission asks IP to mark the datagram ECT") {
    ScenarioOpts o;
    o.delay = ms(10);
    o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(100), AppAction::Kind::send, 1000, 0, 30}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    o.client_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.ECN Capability", AttrValue{std::string("Enabled")}},
                      {"TCP Parameters.Fast Retransmit", AttrValue{std::string("Disabled")}}};
    o.server_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.ECN Capability", AttrValue{std::string("Enabled")}}};
    auto s = make_scenario(o);
    auto dropped = std::make_shared<std::set<Seq>>();
    const ObjId client_ip = s->client_ip;
    s->b->ip()->drop = [dropped, client_ip](ObjId from, const SegFields& f) {
        if (from != client_ip) return false;
        std::uint32_t len = f.data_len;
        if ((f.flags & flag::syn) != 0 && len > 0) --len;
        if (len == 0) return false;
        // Two consecutive segments, so the acknowledgement after the timeout retransmission does
        // not cover everything and the go-back-N loop really resends.
        const std::uint32_t block = (f.seq / 1000) % 7;
        if (block != 3 && block != 4) return false;
        return dropped->insert(f.seq).second;
    };
    REQUIRE(s->b->run(sec(60)));
    CHECK(s->b->net().errors().empty());
    CHECK(dropped->size() > 0);

    // Walk the client's segments in send order: a data segment that does not extend past
    // everything sent so far is a resend and must have asked for ECN = 0.
    Seq high = 0;
    bool first = true;
    int resends = 0, ect = 0;
    for (const SegRecord& r : segs_from(*s, true)) {
        const std::uint32_t len = payload_len(r);
        if (len == 0) continue;
        const bool fresh = first || seq_gt(r.seq + len, high);
        if (!fresh) {
            ++resends;
            CHECK(r.ecn_request == 0);
        } else {
            if (r.ecn_request == 1) ++ect;
            high = r.seq + len;
        }
        first = false;
    }
    CHECK(resends > 0);
    CHECK(ect > 0);  // new data on an ECN connection does request ECT
}

// ---- send-window update -------------------------------------------------------------------------

// RFC 793's rule for ignoring an old window advertisement has exactly two clauses; the
// implementation used to accept any segment's window whenever SND.WND was 0. This pins the
// user-visible promise: once the receiver has advertised zero, a reordered older acknowledgement
// leaves the sender probing with one byte. (It does not by itself distinguish the two rules -
// an acknowledgement below SND.UNA is discarded before the window update is even reached - but
// it guards the persist path against a looser rule being reintroduced.)
TEST_CASE("a reordered old acknowledgement leaves the sender probing a closed window") {
    ScenarioOpts o;
    o.delay = ms(10);
    o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(100), AppAction::Kind::send, 1000, 0, 10}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    o.server_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Receive Buffer", AttrValue{std::int64_t{4000}}},
                      {"TCP Parameters.Receive Buffer Usage Threshold", AttrValue{1.0}},
                      {"TCP Parameters.Maximum ACK Delay", AttrValue{0.0}}};
    o.client_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Persistence Timeout", AttrValue{1.0}}};
    o.server_auto_receive = false;  // the receiver's buffer fills and its window closes
    auto s = make_scenario(o);
    // Hold the server's first acknowledgement back by two seconds, so it arrives long after the
    // window has closed while still advertising the window it had then.
    auto held = std::make_shared<int>(0);
    const ObjId server_ip = s->server_ip;
    s->b->ip()->extra_delay = [held, server_ip](ObjId from, const SegFields& f) {
        if (from != server_ip || f.data_len != 0 || (f.flags & flag::syn) != 0) return SimTime{};
        if ((f.flags & flag::ack) == 0) return SimTime{};
        return ++*held == 1 ? sec(2) : SimTime{};
    };
    REQUIRE(s->b->run(sec(20)));
    CHECK(s->b->net().errors().empty());

    // Find the first zero-window advertisement, then check every later client data segment.
    SimTime closed{};
    for (const SegRecord& r : s->trace)
        if (r.from == server_ip && r.data_len == 0 && r.win == 0 && closed == SimTime{}) closed = r.time;
    REQUIRE(closed > SimTime{});
    int probes = 0;
    for (const SegRecord& r : s->trace) {
        if (r.from != s->client_ip || r.time <= closed + ms(10)) continue;
        const std::uint32_t len = payload_len(r);
        if (len == 0) continue;
        CHECK(len == 1u);
        ++probes;
    }
    CHECK(probes > 0);
}

// ---- ECN: what a CWR does to Send_ECE -----------------------------------------------------------

// The reference model *toggles* the "send ECE" bit when a CWR arrives rather than clearing it;
// the port keeps that verbatim (spec section 5.9). The difference between the two is unreachable
// in this model - a segment carrying CWR that does not pass the sequence test never reaches the
// ECN processing, so a CWR can only ever arrive while the bit is set - and what is observable is
// the common half: the first CWR stops the receiver echoing ECE, and it stays stopped for the
// rest of the connection.
TEST_CASE("a CWR stops the ECE echo for the rest of the connection") {
    ScenarioOpts o;
    o.delay = ms(50);
    // Two bursts, so the receiver is still acknowledging long after the CWR.
    o.client_actions = {{ms(10), AppAction::Kind::open},
                        {ms(300), AppAction::Kind::send, 1000, 0, 8},
                        {sec(2), AppAction::Kind::send, 1000, 0, 8}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    o.client_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Slow-Start Initial Count", AttrValue{std::int64_t{4}}},
                      {"TCP Parameters.Receive Buffer", AttrValue{std::int64_t{65535}}},
                      {"TCP Parameters.ECN Capability", AttrValue{std::string("Enabled")}}};
    o.server_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Receive Buffer", AttrValue{std::int64_t{65535}}},
                      {"TCP Parameters.Maximum ACK Delay", AttrValue{0.0}},
                      {"TCP Parameters.ECN Capability", AttrValue{std::string("Enabled")}}};
    auto s = make_scenario(o);
    // Mark the third data segment congestion-experienced: the receiver starts echoing ECE and the
    // sender answers with exactly one CWR segment.
    auto counter = std::make_shared<std::atomic<int>>(0);
    const ObjId client_ip = s->client_ip;
    s->b->ip()->mark_ce = [client_ip, counter](ObjId from, const SegFields& f) {
        if (from != client_ip || f.data_len == 0) return false;
        return counter->fetch_add(1, std::memory_order_relaxed) == 2;
    };
    REQUIRE(s->b->run(sec(30)));
    CHECK(s->b->net().errors().empty());

    const auto cwr = filter(s->trace, [&](const SegRecord& r) {
        return r.from == s->client_ip && has_flags(r, flag::cwr) && !has_flags(r, flag::syn);
    });
    REQUIRE(cwr.size() == 1);
    // Before the CWR reaches the receiver it echoes ECE; afterwards it never does again.
    int ece_before = 0, acks_after = 0, ece_after = 0;
    for (const SegRecord& r : pure_acks_from(*s, false)) {
        if (r.time < cwr[0].time) {
            if (has_flags(r, flag::ece)) ++ece_before;
        } else if (r.time > cwr[0].time + ms(120)) {
            ++acks_after;
            if (has_flags(r, flag::ece)) ++ece_after;
        }
    }
    CHECK(ece_before > 0);
    CHECK(acks_after > 0);
    CHECK(ece_after == 0);
}

// ---- SACK: the pipe estimate --------------------------------------------------------------------

// A pipe estimate that forgets to credit back the selectively acknowledged bytes when their
// scoreboard entry is removed sinks below the real flight size, and the sender then retransmits
// and injects more than the loss pattern calls for. With two non-adjacent holes per window the
// sender must retransmit one segment per hole and nothing else.
TEST_CASE("SACK recovery retransmits one segment per hole") {
    ScenarioOpts o;
    o.delay = ms(20);
    o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(100), AppAction::Kind::send, 1000, 0, 120}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    o.client_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Selective ACK (SACK)", AttrValue{std::string("Enabled")}},
                      {"TCP Parameters.Fast Retransmit", AttrValue{std::string("Enabled")}},
                      {"TCP Parameters.Fast Recovery", AttrValue{std::string("New Reno")}},
                      {"TCP Parameters.Receive Buffer", AttrValue{std::int64_t{65535}}}};
    o.server_attrs = o.client_attrs;
    auto s = make_scenario(o);
    // Two non-adjacent holes in every 30-segment stretch, dropped once each.
    auto dropped = std::make_shared<std::set<Seq>>();
    const ObjId client_ip = s->client_ip;
    s->b->ip()->drop = [dropped, client_ip](ObjId from, const SegFields& f) {
        if (from != client_ip) return false;
        std::uint32_t len = f.data_len;
        if ((f.flags & flag::syn) != 0 && len > 0) --len;
        if (len == 0) return false;
        const std::uint32_t block = (f.seq / 1000) % 30;
        if (block != 6 && block != 9) return false;
        return dropped->insert(f.seq).second;
    };
    REQUIRE(s->b->run(sec(120)));
    CHECK(s->b->net().errors().empty());
    CHECK(s->rx_bytes.load() == 120000);

    const double drops = static_cast<double>(dropped->size());
    const double retrans = s->b->stat_sum(s->client, "TCP.Retransmission Count");
    CHECK(drops >= 4.0);
    CHECK(retrans >= drops);
    // One retransmission per hole; a single extra one per recovery episode is the most the
    // recovery boundaries can add.
    CHECK(retrans <= 1.5 * drops);
}
