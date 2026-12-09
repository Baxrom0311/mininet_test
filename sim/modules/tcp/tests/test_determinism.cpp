// T-37: the same seed produces bit-identical results for every partition count and thread count.
// Two independent connections (four nodes) carry a lossy bulk transfer with SACK, fast
// retransmit, timeouts, delayed ACKs and a graceful close, so every timer and every statistic
// write point is exercised.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <tuple>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::tcp;
using namespace netlab::tcp::testing;
using namespace netlab::process;

namespace {

struct Run {
    std::unique_ptr<NetBuilder> b;
    std::vector<AppEvent> log;
    std::vector<SegRecord> trace;
    std::vector<int> clients, servers;
};

// Four nodes, two client/server pairs; node i lives in partition i % partitions.
std::unique_ptr<Run> build(std::uint32_t partitions, std::uint32_t threads, bool sack, bool same_iss = false) {
    auto r = std::make_unique<Run>();
    r->b = std::make_unique<NetBuilder>(
        NetworkConfig{.seed = 7, .partitions = partitions, .threads = threads, .end_lookahead = {}});
    r->b->ip()->trace = &r->trace;

    const std::vector<std::pair<std::string, AttrValue>> attrs{
        {"TCP Parameters.Maximum Segment Size", AttrValue{std::int64_t{1000}}},
        {"TCP Parameters.Receive Buffer", AttrValue{std::int64_t{65535}}},
        {"TCP Parameters.Slow-Start Initial Count", AttrValue{std::int64_t{4}}},
        {"TCP Parameters.Fast Retransmit", AttrValue{std::string("Enabled")}},
        {"TCP Parameters.Fast Recovery", AttrValue{std::string("New Reno")}},
        {"TCP Parameters.Selective ACK (SACK)", AttrValue{std::string(sack ? "Enabled" : "Disabled")}}};
    // With a fixed initial sequence number both pairs produce exactly the same (local port,
    // sequence number) keys, so a drop filter that keyed on those alone would let the two
    // partitions race for the same entry.
    std::vector<std::pair<std::string, AttrValue>> attrs_v = attrs;
    if (same_iss) attrs_v.push_back({"TCP Parameters.Initial Sequence Number", AttrValue{std::int64_t{1000}}});

    for (int pair = 0; pair < 2; ++pair) {
        AppScript client;
        client.local_port = TCPC_PORT_UNSPEC;
        client.rem_port = 80;
        client.rem_addr = netaddr::Ipv4Address{static_cast<std::uint32_t>(0x0A000002 + 2 * pair)};
        client.log = &r->log;
        client.actions = {{ms(10 + pair), AppAction::Kind::open},
                          {ms(300), AppAction::Kind::send, 1000, 0, 60},
                          {sec(4), AppAction::Kind::send, 1000, 0, 40},
                          {sec(8), AppAction::Kind::close}};
        AppScript server;
        server.local_port = 80;
        server.log = &r->log;
        server.actions = {{ms(1), AppAction::Kind::listen}, {sec(9), AppAction::Kind::close}};

        const auto part = [partitions](std::uint32_t node) {
            return static_cast<kernel::PartitionId>(node % partitions);
        };
        const int c = r->b->add_node("c" + std::to_string(pair),
                                     netaddr::Ipv4Address{static_cast<std::uint32_t>(0x0A000001 + 2 * pair)},
                                     std::move(client), "Default", attrs_v, part(static_cast<std::uint32_t>(2 * pair)));
        const int s = r->b->add_node("s" + std::to_string(pair),
                                     netaddr::Ipv4Address{static_cast<std::uint32_t>(0x0A000002 + 2 * pair)},
                                     std::move(server), "Default", attrs_v,
                                     part(static_cast<std::uint32_t>(2 * pair + 1)));
        r->b->link(c, s, ms(50));
        r->clients.push_back(c);
        r->servers.push_back(s);
    }
    // A loss pattern that depends only on the segment itself, never on the order in which the
    // partitions happen to execute: every seventeenth 1000-byte block of each stream is dropped
    // the first time it is sent (a retransmission of it gets through).
    // The key carries the sending IP module, so two streams that happen to use the same local
    // port and the same sequence numbers cannot race for the same entry: the decision must not
    // depend on the order in which the partitions execute.
    struct DropOnce {
        std::mutex mu;
        std::set<std::tuple<ObjId, int, Seq>> seen;
    };
    auto once = std::make_shared<DropOnce>();
    r->b->ip()->drop = [once](ObjId from, const SegFields& f) {
        std::uint32_t len = f.data_len;
        if ((f.flags & flag::syn) != 0 && len > 0) --len;
        if ((f.flags & flag::fin) != 0 && len > 0) --len;
        if (len == 0) return false;
        if ((f.seq / 1000) % 17 != 16) return false;
        std::lock_guard lk(once->mu);
        return once->seen.insert({from, f.src_port, f.seq}).second;
    };
    return r;
}

// A canonical, order-independent dump of everything the run produced.
std::string snapshot(Run& r) {
    std::ostringstream out;
    const Network& net = r.b->net();
    for (const auto& mod : net.modules()) {
        std::vector<std::tuple<std::string, int, int>> names;
        for (const auto& st : mod->stats())
            names.emplace_back(st.name, st.dim_index, static_cast<int>(st.scope));
        std::sort(names.begin(), names.end());
        for (const auto& [name, index, scope] : names) {
            const auto* st = mod->find_stat(name, index, static_cast<StatScope>(scope));
            if (!st) continue;
            out << mod->hname() << '|' << name << '[' << index << "]|" << scope << ':';
            for (const Sample& smp : st->samples) out << smp.time.ps() << '=' << smp.value << ',';
            out << '\n';
        }
    }
    for (const std::string& name : net.global_stat_names()) {
        out << "(global)|" << name << ':';
        for (const Sample& smp : net.global_stat(name)) out << smp.time.ps() << '=' << smp.value << ',';
        out << '\n';
    }
    std::vector<std::tuple<std::int64_t, std::string, std::string, int, std::uint64_t>> events;
    for (const AppEvent& e : r.log) events.emplace_back(e.time.ps(), e.module, e.what, e.status, e.bytes);
    std::sort(events.begin(), events.end());
    for (const auto& [t, module, what, status, bytes] : events)
        out << "app " << t << ' ' << module << ' ' << what << ' ' << status << ' ' << bytes << '\n';
    std::vector<std::tuple<std::int64_t, int, int, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
                           std::uint32_t, std::uint64_t, int>>
        segs;
    for (const SegRecord& s : r.trace)
        segs.emplace_back(s.time.ps(), s.src_port, s.dest_port, s.seq, s.ack, s.flags, s.data_len, s.win, s.bytes,
                          s.dropped ? 1 : 0);
    std::sort(segs.begin(), segs.end());
    for (const auto& s : segs)
        out << "seg " << std::get<0>(s) << ' ' << std::get<1>(s) << ' ' << std::get<2>(s) << ' ' << std::get<3>(s)
            << ' ' << std::get<4>(s) << ' ' << std::get<5>(s) << ' ' << std::get<6>(s) << ' ' << std::get<7>(s)
            << ' ' << std::get<8>(s) << ' ' << std::get<9>(s) << '\n';
    return out.str();
}

}  // namespace

TEST_CASE("T-37: identical results for 1/2/4 partitions and 1/2/4/8 threads") {
    auto reference = build(1, 1, true);
    REQUIRE(reference->b->run(sec(30)));
    CHECK(reference->b->net().errors().empty());
    const std::string expected = snapshot(*reference);
    // The run really did something: losses, retransmissions and completed transfers.
    CHECK(reference->b->ip()->dropped.load() > 5);
    CHECK(reference->b->stat_sum(reference->clients[0], "TCP.Retransmission Count") > 0);
    // Almost everything arrives; the server application closes at 9 s, and data still waiting for
    // a RECEIVE credit at that point is not delivered any more (delivery happens on entry to the
    // data states and on a RECEIVE in CLOSE_WAIT, not in LAST_ACK).
    CHECK(reference->b->stat_sum(reference->servers[0], "TCP.Traffic Received (bytes)") >= 99000);
    CHECK(expected.size() > 10000);

    for (std::uint32_t partitions : {1u, 2u, 4u}) {
        for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
            auto run = build(partitions, threads, true);
            REQUIRE(run->b->run(sec(30)));
            CHECK(run->b->net().errors().empty());
            CHECK(run->b->net().late_cancels() == 0);
            const std::string got = snapshot(*run);
            if (got != expected) {
                // Report the first difference instead of dumping megabytes.
                std::size_t i = 0;
                while (i < got.size() && i < expected.size() && got[i] == expected[i]) ++i;
                FAIL("partitions=" << partitions << " threads=" << threads << " differ at byte " << i << ": got '"
                                   << got.substr(i > 80 ? i - 80 : 0, 160) << "' expected '"
                                   << expected.substr(i > 80 ? i - 80 : 0, 160) << "'");
            }
            CHECK(got == expected);
        }
    }
}

TEST_CASE("T-37: the non-SACK flavour is deterministic too") {
    auto reference = build(1, 1, false);
    REQUIRE(reference->b->run(sec(30)));
    const std::string expected = snapshot(*reference);
    for (std::uint32_t partitions : {2u, 4u}) {
        auto run = build(partitions, 4, false);
        REQUIRE(run->b->run(sec(30)));
        CHECK(run->b->net().errors().empty());
        CHECK(snapshot(*run) == expected);
    }
}

// The drop decision must be a pure function of the segment and its sender, never of the order in
// which the partitions happen to run. Both pairs use the same initial sequence number here, so
// the two streams' segments are indistinguishable except by the sending node.
TEST_CASE("T-37: determinism when two streams carry identical port and sequence numbers") {
    auto reference = build(1, 1, true, true);
    REQUIRE(reference->b->run(sec(30)));
    CHECK(reference->b->net().errors().empty());
    const std::string expected = snapshot(*reference);
    CHECK(reference->b->ip()->dropped.load() > 5);
    for (std::uint32_t partitions : {2u, 4u}) {
        for (std::uint32_t threads : {4u, 8u}) {
            for (int rep = 0; rep < 3; ++rep) {
                auto run = build(partitions, threads, true, true);
                REQUIRE(run->b->run(sec(30)));
                CHECK(run->b->net().errors().empty());
                CHECK(snapshot(*run) == expected);
            }
        }
    }
}
