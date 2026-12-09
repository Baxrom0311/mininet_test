// Single-flow throughput against the analytic expectation: the bandwidth-delay-product limit on
// a lossless link and the AIMD (square-root) law on a link with a deterministic loss pattern.
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::tcp;
using namespace netlab::tcp::testing;
using namespace netlab::process;

namespace {

// Bytes the server's application received between t0 and t1.
double received_between(const NetBuilder& b, int server, SimTime t0, SimTime t1) {
    double bytes = 0;
    for (const Sample& s : b.stat(server, "TCP.Traffic Received (bytes)"))
        if (s.time >= t0 && s.time < t1) bytes += s.value;
    return bytes;
}

ScenarioOpts flow_opts(SimTime delay, std::int64_t recv_buffer, int packets) {
    ScenarioOpts o;
    o.delay = delay;
    o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(300), AppAction::Kind::send, 1000, 0, packets}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    o.client_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Slow-Start Initial Count", AttrValue{std::int64_t{2}}},
                      {"TCP Parameters.Fast Retransmit", AttrValue{std::string("Enabled")}},
                      {"TCP Parameters.Fast Recovery", AttrValue{std::string("Reno")}}};
    o.server_attrs = {{"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
                      {"TCP Parameters.Receive Buffer", AttrValue{recv_buffer}},
                      {"TCP Parameters.Maximum ACK Delay", AttrValue{0.0}}};
    return o;
}

}  // namespace

TEST_CASE("a lossless flow is limited by the bandwidth-delay product (window / round trip)") {
    // The relay has no rate limit, so the only limit is the bandwidth-delay product: the
    // advertised window of 8760 bytes over a round trip of 2 * 50 ms. The sender's silly-window
    // rule only emits whole MSS-sized segments while more data is waiting, so the window in use
    // is floor(8760 / 1000) * 1000 = 8000 bytes per round trip, i.e. 80 kB/s. That is exact, so
    // the tolerance is 2% (one segment in four seconds).
    auto s = make_scenario(flow_opts(ms(50), 8760, 700));
    REQUIRE(s->b->run(sec(9)));
    CHECK(s->b->net().errors().empty());
    const double window = 8760, mss = 1000, rtt = 0.1;
    const double usable = std::floor(window / mss) * mss;
    const double expected = usable / rtt * 4.0;
    const double measured = received_between(*s->b, s->server, sec(2), sec(6));
    CHECK(measured > expected * 0.98);
    CHECK(measured < expected * 1.02);
    // Nothing was retransmitted on a lossless link.
    CHECK(s->b->stat_sum(s->client, "TCP.Retransmission Count") == 0);
}

TEST_CASE("a lossy flow follows the AIMD square-root law") {
    // Every 50th segment of the flow is dropped (p = 0.02) and the window is large enough not to
    // bind, so the throughput should follow the deterministic AIMD sawtooth
    //   B = (MSS / RTT) * sqrt(3 / (2p))
    // which is 86.6 kB/s for MSS 1000, RTT 0.1 s and p = 0.02. The tolerance is 35%: the law is
    // asymptotic, the real sawtooth is cut short by the 3-duplicate-ACK detection delay and by
    // fast recovery's window inflation, and a deterministic drop pattern gives one sawtooth per
    // 50 segments rather than an average over a random process.
    auto s = make_scenario(flow_opts(ms(50), 65535, 3000));
    auto counter = std::make_shared<std::atomic<int>>(0);
    const ObjId client_ip = s->client_ip;
    s->b->ip()->drop = [client_ip, counter](ObjId from, const SegFields& f) {
        if (from != client_ip) return false;
        std::uint32_t len = f.data_len;
        if ((f.flags & flag::syn) != 0 && len > 0) --len;
        if ((f.flags & flag::fin) != 0 && len > 0) --len;
        if (len == 0) return false;
        return counter->fetch_add(1, std::memory_order_relaxed) % 50 == 49;
    };
    REQUIRE(s->b->run(sec(30)));
    CHECK(s->b->net().errors().empty());
    const double mss = 1000, rtt = 0.1, p = 0.02;
    const double analytic = mss / rtt * std::sqrt(3.0 / (2.0 * p));
    const double seconds = 20.0;
    const double measured = received_between(*s->b, s->server, sec(5), sec(25)) / seconds;
    CHECK(measured > analytic * 0.65);
    CHECK(measured < analytic * 1.35);
    // Roughly one retransmission per dropped segment (fast retransmit, no timeouts).
    const double drops = static_cast<double>(s->b->ip()->dropped.load());
    const double retrans = s->b->stat_sum(s->client, "TCP.Retransmission Count");
    CHECK(drops > 10);
    CHECK(retrans >= drops);
    CHECK(retrans < drops * 2.0);
}

TEST_CASE("the SACK flavour beats Reno under the same loss pattern") {
    // Ordering test (acceptance test T-38d in analytic form): with two losses per window SACK
    // recovers without go-back-N, so it delivers at least as much as Reno in the same time.
    const auto run = [](bool sack) {
        auto o = flow_opts(ms(50), 65535, 1500);
        if (sack) {
            o.client_attrs.push_back({"TCP Parameters.Selective ACK (SACK)", AttrValue{std::string("Enabled")}});
            o.server_attrs.push_back({"TCP Parameters.Selective ACK (SACK)", AttrValue{std::string("Enabled")}});
        }
        auto s = make_scenario(o);
        auto counter = std::make_shared<std::atomic<int>>(0);
        const ObjId client_ip = s->client_ip;
        // Two drops in quick succession every 60 segments.
        s->b->ip()->drop = [client_ip, counter](ObjId from, const SegFields& f) {
            if (from != client_ip) return false;
            std::uint32_t len = f.data_len;
            if ((f.flags & flag::syn) != 0 && len > 0) --len;
            if (len == 0) return false;
            const int n = counter->fetch_add(1, std::memory_order_relaxed) % 60;
            return n == 40 || n == 42;
        };
        REQUIRE(s->b->run(sec(20)));
        CHECK(s->b->net().errors().empty());
        return s;
    };
    auto reno = run(false);
    auto sack = run(true);
    const double reno_bytes = static_cast<double>(reno->rx_bytes.load());
    const double sack_bytes = static_cast<double>(sack->rx_bytes.load());
    CHECK(sack_bytes >= reno_bytes);
}
