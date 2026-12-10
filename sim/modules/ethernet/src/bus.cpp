#include "netlab/ethernet/bus.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <limits>
#include <utility>

#include "netlab/ethernet/formats.hpp"
#include "netlab/ethernet/topology.hpp"
#include "netlab/ethernet/transceiver.hpp"

namespace netlab::ethernet {

using namespace process::kp;
using process::IntrptType;

namespace {
double attr_dbl(ObjId obj, std::string_view name, double fallback) {
    double v = fallback;
    if (auto r = op_ima_obj_attr_get(obj, name, v); !r) return fallback;
    return v;
}
}  // namespace

// ---- bus transmitter --------------------------------------------------------------------------

const FsmDef& BusTransmitter::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "eth_bus_tx";
        d.initial = "init";
        d.states = {{"init", true, "init", "", "read the data rate, register the busy statistic"},
                    {"idle", false, "", "handle", "serialise transmissions on the bus"}};
        d.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        d.attributes = {
            {"data rate", process::AttrValue{kRate10M}, "bits/sec", "bus data rate", {}},
            {"transceiver", process::AttrValue{std::string("bus tx")}, "", "marks the module as a bus transmitter", {}},
        };
        d.intrpts.begsim = true;
        d.doc = "Bus transmitter: transmission delay, busy statistic, abort command.";
        return d;
    }();
    return def;
}

void BusTransmitter::bind(Binder& b) {
    b.exec("init", &BusTransmitter::init_enter);
    b.exec("handle", &BusTransmitter::idle_exit);
}

void BusTransmitter::init_enter() {
    self_ = op_id_self().value_or(process::kInvalidObjId);
    rate_ = attr_dbl(self_, "data rate", kRate10M);
    if (auto s = out_stream_to_peer(self_)) medium_ = s->module;
    if (auto h = op_stat_reg(stat_name::kTxBusy, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) busy_stat_ = *h;
    (void)op_stat_write(busy_stat_, 0.0);
}

void BusTransmitter::start_next() {
    if (queue_.empty()) return;
    packet::Packet pk = std::move(queue_.front());
    queue_.pop_front();
    busy_ = true;
    (void)op_stat_write(busy_stat_, 1.0);
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (auto ev = op_intrpt_schedule_self(now + bit_time(pk.size_bits(), rate_), kTrxTxDone)) done_ = *ev;
    (void)op_pk_send(std::move(pk), 0);  // the medium sees the first bit at once
}

void BusTransmitter::idle_exit() {
    const process::Interrupt& in = intrpt();
    if (in.type == IntrptType::Stream) {
        auto pk = op_pk_get(in.strm);
        if (!pk) return;
        queue_.push_back(std::move(*pk));
        if (!busy_) start_next();
        return;
    }
    if (in.type == IntrptType::Self && in.code == kTrxTxDone) {
        busy_ = false;
        done_ = Evhandle{};
        (void)op_stat_write(busy_stat_, 0.0);
        start_next();
        return;
    }
    if (in.type == IntrptType::Remote && in.code == kTrxAbort) {
        if (busy_) {
            (void)op_ev_cancel_if_pending(done_);
            done_ = Evhandle{};
            busy_ = false;
            (void)op_stat_write(busy_stat_, 0.0);
            if (medium_ != process::kInvalidObjId) (void)op_intrpt_force_remote(kTrxAbort, medium_);
        }
        start_next();
    }
}

// ---- bus receiver -----------------------------------------------------------------------------

const FsmDef& BusReceiver::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "eth_bus_rx";
        d.initial = "init";
        // The `init` state and the begsim interrupt prime the machine: without them the very
        // first invocation would only *enter* the unforced state and the exit executive would
        // run one interrupt late, delaying every frame by one arrival.
        d.states = {{"init", true, "", "", "primed by the begsim interrupt"},
                    {"idle", false, "", "handle", "hand the frame to the MAC"}};
        d.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "default", "", "tr_1"}};
        d.attributes = {
            {"transceiver", process::AttrValue{std::string("bus rx")}, "", "marks the module as a bus receiver", {}},
            {"data rate", process::AttrValue{kRate10M}, "bits/sec", "bus data rate", {}},
        };
        d.intrpts.begsim = true;
        d.doc = "Bus receiver: the medium has already timed the reception.";
        return d;
    }();
    return def;
}

void BusReceiver::bind(Binder& b) { b.exec("handle", &BusReceiver::idle_exit); }

void BusReceiver::idle_exit() {
    const process::Interrupt& in = intrpt();
    if (in.type != IntrptType::Stream) return;
    if (auto pk = op_pk_get(in.strm)) (void)op_pk_send(std::move(*pk), 0);
}

// ---- bus medium -------------------------------------------------------------------------------

const FsmDef& BusMedium::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "eth_bus_medium";
        d.initial = "init";
        d.states = {{"init", true, "init", "", "read the tap offsets, register the per-tap statistics"},
                    {"idle", false, "", "handle", "carrier sense, collisions and delivery"}};
        d.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        d.attributes = {{"data rate", process::AttrValue{kRate10M}, "bits/sec", "bus data rate", {}}};
        d.intrpts.begsim = true;
        d.doc = "Shared coax medium: per-tap carrier sense, collision detection and delivery.";
        return d;
    }();
    return def;
}

void BusMedium::bind(Binder& b) {
    b.exec("init", &BusMedium::init_enter);
    b.exec("handle", &BusMedium::idle_exit);
}

void BusMedium::init_enter() {
    self_ = op_id_self().value_or(process::kInvalidObjId);
    rate_ = attr_dbl(self_, "data rate", kRate10M);
    ifs_ = bit_time(kIfsSize, rate_);
    for (const StreamRef& s : in_streams_of(self_)) {
        Tap t;
        t.index = s.index;
        t.tx = s.module;
        t.offset = SimTime::from_seconds(attr_dbl(self_, std::format("tap {} offset", s.index), 0.0));
        if (static_cast<std::size_t>(s.index) >= taps_.size()) taps_.resize(static_cast<std::size_t>(s.index) + 1);
        taps_[static_cast<std::size_t>(s.index)] = t;
    }
    for (const Tap& t : taps_) {
        if (t.tx == process::kInvalidObjId) continue;
        auto m = op_kp_module_of(t.tx);
        if (m && (*m)->partition() != module().partition()) {
            // The medium and its taps exchange zero-delay events, so they must share a partition.
            (void)op_sim_end("Ethernet bus: a tap is in another partition "
                             "(a bus and its stations must share one partition)");
            return;
        }
    }
    carrier_.resize(taps_.size());
    collision_.resize(taps_.size());
    for (std::size_t i = 0; i < taps_.size(); ++i) {
        if (auto h = op_stat_reg(std::format("{} {}", stat_name::kBusBusy, i), OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL))
            carrier_[i] = *h;
        if (auto h = op_stat_reg(std::format("{} {}", stat_name::kBusCollision, i), OPC_STAT_INDEX_NONE,
                                 OPC_STAT_LOCAL))
            collision_[i] = *h;
        (void)op_stat_write(carrier_[i], 0.0);
        (void)op_stat_write(collision_[i], 0.0);
    }
}

int BusMedium::tap_of_module(ObjId module) const {
    for (const Tap& t : taps_)
        if (t.tx == module) return t.index;
    return -1;
}

void BusMedium::write_tap_stats(const Tap& t) {
    const std::size_t i = static_cast<std::size_t>(t.index);
    if (i >= carrier_.size()) return;
    (void)op_stat_write(carrier_[i], t.busy > 0 ? 1.0 : 0.0);
    (void)op_stat_write(collision_[i], t.collision ? 1.0 : 0.0);
}

void BusMedium::carrier_on(Tap& t, int transmission) {
    ++t.busy;
    const bool collision = t.busy > 1;
    if (collision) {
        t.collision = true;
        ++collisions_;
    }
    (void)transmission;
    write_tap_stats(t);
}

void BusMedium::carrier_off(Tap& t, int transmission) {
    if (t.busy > 0) --t.busy;
    const bool was_collision = t.collision;
    if (t.busy == 0) t.collision = false;
    auto it = tx_.find(transmission);
    if (it != tx_.end()) {
        Transmission& tr = it->second;
        const bool deliverable = !was_collision && !tr.aborted && tr.tap != t.index;
        if (deliverable && tr.pk) {
            if (auto copy = op_pk_copy(*tr.pk)) {
                ++delivered_;
                (void)op_pk_send(std::move(*copy), t.index);
            }
        }
    }
    write_tap_stats(t);
}

int BusMedium::alloc_boundary_id() {
    if (!free_boundaries_.empty()) {
        const int id = free_boundaries_.back();
        free_boundaries_.pop_back();
        return id;
    }
    if (next_boundary_ == std::numeric_limits<int>::max()) {
        (void)op_sim_end("Ethernet bus: out of reception-boundary interrupt codes");
        return next_boundary_;
    }
    return next_boundary_++;
}

void BusMedium::release_boundary_id(int id) {
    if (id >= kBusBoundaryBase) free_boundaries_.push_back(id);
}

void BusMedium::on_boundary(int id) {
    auto bit = boundaries_.find(id);
    if (bit == boundaries_.end()) return;
    const Boundary b = bit->second;
    boundaries_.erase(bit);
    release_boundary_id(id);
    if (static_cast<std::size_t>(b.tap) >= taps_.size()) return;
    Tap& t = taps_[static_cast<std::size_t>(b.tap)];
    if (b.on) {
        carrier_on(t, b.transmission);
    } else {
        carrier_off(t, b.transmission);
    }
    auto it = tx_.find(b.transmission);
    if (it != tx_.end() && !b.on) {
        if (--it->second.pending <= 0) {
            if (it->second.pk) (void)op_pk_destroy(*it->second.pk);
            tx_.erase(it);
        }
    }
}

void BusMedium::idle_exit() {
    const process::Interrupt& in = intrpt();
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (in.type == IntrptType::Stream) {
        auto got = op_pk_get(in.strm);
        if (!got) return;
        const int tap = in.strm;
        if (static_cast<std::size_t>(tap) >= taps_.size()) {
            (void)op_pk_destroy(*got);
            return;
        }
        Transmission tr;
        tr.id = next_tx_++;
        tr.tap = tap;
        tr.start = now;
        tr.end = now + bit_time(got->size_bits(), rate_);
        tr.pk = std::move(*got);
        for (Tap& t : taps_) {
            if (t.tx == process::kInvalidObjId) continue;
            const SimTime d = SimTime::from_ps(std::abs(t.offset.ps() - taps_[static_cast<std::size_t>(tap)].offset.ps()));
            Boundary on{alloc_boundary_id(), tr.id, t.index, true, {}};
            if (auto ev = op_intrpt_schedule_self(now + d, on.id)) on.ev = *ev;
            boundaries_[on.id] = on;
            Boundary off{alloc_boundary_id(), tr.id, t.index, false, {}};
            if (auto ev = op_intrpt_schedule_self(tr.end + d, off.id)) off.ev = *ev;
            boundaries_[off.id] = off;
            ++tr.pending;
        }
        tx_[tr.id] = std::move(tr);
        return;
    }
    if (in.type == IntrptType::Self && in.code >= kBusBoundaryBase) {
        on_boundary(in.code);
        return;
    }
    if (in.type == IntrptType::Remote && in.code == kTrxAbort) {
        // The sending MAC jammed: truncate the transmission and move its end-of-reception
        // boundaries to `now` plus the propagation delay to each tap.
        const int tap = tap_of_module(in.source);
        if (tap < 0) return;
        for (auto& [id, tr] : tx_) {
            if (tr.tap != tap || tr.aborted) continue;
            tr.aborted = true;
            tr.end = now;
            for (auto& [bid, b] : boundaries_) {
                if (b.transmission != id || b.on) continue;
                const SimTime d = SimTime::from_ps(
                    std::abs(taps_[static_cast<std::size_t>(b.tap)].offset.ps() - taps_[static_cast<std::size_t>(tap)].offset.ps()));
                (void)op_ev_cancel_if_pending(b.ev);
                if (auto ev = op_intrpt_schedule_self(now + d, bid)) b.ev = *ev;
            }
        }
    }
}

// ---- eth_defer_v2 -----------------------------------------------------------------------------

const FsmDef& DeferProcess::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "eth_defer_v2";
        d.initial = "init";
        d.states = {{"init", true, "init", "", "register the deference statistic"},
                    {"wait", false, "", "handle", "track the carrier and the interframe spacing"}};
        d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
        d.attributes = {
            {"data rate", process::AttrValue{kRate10M}, "bits/sec", "bus data rate", {}},
            // 802.3 clause 4.2.7.2 puts `interFrameSpacingPart1` in the range 0 .. 2/3 of the
            // gap; see constants.hpp for why 0 is the default.
            {"interframe spacing part1", process::AttrValue{static_cast<std::int64_t>(kIfsPart1Default)},
             "bit times", "802.3 interFrameSpacingPart1: the deferring part of the interframe gap", {}},
        };
        d.intrpts.begsim = true;
        d.doc = "Deference process of the coax MAC: deference goes off one IFS after the carrier.";
        return d;
    }();
    return def;
}

void DeferProcess::bind(Binder& b) {
    b.exec("init", &DeferProcess::init_enter);
    b.exec("handle", &DeferProcess::wait_exit);
}

void DeferProcess::init_enter() {
    const ObjId self = op_id_self().value_or(process::kInvalidObjId);
    rate_ = attr_dbl(self, "data rate", kRate10M);
    ifs_ = bit_time(kIfsSize, rate_);
    std::int64_t part1 = static_cast<std::int64_t>(kIfsPart1Default);
    (void)op_ima_obj_attr_get(self, "interframe spacing part1", part1);
    if (part1 < 0 || part1 > static_cast<std::int64_t>(kIfsPart1Max)) {
        (void)op_sim_end("Ethernet deference: `interframe spacing part1` is outside the range "
                         "802.3 clause 4.2.7.2 allows (0 .. 2/3 of the interframe gap)");
        return;
    }
    ifs_part1_ = bit_time(static_cast<std::uint64_t>(part1), rate_);
    if (auto h = op_stat_reg("deference", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) deference_ = *h;
    if (auto h = op_stat_reg("Ethcoax.Deference Time (sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) def_time_ = *h;
    (void)op_stat_write(deference_, 0.0);
}

// Deference, per IEEE 802.3 clause 4.2.3.2.1. While carrierSense is asserted the station defers;
// when it is deasserted the station times one interFrameGap and then transmits. The gap is timed
// in two parts, and the second part is the whole of this process's subtlety:
//
//   * `interFrameSpacingPart1` - a carrier appearing here is deferred to. The pending release is
//     cancelled and the gap will be timed again from the instant the medium next goes idle;
//   * `interFrameSpacingPart2`, the remainder - a carrier appearing here is NOT deferred to. The
//     station finishes the gap and transmits into it, which is what clause 4.2.3.2.1 a) requires
//     in its own body text: "transmission is initiated independent of the value of carrierSense".
//     If that produces a collision, the collision is the correct outcome and the MAC's
//     collision-detect, jam and backoff path (802.3 clauses 4.2.3.2.4 and 4.2.3.2.5) deals with
//     it. Part 1's length is an attribute, 0 by default: see constants.hpp.
//
// The instant the gap expires is the last instant of Part 2, so a carrier that reaches the tap at
// EXACTLY the instant a station's deference expires can never suppress that station's
// transmission. That case is not a curiosity: on a line of taps it is the generic one. If Z
// transmits and X and Y both defer to it with X nearer Z, then X is released
// `d(Z,X) + gap` after the frame ends and its own carrier needs `d(X,Y)` to reach Y, while Y is
// released at `d(Z,Y) + gap` - and on a line `d(Z,Y) = d(Z,X) + d(X,Y)` exactly, so X's carrier
// arrives at Y at the very instant Y is due to start. Without Part 2 every such pair silently
// avoids the collision that a real segment would have, which is what issue E-V6 of
// sim/docs/ethernet.md measured: 6.5x too few collisions on a loaded six-station segment.
//
// Nothing here depends on the order of two events that carry the same timestamp, which is why the
// rule is a model rule and not an event-priority convention: the release is kept pending whatever
// order the carrier interrupt and the release arrive in.
void DeferProcess::wait_exit() {
    const process::Interrupt& in = intrpt();
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (in.type == IntrptType::Stat && in.stat == 1) {
        if (in.stat_value > 0.0) {
            // Carrier on. Inside Part 2 of a gap we are committed: leave the pending release
            // alone and say nothing, so the station starts transmitting as scheduled.
            if (in_part2(now)) return;
            (void)op_intrpt_clear_self();
            gap_open_ = false;
            if (!deferring_) {
                deferring_ = true;
                defer_start_ = now;
                (void)op_stat_write(deference_, 1.0);
            }
        } else {
            // Carrier off: time one whole gap, and remember when its Part 2 begins.
            gap_open_ = true;
            gap_part2_start_ = now + ifs_part1_;
            (void)op_intrpt_schedule_self(now + ifs_, kBusDeferOff);
        }
        return;
    }
    if (in.type == IntrptType::Self && in.code == kBusDeferOff) {
        gap_open_ = false;
        if (deferring_) {
            deferring_ = false;
            (void)op_stat_write(deference_, 0.0);
            (void)op_stat_write(def_time_, (now - defer_start_).seconds());
        }
        // Carrier sense is a LEVEL, and the release above may have been taken with a carrier on
        // the tap - that is exactly what Part 2 of the gap allows. Say so again at once, so that
        // the MAC sees the truth later: it reads this variable when its backoff expires, and a
        // station whose backoff runs out while the medium is still busy must defer (802.3
        // clause 4.2.3.2.1), not transmit into it. The MAC has already been released by the 0.0
        // written above - one statistic interrupt earlier - so re-asserting here cannot take the
        // transmission away from it.
        if (carrier_on()) {
            deferring_ = true;
            defer_start_ = now;
            (void)op_stat_write(deference_, 1.0);
        }
    }
}

bool DeferProcess::carrier_on() const {
    auto v = op_stat_local_read(1);
    if (!v || *v == OPC_DBL_INVALID) return false;
    return *v > 0.0;
}

void register_bus_models(process::ProcessModelRegistry& reg) {
    (void)reg.add<BusTransmitter>("eth_bus_tx");
    (void)reg.add<BusReceiver>("eth_bus_rx");
    (void)reg.add<BusMedium>("eth_bus_medium");
    (void)reg.add<DeferProcess>("eth_defer_v2");
}

}  // namespace netlab::ethernet
