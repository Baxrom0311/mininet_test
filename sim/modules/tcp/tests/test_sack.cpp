// Selective acknowledgements: option negotiation, the receiver's block list, the sender's
// scoreboard and hole retransmission. Acceptance test T-17.
#include <catch2/catch_test_macros.hpp>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::tcp;
using namespace netlab::tcp::testing;
using namespace netlab::process;

namespace {

ScenarioOpts sack_opts(int packets, std::int64_t initial_count, bool timestamps = false) {
    ScenarioOpts o;
    o.delay = ms(50);
    o.client_actions = {{ms(10), AppAction::Kind::open}, {ms(300), AppAction::Kind::send, 1000, 0, packets}};
    o.server_actions = {{ms(1), AppAction::Kind::listen}};
    const std::vector<std::pair<std::string, AttrValue>> common{
        {"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
        {"TCP Parameters.Receive Buffer", AttrValue{std::int64_t{65535}}},
        {"TCP Parameters.Selective ACK (SACK)", AttrValue{std::string("Enabled")}},
        {"TCP Parameters.Fast Retransmit", AttrValue{std::string("Enabled")}},
        {"TCP Parameters.Fast Recovery", AttrValue{std::string("Reno")}}};
    o.client_attrs = common;
    o.client_attrs.push_back({"TCP Parameters.Slow-Start Initial Count", AttrValue{initial_count}});
    o.server_attrs = common;
    o.server_attrs.push_back({"TCP Parameters.Maximum ACK Delay", AttrValue{0.0}});
    if (timestamps) {
        o.client_attrs.push_back({"TCP Parameters.Timestamp.Status", AttrValue{std::string("Enabled")}});
        o.server_attrs.push_back({"TCP Parameters.Timestamp.Status", AttrValue{std::string("Enabled")}});
    }
    return o;
}

}  // namespace

TEST_CASE("T-17: the SACK-permitted option is negotiated on the handshake") {
    auto s = make_scenario(sack_opts(2, 2));
    REQUIRE(s->b->run(sec(5)));
    REQUIRE(s->trace.size() >= 3);
    CHECK(s->trace[0].bytes == 28);  // 20 + MSS 4 + SACK-permitted 4
    CHECK(s->trace[1].bytes == 28);
    CHECK(s->trace[2].bytes == 20);  // a pure ACK without blocks carries no SACK option
}

TEST_CASE("T-17: a receiver holding out-of-order data attaches SACK blocks") {
    auto s = make_scenario(sack_opts(20, 8));
    auto counter = std::make_shared<std::atomic<int>>(0);
    const ObjId client_ip = s->client_ip;
    // Drop the first and the third segment of the first window.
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

    // The receiver's duplicate acknowledgements carry SACK blocks: 20 + 2 + 8 per block.
    auto acks = pure_acks_from(*s, false);
    bool one_block = false, two_blocks = false;
    for (const SegRecord& r : acks) {
        if (r.bytes == 20 + 2 + 8) one_block = true;
        if (r.bytes == 20 + 2 + 16) two_blocks = true;
    }
    CHECK(one_block);
    CHECK(two_blocks);

    // The sender retransmits only the two holes, not the whole window.
    auto data = data_segs_from(*s, true);
    const double retrans = s->b->stat_sum(s->client, "TCP.Retransmission Count");
    CHECK(retrans == 2);
    CHECK(s->rx_bytes.load() == 20000);
    // Selectively ACKed data was reported while the holes were outstanding.
    auto sacked = s->b->stat(s->client, "TCP Connection.Selectively ACKed Data (bytes)", 1);
    REQUIRE(!sacked.empty());
    double max_sacked = 0;
    for (const Sample& smp : sacked) max_sacked = std::max(max_sacked, smp.value);
    CHECK(max_sacked >= 1000);
    CHECK(sacked.back().value == 0);  // the scoreboard is empty once recovery ends
    // No segment was sent twice except the two holes.
    int duplicates = 0;
    for (std::size_t i = 0; i < data.size(); ++i)
        for (std::size_t j = i + 1; j < data.size(); ++j)
            if (data[i].seq == data[j].seq) ++duplicates;
    CHECK(duplicates == 2);
}

TEST_CASE("T-17: at most four SACK blocks per segment, three with timestamps") {
    const auto run = [](bool timestamps) {
        auto s = make_scenario(sack_opts(30, 12, timestamps));
        auto counter = std::make_shared<std::atomic<int>>(0);
        const ObjId client_ip = s->client_ip;
        // Drop every other segment of the first window, creating five holes.
        s->b->ip()->drop = [client_ip, counter](ObjId from, const SegFields& f) {
            if (from != client_ip) return false;
            std::uint32_t len = f.data_len;
            if ((f.flags & flag::syn) != 0 && len > 0) --len;
            if (len == 0) return false;
            const int n = counter->fetch_add(1, std::memory_order_relaxed);
            return n < 10 && n % 2 == 0;
        };
        REQUIRE(s->b->run(sec(60)));
        CHECK(s->b->net().errors().empty());
        return s;
    };
    auto plain = run(false);
    auto with_ts = run(true);
    std::uint64_t max_plain = 0, max_ts = 0;
    for (const SegRecord& r : pure_acks_from(*plain, false)) max_plain = std::max(max_plain, r.bytes);
    for (const SegRecord& r : pure_acks_from(*with_ts, false)) max_ts = std::max(max_ts, r.bytes);
    CHECK(max_plain == 20 + 2 + 4 * 8);        // four blocks
    CHECK(max_ts == 20 + 12 + 2 + 3 * 8);      // three blocks beside the timestamp option
    CHECK(plain->rx_bytes.load() == 30000);
    CHECK(with_ts->rx_bytes.load() == 30000);
}

TEST_CASE("T-17: a timeout clears the scoreboard") {
    auto s = make_scenario(sack_opts(20, 8));
    auto counter = std::make_shared<std::atomic<int>>(0);
    const ObjId client_ip = s->client_ip;
    // Drop the first segment and every retransmission of it for a while, forcing a timeout.
    s->b->ip()->drop = [client_ip, counter](ObjId from, const SegFields& f) {
        if (from != client_ip) return false;
        std::uint32_t len = f.data_len;
        if ((f.flags & flag::syn) != 0 && len > 0) --len;
        if (len == 0) return false;
        const int n = counter->fetch_add(1, std::memory_order_relaxed);
        return n == 0 || n == 2 || n == 8;
    };
    REQUIRE(s->b->run(sec(60)));
    CHECK(s->b->net().errors().empty());
    auto sacked = s->b->stat(s->client, "TCP Connection.Selectively ACKed Data (bytes)", 1);
    REQUIRE(!sacked.empty());
    bool zeroed = false;
    for (const Sample& smp : sacked)
        if (smp.value == 0) zeroed = true;
    CHECK(zeroed);
    CHECK(s->rx_bytes.load() == 20000);
}
