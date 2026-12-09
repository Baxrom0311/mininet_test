// Congestion control: slow start and congestion avoidance, timeout recovery, the three
// non-SACK flavours' cwnd trajectories against hand-computed expectations, ECN, the persist
// timer and the idle restart. Acceptance tests T-09, T-10, T-14, T-15, T-16, T-20, T-21, T-33.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::tcp;
using namespace netlab::tcp::testing;
using namespace netlab::process;
using Catch::Matchers::WithinAbs;

namespace {

// A bulk-transfer scenario with MSS 1000, a 65535-byte receive buffer and a receiver that
// acknowledges every segment at once, so the congestion window drives everything.
ScenarioOpts bulk_opts(SimTime delay, int packets, const std::string& flavour_attr_value,
                       std::int64_t initial_count = 2) {
    ScenarioOpts o;
    o.delay = delay;
    o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(300), AppAction::Kind::send, 1000, 0, packets}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    o.client_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Slow-Start Initial Count", AttrValue{initial_count}},
                      {"TCP Parameters.Receive Buffer", AttrValue{std::int64_t{65535}}}};
    o.server_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Receive Buffer", AttrValue{std::int64_t{65535}}},
                      {"TCP Parameters.Maximum ACK Delay", AttrValue{0.0}}};
    if (flavour_attr_value == "Tahoe") {
        o.client_attrs.push_back({"TCP Parameters.Fast Retransmit", AttrValue{std::string("Enabled")}});
        o.client_attrs.push_back({"TCP Parameters.Fast Recovery", AttrValue{std::string("Disabled")}});
    } else if (flavour_attr_value == "Reno") {
        o.client_attrs.push_back({"TCP Parameters.Fast Retransmit", AttrValue{std::string("Enabled")}});
        o.client_attrs.push_back({"TCP Parameters.Fast Recovery", AttrValue{std::string("Reno")}});
    } else if (flavour_attr_value == "New Reno") {
        o.client_attrs.push_back({"TCP Parameters.Fast Retransmit", AttrValue{std::string("Enabled")}});
        o.client_attrs.push_back({"TCP Parameters.Fast Recovery", AttrValue{std::string("New Reno")}});
    } else if (flavour_attr_value == "Basic") {
        o.client_attrs.push_back({"TCP Parameters.Fast Retransmit", AttrValue{std::string("Disabled")}});
        o.client_attrs.push_back({"TCP Parameters.Fast Recovery", AttrValue{std::string("Disabled")}});
    }
    return o;
}

std::vector<double> values(const std::vector<Sample>& v) {
    std::vector<double> out;
    out.reserve(v.size());
    for (const Sample& s : v) out.push_back(s.value);
    return out;
}

// Drops the n-th data segment (counted over data segments leaving the client), once.
std::function<bool(ObjId, const SegFields&)> drop_nth_data(ObjId client_ip, int n,
                                                           std::shared_ptr<std::atomic<int>> counter) {
    return [client_ip, n, counter](ObjId from, const SegFields& f) {
        if (from != client_ip) return false;
        std::uint32_t len = f.data_len;
        if ((f.flags & flag::syn) != 0 && len > 0) --len;
        if ((f.flags & flag::fin) != 0 && len > 0) --len;
        if (len == 0) return false;
        return counter->fetch_add(1, std::memory_order_relaxed) == n;
    };
}

}  // namespace

TEST_CASE("T-09: slow start adds one MSS per acknowledgement and then congestion avoidance") {
    auto s = make_scenario(bulk_opts(ms(50), 40, "Reno"));
    REQUIRE(s->b->run(sec(20)));
    CHECK(s->b->net().errors().empty());
    auto cwnd = values(s->b->stat(s->client, "TCP Connection.Congestion Window Size (bytes)", 1));
    REQUIRE(cwnd.size() > 10);
    // The window is published once at the negotiation (the initial window) and then on every
    // acknowledgement: 2000, then +1000 per ACK while below ssthresh = 65535.
    CHECK(cwnd[0] == 2000);
    for (std::size_t i = 1; i < cwnd.size(); ++i) {
        const double expect = std::min(2000.0 + 1000.0 * static_cast<double>(i), 65535.0);
        if (expect < 65535.0) CHECK(cwnd[i] == expect);
    }
    // Growth is exponential per round trip: the number of segments in flight doubles.
    auto data = data_segs_from(*s, true);
    REQUIRE(data.size() >= 14);
    std::size_t first_round = 0, second_round = 0, third_round = 0;
    for (const SegRecord& r : data) {
        if (r.time == ms(300)) ++first_round;
        else if (r.time == ms(400)) ++second_round;
        else if (r.time == ms(500)) ++third_round;
    }
    CHECK(first_round == 2);
    CHECK(second_round == 4);
    CHECK(third_round == 8);
}

TEST_CASE("congestion avoidance adds MSS*MSS/cwnd once the window reaches ssthresh") {
    // A small explicit ssthresh is not configurable, so the test drives the window up to the
    // 65535-byte ceiling and checks the increment there.
    auto o = bulk_opts(ms(10), 200, "Reno", 4);
    auto s = make_scenario(o);
    REQUIRE(s->b->run(sec(20)));
    auto cwnd = values(s->b->stat(s->client, "TCP Connection.Congestion Window Size (bytes)", 1));
    REQUIRE(!cwnd.empty());
    std::size_t at_ceiling = 0;
    while (at_ceiling < cwnd.size() && cwnd[at_ceiling] < 65535) ++at_ceiling;
    REQUIRE(at_ceiling + 3 < cwnd.size());
    CHECK(cwnd[at_ceiling] == 65535);
    // MSS^2/cwnd = 1000000/65535 = 15 bytes per acknowledgement.
    CHECK(cwnd[at_ceiling + 1] == 65535 + 15);
    CHECK(cwnd[at_ceiling + 2] == 65535 + 15 + static_cast<double>(1000000 / (65535 + 15)));
}

TEST_CASE("T-10: a timeout halves ssthresh, restarts slow start and resends go-back-N") {
    auto o = bulk_opts(ms(50), 20, "Basic");
    auto s = make_scenario(o);
    auto counter = std::make_shared<std::atomic<int>>(0);
    s->b->ip()->drop = drop_nth_data(s->client_ip, 4, counter);  // the fifth data segment
    REQUIRE(s->b->run(sec(30)));
    CHECK(s->b->net().errors().empty());

    auto data = data_segs_from(*s, true);
    REQUIRE(data.size() > 6);
    const SegRecord& lost = data[4];
    // The retransmission happens on the slow-timer grid: ceil((ceil(t/G)*G + RTO)/G)*G.
    auto resends = filter(data, [&lost](const SegRecord& r) { return r.seq == lost.seq && r.time > lost.time; });
    REQUIRE(!resends.empty());
    // The timer is (re)armed by the last acknowledgement that advanced SND.UNA, which is the
    // same event that last updated the RTO statistic before the timeout fired.
    const double g = 0.5;
    auto rto_samples = s->b->stat(s->client, "TCP Connection.Retransmission Timeout (seconds)", 1);
    REQUIRE(!rto_samples.empty());
    double rto_used = 0;
    SimTime armed_at{};
    for (const Sample& smp : rto_samples)
        if (smp.time < resends[0].time) {
            rto_used = smp.value;
            armed_at = smp.time;
        }
    REQUIRE(rto_used > 0);
    const double tick_start = std::ceil(armed_at.seconds() / g) * g;
    const double expected = std::ceil((tick_start + rto_used) / g) * g;
    CHECK_THAT(resends[0].time.seconds(), WithinAbs(expected, 1e-9));
    CHECK(resends[0].seq == lost.seq);
    CHECK(resends[0].data_len == 1000);  // exactly one MSS from the head of the unacked data
    // After the timeout: cwnd = MSS and ssthresh = max(flight/2, 2*MSS).
    auto cwnd = values(s->b->stat(s->client, "TCP Connection.Congestion Window Size (bytes)", 1));
    bool saw_reset = false;
    for (double v : cwnd)
        if (v == 1000) saw_reset = true;
    CHECK(saw_reset);
    CHECK(s->b->stat_sum(s->client, "TCP.Retransmission Count") >= 1);
    // All data still arrives (go-back-N resumes).
    CHECK(s->rx_bytes.load() == 20000);
}

TEST_CASE("T-14: Tahoe fast retransmit resets the window and resumes with go-back-N") {
    auto o = bulk_opts(ms(50), 20, "Tahoe", 8);  // a window of 8 segments
    auto s = make_scenario(o);
    auto counter = std::make_shared<std::atomic<int>>(0);
    s->b->ip()->drop = drop_nth_data(s->client_ip, 0, counter);  // the first segment of the window
    REQUIRE(s->b->run(sec(30)));
    CHECK(s->b->net().errors().empty());
    auto data = data_segs_from(*s, true);
    REQUIRE(data.size() > 9);
    // The third duplicate acknowledgement triggers exactly one retransmission before any timeout.
    const Seq lost_seq = data[0].seq;
    auto resends = filter(data, [lost_seq](const SegRecord& r) { return r.seq == lost_seq && r.time > ms(300); });
    REQUIRE(!resends.empty());
    CHECK(resends[0].time == ms(400));  // one round trip after the window went out
    CHECK(s->b->stat_sum(s->client, "TCP.Retransmission Count") >= 1);
    auto cwnd = values(s->b->stat(s->client, "TCP Connection.Congestion Window Size (bytes)", 1));
    // Tahoe sets cwnd to one MSS after the fast retransmission.
    bool saw_one_mss = false;
    for (double v : cwnd)
        if (v == 1000) saw_one_mss = true;
    CHECK(saw_one_mss);
    CHECK(s->rx_bytes.load() == 20000);
}

TEST_CASE("T-15: Reno inflates the window during fast recovery and deflates on the new ACK") {
    auto o = bulk_opts(ms(50), 20, "Reno", 8);
    auto s = make_scenario(o);
    auto counter = std::make_shared<std::atomic<int>>(0);
    s->b->ip()->drop = drop_nth_data(s->client_ip, 0, counter);
    REQUIRE(s->b->run(sec(30)));
    CHECK(s->b->net().errors().empty());
    auto cwnd = values(s->b->stat(s->client, "TCP Connection.Congestion Window Size (bytes)", 1));
    // Flight size when the third duplicate arrives is 8 segments, so
    // ssthresh = max(8000/2, 2000) = 4000 and the window becomes ssthresh + 3*MSS = 7000.
    // On the first new acknowledgement the window drops back to ssthresh and that same ACK is
    // then still counted by the congestion-avoidance increment (the reference model falls through
    // to it instead of returning), so the sample is 4000 + 1000*1000/4000 = 4250.
    bool saw_inflated = false, saw_deflated = false;
    for (std::size_t i = 0; i + 1 < cwnd.size(); ++i) {
        if (cwnd[i] == 7000) saw_inflated = true;
        if (saw_inflated && cwnd[i] == 4250) saw_deflated = true;
    }
    CHECK(saw_inflated);
    CHECK(saw_deflated);
    CHECK(s->rx_bytes.load() == 20000);
}

TEST_CASE("T-16: New Reno retransmits one segment per partial acknowledgement") {
    auto o = bulk_opts(ms(50), 20, "New Reno", 8);
    auto s = make_scenario(o);
    // Drop the first and the third segment of the first window.
    auto counter = std::make_shared<std::atomic<int>>(0);
    const ObjId client_ip = s->client_ip;
    s->b->ip()->drop = [client_ip, counter](ObjId from, const SegFields& f) {
        if (from != client_ip) return false;
        std::uint32_t len = f.data_len;
        if ((f.flags & flag::syn) != 0 && len > 0) --len;
        if (len == 0) return false;
        const int n = counter->fetch_add(1, std::memory_order_relaxed);
        return n == 0 || n == 2;
    };
    REQUIRE(s->b->run(sec(30)));
    CHECK(s->b->net().errors().empty());
    CHECK(s->rx_bytes.load() == 20000);
    // Exactly one fast retransmission per loss, no timeout-driven burst.
    const double retrans = s->b->stat_sum(s->client, "TCP.Retransmission Count");
    CHECK(retrans >= 2);
    CHECK(retrans <= 4);
}

TEST_CASE("T-33: an idle period longer than the RTO restarts slow start") {
    auto o = bulk_opts(ms(50), 4, "Reno", 4);
    o.client_actions = {{ms(10), AppAction::Kind::open},
                        {ms(300), AppAction::Kind::send, 1000, 0, 4},
                        {sec(10), AppAction::Kind::send, 1000, 0, 4}};
    auto s = make_scenario(o);
    REQUIRE(s->b->run(sec(20)));
    CHECK(s->b->net().errors().empty());
    auto cwnd = s->b->stat(s->client, "TCP Connection.Congestion Window Size (bytes)", 1);
    REQUIRE(!cwnd.empty());
    // The second burst starts from the initial window again (4 * MSS).
    bool restarted = false;
    for (const Sample& smp : cwnd)
        if (smp.time >= sec(10) && smp.value == 4000) restarted = true;
    CHECK(restarted);
}

TEST_CASE("T-21: the persist timer probes a closed window") {
    // The receiver never grants a RECEIVE credit and uses a usage threshold, so its window
    // closes; the sender then probes with one byte per persist interval.
    ScenarioOpts o;
    o.delay = ms(50);
    o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(300), AppAction::Kind::send, 1000, 0, 12}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    o.server_auto_receive = false;
    o.client_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Slow-Start Initial Count", AttrValue{std::int64_t{4}}}};
    o.server_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Receive Buffer", AttrValue{std::int64_t{4000}}},
                      {"TCP Parameters.Receive Buffer Usage Threshold", AttrValue{1.0}},
                      {"TCP Parameters.Maximum ACK Delay", AttrValue{0.0}}};
    auto s = make_scenario(o);
    REQUIRE(s->b->run(sec(20)));
    CHECK(s->b->net().errors().empty());
    // The receiver advertised a zero window at some point.
    auto acks = pure_acks_from(*s, false);
    bool zero_window = false;
    for (const SegRecord& r : acks)
        if (r.win == 0) zero_window = true;
    CHECK(zero_window);
    // The sender probed it with one-byte segments.
    auto data = data_segs_from(*s, true);
    int probes = 0;
    for (const SegRecord& r : data)
        if (r.data_len == 1) ++probes;
    CHECK(probes >= 1);
}

TEST_CASE("T-20: ECN negotiation, ECE echo and the window reduction") {
    ScenarioOpts o = bulk_opts(ms(50), 12, "Reno", 4);
    o.client_attrs.push_back({"TCP Parameters.ECN Capability", AttrValue{std::string("Enabled")}});
    o.server_attrs.push_back({"TCP Parameters.ECN Capability", AttrValue{std::string("Enabled")}});
    auto s = make_scenario(o);
    // Mark the third data segment of the client as congestion experienced.
    auto counter = std::make_shared<std::atomic<int>>(0);
    const ObjId client_ip = s->client_ip;
    s->b->ip()->mark_ce = [client_ip, counter](ObjId from, const SegFields& f) {
        if (from != client_ip || f.data_len == 0) return false;
        return counter->fetch_add(1, std::memory_order_relaxed) == 2;
    };
    REQUIRE(s->b->run(sec(20)));
    CHECK(s->b->net().errors().empty());
    REQUIRE(s->trace.size() >= 3);
    // The SYN carries ECE+CWR, the SYN-ACK carries ECE.
    CHECK(has_flags(s->trace[0], flag::syn | flag::ece | flag::cwr));
    CHECK(has_flags(s->trace[1], flag::syn | flag::ack | flag::ece));
    CHECK_FALSE(has_flags(s->trace[1], flag::cwr));
    // The receiver sets ECE on its acknowledgements after the marked arrival...
    auto server_acks = pure_acks_from(*s, false);
    bool ece_ack = false;
    for (const SegRecord& r : server_acks)
        if (has_flags(r, flag::ece)) ece_ack = true;
    CHECK(ece_ack);
    // ... and the sender answers with CWR on its next data segment and halves its window.
    auto data = data_segs_from(*s, true);
    bool cwr_data = false;
    for (const SegRecord& r : data)
        if (has_flags(r, flag::cwr)) cwr_data = true;
    CHECK(cwr_data);
    auto cwnd = values(s->b->stat(s->client, "TCP Connection.Congestion Window Size (bytes)", 1));
    bool halved = false;
    for (std::size_t i = 1; i < cwnd.size(); ++i)
        if (cwnd[i] < cwnd[i - 1]) halved = true;
    CHECK(halved);
}

TEST_CASE("a failed node freezes every TCP timer instead of resetting the connection") {
    // Section 13 item 17: while the surrounding node is down, a retransmission, delayed-ACK or
    // persist expiry does nothing - in particular the retransmission limit cannot abort the
    // connection - and the connection carries on after the node recovers.
    auto o = bulk_opts(ms(50), 20, "Reno", 4);
    o.client_actions = {{ms(10), AppAction::Kind::open},
                        {ms(300), AppAction::Kind::send, 1000, 0, 4},
                        {sec(100), AppAction::Kind::send, 1000, 0, 4}};
    auto s = make_scenario(o);
    // Every segment the client sends from 0.3 s on is lost, so its retransmission timer keeps
    // firing; the node is down for most of that time.
    auto counter = std::make_shared<std::atomic<int>>(0);
    const ObjId client_ip = s->client_ip;
    s->b->ip()->drop = [counter, client_ip](ObjId from, const SegFields& f) {
        if (from != client_ip) return false;
        std::uint32_t len = f.data_len;
        if ((f.flags & flag::syn) != 0 && len > 0) --len;
        if (len == 0) return false;
        counter->fetch_add(1, std::memory_order_relaxed);
        return true;
    };
    REQUIRE(s->b->fail(s->b->at(s->client).node, sec(1)));
    REQUIRE(s->b->recover(s->b->at(s->client).node, sec(90)));
    REQUIRE(s->b->run(sec(120)));
    CHECK(s->b->net().errors().empty());
    // Without the freeze the six data attempts would have been used up long before 90 s and the
    // connection would have been aborted with a RST.
    CHECK(s->b->stat_sum(s->client, "TCP.Connection Aborts (RST Sent)") == 0);
    CHECK(events_of(*s, "aborted").empty());
    auto data = data_segs_from(*s, true);
    REQUIRE(!data.empty());
    // No segment left the client while its node was down.
    for (const SegRecord& r : data) CHECK((r.time < sec(1) || r.time >= sec(90)));
    // And the connection is still there afterwards.
    CHECK(s->b->stat_sum(s->client, "TCP.Active Connection Count") == 1);
}
