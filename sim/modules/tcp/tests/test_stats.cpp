// Statistic write points and the per-connection statistic dimension.
// Acceptance tests T-29 and T-30.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::tcp;
using namespace netlab::tcp::testing;
using namespace netlab::process;
using Catch::Matchers::WithinAbs;

TEST_CASE("T-29: statistic write points of a ten-packet transfer") {
    ScenarioOpts o;
    o.delay = ms(50);
    o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(300), AppAction::Kind::send, 1000, 0, 10}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    o.client_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Slow-Start Initial Count", AttrValue{std::int64_t{10}}}};
    o.server_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Maximum ACK Delay", AttrValue{0.0}}};
    auto s = make_scenario(o);
    REQUIRE(s->b->run(sec(5)));
    CHECK(s->b->net().errors().empty());

    // Sender: the manager counts every application packet it accepts.
    CHECK(s->b->stat_sum(s->client, "TCP.Load (packets)") == 10);
    CHECK(s->b->stat_sum(s->client, "TCP.Load (bytes)") == 10000);
    CHECK(s->b->stat_count(s->client, "TCP.Load (packets)") == 10);
    // The rate statistics write the value and an extra zero sample per event.
    CHECK(s->b->stat_count(s->client, "TCP.Load (bytes/sec)") == 20);
    CHECK(s->b->stat_sum(s->client, "TCP.Load (bytes/sec)") == 10000);
    auto rate = s->b->stat(s->client, "TCP.Load (packets/sec)");
    REQUIRE(rate.size() == 20);
    for (std::size_t i = 0; i < rate.size(); i += 2) {
        CHECK(rate[i].value == 1);
        CHECK(rate[i + 1].value == 0);
        CHECK(rate[i].time == rate[i + 1].time);
    }
    // Per-connection load of connection 1.
    CHECK(s->b->stat_sum(s->client, "TCP Connection.Load (bytes)", 1) == 10000);

    // Receiver: every delivered packet is counted once, with the end-to-end delay.
    CHECK(s->b->stat_sum(s->server, "TCP.Traffic Received (packets)") == 10);
    CHECK(s->b->stat_sum(s->server, "TCP.Traffic Received (bytes)") == 10000);
    auto delay = s->b->stat(s->server, "TCP.Delay (sec)");
    REQUIRE(delay.size() == 10);
    // The receive buffer of 8760 bytes only admits eight 1000-byte segments per round trip, so
    // eight packets are delivered one link delay after the send and the last two one round trip
    // later; the delay is measured from the moment the sender's TCP took the packet.
    for (std::size_t i = 0; i < 8; ++i) CHECK_THAT(delay[i].value, WithinAbs(0.05, 1e-9));
    CHECK_THAT(delay[8].value, WithinAbs(0.15, 1e-9));
    CHECK_THAT(delay[9].value, WithinAbs(0.15, 1e-9));
    CHECK(s->b->stat_count(s->server, "TCP Connection.Delay (sec)", 1) == 10);
    // Every accepted segment produces a segment-delay sample.
    const std::size_t segments_to_server = data_segs_from(*s, true).size();
    CHECK(s->b->stat_count(s->server, "TCP.Segment Delay (sec)") >= segments_to_server);

    // Flight size never exceeds the window in use, and the sent sequence numbers are monotone
    // (nothing was retransmitted in this run).
    auto flight = s->b->stat(s->client, "TCP Connection.Flight Size (bytes)", 1);
    REQUIRE(!flight.empty());
    for (const Sample& smp : flight) CHECK(smp.value <= 10000);
    auto sent_seq = s->b->stat(s->client, "TCP Connection.Sent Segment Sequence Number", 1);
    REQUIRE(!sent_seq.empty());
    for (std::size_t i = 1; i < sent_seq.size(); ++i) CHECK(sent_seq[i].value >= sent_seq[i - 1].value);
    CHECK(s->b->stat_sum(s->client, "TCP.Retransmission Count") == 0);
    // The receiver reports the acknowledgement numbers it sends and the sequence numbers it sees.
    CHECK(s->b->stat_count(s->server, "TCP Connection.Received Segment Sequence Number", 1) >= 10);
    CHECK(s->b->stat_count(s->client, "TCP Connection.Received Segment Ack Number", 1) >= 10);

    // Global statistics are shared by both nodes.
    auto global_delay = s->b->net().global_stat("TCP.Delay (sec)");
    CHECK(global_delay.size() == 10);
}

TEST_CASE("T-30: per-connection statistics exist for connection ids 1..31") {
    ScenarioOpts o;
    o.delay = ms(20);
    // 32 active opens from the same node; the server only ever has one listener, so most of them
    // are refused - the connection ids are allocated all the same.
    for (int i = 0; i < 32; ++i) o.client_actions.push_back({ms(10 + 10 * i), AppAction::Kind::open});
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    auto s = make_scenario(o);
    REQUIRE(s->b->run(sec(10)));
    CHECK(s->b->net().errors().empty());
    CHECK(s->b->stat_registered(s->client, "TCP Connection.Load (bytes)", 1));
    CHECK(s->b->stat_registered(s->client, "TCP Connection.Load (bytes)", 31));
    CHECK_FALSE(s->b->stat_registered(s->client, "TCP Connection.Load (bytes)", 32));
    // The annotation names the connection, its ports and the application behind the port.
    CHECK(s->b->stat_annotation(s->client, "TCP Connection.Load (bytes)", 1) ==
          "Conn 1 [HTTP]: (Port 1024) <-> 192.168.0.2 (Port 80)");
    // Every open consumed a connection id (ids are never reused).
    const auto* mgr = dynamic_cast<const TcpManager*>(
        s->b->net().module(s->b->at(s->client).tcp)->process(s->b->net().module(s->b->at(s->client).tcp)->root()));
    REQUIRE(mgr != nullptr);
    CHECK(mgr->next_conn_id() == 33);
}

TEST_CASE("the manager counts aborts, blocked and active connections") {
    ScenarioOpts o;
    o.delay = ms(20);
    o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(200), AppAction::Kind::abort}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    auto s = make_scenario(o);
    REQUIRE(s->b->run(sec(5)));
    CHECK(s->b->net().errors().empty());
    // The application's ABORT command is counted, a RST is sent and both ends drop the connection.
    CHECK(s->b->stat_sum(s->client, "TCP.Connection Aborts") == 1);
    CHECK(s->b->stat_sum(s->server, "TCP.Connection Aborts (RST Rcvd)") == 1);
    CHECK(s->b->stat_sum(s->client, "TCP.Active Connection Count") == 0);
    CHECK(s->b->stat_sum(s->server, "TCP.Active Connection Count") == 0);
    auto rsts = filter(s->trace, [](const SegRecord& r) { return has_flags(r, flag::rst); });
    REQUIRE(rsts.size() == 1);
    CHECK(rsts[0].time == ms(200));
}
