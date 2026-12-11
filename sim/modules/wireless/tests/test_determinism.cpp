// Determinism. The run must be bit-identical under any number of partitions and any number of
// threads, including with nodes in motion, because a simulator whose answer depends on how it
// was scheduled is not measuring anything.
#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::wireless;
using namespace netlab::wireless::test;

namespace {

// Everything observable about a run, in a form that can be compared byte for byte: every sample
// of every statistic the wireless module writes, with its exact time in picoseconds and its
// exact value's bit pattern, plus every MAC's counters. A difference anywhere shows up here.
std::string fingerprint(Scenario& s, const std::vector<StationNode>& nodes) {
    std::ostringstream out;
    out.setf(std::ios::fixed);
    auto dump = [&](ObjId module, std::string_view what, std::string_view name) {
        const auto* samples = s.n().local_stat(module, name);
        if (samples == nullptr) return;
        out << what << '|' << name << '|' << samples->size() << '\n';
        for (const auto& sm : *samples) {
            // The value's bits, not its decimal rendering: two doubles that print the same can
            // still differ, and this test is about bit-identical.
            std::uint64_t bits = 0;
            static_assert(sizeof(bits) == sizeof(sm.value));
            __builtin_memcpy(&bits, &sm.value, sizeof(bits));
            out << ' ' << sm.time.ps() << ':' << bits << '\n';
        }
    };
    int index = 0;
    for (const StationNode& node : nodes) {
        const std::string tag = "n" + std::to_string(index++);
        for (const std::string_view name :
             {stat::kThroughput, stat::kDelay, stat::kLoadBits, stat::kLoadPackets,
              stat::kMediaAccessDelay, stat::kRetransmissionAttempts, stat::kBackoffSlots,
              stat::kQueueSize, stat::kDroppedRetryBits, stat::kDroppedOverflowBits,
              stat::kDataTrafficSentBits, stat::kDataTrafficRcvdBits,
              stat::kControlTrafficSentBits, stat::kControlTrafficRcvdBits})
            dump(node.mac, tag + ".mac", name);
        dump(node.tx, tag + ".tx", stat::kRadioTxBusy);
        dump(node.rx, tag + ".rx", stat::kRadioRxPower);
        dump(node.rx, tag + ".rx", stat::kRadioRxSnr);

        const WlanMac* mac = s.mac_of(node);
        if (mac == nullptr) continue;
        out << tag << ".counters "
            << mac->frames_sent() << ' ' << mac->frames_received() << ' ' << mac->fragments_sent()
            << ' ' << mac->acks_sent() << ' ' << mac->rts_sent() << ' ' << mac->cts_sent() << ' '
            << mac->retries() << ' ' << mac->dropped_retry() << ' ' << mac->dropped_overflow()
            << ' ' << mac->msdus_delivered() << ' ' << mac->bits_delivered() << ' '
            << mac->beacons_sent() << ' ' << mac->relayed() << ' ' << mac->nav_updates_from_others()
            << ' ' << mac->backoff_arms() << ' ' << mac->backoff_freezes() << ' '
            << mac->backoff_completions() << ' ' << mac->cw() << ' ' << mac->nav().ps() << ' '
            << mac->state_name() << '\n';
    }
    // The global statistics, which a parallel run has to merge from every partition in order.
    for (const std::string_view name :
         {stat::kGlobalThroughput, stat::kGlobalDelay, stat::kGlobalLoad,
          stat::kGlobalMediaAccessDelay, stat::kGlobalRetransmissionAttempts,
          stat::kGlobalDroppedRetryBits, stat::kGlobalDroppedOverflowBits,
          // The filler load's globals. These are the ones that really are merged from several
          // partitions, so leaving them out of the fingerprint left the merge uncompared.
          std::string_view("Traffic Sink.Traffic Received (bits)"),
          std::string_view("Traffic Sink.Traffic Received (packets)")}) {
        const auto values = s.global_values(name);
        out << "global|" << name << '|' << values.size() << '\n';
        for (const double v : values) {
            std::uint64_t bits = 0;
            __builtin_memcpy(&bits, &v, sizeof(bits));
            out << ' ' << bits << '\n';
        }
    }
    // And the medium's own counters, which every partition's traffic passes through.
    out << "medium " << s.s().transmissions() << ' ' << s.s().receptions_begun() << ' '
        << s.s().receptions_accepted() << ' ' << s.s().receptions_rejected() << '\n';
    return out.str();
}

// Every radio node must share the medium's partition - the medium holds the receiver groups and
// evaluates propagation delay against positions that change, so splitting it would need a
// lookahead no conservative window can give. So a wireless run on its own puts everything in one
// partition and the other partitions sit empty, which would make a partition-count sweep prove
// nothing at all.
//
// This load fixes that: three simple_source -> sink pairs, with the source and the sink of each
// pair in DIFFERENT nodes, so the stream between them really can be a cross-partition link. That
// detail is the whole point and an earlier version of this helper got it wrong: it put the source
// and its sink in the same node, so the network had no cross-partition link at all:
// `min_cross_lookahead()` stayed at SimTime::max() (measured at 1, 2, 4 and 8 partitions), no
// message ever crossed a partition, the outbox, the message handover, the remote-handle table and
// the cross-partition cancellation rule were never touched, and the sweep proved nothing beyond
// "the partition count does not move an object id". The window count was NOT a symptom of this -
// measured, it was 4752 either way, because with `max_run_ahead` at 0 it is the lockstep cap that
// cuts the windows, not the links.
// With the pair split, every partition count above one has real links, real lookahead-bounded
// windows that have to be re-synchronised, and `Traffic Sink.*` global statistics that really are
// merged from several partitions in a defined order - which `assert_really_parallel` below checks
// rather than assumes.
//
// The same THREE pairs (six nodes) are always created, whatever the partition count: only which
// partition each node lands in changes. Creating a different number of nodes per configuration
// would shift every object id, and with it every per-process RNG stream, so the runs would
// differ for a reason that has nothing to do with scheduling - which is exactly what the first
// version of this helper did, and what the fingerprint caught.
constexpr std::uint32_t kFillerPairs = 3;
constexpr SimTime kFillerDelay = SimTime::from_ps(1'000'000'000);  // 1 ms: the links' lookahead

std::size_t add_cross_partition_load(Scenario& s, std::uint32_t partitions) {
    std::size_t added = 0;
    for (std::uint32_t i = 0; i < kFillerPairs; ++i) {
        const auto src_pid = static_cast<kernel::PartitionId>((2 * i) % partitions);
        const auto snk_pid = static_cast<kernel::PartitionId>((2 * i + 1) % partitions);
        auto src_node = s.n().add_node("filler_src" + std::to_string(i), src_pid);
        auto snk_node = s.n().add_node("filler_snk" + std::to_string(i), snk_pid);
        if (!src_node || !snk_node) continue;
        process::ModuleAttrs src;
        src.process_model = "simple_source";
        auto source = s.n().add_module(*src_node, "src", process::ModuleKind::Processor, src);
        process::ModuleAttrs snk;
        snk.process_model = "sink";
        auto sink = s.n().add_module(*snk_node, "snk", process::ModuleKind::Processor, snk);
        if (!source || !sink) continue;
        // A different rate for each, so they do not advance in lockstep.
        s.n().set_attr(*source, "Packet Interarrival Time",
                       process::AttrValue{"exponential (" +
                                          std::to_string(0.0005 * static_cast<double>(i + 1)) +
                                          ")"});
        s.n().set_attr(*source, "Packet Size", process::AttrValue{std::string("constant (512)")});
        s.n().set_attr(*source, "Start Time", process::AttrValue{0.1});
        if (!s.n().add_stream(*source, *sink,
                              process::StreamAttrs{0, 0, kFillerDelay, process::IntrptMethod::Scheduled}))
            continue;
        ++added;
    }
    return added;
}

// The load is only worth having if the kernel really is running in parallel over it.
void assert_really_parallel(Scenario& s, std::uint32_t partitions) {
    if (partitions <= 1) return;
    REQUIRE(s.n().sim().min_cross_lookahead() == kFillerDelay);
}

struct Shape {
    bool moving = false;
    bool rts = false;
    bool infrastructure = false;
    int stations = 6;
    double seconds = 2.0;
};

std::string run_once(const Shape& shape, std::uint32_t partitions, std::uint32_t threads) {
    Scenario s(1, partitions, threads);
    const std::size_t filler = add_cross_partition_load(s, partitions);
    CHECK(filler == kFillerPairs);
    assert_really_parallel(s, partitions);
    std::vector<StationNode> nodes;
    const std::int64_t ap_addr = 100;
    if (shape.infrastructure) {
        StationOptions ap;
        ap.address = ap_addr;
        ap.bss_id = 7;
        ap.access_point = true;
        ap.position = Position{0, 0, 0};
        ap.data_rate_bps = 11'000'000.0;
        ap.beacon_interval = SimTime::from_seconds(0.05);
        ap.interarrival = "constant (1000.0)";
        ap.start_time = -1.0;
        nodes.push_back(s.b().add_station("ap", ap));
    }
    for (int i = 0; i < shape.stations; ++i) {
        StationOptions o;
        o.address = i + 1;
        o.bss_id = shape.infrastructure ? 7 : kBssidNotUsed;
        // A ring 40 m across, so every station hears every other and they all contend.
        const double angle = 6.283185307179586 * static_cast<double>(i) /
                             static_cast<double>(shape.stations);
        o.position = Position{40.0 * std::cos(angle), 40.0 * std::sin(angle), 0};
        o.data_rate_bps = 11'000'000.0;
        o.traffic_destination = shape.infrastructure ? ((i + 1) % shape.stations + 1)
                                                     : ((i + 1) % shape.stations + 1);
        o.packet_size = "exponential (6000.0)";
        o.interarrival = "exponential (0.001)";
        o.start_time = 0.1;
        o.rts_threshold_octets = shape.rts ? 256 : kThresholdNone;
        o.frag_threshold_octets = shape.rts ? 512 : kThresholdNone;
        if (shape.moving) {
            // Every station drives somewhere different, so the whole geometry - and with it
            // every propagation delay and every received power - changes continuously.
            const double dx = 600.0 * std::cos(angle * 2.0);
            const double dy = 600.0 * std::sin(angle * 3.0);
            o.trajectory = straight_line(Position{o.position.x + dx, o.position.y + dy, 0},
                                         SimTime::from_seconds(shape.seconds));
        }
        nodes.push_back(s.b().add_station("st" + std::to_string(i), o));
    }
    REQUIRE(s.n().run_until(SimTime::from_seconds(shape.seconds)).has_value());
    CHECK(s.n().errors().empty());
    if (partitions > 1) CHECK(s.n().sim().windows_executed() > 1);
    CHECK(s.n().late_cancels() == 0);
    return fingerprint(s, nodes);
}

void check_invariant(const Shape& shape) {
    // 1 partition, 1 thread is the reference: the sequential run.
    const std::string reference = run_once(shape, 1, 1);
    REQUIRE(reference.size() > 10'000);  // the run did something worth comparing

    struct Case {
        std::uint32_t partitions, threads;
    };
    for (const Case c : {Case{1, 1}, Case{1, 4}, Case{2, 1}, Case{2, 4}, Case{4, 1}, Case{4, 4}}) {
        const std::string got = run_once(shape, c.partitions, c.threads);
        // Compare, and when it differs say where rather than dumping two large strings.
        if (got != reference) {
            std::size_t i = 0;
            while (i < got.size() && i < reference.size() && got[i] == reference[i]) ++i;
            const std::size_t from = i > 200 ? i - 200 : 0;
            FAIL("partitions=" << c.partitions << " threads=" << c.threads
                               << " diverged at byte " << i << "\n  reference: ..."
                               << reference.substr(from, 400) << "\n  got:       ..."
                               << got.substr(from, 400));
        }
        CHECK(got == reference);
    }
}

}  // namespace

TEST_CASE("a contended ad-hoc run is identical under any partitioning or threading",
          "[wireless][determinism]") {
    Shape shape;
    shape.stations = 6;
    shape.seconds = 2.0;
    check_invariant(shape);
}

TEST_CASE("so is one with RTS/CTS and fragmentation", "[wireless][determinism]") {
    Shape shape;
    shape.stations = 5;
    shape.rts = true;
    shape.seconds = 2.0;
    check_invariant(shape);
}

TEST_CASE("so is an infrastructure BSS with beacons and relaying", "[wireless][determinism]") {
    Shape shape;
    shape.stations = 4;
    shape.infrastructure = true;
    shape.seconds = 2.0;
    check_invariant(shape);
}

TEST_CASE("and so is one with every node in motion", "[wireless][determinism]") {
    // The hardest case: the geometry changes continuously, so every propagation delay and every
    // received power is a function of time. If anything read a position at the wrong moment -
    // or at a moment that depended on which partition got there first - this is where it shows.
    Shape shape;
    shape.stations = 6;
    shape.moving = true;
    shape.seconds = 2.0;
    check_invariant(shape);
}

TEST_CASE("the seed is the only thing that changes an answer", "[wireless][determinism]") {
    // The flip side: two different seeds must give different answers, otherwise the fingerprint
    // is not actually sensitive to anything and every test above is vacuous.
    Shape shape;
    shape.stations = 6;
    shape.seconds = 1.0;

    auto with_seed = [&](std::uint64_t seed) {
        Scenario s(seed, 1, 1);
        std::vector<StationNode> nodes;
        for (int i = 0; i < shape.stations; ++i) {
            StationOptions o;
            o.address = i + 1;
            o.bss_id = kBssidNotUsed;
            const double angle = 6.283185307179586 * static_cast<double>(i) /
                                 static_cast<double>(shape.stations);
            o.position = Position{40.0 * std::cos(angle), 40.0 * std::sin(angle), 0};
            o.data_rate_bps = 11'000'000.0;
            o.traffic_destination = (i + 1) % shape.stations + 1;
            o.packet_size = "exponential (6000.0)";
            o.interarrival = "exponential (0.001)";
            o.start_time = 0.1;
            nodes.push_back(s.b().add_station("st" + std::to_string(i), o));
        }
        REQUIRE(s.n().run_until(SimTime::from_seconds(shape.seconds)).has_value());
        return fingerprint(s, nodes);
    };
    const std::string a = with_seed(1);
    const std::string b = with_seed(2);
    CHECK(a != b);
    CHECK(a == with_seed(1));  // and the same seed twice is the same answer
}
