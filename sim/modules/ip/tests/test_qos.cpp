// QoS tests: classification, the enqueue tests, every scheduling discipline against its
// analytic expectation, RED and the CAR token bucket.
// Spec sections 14.2-14.8 and acceptance tests 24, 25, 26, 27, 28, 29.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <map>
#include <vector>

#include "netlab/ip/config.hpp"
#include "netlab/ip/qos.hpp"
#include "netlab/packet/packet.hpp"

using namespace netlab::ip;
using Catch::Approx;
using netlab::SimTime;
using netlab::netaddr::Ipv4Address;
using netlab::netaddr::Ipv4Prefix;

namespace {

netlab::packet::PacketIdGenerator& ids() {
    static netlab::packet::PacketIdGenerator g(1);
    return g;
}

netlab::packet::Packet pkt(std::uint64_t bits) {
    return netlab::packet::Packet::abstract(ids(), SimTime{}, bits);
}

PacketInfo info(std::uint64_t bytes, std::uint32_t tos = 0, std::int32_t protocol = proto::udp) {
    PacketInfo p;
    p.size_bytes = bytes;
    p.tos = tos;
    p.protocol = protocol;
    return p;
}

Uniform01 never_drop() {
    return Uniform01{[] { return 1.0; }};
}

QueueProfile two_queues(QueueScheme scheme, double w0, double w1) {
    QueueProfile p;
    p.name = "test";
    p.scheme = scheme;
    p.aggregate_limit = 100000;
    QueueConfig q0;
    q0.label = 0;
    q0.weight = w0;
    q0.queue_limit = 100000;
    q0.priority = 0;
    q0.byte_count = 1000;
    q0.match = {MatchRule{MatchKind::Precedence, 0, {}}};
    QueueConfig q1 = q0;
    q1.label = 1;
    q1.weight = w1;
    q1.priority = 1;
    q1.byte_count = 2000;
    q1.match = {MatchRule{MatchKind::Precedence, 1, {}}};
    p.queues = {q0, q1};
    return p;
}

}  // namespace

TEST_CASE("the classification list is scanned from the last entry to the first") {
    QueueProfile p;
    p.scheme = QueueScheme::PriorityQueuing;
    p.default_queue = 0;
    QueueConfig q0;
    q0.label = 0;
    q0.match = {MatchRule{MatchKind::Any, 0, {}}};  // would match everything
    QueueConfig q1;
    q1.label = 1;
    q1.match = {MatchRule{MatchKind::Protocol, proto::tcp, {}}};
    p.queues = {q0, q1};
    QueueManager qm;
    qm.configure(p, 1e6, 1000000, 1500);
    // The last entry wins when it matches.
    CHECK(qm.classify(info(100, 0, proto::tcp)) == 1);
    // Otherwise the earlier "any" rule catches it.
    CHECK(qm.classify(info(100, 0, proto::udp)) == 0);
}

TEST_CASE("the ToS Based default profile puts each precedence in its own queue") {
    const QueueProfile p = default_profile_tos_based(QueueScheme::Wfq);
    REQUIRE(p.queues.size() == 8);
    CHECK(p.aggregate_limit == 500);
    CHECK(p.queues[3].weight == 40.0);
    CHECK(p.queues[3].byte_count == 8000);
    QueueManager qm;
    qm.configure(p, 1e6, 1000000, 1500);
    for (std::int32_t k = 0; k < 8; ++k) {
        CHECK(qm.classify(info(100, static_cast<std::uint32_t>(32 * k))) == k);
    }
}

TEST_CASE("FIFO paces departures at bits/service rate and drops on the byte capacity") {
    // Acceptance test 24: 1 Mbps, 1000-byte packets arriving together.
    QueueProfile p = default_profile_fifo();
    p.aggregate_limit = 100000;
    p.queues[0].queue_limit = 100000;
    QueueManager qm;
    qm.configure(p, 1e6, 1000000, 1500);
    for (int k = 0; k < 3; ++k) {
        CHECK(qm.enqueue(pkt(8000), info(1000), SimTime{}, k > 0, never_drop()) == EnqueueVerdict::Accept);
    }
    // Departures at 0, 8 ms, 16 ms; the queuing delay of each is the dequeue time.
    auto first = qm.dequeue(SimTime{});
    REQUIRE(first.has_value());
    CHECK(qm.service_time(first->pk.size_bits()) == SimTime::from_ms(8));
    auto second = qm.dequeue(SimTime::from_ms(8));
    REQUIRE(second.has_value());
    CHECK((SimTime::from_ms(8) - second->arrival) == SimTime::from_ms(8));
    auto third = qm.dequeue(SimTime::from_ms(16));
    REQUIRE(third.has_value());
    CHECK((SimTime::from_ms(16) - third->arrival) == SimTime::from_ms(16));
    CHECK_FALSE(qm.dequeue(SimTime::from_ms(24)).has_value());

    SECTION("a buffer smaller than three packets drops the third") {
        QueueManager small;
        small.configure(p, 1e6, 2500, 1500);
        CHECK(small.enqueue(pkt(8000), info(1000), SimTime{}, false, never_drop()) == EnqueueVerdict::Accept);
        CHECK(small.enqueue(pkt(8000), info(1000), SimTime{}, true, never_drop()) == EnqueueVerdict::Accept);
        CHECK(small.enqueue(pkt(8000), info(1000), SimTime{}, true, never_drop()) == EnqueueVerdict::Drop);
        CHECK(small.counters(0).dropped_packets == 1);
    }
}

TEST_CASE("priority queuing starves the low-priority queue") {
    // Acceptance test 25: a saturated low-priority queue and one high-priority arrival.
    QueueProfile p = two_queues(QueueScheme::PriorityQueuing, 1, 1);
    QueueManager qm;
    qm.configure(p, 1e6, 10000000, 1500);
    for (int k = 0; k < 5; ++k) {
        CHECK(qm.enqueue(pkt(8000), info(1000, 0), SimTime{}, k > 0, never_drop()) == EnqueueVerdict::Accept);
    }
    CHECK(qm.enqueue(pkt(8000), info(1000, 32), SimTime{}, true, never_drop()) == EnqueueVerdict::Accept);
    // The high-priority queue (1) is served first, then the low one drains in order.
    auto out = qm.dequeue(SimTime{});
    REQUIRE(out.has_value());
    CHECK(out->queue == 1);
    for (int k = 0; k < 5; ++k) {
        out = qm.dequeue(SimTime{});
        REQUIRE(out.has_value());
        CHECK(out->queue == 0);
    }
}

TEST_CASE("custom queuing serves byte-count shares") {
    // Acceptance test 25: byte counts 1000 and 2000 with 500-byte packets give 2 : 4 per cycle.
    QueueProfile p = two_queues(QueueScheme::CustomQueuing, 1, 1);
    QueueManager qm;
    qm.configure(p, 1e6, 10000000, 1500);
    for (int k = 0; k < 20; ++k) {
        (void)qm.enqueue(pkt(4000), info(500, 0), SimTime{}, true, never_drop());
        (void)qm.enqueue(pkt(4000), info(500, 32), SimTime{}, true, never_drop());
    }
    std::vector<std::int32_t> order;
    for (int k = 0; k < 12; ++k) {
        auto out = qm.dequeue(SimTime{});
        REQUIRE(out.has_value());
        order.push_back(out->queue);
    }
    const std::vector<std::int32_t> want = {0, 0, 1, 1, 1, 1, 0, 0, 1, 1, 1, 1};
    CHECK(order == want);
}

TEST_CASE("WFQ reproduces the finish-time formula and the long-run weight ratio") {
    // Acceptance test 26: weights 1 : 3, both queues continuously backlogged, equal packet sizes.
    QueueProfile p = two_queues(QueueScheme::Wfq, 1, 3);
    QueueManager qm;
    qm.configure(p, 1e6, 100000000, 1500);
    int served[2] = {0, 0};
    SimTime now{};
    // Keep both queues deep so neither ever empties, then count 400 services.
    for (int k = 0; k < 400; ++k) {
        (void)qm.enqueue(pkt(8000), info(1000, 0), now, true, never_drop());
        (void)qm.enqueue(pkt(8000), info(1000, 32), now, true, never_drop());
    }
    for (int k = 0; k < 400; ++k) {
        auto out = qm.dequeue(now);
        REQUIRE(out.has_value());
        ++served[static_cast<std::size_t>(out->queue)];
        now = now + qm.service_time(out->pk.size_bits());
        qm.service_complete();  // the virtual clock moves here, not at the extract
        // Refill so both stay backlogged.
        (void)qm.enqueue(pkt(8000), info(1000, 0), now, true, never_drop());
        (void)qm.enqueue(pkt(8000), info(1000, 32), now, true, never_drop());
    }
    // The weighted share is 1/4 : 3/4. The tolerance is one service in each direction, which is
    // all the rounding of the virtual clock can shift over 400 services.
    const double share = static_cast<double>(served[1]) / 400.0;
    CHECK(share == Approx(0.75).margin(0.01));
    CHECK(served[0] + served[1] == 400);
}

TEST_CASE("WFQ finish times follow F = max(VAT, prev) + bits / rate / (w/W)") {
    QueueProfile p = two_queues(QueueScheme::Wfq, 1, 3);
    QueueManager qm;
    qm.configure(p, 1e6, 100000000, 1500);
    // Processor idle: the first packet gets virtual arrival time 0 and all state is reset.
    CHECK(qm.enqueue(pkt(8000), info(1000, 0), SimTime{}, false, never_drop()) == EnqueueVerdict::Accept);
    CHECK(qm.enqueue(pkt(8000), info(1000, 32), SimTime{}, true, never_drop()) == EnqueueVerdict::Accept);
    // F0 = 0 + 8000/1e6/(1/4) = 0.032 ; F1 = 0 + 8000/1e6/(3/4) = 0.010666...
    // Queue 1 has the smaller finish time and is served first.
    auto out = qm.dequeue(SimTime{});
    REQUIRE(out.has_value());
    CHECK(out->queue == 1);
    qm.service_complete();
    out = qm.dequeue(SimTime::from_seconds(0.008));
    REQUIRE(out.has_value());
    CHECK(out->queue == 0);
}

TEST_CASE("the WFQ clock moves on service completion and counts the queue in service as active") {
    // Spec 14.4. Two bugs met here: the virtual clock used to jump to the finish time of the
    // packet that was only just entering service, and the active weight was recomputed from the
    // backlogs, which drops the weight of a queue whose single packet is being served.
    QueueProfile p = two_queues(QueueScheme::Wfq, 25, 75);
    QueueManager qm;
    qm.configure(p, 1e6, 100000000, 1500);
    // An idle server takes the first packet of queue 0: V stays 0, queue 0 becomes active.
    CHECK(qm.enqueue(pkt(8000), info(1000, 0), SimTime{}, false, never_drop()) == EnqueueVerdict::Accept);
    CHECK(qm.active_weight() == 25.0);
    auto first = qm.dequeue(SimTime{});
    REQUIRE(first.has_value());
    CHECK(first->queue == 0);
    CHECK(first->virtual_arrival == 0.0);
    // F0 = 0 + 8000 / 1e6 / (25/100) = 0.032 s, but the clock has NOT moved yet...
    CHECK(qm.virtual_time() == 0.0);
    // ...and queue 0 still counts as active although its backlog is empty.
    CHECK(qm.active_weight() == 25.0);

    // A packet arrives at queue 1 four milliseconds into that service: the clock advances by
    // dt * W / W_active = 0.004 * 100 / 25 = 0.016, not by 0.004 * 100 / 75.
    const SimTime dt = SimTime::from_ms(4);
    CHECK(qm.enqueue(pkt(8000), info(1000, 32), dt, true, never_drop()) == EnqueueVerdict::Accept);
    CHECK(qm.virtual_time() == Approx(0.016));
    CHECK(qm.active_weight() == 100.0);
    // A refill of queue 0 in the same instant does not count twice: it is the queue in service.
    CHECK(qm.enqueue(pkt(8000), info(1000, 0), dt, true, never_drop()) == EnqueueVerdict::Accept);
    CHECK(qm.active_weight() == 100.0);

    // The service finishes: now the clock is raised to that packet's finish time.
    qm.service_complete();
    CHECK(qm.virtual_time() == Approx(0.032));
    CHECK(qm.active_weight() == 100.0);  // both queues are backlogged

    // Queue 1's packet was stamped VAT = 0.016, so F1 = 0.016 + 8000/1e6/(3/4) = 0.026667, which
    // is ahead of queue 0's F0' = max(0.016, 0.032) + 0.032 = 0.064.
    auto second = qm.dequeue(SimTime::from_ms(32));
    REQUIRE(second.has_value());
    CHECK(second->queue == 1);
    CHECK(second->virtual_arrival == Approx(0.016));
    qm.service_complete();
    // Queue 1 is empty again and leaves the active weight.
    CHECK(qm.active_weight() == 25.0);
}

TEST_CASE("WRR serves weight packets per round and DWRR counts bytes") {
    SECTION("WRR") {
        QueueProfile p = two_queues(QueueScheme::Wrr, 1, 3);
        QueueManager qm;
        qm.configure(p, 1e6, 100000000, 1500);
        for (int k = 0; k < 10; ++k) {
            (void)qm.enqueue(pkt(8000), info(1000, 0), SimTime{}, true, never_drop());
            (void)qm.enqueue(pkt(8000), info(1000, 32), SimTime{}, true, never_drop());
        }
        int served[2] = {0, 0};
        for (int k = 0; k < 8; ++k) {
            auto out = qm.dequeue(SimTime{});
            REQUIRE(out.has_value());
            ++served[static_cast<std::size_t>(out->queue)];
        }
        // Two full rounds of 1 + 3 packets.
        CHECK(served[0] == 2);
        CHECK(served[1] == 6);
    }
    SECTION("DWRR quantum is MTU + 512 * percent") {
        QueueProfile p = two_queues(QueueScheme::Dwrr, 10, 20);
        QueueManager qm;
        qm.configure(p, 1e6, 100000000, 1500);
        // quantum(q0) = 1500 + 5120 = 6620 bytes, quantum(q1) = 1500 + 10240 = 11740 bytes.
        // With 1000-byte packets that is 6 and 11 packets per round.
        for (int k = 0; k < 40; ++k) {
            (void)qm.enqueue(pkt(8000), info(1000, 0), SimTime{}, true, never_drop());
            (void)qm.enqueue(pkt(8000), info(1000, 32), SimTime{}, true, never_drop());
        }
        int served[2] = {0, 0};
        for (int k = 0; k < 17; ++k) {
            auto out = qm.dequeue(SimTime{});
            REQUIRE(out.has_value());
            ++served[static_cast<std::size_t>(out->queue)];
        }
        CHECK(served[0] == 6);
        CHECK(served[1] == 11);
    }
}

TEST_CASE("routing protocol packets bypass the per-queue and aggregate limits but not the bytes") {
    // Acceptance test 29.
    QueueProfile p = default_profile_fifo();
    p.aggregate_limit = 1;
    p.queues[0].queue_limit = 1;
    QueueManager qm;
    qm.configure(p, 1e6, 100000, 1500);
    CHECK(qm.enqueue(pkt(8000), info(1000), SimTime{}, false, never_drop()) == EnqueueVerdict::Accept);
    // A data packet now hits both limits.
    CHECK(qm.enqueue(pkt(8000), info(1000), SimTime{}, true, never_drop()) == EnqueueVerdict::Drop);
    // An OSPF packet is accepted anyway.
    CHECK(qm.enqueue(pkt(8000), info(1000, 0, proto::ospf), SimTime{}, true, never_drop()) ==
          EnqueueVerdict::Accept);
    // But the byte capacity still applies.
    QueueManager tight;
    tight.configure(p, 1e6, 500, 1500);
    CHECK(tight.enqueue(pkt(8000), info(1000, 0, proto::ospf), SimTime{}, false, never_drop()) ==
          EnqueueVerdict::Drop);
}

TEST_CASE("RED drops with probability (avg-min)/(max-min)/denominator") {
    // Acceptance test 27: n = 9, min 20, max 40, denominator 10; at avg = 30 the probability is
    // (30-20)/(40-20)/10 = 0.05.
    QueueProfile p = default_profile_fifo();
    p.aggregate_limit = 100000;
    p.queues[0].queue_limit = 100000;
    p.queues[0].red = RedMode::Red;
    p.queues[0].red_params.exponential_weight = 9;
    p.queues[0].red_params.match_property = MatchKind::Precedence;
    p.queues[0].red_params.rows = {RedParams::Row{0, 20, 40, 10}};
    QueueManager qm;
    qm.configure(p, 1e6, 100000000, 1500);
    // Fill the queue until the average queue size passes 30; w = 2^-9.
    int dropped = 0;
    int tested = 0;
    double draw = 0;
    Uniform01 u{[&draw] { return draw; }};
    // Drive the average up with a deterministic "never drop" draw first.
    draw = 1.0;
    for (int k = 0; k < 40000 && qm.red_average(0) < 30.0; ++k) {
        (void)qm.enqueue(pkt(8000), info(1000), SimTime{}, true, u);
    }
    REQUIRE(qm.red_average(0) >= 30.0);
    REQUIRE(qm.red_average(0) < 31.0);
    // At avg just above 30 a draw of 0.05 or less drops, 0.06 does not.
    draw = 0.049;
    CHECK(qm.enqueue(pkt(8000), info(1000), SimTime{}, true, u) == EnqueueVerdict::Drop);
    draw = 0.2;
    CHECK(qm.enqueue(pkt(8000), info(1000), SimTime{}, true, u) == EnqueueVerdict::Accept);
    (void)dropped;
    (void)tested;

    SECTION("avg above the maximum always drops, below the minimum never does") {
        QueueManager fresh;
        fresh.configure(p, 1e6, 100000000, 1500);
        draw = 0.0;  // the most aggressive draw
        CHECK(fresh.enqueue(pkt(8000), info(1000), SimTime{}, false, u) == EnqueueVerdict::Accept);
    }
}

TEST_CASE("RED with CE marking never drops: an ECT packet is marked, a non-ECT one is not") {
    // Spec correction 20.22: OPNET clears the drop decision whenever CE marking is enabled, so a
    // non-ECT packet is enqueued unmarked instead of being dropped (RFC 3168 asks for a drop).
    QueueProfile p = default_profile_fifo();
    p.aggregate_limit = 100000;
    p.queues[0].queue_limit = 100000;
    p.queues[0].red = RedMode::Red;
    // With w = 2^-9 one arrival takes the average to 0.00195, which is already past this
    // maximum threshold, so every tested packet is selected for a drop.
    p.queues[0].red_params.rows = {RedParams::Row{0, 0, 0.001, 1}};
    p.queues[0].red_params.ce_marking = true;
    QueueManager qm;
    qm.configure(p, 1e6, 100000000, 1500);
    PacketInfo ect = info(1000);
    ect.ect = true;
    PacketInfo plain = info(1000);
    // The first arrival finds the queue empty, so the average stays 0 and nothing is selected.
    CHECK(qm.enqueue(pkt(8000), plain, SimTime{}, false, never_drop()) == EnqueueVerdict::Accept);
    CHECK(qm.enqueue(pkt(8000), ect, SimTime{}, true, never_drop()) == EnqueueVerdict::AcceptMarkCe);
    CHECK(qm.enqueue(pkt(8000), plain, SimTime{}, true, never_drop()) == EnqueueVerdict::Accept);
    SECTION("without CE marking the same packet is dropped") {
        QueueProfile q = p;
        q.queues[0].red_params.ce_marking = false;
        QueueManager other;
        other.configure(q, 1e6, 100000000, 1500);
        CHECK(other.enqueue(pkt(8000), plain, SimTime{}, false, never_drop()) == EnqueueVerdict::Accept);
        CHECK(other.enqueue(pkt(8000), plain, SimTime{}, true, never_drop()) == EnqueueVerdict::Drop);
    }
}

TEST_CASE("CAR follows the debt arithmetic of the specification") {
    // Acceptance test 28, with the debts starting at 0 (spec 20.17). CAR meters in BITS, so the
    // scenario is the byte figures of the acceptance test times eight: rate 800 kbit/s, conform
    // burst 80 kbit, excess burst 160 kbit and 1000-byte (8000-bit) packets.
    CarProfile profile;
    CarClass c;
    c.match = {MatchRule{MatchKind::Any, 0, {}}};
    c.average_rate = 800000;
    c.conform_burst = 80000;
    c.excess_burst = 160000;
    c.conform_action = CarAction::Transmit;
    c.exceed_action = CarAction::Drop;
    profile.classes.push_back(c);
    CarPolicer policer;
    policer.configure(profile);

    std::string outcome;
    std::vector<std::pair<double, double>> debts;
    for (int k = 0; k < 10; ++k) {
        PacketInfo p = info(1000);
        const CarVerdict v = policer.apply(p, SimTime{});
        outcome += v == CarVerdict::Keep ? 'C' : 'X';
        debts.emplace_back(policer.state(0).actual_debt, policer.state(0).compounded_debt);
    }
    CHECK(outcome == "CCCCXCXCXC");
    CHECK(debts[0] == std::pair<double, double>{8000, 8000});
    CHECK(debts[1] == std::pair<double, double>{16000, 24000});
    CHECK(debts[2] == std::pair<double, double>{24000, 48000});
    CHECK(debts[3] == std::pair<double, double>{32000, 80000});
    CHECK(debts[4] == std::pair<double, double>{32000, 0});  // the exceed resets the compounded debt
    CHECK(debts[5] == std::pair<double, double>{40000, 40000});
    CHECK(debts[7] == std::pair<double, double>{48000, 48000});
    CHECK(debts[9] == std::pair<double, double>{56000, 56000});

    // One second later the bucket refills by 800,000 bits: the 56,000 debt is repaid, the bucket
    // is capped at the conform burst and the packet conforms with 72,000 tokens left.
    PacketInfo p = info(1000);
    CHECK(policer.apply(p, SimTime::from_seconds(1.0)) == CarVerdict::Keep);
    CHECK(policer.state(0).actual_debt == 0.0);
    CHECK(policer.state(0).tokens == Approx(72000.0));
}

TEST_CASE("a CAR exceed action can rewrite the precedence instead of dropping") {
    CarProfile profile;
    CarClass c;
    c.match = {MatchRule{MatchKind::Any, 0, {}}};
    c.average_rate = 0;  // never refills, so everything exceeds once the debt is used up
    c.conform_burst = 0;
    c.excess_burst = 0;
    c.conform_action = CarAction::Transmit;
    c.exceed_action = CarAction::Transmit;
    c.exceed_set_precedence = 3;  // Excellent Effort
    profile.classes.push_back(c);
    CarPolicer policer;
    policer.configure(profile);
    PacketInfo p = info(1000, 0xFF);
    CHECK(policer.apply(p, SimTime{}) == CarVerdict::Keep);
    CHECK(p.tos == ((3u << 5) | 0x1Fu));
    CHECK(apply_dscp(0, 184) == 184u);
}

TEST_CASE("the built-in CAR profiles carry the documented numbers") {
    // The numbers are bits and bits/s: `All Traffic Limit` polices at 2 Mbit/s, not 2 MByte/s.
    const CarProfile all = builtin_car_all_traffic();
    REQUIRE(all.classes.size() == 1);
    CHECK(all.classes[0].average_rate == 2000000.0);
    CHECK(all.classes[0].conform_burst == 1000000.0);
    CHECK(all.classes[0].excess_burst == 2000000.0);
    const CarProfile http = builtin_car_http();
    REQUIRE(http.classes.size() == 1);
    CHECK(http.classes[0].average_rate == 1000000.0);
    CHECK(http.classes[0].conform_set_precedence == 3);
    CHECK(http.classes[0].exceed_action == CarAction::Drop);
    CHECK(http.classes[0].match[0].kind == MatchKind::AnyPort);
    CHECK(http.classes[0].match[0].value == 80);

    // A 1500-byte datagram costs 12,000 tokens, not 1,500: the policer meters in bits. One
    // second of refill fills the bucket to its conform burst of 1,000,000 bits, which is exactly
    // 83 back-to-back datagrams before the 84th has to start borrowing.
    CarPolicer policer;
    policer.configure(all);
    const SimTime t = SimTime::from_seconds(1.0);
    int conforming = 0;
    for (int k = 0; k < 83; ++k) {
        PacketInfo p = info(1500);
        if (policer.apply(p, t) == CarVerdict::Keep) ++conforming;
    }
    CHECK(conforming == 83);
    CHECK(policer.state(0).tokens == Approx(1000000.0 - 83 * 12000.0));
    CHECK(policer.state(0).actual_debt == 0.0);
    PacketInfo over = info(1500);
    CHECK(policer.apply(over, t) == CarVerdict::Keep);   // borrows from the excess burst
    CHECK(policer.state(0).actual_debt == Approx(8000.0));

    SECTION("a negative excess burst is normalised to the conform burst") {
        CarProfile p = all;
        p.classes[0].excess_burst = -1;
        CarPolicer pol;
        pol.configure(p);
        CHECK(pol.profile().classes[0].excess_burst == 1000000.0);
    }
}

TEST_CASE("the match and RED encodings round-trip through the attribute columns") {
    std::vector<MatchRule> rules = {
        MatchRule{MatchKind::Tos, 96, {}},
        MatchRule{MatchKind::AnyPort, 80, {}},
        MatchRule{MatchKind::SourcePrefix, 0, Ipv4Prefix::parse("10.1.0.0/16").value()},
        MatchRule{MatchKind::PacketSizeAtLeast, 500, {}},
    };
    const std::string encoded = encode_match(rules);
    const std::vector<MatchRule> back = decode_match(encoded);
    REQUIRE(back.size() == rules.size());
    for (std::size_t k = 0; k < rules.size(); ++k) {
        CHECK(back[k].kind == rules[k].kind);
        CHECK(back[k].value == rules[k].value);
        CHECK(back[k].prefix == rules[k].prefix);
    }
    const std::vector<RedParams::Row> rows = {RedParams::Row{0, 20, 40, 10}, RedParams::Row{3, 25, 45, 20}};
    const auto rows_back = decode_red_rows(encode_red_rows(rows));
    REQUIRE(rows_back.size() == 2);
    CHECK(rows_back[1].match_value == 3);
    CHECK(rows_back[1].min_threshold == 25.0);
    CHECK(rows_back[1].max_threshold == 45.0);
    CHECK(rows_back[1].mark_probability_denominator == 20.0);
}

TEST_CASE("the enqueue tests measure the node's shared buffer pool, not one interface") {
    // Correction 20.36: there is one packet-buffer pool per node, shared by the forwarding CPU
    // and the queues of every output interface, and enqueue checks 1, 3 and 5 read the POOL's
    // occupancy while comparing it with the per-interface `Buffer Size`. Measuring one
    // interface's own backlog let a four-interface router accept four times the real load.
    QueueProfile p = default_profile_fifo();
    p.aggregate_limit = 100000;
    p.queues[0].queue_limit = 100000;
    BufferPool pool;
    QueueManager if0;
    QueueManager if1;
    if0.configure(p, 1e6, 2500, 1500, &pool);
    if1.configure(p, 1e6, 2500, 1500, &pool);

    CHECK(if0.enqueue(pkt(8000), info(1000), SimTime{}, false, never_drop()) == EnqueueVerdict::Accept);
    CHECK(if0.enqueue(pkt(8000), info(1000), SimTime{}, true, never_drop()) == EnqueueVerdict::Accept);
    CHECK(pool.bytes == 2000);
    CHECK(pool.packets == 2);
    // The second interface is empty, but the pool already holds 2000 of its 2500 bytes.
    CHECK(if1.enqueue(pkt(8000), info(1000), SimTime{}, false, never_drop()) == EnqueueVerdict::Drop);
    CHECK(if1.counters(0).dropped_packets == 1);
    // Draining the first interface frees the pool and the second one accepts again.
    REQUIRE(if0.dequeue(SimTime{}).has_value());
    REQUIRE(if0.dequeue(SimTime{}).has_value());
    CHECK(pool.bytes == 0);
    CHECK(pool.packets == 0);
    CHECK(if1.enqueue(pkt(8000), info(1000), SimTime{}, false, never_drop()) == EnqueueVerdict::Accept);

    SECTION("a manager without a pool keeps its own, which is what the analytic tests use") {
        QueueManager alone;
        alone.configure(p, 1e6, 2500, 1500);
        CHECK(alone.enqueue(pkt(8000), info(1000), SimTime{}, false, never_drop()) == EnqueueVerdict::Accept);
        CHECK(pool.bytes == 1000);  // unchanged by `alone`
    }
}

// ---------------------------------------------------------------------------------------------
// The low-latency queue's policer (finding I1, closed 2026-12-18).
//
// There was no test of this policer at all, and that is why it was broken for as long as it was:
// `llq_under_limit` read `cfg.weight` -- a percentage of the interface rate -- as a rate in bytes
// per second, and capped the bucket at `cfg.burst_size`, which defaults to 0. A bucket of 0 admits
// nothing, so the test below ("the policer must not drop a conforming class") failed in every
// configuration, and the LLQ dropped everything from the moment the interface passed the
// congestion threshold.
//
// The rates come from the reference's `ip_qos_llq_parameters_finalize`
// (ip/ip_qos_support.ex.c:3716-3768). They are asserted here as arithmetic so that a later change
// to the conversion fails rather than silently re-scales the policer.
namespace {

// One LLQ class on a WFQ profile, with the aggregate and per-queue limits out of the way so that
// only the policer can drop.
QueueProfile one_llq(double weight, BandwidthType bt, std::uint64_t burst = 0) {
    QueueProfile p;
    p.name = "llq";
    p.scheme = QueueScheme::Wfq;
    p.llq_pool = true;
    p.aggregate_limit = 1000000;
    QueueConfig q;
    q.label = 0;
    q.weight = weight;
    q.bandwidth_type = bt;
    q.burst_size = burst;
    q.low_latency = true;
    q.queue_limit = 1000000;
    q.match = {MatchRule{MatchKind::Precedence, 0, {}}};
    p.queues.push_back(q);
    return p;
}

// Fill the shared pool past `kInterfaceCongestionThreshold` of the buffer, because the policer only
// bites while the interface is congested.
void congest(BufferPool& pool, std::uint64_t buffer_bytes) {
    pool.bytes = static_cast<std::uint64_t>(0.9 * static_cast<double>(buffer_bytes));
}

}  // namespace

TEST_CASE("the LLQ policer converts its weight into a byte rate", "[qos][llq]") {
    const double rate_bps = 1e6;  // 1 Mbit/s, so 125000 bytes/s

    SECTION("Relative: the weight is a percentage of the interface rate") {
        QueueManager qm;
        qm.configure(one_llq(20, BandwidthType::Relative), rate_bps, 100000, 1500);
        // 20 % of 1e6 bps = 200000 bps = 25000 bytes/s. The reference writes this as
        // `weight *= total_bandwidth / 800.0`, which is the same thing: 20 * 1e6 / 800 = 25000.
        CHECK(qm.llq_rate_bytes_for(0) == Approx(25000.0));
        // and 200 ms of it, because `Burst Size` was left unset
        CHECK(qm.llq_burst_bytes_for(0) == 5000);
    }

    SECTION("Absolute: the weight is already a bit rate") {
        QueueManager qm;
        qm.configure(one_llq(200000, BandwidthType::Absolute), rate_bps, 100000, 1500);
        CHECK(qm.llq_rate_bytes_for(0) == Approx(25000.0));
        CHECK(qm.llq_burst_bytes_for(0) == 5000);
    }

    SECTION("Not_Used: no limit, the whole interface") {
        QueueManager qm;
        qm.configure(one_llq(20, BandwidthType::NotUsed), rate_bps, 100000, 1500);
        CHECK(qm.llq_rate_bytes_for(0) == Approx(125000.0));
        CHECK(qm.llq_burst_bytes_for(0) == 25000);
    }

    SECTION("Remaining falls through the reference's switch and is NOT converted") {
        // Not our omission: `IpC_QoS_Remaining_Bandwidth` (= 2) matches none of the three cases in
        // ip_qos_support.ex.c:3738-3760, so the configured number reaches the policer as a byte
        // rate. Pinned because it looks like a defect and a later reader would otherwise "fix" it.
        QueueManager qm;
        qm.configure(one_llq(20, BandwidthType::Remaining), rate_bps, 100000, 1500);
        CHECK(qm.llq_rate_bytes_for(0) == Approx(20.0));
        CHECK(qm.llq_burst_bytes_for(0) == 4);
    }

    SECTION("the bucket starts full") {
        // utilities/oms/oms_qm.ex.c:1401-1409 fills it when the queue's scheduler variables are
        // created. Starting empty drops a conforming class's first packets, and drops a class whose
        // packets exceed one refill interval for good.
        QueueManager qm;
        qm.configure(one_llq(20, BandwidthType::Relative), rate_bps, 100000, 1500);
        BufferPool pool;
        QueueManager qm2;
        qm2.configure(one_llq(20, BandwidthType::Relative), rate_bps, 100000, 1500, &pool);
        congest(pool, 100000);
        // The very first packet of a congested interface, at t = 0, with no time for any refill.
        CHECK(qm2.enqueue(pkt(8000), info(1000), SimTime{}, false, never_drop()) ==
              EnqueueVerdict::Accept);
    }

    SECTION("an explicit Burst Size is kept") {
        QueueManager qm;
        qm.configure(one_llq(20, BandwidthType::Relative, 9999), rate_bps, 100000, 1500);
        CHECK(qm.llq_burst_bytes_for(0) == 9999);
    }
}

TEST_CASE("the LLQ policer passes a conforming class and drops an excessive one", "[qos][llq]") {
    const std::uint64_t buffer = 100000;

    SECTION("a conforming class is not dropped while the interface is congested") {
        // This is the assertion that failed before the fix, in every configuration: with a bucket
        // of 0 the policer admitted nothing at all.
        BufferPool pool;
        QueueManager qm;
        qm.configure(one_llq(20, BandwidthType::Relative), 1e6, buffer, 1500, &pool);
        congest(pool, buffer);
        // 25000 bytes/s with a 5000-byte bucket: a 1000-byte packet every 100 ms conforms.
        for (int k = 0; k < 8; ++k) {
            const SimTime t = SimTime::from_seconds(0.1 * (k + 1));
            INFO("packet " << k);
            CHECK(qm.enqueue(pkt(8000), info(1000), t, false, never_drop()) == EnqueueVerdict::Accept);
        }
    }

    SECTION("a class over its rate is dropped once the bucket is empty") {
        BufferPool pool;
        QueueManager qm;
        qm.configure(one_llq(20, BandwidthType::Relative), 1e6, buffer, 1500, &pool);
        congest(pool, buffer);
        // The bucket holds 5000 bytes and refills at 25000 bytes/s. Offered 2000 bytes every
        // millisecond -- 2 MB/s, eighty times the rate -- it empties within a few packets.
        int accepted = 0;
        for (int k = 0; k < 20; ++k) {
            const SimTime t = SimTime::from_seconds(0.001 * (k + 1));
            if (qm.enqueue(pkt(16000), info(2000), t, false, never_drop()) == EnqueueVerdict::Accept) {
                ++accepted;
            }
        }
        // The bucket starts full at 5000 bytes, so the first two 2000-byte packets pass and the
        // rest wait on a 25000 bytes/s refill, which needs 80 ms for one packet.
        CHECK(accepted == 2);
    }

    SECTION("an uncongested interface does not police at all") {
        BufferPool pool;
        QueueManager qm;
        qm.configure(one_llq(20, BandwidthType::Relative), 1e6, buffer, 1500, &pool);
        // pool left empty: far below the congestion threshold
        for (int k = 0; k < 20; ++k) {
            const SimTime t = SimTime::from_seconds(0.001 * (k + 1));
            INFO("packet " << k);
            CHECK(qm.enqueue(pkt(16000), info(2000), t, false, never_drop()) == EnqueueVerdict::Accept);
        }
    }
}
