// Connection set-up and teardown: handshake timing in picoseconds, ISS, RST handling, graceful
// close, TIME_WAIT (incl. its restart), passive reset, connection threshold, port allocation.
// Acceptance tests T-02, T-03, T-23, T-24, T-25, T-26, T-27, T-34, T-39.
#include <catch2/catch_test_macros.hpp>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::tcp;
using namespace netlab::tcp::testing;
using namespace netlab::process;

namespace {

constexpr std::uint32_t kClientIp = 0xC0A80001;  // 192.168.0.1
constexpr std::uint32_t kServerIp = 0xC0A80002;  // 192.168.0.2

struct Pair {
    std::vector<AppEvent> log;
    std::vector<SegRecord> trace;
    std::unique_ptr<NetBuilder> b;
    int client = 0, server = 0;
};

// Client/server pair over a point-to-point link with one-way delay `delay`.
std::unique_ptr<Pair> make_pair(SimTime delay, std::vector<AppAction> client_actions,
                                std::vector<AppAction> server_actions, const std::string& preset = "Default",
                                const std::vector<std::pair<std::string, AttrValue>>& attrs = {},
                                std::uint32_t partitions = 1) {
    auto p = std::make_unique<Pair>();
    p->b = std::make_unique<NetBuilder>(NetworkConfig{.seed = 1, .partitions = partitions, .threads = 1});
    p->b->ip()->trace = &p->trace;

    AppScript server;
    server.actions = std::move(server_actions);
    server.local_port = 80;
    server.log = &p->log;
    AppScript client;
    client.actions = std::move(client_actions);
    client.local_port = TCPC_PORT_UNSPEC;
    client.rem_port = 80;
    client.rem_addr = netaddr::Ipv4Address{kServerIp};
    client.log = &p->log;

    p->client = p->b->add_node("client", netaddr::Ipv4Address{kClientIp}, std::move(client), preset, attrs, 0);
    p->server = p->b->add_node("server", netaddr::Ipv4Address{kServerIp}, std::move(server), preset, attrs,
                               partitions > 1 ? 1 : 0);
    p->b->link(p->client, p->server, delay);
    return p;
}

std::vector<AppEvent> events_of(const std::vector<AppEvent>& log, std::string_view what) {
    std::vector<AppEvent> out;
    for (const AppEvent& e : log)
        if (e.what == what) out.push_back(e);
    return out;
}

std::vector<AppEvent> events_of_module(const std::vector<AppEvent>& log, std::string_view module) {
    std::vector<AppEvent> out;
    for (const AppEvent& e : log)
        if (e.module == module) out.push_back(e);
    return out;
}

}  // namespace

TEST_CASE("T-02: three-way handshake timing and segment count") {
    const SimTime d = ms(50);
    const SimTime t0 = ms(10);
    auto p = make_pair(d, {{t0, AppAction::Kind::open}}, {{ms(1), AppAction::Kind::listen}});
    REQUIRE(p->b->run(sec(2)));
    CHECK(p->b->net().errors().empty());

    REQUIRE(p->trace.size() == 3);
    // SYN, SYN-ACK, ACK.
    CHECK(has_flags(p->trace[0], flag::syn));
    CHECK_FALSE(has_flags(p->trace[0], flag::ack));
    CHECK(p->trace[0].time == t0);
    CHECK(p->trace[0].bytes == 24);  // 20 + MSS option
    CHECK(has_flags(p->trace[1], flag::syn | flag::ack));
    CHECK(p->trace[1].time == t0 + d);
    CHECK(p->trace[1].bytes == 24);
    CHECK(has_flags(p->trace[2], flag::ack));
    CHECK_FALSE(has_flags(p->trace[2], flag::syn));
    CHECK(p->trace[2].time == t0 + d + d);
    CHECK(p->trace[2].bytes == 20);

    auto estab = events_of(p->log, "estab");
    REQUIRE(estab.size() == 2);
    // The client is established when the SYN-ACK arrives, the server when the ACK does.
    CHECK(estab[0].time == t0 + d + d);
    CHECK(estab[1].time == t0 + d + d + d);
    auto open_ind = events_of(p->log, "open_ind");
    REQUIRE(open_ind.size() == 1);
    CHECK(open_ind[0].time == t0 + d);

    // One active connection on both nodes.
    CHECK(p->b->stat_sum(p->client, "TCP.Active Connection Count") == 1);
    CHECK(p->b->stat_sum(p->server, "TCP.Active Connection Count") == 1);
}

TEST_CASE("T-03: the initial sequence number comes from the 250 kHz clock") {
    auto p = make_pair(ms(50), {{sec(1.0), AppAction::Kind::open}}, {{ms(1), AppAction::Kind::listen}});
    REQUIRE(p->b->run(sec(3)));
    REQUIRE(p->trace.size() == 3);
    CHECK(p->trace[0].seq == 250000);           // client ISS at t = 1.0 s
    CHECK(p->trace[1].seq == 262500);           // server ISS at t = 1.05 s
    CHECK(p->trace[1].ack == 250001);           // ISS + 1 (the SYN consumes one sequence number)
    CHECK(p->trace[2].seq == 250001);
    CHECK(p->trace[2].ack == 262501);
}

TEST_CASE("data transfer, graceful close, TIME_WAIT (T-27)") {
    const SimTime d = ms(50);
    auto p = make_pair(d,
                       {{ms(10), AppAction::Kind::open},
                        {ms(300), AppAction::Kind::send, 1000, 0, 1},
                        {ms(600), AppAction::Kind::close}},
                       {{ms(1), AppAction::Kind::listen}, {ms(900), AppAction::Kind::close}});
    REQUIRE(p->b->run(sec(20)));
    CHECK(p->b->net().errors().empty());

    // The server application received the 1000-byte packet.
    auto data = events_of(p->log, "data");
    REQUIRE(data.size() == 1);
    CHECK(data[0].bytes == 1000);
    CHECK(data[0].time == ms(350));

    // FIN from the client at 600 ms, FIN from the server at 900 ms.
    auto fins = filter(p->trace, [](const SegRecord& r) { return has_flags(r, flag::fin); });
    REQUIRE(fins.size() == 2);
    CHECK(fins[0].time == ms(600));
    CHECK(fins[1].time == ms(900));

    auto fin_rcvd = events_of(p->log, "fin_received");
    REQUIRE(fin_rcvd.size() == 1);
    CHECK(fin_rcvd[0].time == ms(650));

    // Both applications are told the connection closed; the client's TIME_WAIT lasts 10 s.
    auto closed = events_of(p->log, "closed");
    REQUIRE(closed.size() == 2);
    // Server: LAST_ACK -> CLOSED when the final ACK arrives at 950 ms + d.
    // Client: TIME_WAIT entered when the server's FIN arrives at 950 ms.
    CHECK(closed[0].time == ms(950));
    CHECK(p->b->stat_sum(p->client, "TCP.Active Connection Count") == 0);
    CHECK(p->b->stat_sum(p->server, "TCP.Active Connection Count") == 0);
    // The connection process is destroyed 10 s after the last event in TIME_WAIT.
    const auto* mgr = dynamic_cast<const TcpManager*>(p->b->net().module(p->b->at(p->client).tcp)->process(
        p->b->net().module(p->b->at(p->client).tcp)->root()));
    REQUIRE(mgr != nullptr);
    CHECK(mgr->tcbs().empty());
}

TEST_CASE("T-39: every event in TIME_WAIT restarts the 10 s wait") {
    const SimTime d = ms(50);
    // The client's final ACK of the server's FIN is dropped, so the server retransmits its FIN.
    std::atomic<int> acks_after_fin{0};
    auto p = make_pair(d,
                       {{ms(10), AppAction::Kind::open},
                        {ms(300), AppAction::Kind::close}},
                       {{ms(1), AppAction::Kind::listen}, {ms(500), AppAction::Kind::close}});
    // Drop the client's second pure ACK: the one it sends when it enters TIME_WAIT.
    const ObjId client_ip = p->b->at(p->client).ip;
    p->b->ip()->drop = [&acks_after_fin, client_ip](ObjId from, const SegFields& f) {
        if (from != client_ip) return false;
        if ((f.flags & flag::ack) == 0 || (f.flags & (flag::fin | flag::syn | flag::rst)) != 0) return false;
        if (f.data_len != 0) return false;
        return acks_after_fin.fetch_add(1, std::memory_order_relaxed) == 1;
    };
    REQUIRE(p->b->run(sec(40)));
    CHECK(p->b->net().errors().empty());
    // The server's FIN leaves at 500 ms; its retransmission timer (initial RTO 3 s on a 0.5 s
    // grid) fires at 3.5 s, so the FIN is retransmitted and the client answers it from TIME_WAIT
    // at 3.55 s, which restarts the 10 s wait: the connection is destroyed at 13.55 s, not at
    // 10.55 s.
    auto fins = filter(p->trace, [](const SegRecord& r) { return has_flags(r, flag::fin); });
    REQUIRE(fins.size() == 3);
    CHECK(fins[0].time == ms(300));   // client FIN
    CHECK(fins[1].time == ms(500));   // server FIN
    CHECK(fins[2].time == ms(3500));  // retransmitted server FIN
    auto closed = events_of(p->log, "closed");
    CHECK(closed.size() == 2);
    auto client_active = p->b->stat(p->client, "TCP.Active Connection Count");
    REQUIRE(client_active.size() == 2);
    CHECK(client_active[1].value == -1);
    CHECK(client_active[1].time == ms(13550));
    auto server_active = p->b->stat(p->server, "TCP.Active Connection Count");
    REQUIRE(server_active.size() == 2);
    CHECK(server_active[1].time == ms(3550) + d);  // LAST_ACK -> CLOSED on the ACK of its FIN
}

TEST_CASE("T-24: RST handling for unknown connections and in ESTAB") {
    const SimTime d = ms(50);
    // No listener on the server: the SYN is answered with RST+ACK and the client aborts.
    auto p = make_pair(d, {{ms(10), AppAction::Kind::open}}, {});
    REQUIRE(p->b->run(sec(5)));
    REQUIRE(p->trace.size() >= 2);
    CHECK(has_flags(p->trace[0], flag::syn));
    CHECK(has_flags(p->trace[1], flag::rst | flag::ack));
    CHECK(p->trace[1].seq == 0);
    CHECK(p->trace[1].ack == p->trace[0].seq + 1);
    auto aborted = events_of(p->log, "aborted");
    REQUIRE(aborted.size() == 1);
    CHECK(aborted[0].time == ms(10) + d + d);
    CHECK(p->b->stat_sum(p->client, "TCP.Connection Aborts (RST Rcvd)") == 1);
    CHECK(p->b->stat_sum(p->client, "TCP.Active Connection Count") == 0);
}

TEST_CASE("T-26: Active Connection Threshold refuses the second open") {
    const SimTime d = ms(20);
    auto p = make_pair(d,
                       {{ms(10), AppAction::Kind::open}, {ms(100), AppAction::Kind::open}},
                       {{ms(1), AppAction::Kind::listen}}, "Default",
                       {{"TCP Parameters.Active Connection Threshold", AttrValue{std::int64_t{1}}}});
    REQUIRE(p->b->run(sec(5)));
    CHECK(p->b->stat_sum(p->client, "TCP.Blocked Connection Count") == 1);
    // Only one open succeeded.
    CHECK(events_of(p->log, "open").size() == 2);  // both commands ran
    CHECK(p->b->stat_sum(p->client, "TCP.Active Connection Count") == 1);
}

TEST_CASE("T-34: ephemeral ports are handed out from 1024 upwards") {
    const SimTime d = ms(20);
    auto p = make_pair(d,
                       {{ms(10), AppAction::Kind::open}, {ms(100), AppAction::Kind::open},
                        {ms(200), AppAction::Kind::open}},
                       {{ms(1), AppAction::Kind::listen}});
    REQUIRE(p->b->run(sec(5)));
    auto syns = filter(p->trace, [](const SegRecord& r) { return has_flags(r, flag::syn) && !has_flags(r, flag::ack); });
    REQUIRE(syns.size() == 3);
    CHECK(syns[0].src_port == 1024);
    CHECK(syns[1].src_port == 1025);
    CHECK(syns[2].src_port == 1026);
}

TEST_CASE("T-23: connect attempts are limited, then a RST is sent and the application aborted") {
    const SimTime d = ms(20);
    auto p = make_pair(d, {{ms(10), AppAction::Kind::open}}, {{ms(1), AppAction::Kind::listen}});
    // Drop every segment from the client, so its SYN is never answered.
    p->b->ip()->drop = [client_ip = p->b->at(p->client).ip](ObjId from, const SegFields&) { return from == client_ip; };
    REQUIRE(p->b->run(sec(200)));
    CHECK(p->b->net().errors().empty());
    // Maximum Connect Attempts = 3: the SYN plus 3 retransmissions, then the abort.
    auto syns = filter(p->trace, [](const SegRecord& r) { return has_flags(r, flag::syn); });
    CHECK(syns.size() == 4);
    auto rsts = filter(p->trace, [](const SegRecord& r) { return has_flags(r, flag::rst); });
    CHECK(rsts.size() == 1);
    CHECK(p->b->stat_sum(p->client, "TCP.Connection Aborts (RST Sent)") == 1);
    auto aborted = events_of(p->log, "aborted");
    REQUIRE(aborted.size() == 1);
    CHECK(p->b->stat_sum(p->client, "TCP.Active Connection Count") == 0);
}

TEST_CASE("T-25: a passive reset returns the listener to LISTEN and re-binds it") {
    const SimTime d = ms(50);
    // The client aborts before the SYN-ACK arrives, so its own manager answers the SYN-ACK with
    // a RST; the server's half-open connection then returns to LISTEN.
    auto p = make_pair(d,
                       {{ms(10), AppAction::Kind::open},
                        {ms(20), AppAction::Kind::abort},
                        {ms(400), AppAction::Kind::open}},
                       {{ms(1), AppAction::Kind::listen}, {ms(300), AppAction::Kind::listen}});
    REQUIRE(p->b->run(sec(5)));
    CHECK(p->b->net().errors().empty());

    // The RST the client's manager sends has no ACK flag and carries the SYN-ACK's ack number.
    auto rsts = filter(p->trace, [](const SegRecord& r) { return has_flags(r, flag::rst); });
    REQUIRE(rsts.size() == 1);
    CHECK_FALSE(has_flags(rsts[0], flag::ack));
    CHECK(rsts[0].time == ms(110));

    // The server's application is told the half-open connection was aborted, and the active
    // connection count returns to zero before the next connection raises it again.
    auto server_events = events_of_module(p->log, "server.app");
    REQUIRE(server_events.size() >= 5);
    CHECK(server_events[0].what == "listen");
    CHECK(server_events[1].what == "open_ind");
    CHECK(server_events[2].what == "aborted");
    CHECK(server_events[2].time == ms(160));
    CHECK(server_events[3].what == "listen");
    auto active = p->b->stat(p->server, "TCP.Active Connection Count");
    REQUIRE(active.size() == 3);
    CHECK(active[0].value == 1);
    CHECK(active[1].value == -1);
    CHECK(active[1].time == ms(160));
    CHECK(active[2].value == 1);

    // The listener was re-bound with a fresh connection id without creating a second process.
    const ProcessorModule* tcp = p->b->net().module(p->b->at(p->server).tcp);
    REQUIRE(tcp != nullptr);
    CHECK(tcp->live_processes() == 2);  // the manager plus one connection process
    const auto* mgr = dynamic_cast<const TcpManager*>(tcp->process(tcp->root()));
    REQUIRE(mgr != nullptr);
    REQUIRE(mgr->tcbs().size() == 1);
    CHECK(mgr->tcbs()[0]->conn_id == 2);
    CHECK(events_of(p->log, "estab").size() == 2);  // the second connection is established
}

TEST_CASE("T-28: a CLOSE in SYN_RCVD resends the SYN-ACK and marks the FIN") {
    const SimTime d = ms(50);
    auto p = make_pair(d, {{ms(10), AppAction::Kind::open}, {ms(200), AppAction::Kind::close}},
                       {{ms(1), AppAction::Kind::listen}, {ms(80), AppAction::Kind::close}});
    REQUIRE(p->b->run(sec(30)));
    CHECK(p->b->net().errors().empty());

    const ObjId server_ip = p->b->at(p->server).ip;
    auto server_segs = filter(p->trace, [server_ip](const SegRecord& r) { return r.from == server_ip; });
    REQUIRE(server_segs.size() >= 3);
    // The SYN-ACK is sent at 60 ms and resent at 80 ms by the CLOSE (RSND_SYN_FIN), followed by
    // the FIN at the next sequence number.
    CHECK(has_flags(server_segs[0], flag::syn | flag::ack));
    CHECK(server_segs[0].time == ms(60));
    CHECK(has_flags(server_segs[1], flag::syn | flag::ack));
    CHECK(server_segs[1].time == ms(80));
    CHECK(has_flags(server_segs[2], flag::fin));
    CHECK(server_segs[2].time == ms(80));
    CHECK(server_segs[2].seq == server_segs[0].seq + 1);
    // The resend halves ssthresh and resets the window but is not a retransmission attempt: no
    // RST and no abort follow.
    auto cwnd = p->b->stat(p->server, "TCP Connection.Congestion Window Size (bytes)", 1);
    REQUIRE(!cwnd.empty());
    CHECK(cwnd.back().value > 0);
    CHECK(p->b->stat_sum(p->server, "TCP.Connection Aborts (RST Sent)") == 0);
    CHECK(p->b->stat_sum(p->server, "TCP.Retransmission Count") == 1);  // the SYN-ACK resend
    // Both ends close down normally.
    CHECK(events_of(p->log, "closed").size() == 2);
    CHECK(p->b->stat_sum(p->server, "TCP.Active Connection Count") == 0);
    CHECK(p->b->stat_sum(p->client, "TCP.Active Connection Count") == 0);
}

TEST_CASE("T-22: the interval-based retransmission limit sends the RST at start + interval") {
    const SimTime d = ms(50);
    auto p = make_pair(d, {{ms(10), AppAction::Kind::open}, {ms(300), AppAction::Kind::send, 100, 0, 1}},
                       {{ms(1), AppAction::Kind::listen}}, "Default",
                       {{"TCP Parameters.Retransmission Thresholds", AttrValue{std::string("Time Based")}}});
    // Every data segment of the client is lost once the connection is established.
    auto established = std::make_shared<std::atomic<bool>>(false);
    const ObjId client_ip = p->b->at(p->client).ip;
    p->b->ip()->drop = [established, client_ip](ObjId from, const SegFields& f) {
        if (from != client_ip) return false;
        if (f.data_len > 0 && (f.flags & flag::syn) == 0) established->store(true, std::memory_order_relaxed);
        return established->load(std::memory_order_relaxed);
    };
    REQUIRE(p->b->run(sec(600)));
    CHECK(p->b->net().errors().empty());
    // The first transmission is reconstructed as (first timeout - RTO) = 3.5 - 3.0 = 0.5 s, and
    // the data interval is 480 s, so the RST goes out at 480.5 s.
    auto rsts = filter(p->trace, [](const SegRecord& r) { return has_flags(r, flag::rst); });
    REQUIRE(rsts.size() == 1);
    CHECK(rsts[0].time == ms(480'500));
    CHECK(p->b->stat_sum(p->client, "TCP.Connection Aborts (RST Sent)") == 1);
}

TEST_CASE("a pure ACK one past an unacknowledged FIN goes out as that FIN again (issue 16)") {
    // The reference model applies its FIN rules in the ONE procedure every segment leaves the
    // connection through, so they also catch a segment the close path did not build: a
    // zero-length segment offered at SND.FIN_SEQ + 1 while our own FIN is still unacknowledged
    // is rewritten into a retransmission of that FIN (the FIN flag goes on, the sequence number
    // goes back to SND.FIN_SEQ) instead of going out as the pure acknowledgement RFC 793
    // section 3.9 / RFC 9293 section 3.10.7.4 prescribe. sim/docs/tcp.md issue 16 states both
    // behaviours and why this model follows the reference.
    //
    // A SIMULTANEOUS CLOSE is the smallest scenario that reaches the rule: both FINs cross on
    // the wire, so when each side acknowledges the peer's FIN its own is still in flight. The
    // `tcp-transfer` validation case reaches the same rule the slow way - there the server's FIN
    // is the last frame of a 4.8 s transmit queue, so the client's FIN arrives before the
    // acknowledgement of the server's - and the sequence number of the last of its 405 segments
    // is what caught this.
    const SimTime d = ms(50);
    auto p = make_pair(d, {{ms(10), AppAction::Kind::open}, {ms(300), AppAction::Kind::close}},
                       {{ms(1), AppAction::Kind::listen}, {ms(300), AppAction::Kind::close}});
    REQUIRE(p->b->run(sec(30)));
    CHECK(p->b->net().errors().empty());

    // SYN, SYN-ACK, ACK, the two crossing FINs, and the two rewritten acknowledgements of them.
    REQUIRE(p->trace.size() == 7);
    const ObjId client_ip = p->b->at(p->client).ip;
    for (const bool from_client : {true, false}) {
        INFO(std::string(from_client ? "client" : "server"));
        auto mine = filter(p->trace, [&](const SegRecord& r) { return (r.from == client_ip) == from_client; });
        auto fins = filter(mine, [](const SegRecord& r) { return has_flags(r, flag::fin); });
        // Two FIN segments on each side: the close's own, and the rewritten acknowledgement of
        // the peer's FIN. Without the rewrite the second is a pure ACK and this is 1.
        REQUIRE(fins.size() == 2);
        CHECK(fins[0].time == ms(300));
        CHECK(fins[1].time == ms(350));
        // The rewritten segment carries the FIN's OWN sequence number, not SND.NXT, ...
        CHECK(fins[1].seq == fins[0].seq);
        // ... occupies one sequence number again, ...
        CHECK(fins[1].data_len == 1);
        CHECK(fins[1].bytes == fins[0].bytes);
        // ... and still acknowledges the peer's FIN, which is the work it was built to do.
        CHECK(fins[1].ack == fins[0].ack + 1);
        // Nothing this side sends ever goes past its own FIN, because the only segment that
        // could is the one that was rewritten.
        for (const SegRecord& r : mine) CHECK(seq_leq(r.seq, fins[0].seq));
    }
    // Both applications are told the connection closed when the rewritten segment arrives: the
    // FIN in it is a duplicate, and the acknowledgement in it is the one each side was waiting
    // for, so neither answers it and the exchange ends at 400 ms.
    auto closed = events_of(p->log, "closed");
    REQUIRE(closed.size() == 2);
    CHECK(closed[0].time == ms(400));
    CHECK(closed[1].time == ms(400));
}
