// Adversarial determinism audit of the wireless module (review branch).
//
// `test_determinism.cpp` compares a fingerprint across 1, 2 and 4 partitions times 1 and 4
// threads. This file goes after the three things that sweep does NOT establish:
//
//  1. It sweeps 1, 2, 4 and 8 partitions against 1, 2, 4 and 8 threads - sixteen configurations -
//     on a scenario larger than any other in the module (eight moving stations, RTS/CTS and
//     fragmentation), and it fingerprints EVERY statistic the module registers, not the fourteen
//     the other file samples: all twenty-five local MAC statistics, all four radio statistics,
//     all seven globals, the `Traffic Sink` globals of the non-radio load, and the medium's and
//     every receiver's counters.
//  2. Its cross-partition load is a REAL one. The load in `test_determinism.cpp` put each
//     filler source and its sink in the same node, so the network it built had no cross-partition
//     link at all: `min_cross_lookahead()` stayed at SimTime::max() (measured at 1, 2, 4 and 8
//     partitions), no message ever crossed a partition, and so the outbox, the message handover,
//     the remote-handle table and the cross-partition cancellation rule were never touched and no
//     window boundary was ever decided by another partition's work. Here the
//     source and the sink of each filler pair sit in DIFFERENT nodes with a declared stream delay,
//     so for every partition count above one there are genuine cross-partition links, and the test
//     asserts that there are (see `kFillerDelay` and the REQUIREs in `run_once`).
//  3. Order and isolation: the same configuration run before and after other configurations, and
//     after a different scenario, must give the same bytes; and a station's own draws must not
//     move when another station is added behind it.
//
// What is still true after all of that, and is open item 1 of sim/docs/wireless.md: no radio
// traffic crosses a partition boundary, because the builder puts every radio node in the medium's
// partition. These sweeps exercise the kernel's parallel machinery with non-radio load only.
#include <algorithm>
#include <cstdint>
#include <cmath>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::wireless;
using namespace netlab::wireless::test;

namespace {

// Every local statistic the MAC registers, in a fixed order.
const std::vector<std::string_view>& all_mac_stats() {
    static const std::vector<std::string_view> v = {
        stat::kLoadBits,                  stat::kLoadPackets,
        stat::kThroughput,                stat::kDelay,
        stat::kMediaAccessDelay,          stat::kRetransmissionAttempts,
        stat::kBackoffSlots,              stat::kQueueSize,
        stat::kDataTrafficSentBits,       stat::kDataTrafficSentPackets,
        stat::kDataTrafficRcvdBits,       stat::kDataTrafficRcvdPackets,
        stat::kControlTrafficSentBits,    stat::kControlTrafficSentPackets,
        stat::kControlTrafficRcvdBits,    stat::kControlTrafficRcvdPackets,
        stat::kMgmtTrafficSentBits,       stat::kMgmtTrafficSentPackets,
        stat::kMgmtTrafficRcvdBits,       stat::kMgmtTrafficRcvdPackets,
        stat::kDroppedRetryBits,          stat::kDroppedRetryPackets,
        stat::kDroppedOverflowBits,       stat::kDroppedOverflowPackets,
        stat::kApConnectivity,
    };
    return v;
}

const std::vector<std::string_view>& all_globals() {
    static const std::vector<std::string_view> v = {
        stat::kGlobalThroughput,
        stat::kGlobalDelay,
        stat::kGlobalLoad,
        stat::kGlobalMediaAccessDelay,
        stat::kGlobalRetransmissionAttempts,
        stat::kGlobalDroppedRetryBits,
        stat::kGlobalDroppedOverflowBits,
        // The non-radio load's globals, which really are merged from several partitions. The
        // other file never looked at these, so the merge it claimed to exercise was invisible.
        "Traffic Sink.Traffic Received (bits)",
        "Traffic Sink.Traffic Received (packets)",
        "Traffic Sink.End-to-End Delay (seconds)",
    };
    return v;
}

void append_bits(std::ostringstream& out, double v) {
    std::uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(v));
    __builtin_memcpy(&bits, &v, sizeof(bits));
    out << bits;
}

std::string fingerprint(Scenario& s, const std::vector<StationNode>& nodes) {
    std::ostringstream out;
    auto dump = [&](ObjId module, const std::string& tag, std::string_view name) {
        const auto* samples = s.n().local_stat(module, name);
        out << tag << '|' << name << '|' << (samples == nullptr ? 0 : samples->size()) << '\n';
        if (samples == nullptr) return;
        for (const auto& sm : *samples) {
            out << ' ' << sm.time.ps() << ':';
            append_bits(out, sm.value);
            out << '\n';
        }
    };
    int index = 0;
    for (const StationNode& node : nodes) {
        const std::string tag = "n" + std::to_string(index++);
        for (const std::string_view name : all_mac_stats()) dump(node.mac, tag + ".mac", name);
        dump(node.tx, tag + ".tx", stat::kRadioTxBusy);
        for (const std::string_view name :
             {stat::kRadioRxPower, stat::kRadioRxBusy, stat::kRadioRxSnr})
            dump(node.rx, tag + ".rx", name);

        if (const WlanMac* mac = s.mac_of(node); mac != nullptr) {
            out << tag << ".mac.counters " << mac->frames_sent() << ' ' << mac->frames_received()
                << ' ' << mac->fragments_sent() << ' ' << mac->acks_sent() << ' '
                << mac->rts_sent() << ' ' << mac->cts_sent() << ' ' << mac->retries() << ' '
                << mac->dropped_retry() << ' ' << mac->dropped_overflow() << ' '
                << mac->msdus_delivered() << ' ' << mac->bits_delivered() << ' '
                << mac->beacons_sent() << ' ' << mac->relayed() << ' '
                << mac->nav_updates_from_others() << ' ' << mac->backoff_arms() << ' '
                << mac->backoff_freezes() << ' ' << mac->backoff_completions() << ' '
                << mac->cw() << ' ' << mac->nav().ps() << ' ' << mac->queue_size() << ' '
                << mac->last_cts_duration().ps() << ' ' << (mac->associated() ? 1 : 0) << ' '
                << mac->ap_address() << ' ' << mac->state_name() << '\n';
            // Every backoff this station drew, in order: the per-process RNG stream itself.
            out << tag << ".backoffs " << mac->drawn_backoffs().size();
            for (const double d : mac->drawn_backoffs()) {
                out << ' ';
                append_bits(out, d);
            }
            out << '\n';
        }
        // The receiver's own accept/reject split, which the bit-error stream decides.
        if (const RadioReceiver* rx = s.rx_of(node); rx != nullptr)
            out << tag << ".rx.counters " << rx->accepted() << ' ' << rx->rejected() << ' '
                << rx->active_receptions() << '\n';
        if (const RadioTransmitter* tx = s.tx_of(node); tx != nullptr)
            out << tag << ".tx.counters " << tx->sent() << '\n';
        out << tag << ".sink " << s.sink_received(node) << '\n';
    }
    for (const std::string_view name : all_globals()) {
        const auto values = s.global_values(name);
        out << "global|" << name << '|' << values.size() << '\n';
        for (const double v : values) {
            out << ' ';
            append_bits(out, v);
            out << '\n';
        }
    }
    out << "medium " << s.s().transmissions() << ' ' << s.s().receptions_begun() << ' '
        << s.s().receptions_accepted() << ' ' << s.s().receptions_rejected() << '\n';
    out << "errors " << s.n().errors().size() << '\n';
    return out.str();
}

// ---- a cross-partition load that really is one -----------------------------------------------
// Four source/sink pairs, each pair split over TWO nodes so the stream between them can be a
// cross-partition link. The same eight nodes are created for every partition count, in the same
// order, so no object id and therefore no per-process RNG stream moves; only the partition each
// node lands in changes. The delay is the kernel lookahead of the link.
constexpr std::uint32_t kFillerPairs = 4;
constexpr SimTime kFillerDelay = SimTime::from_ps(1'000'000'000);  // 1 ms

std::size_t add_real_cross_partition_load(Scenario& s, std::uint32_t partitions) {
    std::size_t added = 0;
    for (std::uint32_t i = 0; i < kFillerPairs; ++i) {
        const auto src_pid = static_cast<kernel::PartitionId>((2 * i) % partitions);
        const auto snk_pid = static_cast<kernel::PartitionId>((2 * i + 1) % partitions);
        auto src_node = s.n().add_node("fsrc" + std::to_string(i), src_pid);
        auto snk_node = s.n().add_node("fsnk" + std::to_string(i), snk_pid);
        if (!src_node || !snk_node) continue;
        process::ModuleAttrs src;
        src.process_model = "simple_source";
        auto source = s.n().add_module(*src_node, "src", process::ModuleKind::Processor, src);
        process::ModuleAttrs snk;
        snk.process_model = "sink";
        auto sink = s.n().add_module(*snk_node, "snk", process::ModuleKind::Processor, snk);
        if (!source || !sink) continue;
        s.n().set_attr(*source, "Packet Interarrival Time",
                       process::AttrValue{"exponential (" +
                                          std::to_string(0.0005 * static_cast<double>(i + 1)) + ")"});
        s.n().set_attr(*source, "Packet Size", process::AttrValue{std::string("constant (512)")});
        s.n().set_attr(*source, "Start Time", process::AttrValue{0.1});
        const auto st = s.n().add_stream(
            *source, *sink, process::StreamAttrs{0, 0, kFillerDelay, process::IntrptMethod::Scheduled});
        if (!st) continue;
        ++added;
    }
    return added;
}

struct Shape {
    bool moving = false;
    bool rts = false;
    bool infrastructure = false;
    int stations = 8;
    double seconds = 1.0;
};

std::vector<StationNode> build_stations(Scenario& s, const Shape& shape) {
    std::vector<StationNode> nodes;
    if (shape.infrastructure) {
        StationOptions ap;
        ap.address = 100;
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
        const double angle =
            6.283185307179586 * static_cast<double>(i) / static_cast<double>(shape.stations);
        o.position = Position{40.0 * std::cos(angle), 40.0 * std::sin(angle), 0};
        o.data_rate_bps = 11'000'000.0;
        o.traffic_destination = (i + 1) % shape.stations + 1;
        o.packet_size = "exponential (6000.0)";
        o.interarrival = "exponential (0.001)";
        o.start_time = 0.1;
        o.rts_threshold_octets = shape.rts ? 256 : kThresholdNone;
        o.frag_threshold_octets = shape.rts ? 512 : kThresholdNone;
        if (shape.moving) {
            const double dx = 600.0 * std::cos(angle * 2.0);
            const double dy = 600.0 * std::sin(angle * 3.0);
            o.trajectory = straight_line(Position{o.position.x + dx, o.position.y + dy, 0},
                                         SimTime::from_seconds(shape.seconds));
        }
        nodes.push_back(s.b().add_station("st" + std::to_string(i), o));
    }
    return nodes;
}

std::string run_once(const Shape& shape, std::uint32_t partitions, std::uint32_t threads,
                     SimTime end_lookahead = SimTime{}) {
    Scenario s(1, partitions, threads, end_lookahead);
    REQUIRE(add_real_cross_partition_load(s, partitions) == kFillerPairs);
    const std::vector<StationNode> nodes = build_stations(s, shape);
    // The point of the load: for more than one partition the kernel really has cross-partition
    // links, so its windows really are bounded by a lookahead and really have to interact.
    if (partitions > 1) {
        REQUIRE(s.n().sim().min_cross_lookahead() < SimTime::max());
        REQUIRE(s.n().sim().min_cross_lookahead() == kFillerDelay);
    }
    REQUIRE(s.n().run_until(SimTime::from_seconds(shape.seconds)).has_value());
    CHECK(s.n().errors().empty());
    if (partitions > 1) {
        // More than one window means the partitions were genuinely cut apart in time and
        // re-synchronised, which is the machinery a determinism sweep is supposed to stress.
        CHECK(s.n().sim().windows_executed() > 1);
    }
    // A cancellation refused for coming too late is the one documented way the process layer can
    // make a result depend on the partitioning. It must never happen here.
    CHECK(s.n().late_cancels() == 0);
    return fingerprint(s, nodes);
}

void report_divergence(const std::string& reference, const std::string& got, const char* what) {
    std::size_t i = 0;
    while (i < got.size() && i < reference.size() && got[i] == reference[i]) ++i;
    const std::size_t from = i > 200 ? i - 200 : 0;
    FAIL(what << " diverged at byte " << i << " of " << reference.size() << "\n  reference: ..."
              << reference.substr(from, 400) << "\n  got:       ..." << got.substr(from, 400));
}

}  // namespace

TEST_CASE("the largest scenario is bit-identical over 1/2/4/8 partitions and 1/2/4/8 threads",
          "[wireless][determinism][review]") {
    Shape shape;
    shape.stations = 8;
    shape.moving = true;
    shape.rts = true;
    shape.seconds = 1.0;

    const std::string reference = run_once(shape, 1, 1);
    REQUIRE(reference.size() > 10'000);

    for (const std::uint32_t p : {1u, 2u, 4u, 8u})
        for (const std::uint32_t t : {1u, 2u, 4u, 8u}) {
            const std::string got = run_once(shape, p, t);
            if (got != reference) {
                const std::string what =
                    "partitions=" + std::to_string(p) + " threads=" + std::to_string(t);
                report_divergence(reference, got, what.c_str());
            }
            CHECK(got == reference);
        }
}

TEST_CASE("an infrastructure BSS is bit-identical over the same sixteen configurations",
          "[wireless][determinism][review]") {
    Shape shape;
    shape.stations = 5;
    shape.infrastructure = true;
    shape.seconds = 1.0;

    const std::string reference = run_once(shape, 1, 1);
    REQUIRE(reference.size() > 10'000);
    for (const std::uint32_t p : {1u, 2u, 4u, 8u})
        for (const std::uint32_t t : {1u, 2u, 4u, 8u}) {
            const std::string got = run_once(shape, p, t);
            if (got != reference) {
                const std::string what =
                    "bss partitions=" + std::to_string(p) + " threads=" + std::to_string(t);
                report_divergence(reference, got, what.c_str());
            }
        }
}

TEST_CASE("and it is still bit-identical when the partitions really do run ahead of each other",
          "[wireless][determinism][review]") {
    // `NetworkConfig::end_lookahead` defaults to 0, which makes the kernel's `max_run_ahead` 0:
    // no partition may execute an event later than the earliest event still unexecuted anywhere,
    // so the partitions walk the simulated time line in LOCKSTEP and a YAWNS window is one
    // timestamp wide. Every partition sweep in this module so far ran that way, which means it
    // never exercised the case the conservative algorithm exists for: one partition executing at
    // time t while another is still behind it. Raising the cap to the filler links' lookahead
    // lets them genuinely diverge, and the answer still has to be the same bytes.
    Shape shape;
    shape.stations = 6;
    shape.rts = true;
    shape.seconds = 1.0;

    const std::string reference = run_once(shape, 1, 1);
    REQUIRE(reference.size() > 10'000);
    for (const std::uint32_t p : {2u, 4u, 8u})
        for (const std::uint32_t t : {1u, 4u, 8u}) {
            const std::string got = run_once(shape, p, t, kFillerDelay);
            if (got != reference) {
                const std::string what = "run-ahead partitions=" + std::to_string(p) +
                                         " threads=" + std::to_string(t);
                report_divergence(reference, got, what.c_str());
            }
        }
}

TEST_CASE("the run-ahead cap really does change how the run is cut into windows",
          "[wireless][determinism][review]") {
    // The flip side of the test above: if the cap changed nothing, that test would be a second
    // copy of the lockstep one. The observable difference is the WINDOW COUNT. With the cap at
    // zero every window is one timestamp wide, so there is one window per distinct event time;
    // with the cap at the links' lookahead a window spans a millisecond of simulated time and
    // there are orders of magnitude fewer.
    //
    // `observed_run_ahead()` is NOT the right probe here and the review learned that the hard
    // way: it is the high-water mark, taken at each window boundary, of (latest event executed
    // anywhere) - (earliest event still unexecuted anywhere). In this topology no partition has
    // an inbound cross-partition chain, so every partition gets the SAME window bound
    // (`Tmin + cap`) and by the next boundary they have all arrived at it together - the figure
    // is near zero however wide the windows are. It is a real invariant with the cap at zero,
    // which is asserted below, and says nothing with the cap raised.
    Shape shape;
    shape.stations = 6;
    shape.seconds = 0.6;
    std::uint64_t lockstep_windows = 0, ahead_windows = 0;
    {
        Scenario s(1, 4, 4, SimTime{});
        REQUIRE(add_real_cross_partition_load(s, 4) == kFillerPairs);
        (void)build_stations(s, shape);
        REQUIRE(s.n().run_until(SimTime::from_seconds(shape.seconds)).has_value());
        CHECK(s.n().sim().max_run_ahead() == SimTime{});
        CHECK(s.n().sim().observed_run_ahead() == SimTime{});  // the invariant the cap promises
        lockstep_windows = s.n().sim().windows_executed();
    }
    {
        Scenario s(1, 4, 4, kFillerDelay);
        REQUIRE(add_real_cross_partition_load(s, 4) == kFillerPairs);
        (void)build_stations(s, shape);
        REQUIRE(s.n().run_until(SimTime::from_seconds(shape.seconds)).has_value());
        CHECK(s.n().sim().max_run_ahead() == kFillerDelay);
        ahead_windows = s.n().sim().windows_executed();
    }
    REQUIRE(ahead_windows > 0);
    REQUIRE(lockstep_windows > 0);
    CHECK(lockstep_windows > 10 * ahead_windows);
}

TEST_CASE("the order the configurations are run in does not change any of them",
          "[wireless][determinism][review]") {
    // Nothing may survive from one run to the next: not a cached receiver group, not an RNG
    // state, not an entry in the shared-state registry. So the same configuration must give the
    // same bytes whether it runs first, after a parallel run, or after a different scenario.
    Shape a;
    a.stations = 4;
    a.rts = true;
    a.seconds = 0.6;
    Shape b;
    b.stations = 6;
    b.moving = true;
    b.seconds = 0.6;

    const std::string a_first = run_once(a, 1, 1);
    const std::string b_first = run_once(b, 4, 4);
    const std::string a_again = run_once(a, 1, 1);
    const std::string b_again = run_once(b, 4, 4);
    const std::string a_third = run_once(a, 2, 2);

    if (a_again != a_first) report_divergence(a_first, a_again, "scenario A rerun");
    if (b_again != b_first) report_divergence(b_first, b_again, "scenario B rerun");
    // And A under a different partitioning, run last of all, still matches A run first.
    if (a_third != a_first) report_divergence(a_first, a_third, "scenario A at 2x2, run last");
    CHECK(a_first != b_first);  // the fingerprint distinguishes the two scenarios at all
}

TEST_CASE("adding a silent station behind another does not move the first one's draws",
          "[wireless][determinism][review]") {
    // Each process draws from its own stream, keyed by its node and module ids, and each radio
    // receiver from a stream keyed by its registration index. So a station added AFTER another -
    // which takes larger ids and larger indices - must leave the earlier station's own sequence
    // of draws untouched, even though it joins every receiver group and so changes what the new
    // station's own receiver sees.
    auto run = [](bool with_extra) {
        Scenario s(7, 1, 1);
        StationOptions a;
        a.address = 1;
        a.position = Position{0, 0, 0};
        a.data_rate_bps = 11'000'000.0;
        a.traffic_destination = 2;
        a.packet_size = "constant (8000)";
        a.interarrival = "exponential (0.0008)";
        a.start_time = 0.1;
        const StationNode sa = s.b().add_station("a", a);
        StationOptions b2 = a;
        b2.address = 2;
        b2.position = Position{30, 0, 0};
        b2.traffic_destination = 1;
        const StationNode sb = s.b().add_station("b", b2);
        if (with_extra) {
            // Far enough away that it decodes nothing, and silent: it only ever adds a receiver
            // to the two existing stations' receiver groups.
            StationOptions c;
            c.address = 3;
            c.position = Position{100'000, 0, 0};
            c.data_rate_bps = 11'000'000.0;
            c.with_traffic_stack = false;
            (void)s.b().add_station("c", c);
        }
        REQUIRE(s.n().run_until(SimTime::from_seconds(0.5)).has_value());
        const WlanMac* ma = s.mac_of(sa);
        const WlanMac* mb = s.mac_of(sb);
        REQUIRE(ma != nullptr);
        REQUIRE(mb != nullptr);
        std::ostringstream out;
        for (const WlanMac* m : {ma, mb}) {
            out << m->drawn_backoffs().size();
            for (const double d : m->drawn_backoffs()) {
                out << ' ';
                append_bits(out, d);
            }
            out << '|' << m->frames_sent() << ' ' << m->msdus_delivered() << ' '
                << m->bits_delivered() << ' ' << m->retries() << '\n';
        }
        return out.str();
    };
    const std::string without = run(false);
    const std::string with = run(true);
    REQUIRE(without.size() > 40);
    CHECK(with == without);
}

TEST_CASE("each receiver draws its bit errors from its own stream",
          "[wireless][determinism][review]") {
    // The receiver-side `error` stage draws from `WirelessShared::rx_rng(radio)`. If that were one
    // shared generator instead of one per receiver channel, adding a THIRD listener that also
    // draws would shift the second one's draws and change which of its frames decode. So: one
    // sender broadcasting at the measured range cliff, one listener, and then a second listener
    // at the same range added behind it. The first listener's accept/reject pattern must not move.
    //
    // The earlier "silent station" test cannot show this: it parks the extra station at 100 km,
    // where the bit-error rate saturates at 1 and `sample_bit_errors` returns without drawing at
    // all. At 900 m the stage really draws, every reception.
    std::uint64_t rejected_seen = 0;
    auto run = [&rejected_seen](bool with_third, std::uint64_t seed) {
        Scenario s(seed, 1, 1);
        StationOptions a;
        a.address = 1;
        a.position = Position{0, 0, 0};
        a.data_rate_bps = 11'000'000.0;
        a.traffic_destination = kBroadcastAddr;  // broadcast: nobody acknowledges, nothing feeds back
        // A short frame, so the chance of it arriving with no bit error at all is a coin flip
        // rather than zero: with 8184 payload bits at this range every single frame is rejected
        // and the measurement cannot see a changed draw at all.
        a.packet_size = "constant (200)";
        a.interarrival = "constant (0.002)";
        a.start_time = 0.1;
        (void)s.b().add_station("sender", a);

        StationOptions listener;
        listener.address = 2;
        listener.position = Position{900, 0, 0};
        listener.data_rate_bps = 11'000'000.0;
        listener.with_traffic_stack = false;
        const StationNode first = s.b().add_station("listener", listener);
        if (with_third) {
            StationOptions third = listener;
            third.address = 3;
            third.position = Position{0, 900, 0};  // same range, so it draws just as often
            (void)s.b().add_station("third", third);
        }
        REQUIRE(s.n().run_until(SimTime::from_seconds(1.0)).has_value());
        const RadioReceiver* rx = s.rx_of(first);
        REQUIRE(rx != nullptr);
        rejected_seen = rx->rejected();
        std::ostringstream out;
        out << rx->accepted() << '/' << rx->rejected();
        return out.str();
    };
    const std::string without = run(false, 19);
    // A rejection means the error stage really drew: the bit-error rate at this range is above
    // zero (below it `sample_bit_errors` returns without touching the generator) and below one.
    REQUIRE(rejected_seen > 0);
    // And the quantity being compared is RNG-driven at all - without this the equality below
    // could hold for a reason that has nothing to do with streams.
    REQUIRE(run(false, 23) != without);
    // The actual claim: a third listener drawing from its own stream leaves the first one's
    // accept/reject pattern exactly where it was.
    CHECK(run(true, 19) == without);
}

TEST_CASE("a WirelessShared cannot be silently reused for a second run",
          "[wireless][determinism][review]") {
    // WirelessShared holds per-run state: the radio registry, the receiver-group cache, every
    // receiver's reception state and every receiver's RNG. Installing the same object into a
    // second network would carry all of it over and the second run's answer would depend on what
    // the first run did. `install` must refuse that rather than produce a quietly wrong run.
    WirelessShared shared;
    process::NetworkConfig cfg;
    cfg.seed = 3;
    auto first = std::make_unique<process::Network>(cfg);
    {
        WlanBuilder b(*first, shared);
        StationOptions o;
        o.address = 1;
        o.position = Position{0, 0, 0};
        o.traffic_destination = kBroadcastAddr;
        o.packet_size = "constant (4000)";
        o.interarrival = "exponential (0.001)";
        o.start_time = 0.1;
        (void)b.add_station("a", o);
        REQUIRE(first->run_until(SimTime::from_seconds(0.2)).has_value());
    }
    REQUIRE(shared.transmissions() > 0);

    process::Network second(cfg);
    const auto again = WirelessShared::try_install(second, shared);
    CHECK_FALSE(again.has_value());
    // And `reset()` is the deliberate way to reuse it: afterwards the object is pristine.
    shared.reset();
    CHECK(shared.transmissions() == 0);
    CHECK(shared.radio_count() == 0);
    CHECK(WirelessShared::try_install(second, shared).has_value());
    // The reset network can no longer be resolved: its handle is still in its attributes, but the
    // instance now belongs to `second`, and `of` must say "nothing installed" rather than hand
    // the first network somebody else's registry.
    CHECK(WirelessShared::of(*first) == nullptr);
    CHECK(WirelessShared::of(second) == &shared);
}

TEST_CASE("a stale wireless handle resolves to nothing, not to the next scenario's state",
          "[wireless][determinism][review]") {
    // The handle `install` writes into the network is an index into a process-wide table, and the
    // review made that table reuse the slots destroyed instances leave behind, so it cannot grow
    // without bound over a process that builds many scenarios. That reuse means a handle left in
    // an old network can NAME a different, live instance - which would be a cached value
    // surviving a run in the worst possible way. `of` checks the instance agrees it belongs to
    // the network asking.
    process::NetworkConfig cfg;
    cfg.seed = 5;
    auto outlives = std::make_unique<process::Network>(cfg);
    {
        WirelessShared first_shared;
        REQUIRE(WirelessShared::try_install(*outlives, first_shared).has_value());
        REQUIRE(WirelessShared::of(*outlives) == &first_shared);
    }  // first_shared dies here and frees its slot; the handle stays in `outlives`.
    CHECK(WirelessShared::of(*outlives) == nullptr);

    process::Network next(cfg);
    WirelessShared second_shared;
    REQUIRE(WirelessShared::try_install(next, second_shared).has_value());
    // The reused slot must not make the dead network resolve to the live scenario's state.
    CHECK(WirelessShared::of(*outlives) == nullptr);
    CHECK(WirelessShared::of(next) == &second_shared);
}

TEST_CASE("an unvalidated antenna boresight cannot hang the gain lookup",
          "[wireless][determinism][review][antenna]") {
    // `AntennaOrientation` is a plain struct and nothing validates it - not `AntennaPattern`,
    // which only checks the TABLE's angles, not `StationOptions`, not `WlanBuilder::set_antenna`.
    // The azimuth fold used to subtract 360 in a `while` loop, so a boresight of 1e9 degrees cost
    // 2.8 million iterations and one of 1e300 never returned at all. Every value must now give a
    // finite gain from the table, promptly.
    const AntennaPattern p = AntennaPattern::sector(6.0, 60.0, -20.0);
    const Position here{0, 0, 0};
    const Position there{100, 0, 0};
    const double on_boresight = antenna_gain_db(p, AntennaOrientation{0.0, 0.0}, here, there);
    CHECK(on_boresight == Catch::Approx(6.0));
    for (const double az : {360.0, -360.0, 1e9, -1e9, 1e300,
                            std::numeric_limits<double>::infinity(),
                            -std::numeric_limits<double>::infinity(),
                            std::numeric_limits<double>::quiet_NaN()}) {
        const double g = antenna_gain_db(p, AntennaOrientation{az, 0.0}, here, there);
        CHECK(std::isfinite(g));
    }
    // A full turn is the same direction, so the gain is the boresight gain again.
    CHECK(antenna_gain_db(p, AntennaOrientation{360.0, 0.0}, here, there) == on_boresight);
    CHECK(antenna_gain_db(p, AntennaOrientation{-720.0, 0.0}, here, there) == on_boresight);
    // And a non-finite elevation is read as "on boresight" rather than poisoning the lookup.
    for (const double el : {std::numeric_limits<double>::infinity(),
                            std::numeric_limits<double>::quiet_NaN()})
        CHECK(antenna_gain_db(p, AntennaOrientation{0.0, el}, here, there) == on_boresight);
}

// ---- the receiver-group cache, which is the one value that survives inside a run -------------
//
// `WirelessShared::receiver_group` computes a transmitter's group at its FIRST transmission and
// caches it for the rest of the run. `recompute_groups()` exists and `kRxGroupRecompute` is
// handled, but NOTHING in the module ever schedules that interrupt and nothing calls
// `recompute_groups()`, so the "recomputation interval" of fact 3 is not modelled: the group is
// computed once, full stop. With the shipped defaults (no distance and no pathloss threshold) the
// group is every receiver in the network and the freeze is invisible, which is why the mobility
// tests do not see it - their distance cliff comes from SNR, not from the group. The moment a
// scenario sets a threshold AND a node moves, the frozen group decides the whole run from the
// geometry of one instant.
//
// These two cases pin that, in both directions, so the limitation cannot be forgotten. When the
// recomputation interval is implemented (open item 14), both must be inverted.
namespace {

// Count of samples of the receiver's power statistic. The receiver writes one at INIT and then one
// at every reception boundary, so "1" means "this receiver was never reached".
std::size_t rx_power_writes(Scenario& s, const StationNode& n) {
    return s.stat_count(n.rx, stat::kRadioRxPower);
}

Scenario make_threshold_scenario(double b_start_x, double b_end_x, StationNode& a, StationNode& b) {
    Scenario s(5, 1, 1);
    PipelineDefaults d;
    d.group.max_distance_m = 1000.0;  // a receiver-group distance threshold
    s.s().install_standard_pipeline(d);

    StationOptions oa;
    oa.address = 1;
    oa.position = Position{0, 0, 0};
    oa.data_rate_bps = 11'000'000.0;
    oa.traffic_destination = kBroadcastAddr;  // broadcast: no ACK, so B's silence changes nothing
    oa.packet_size = "constant (4000)";
    oa.interarrival = "constant (0.01)";
    oa.start_time = 0.1;
    a = s.b().add_station("a", oa);

    StationOptions ob;
    ob.address = 2;
    ob.position = Position{b_start_x, 0, 0};
    ob.data_rate_bps = 11'000'000.0;
    ob.with_traffic_stack = false;  // silent: it only ever listens
    ob.trajectory = straight_line(Position{b_end_x, 0, 0}, SimTime::from_seconds(1.0));
    b = s.b().add_station("b", ob);
    return s;
}

}  // namespace

TEST_CASE("the receiver group is frozen at the first transmission: a node driving INTO range is "
          "never heard",
          "[wireless][determinism][review][rxgroup]") {
    StationNode a, b;
    Scenario s = make_threshold_scenario(5000.0, 50.0, a, b);
    REQUIRE(s.n().run_until(SimTime::from_seconds(1.0)).has_value());
    CHECK(s.n().errors().empty());
    // A transmitted plenty; its own receiver (distance 0) heard every frame.
    REQUIRE(s.s().transmissions() > 50);
    CHECK(rx_power_writes(s, a) > 50);
    // B ended 50 m away and never heard a thing, because the group was fixed when it was 5 km off.
    CHECK(rx_power_writes(s, b) == 1);
}

TEST_CASE("and a node driving OUT of range keeps being reached", "[wireless][determinism][review][rxgroup]") {
    StationNode a, b;
    Scenario s = make_threshold_scenario(50.0, 5000.0, a, b);
    REQUIRE(s.n().run_until(SimTime::from_seconds(1.0)).has_value());
    CHECK(s.n().errors().empty());
    REQUIRE(s.s().transmissions() > 50);
    // In the group at the first transmission, so still in it at 5 km: the receptions are still
    // created and the two boundary interrupts still posted (the power is far too low to decode,
    // which is why no test of the module noticed).
    CHECK(rx_power_writes(s, b) > 50);
}

// ---- how far the determinism claim reaches across platforms ----------------------------------
//
// `sim/docs/netmodel.md` already records that the radio path (Friis `pow`, `log10` for SNR,
// `exp`/`log` curve interpolation) and the binomial sampler depend on the platform's libm, so bit
// identity is claimed for one platform only. This module is the heaviest user of that path and
// the one where a last-bit difference has somewhere to go: `ber` feeds an integer error count,
// which feeds `accept`, which decides whether a frame is delivered, which decides the whole ACK
// and retry sequence after it. So the question is whether a one-ulp difference in `ber`
// AMPLIFIES into a different run or is absorbed.
//
// MEASURED below: it is absorbed. The error count is a thresholded integer, so a one-ulp change
// in `p` only changes it when a uniform draw lands inside a sliver of width ~1e-16, and over a
// run's worth of draws that does not happen. What a different libm would still change is the
// recorded value of the SNR and BER statistics themselves, which are doubles.
TEST_CASE("a one-ulp difference in the bit-error rate is absorbed, not amplified",
          "[wireless][determinism][review]") {
    std::uint64_t accepted = 0, rejected = 0;
    auto run = [&accepted, &rejected](bool perturb) {
        Scenario s(11, 1, 1);
        if (perturb) {
            const netmodel::Stage base = stages::ber();
            const auto r = s.s().pipeline().replace(
                "ber", [base](TransmissionData& td, const StageContext& c) {
                    base(td, c);
                    // The smallest representable increase: what a differently rounded
                    // `exp`/`erfc` in the modulation curve could plausibly produce.
                    if (td.ber > 0.0 && td.ber < 1.0) td.ber = std::nextafter(td.ber, 1.0);
                });
            REQUIRE(r.has_value());
        }
        // Near the measured range cliff, so the bit-error rate is small but definitely not zero
        // and the error stage really does draw.
        StationOptions a;
        a.address = 1;
        a.position = Position{0, 0, 0};
        a.data_rate_bps = 11'000'000.0;
        a.traffic_destination = 2;
        a.packet_size = "constant (8184)";
        a.interarrival = "constant (0.002)";
        a.start_time = 0.1;
        const StationNode sa = s.b().add_station("a", a);
        StationOptions b = a;
        b.address = 2;
        b.position = Position{900, 0, 0};
        b.traffic_destination = 1;
        b.interarrival = "constant (1000.0)";
        b.start_time = -1.0;
        const StationNode sb = s.b().add_station("b", b);
        REQUIRE(s.n().run_until(SimTime::from_seconds(1.0)).has_value());
        accepted = s.s().receptions_accepted();
        rejected = s.s().receptions_rejected();
        std::ostringstream out;
        out << accepted << ' ' << rejected << ' ';
        for (const StationNode& n : {sa, sb}) {
            const WlanMac* m = s.mac_of(n);
            out << (m ? m->msdus_delivered() : 0) << ' ' << (m ? m->retries() : 0) << ' '
                << (m ? m->frames_sent() : 0) << ' ';
        }
        // And the SNR statistic itself, bit for bit: this is the part a different libm WOULD move.
        for (const double v : s.stat_values(sb.rx, stat::kRadioRxSnr)) {
            append_bits(out, v);
            out << ',';
        }
        return out.str();
    };
    const std::string plain = run(false);
    // The error stage really was exercised: at 900 m some receptions decode and some do not, so
    // the bit-error rate is neither 0 nor 1 and the binomial sampler really draws.
    REQUIRE(accepted > 0);
    REQUIRE(rejected > 0);
    const std::string nudged = run(true);
    REQUIRE(plain.size() > 100);
    // Identical: the integer error count absorbs a one-ulp change in its probability.
    CHECK(nudged == plain);
}

TEST_CASE("a radio in another partition than the medium is reported, not silently dropped",
          "[wireless][determinism][review]") {
    // The builder puts every radio node in the medium's partition, so this cannot happen through
    // it. A hand-built scenario can still do it, and before the guard the result was a run with
    // NO radio traffic and NO complaint: the transmitter reaches the medium with a forced remote
    // interrupt, the kernel refuses that across a partition boundary, and the status was
    // discarded. This asserts the refusal is now visible.
    process::NetworkConfig cfg;
    cfg.seed = 1;
    cfg.partitions = 2;
    WirelessShared shared;
    process::Network net(cfg);
    register_models(net);
    REQUIRE(WirelessShared::try_install(net, shared).has_value());

    const auto medium_node = net.add_node("medium_node", 0);
    REQUIRE(medium_node.has_value());
    process::ModuleAttrs ma;
    ma.process_model = "wlan_radio_medium";
    const auto medium = net.add_module(*medium_node, "medium", process::ModuleKind::Processor, ma);
    REQUIRE(medium.has_value());
    shared.set_medium(*medium);

    // A radio transmitter and receiver in the OTHER partition.
    const auto station = net.add_node("st", 1);
    REQUIRE(station.has_value());
    process::ModuleAttrs ta;
    ta.process_model = "wlan_radio_tx";
    const auto tx = net.add_module(*station, "ra_tx", process::ModuleKind::Processor, ta);
    REQUIRE(tx.has_value());
    process::ModuleAttrs ra;
    ra.process_model = "wlan_radio_rx";
    const auto rx = net.add_module(*station, "ra_rx", process::ModuleKind::Processor, ra);
    REQUIRE(rx.has_value());

    const PhyParams phy = phy_params(PhyType::DsssLong, 1'000'000.0);
    RadioRegistration txreg;
    txreg.node = *station;
    txreg.module = *tx;
    TxChannelAttrs txc;
    txc.data_rate_bps = 1'000'000.0;
    txc.bandwidth_hz = phy.channel_bandwidth_hz;
    txc.min_frequency_hz = dsss_channel_min_freq_hz(1);
    txc.power_w = kDefaultTransmitPowerW;
    txc.modulation = std::string(stages::kDefaultModulation);
    txreg.tx = txc;
    (void)shared.add_radio(std::move(txreg));
    RadioRegistration rxreg;
    rxreg.node = *station;
    rxreg.module = *rx;
    RxChannelAttrs rxc;
    rxc.data_rate_bps = 1'000'000.0;
    rxc.bandwidth_hz = phy.channel_bandwidth_hz;
    rxc.min_frequency_hz = dsss_channel_min_freq_hz(1);
    rxc.modulation = std::string(stages::kDefaultModulation);
    rxreg.rx = rxc;
    (void)shared.add_radio(std::move(rxreg));

    REQUIRE(net.run_until(SimTime::from_seconds(0.001)).has_value());
    // One complaint per radio module, raised at INIT before any frame could be lost.
    std::size_t named = 0;
    for (const auto& e : net.errors())
        if (e.message.find("must share the medium's partition") != std::string::npos) ++named;
    CHECK(named == 2);
}
