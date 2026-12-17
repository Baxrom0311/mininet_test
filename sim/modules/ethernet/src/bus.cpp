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
//
// Seven states. Three of them are forced (they run and leave in the same invocation) and four
// block waiting for a statistic interrupt:
//
//   INIT       F  read the attributes, register the two statistics, zero the timers
//   DEF_OFF    F  deference may be lowered: write 0 and add the interval that just ended to the
//                 running total. Entered from INIT and from the end of every interframe gap
//   FRM_WAIT      a frame is waiting and deference is off; wait for the medium or for the frame
//   BSY_WAIT      nothing is waiting and the medium is idle; wait for the medium to go busy
//   DEF_ON     F  the medium went busy with nothing of ours waiting: write 1, stamp the interval
//   FREE_WAIT     deferring; wait for the medium to go idle
//   SPACING       time one interframe gap, then go back to DEF_OFF
//
// and fourteen transitions. Thirteen of them are the reference's, and two of those thirteen read
// differently from it; the `eth_defer_v2` state table in sim/docs/ethernet.md has the whole
// machine, both differences and why each is there. The fourteenth, tr_13, is SPACING's default self loop and is discussed where
// SPACING is implemented below.
//
// What the shape buys, and why the two-state machine this replaces could not have it: the release
// at the end of the gap is conditional. DEF_OFF lowers deference when a frame is waiting OR the
// medium is idle, so a station that has a frame in hand when its gap runs out is released into
// whatever carrier sense then says - IEEE 802.3 clause 4.2.3.2.1 a), "transmission is initiated
// independent of the value of carrierSense" - while a station with nothing to send is not released
// at all and goes straight back to DEF_ON. The old machine had no way to tell the two apart,
// because it could not see the MAC's frame-waiting wire, and released both.
//
// Part 1 and Part 2 of the gap (clause 4.2.7.2) are the `interframe spacing part1` attribute. At
// its default of 0 the whole gap is Part 2 and SPACING ignores carrier sense completely, which is
// what the reference does; a positive value makes SPACING defer to a carrier arriving in the first
// Part 1 of the gap and time the gap again from the instant the medium next goes idle.

const FsmDef& DeferProcess::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "eth_defer_v2";
        d.initial = "INIT";
        d.states = {
            {"INIT", true, "init", "", "register the statistics and read the attributes"},
            {"DEF_OFF", true, "def_off", "", "lower deference and bank the interval that ended"},
            {"FRM_WAIT", false, "", "frm_wait", "a frame is waiting and the medium is free"},
            {"BSY_WAIT", false, "", "bsy_wait", "nothing waiting and the medium is free"},
            {"DEF_ON", true, "def_on", "", "raise deference and stamp the interval"},
            {"FREE_WAIT", false, "", "free_wait", "deferring: wait for the medium to go idle"},
            {"SPACING", false, "", "spacing_exit", "time one interframe gap"},
        };
        // Declaration order is evaluation order; `default` is always tried last.
        d.transitions = {
            {"INIT", "DEF_OFF", "", "", "tr_0"},
            {"DEF_OFF", "FRM_WAIT", "FRAME_WAITING_AND_FREE", "", "tr_1"},
            {"DEF_OFF", "BSY_WAIT", "FREE_AND_NOTHING_WAITING", "", "tr_2"},
            {"DEF_OFF", "DEF_ON", "default", "", "tr_3"},
            {"FRM_WAIT", "BSY_WAIT", "FRAME_WAITING_LOW_AND_FREE", "", "tr_4"},
            {"FRM_WAIT", "DEF_ON", "BUSY_AND_NOT_FRAME_WAITING_EDGE", "", "tr_5"},
            {"FRM_WAIT", "FRM_WAIT", "default", "", "tr_6"},
            {"BSY_WAIT", "DEF_ON", "BUSY_HIGH", "", "tr_7"},
            {"BSY_WAIT", "BSY_WAIT", "default", "", "tr_8"},
            {"DEF_ON", "FREE_WAIT", "", "", "tr_9"},
            {"FREE_WAIT", "SPACING", "BUSY_LOW", "START_SPACING", "tr_10"},
            {"FREE_WAIT", "FREE_WAIT", "default", "", "tr_11"},
            {"SPACING", "DEF_OFF", "SPACING_ELAPSED", "", "tr_12"},
            {"SPACING", "SPACING", "default", "", "tr_13"},
        };
        d.attributes = {
            {"data rate", process::AttrValue{kRate10M}, "bits/sec", "bus data rate", {}},
            // 802.3 clause 4.2.7.2 puts `interFrameSpacingPart1` in the range 0 .. 2/3 of the
            // gap; see constants.hpp for why 0 is the default.
            {"interframe spacing part1", process::AttrValue{static_cast<std::int64_t>(kIfsPart1Default)},
             "bit times", "802.3 interFrameSpacingPart1: the deferring part of the interframe gap", {}},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"double rate_",
                        "SimTime ifs_, ifs_part1_",
                        "Stathandle deference_",
                        "SimTime def_on_time_",
                        "bool frame_waiting_",
                        "Evhandle gap_ev_",
                        "SimTime part2_start_",
                        "bool gap_abandoned_"};
        // No begin-simulation interrupt, and none is needed: INIT and DEF_OFF are both forced and
        // DEF_OFF decides on the two wire LEVELS rather than on the edge that woke it, so the
        // process's first invocation - whichever statistic interrupt it is - initialises the model
        // and is then acted on correctly in the same breath. The old two-state machine had to
        // enable it, because its unforced `wait` state would otherwise have swallowed the first
        // carrier edge (sim/docs/process.md section 2).
        d.intrpts.begsim = false;
        d.doc = "Deference process of the coax MAC: the deference variable and the deference time.";
        return d;
    }();
    return def;
}

void DeferProcess::bind(Binder& b) {
    b.exec("init", &DeferProcess::init_enter);
    b.exec("def_off", &DeferProcess::def_off_enter);
    b.exec("def_on", &DeferProcess::def_on_enter);
    b.exec("START_SPACING", &DeferProcess::spacing_enter);
    b.exec("spacing_exit", &DeferProcess::spacing_exit);
    b.exec("frm_wait", &DeferProcess::frm_wait_exit);
    b.exec("bsy_wait", &DeferProcess::bsy_wait_exit);
    b.exec("free_wait", &DeferProcess::free_wait_exit);

    b.cond("FRAME_WAITING_AND_FREE", &DeferProcess::c_waiting_and_idle);
    b.cond("FREE_AND_NOTHING_WAITING", &DeferProcess::c_idle_and_nothing_waiting);
    b.cond("FRAME_WAITING_LOW_AND_FREE", &DeferProcess::c_frame_waiting_low_and_idle);
    b.cond("BUSY_AND_NOT_FRAME_WAITING_EDGE", &DeferProcess::c_busy_without_frame_edge);
    b.cond("BUSY_HIGH", &DeferProcess::c_busy_high);
    b.cond("BUSY_LOW", &DeferProcess::c_busy_low);
    b.cond("SPACING_ELAPSED", &DeferProcess::c_spacing_elapsed);
}

double DeferProcess::instat_level(int index) const {
    auto v = op_stat_local_read(index);
    // A wire nothing has written to yet reads as invalid. The reference ends the run on that,
    // because its kernel keeps a statistic wire's level live from the instant the source
    // registers the statistic; ours only updates an input level when an interrupt is delivered
    // over the wire, so a wire that has not carried one yet is the ordinary state of affairs at
    // the first invocation and 0 is the right reading of it.
    if (!v || *v == OPC_DBL_INVALID) return 0.0;
    return *v;
}

bool DeferProcess::on_carrier_wire() const {
    const process::Interrupt& in = intrpt();
    return in.type == IntrptType::Stat && in.stat == kDeferCarrierInstat;
}

bool DeferProcess::on_frame_waiting_wire() const {
    const process::Interrupt& in = intrpt();
    return in.type == IntrptType::Stat && in.stat == kDeferFrameWaitingInstat;
}

bool DeferProcess::c_spacing_elapsed() const {
    const process::Interrupt& in = intrpt();
    return in.type == IntrptType::Self && in.code == kBusDeferOff;
}

void DeferProcess::require_stat_interrupt(std::string_view state) {
    if (intrpt().type == IntrptType::Stat) return;
    (void)op_sim_end(std::format("Ethernet deference: state {} was woken by something other than a "
                                 "statistic interrupt, which this model has no meaning for",
                                 state));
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
    def_on_time_ = SimTime{};
    def_off_time_ = SimTime{};
    total_deference_ = SimTime{};
    if (auto h = op_stat_reg("deference", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) deference_ = *h;
    if (auto h = op_stat_reg("Ethcoax.Deference Time (sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) def_time_ = *h;
    // Neither statistic is written here: the reference writes the deference variable only where
    // it changes, in DEF_ON and DEF_OFF, so a station that never hears a carrier publishes no
    // sample at all and the MAC reads the wire as free. INIT is reached from the first interrupt
    // and DEF_OFF follows it in the same invocation, so the first sample is never late.
}

// Deference may go off. The reference lowers it when a frame is waiting OR the medium is free,
// and that disjunction is the model's whole decision: a station holding a frame is released even
// into a live carrier, a station holding nothing is not released at all and tr_3 takes it
// straight back to DEF_ON, where the interval it is already inside is re-stamped.
//
// tr_3 also catches the case the reference leaves to its carrier-sense wire. A station released
// into a live carrier has to go on deferring to it, or its BACKOFF would expire later in the same
// busy period and read the medium as free: so when the medium is still busy here, whether or not
// a frame is waiting, the next state is DEF_ON and the level is raised again at this same instant.
// The reference reaches the same place because its carrier sense counts the receptions
// overlapping at the tap and so gives it an edge whenever another station joins or leaves; ours
// is a 0/1 level and gives none. The 0 written below is what the MAC acts on and it is written
// first, so raising the level again cannot take that transmission away.
//
// The interval accounting is the reference's, including the part that looks like an accident and
// is not: `def_on_time` starts at zero, so if the very first DEF_OFF lowers deference the whole
// span from t = 0 is banked as deference time, and an interval that DEF_ON re-stamps without a
// DEF_OFF in between is dropped from the total rather than added to it. Both are visible in
// `Ethcoax.Deference Time (sec)` and both are reproduced, because the statistic is only worth
// comparing with the reference's if it is computed the way the reference computes it.
void DeferProcess::def_off_enter() {
    sample_carrier();
    sample_frame_waiting();
    if (!frame_waiting_ && carrier_sense_) return;
    def_off_time_ = op_sim_time().value_or(SimTime{});
    total_deference_ = total_deference_ + (def_off_time_ - def_on_time_);
    (void)op_stat_write(def_time_, total_deference_.seconds());
    (void)op_stat_write(deference_, 0.0);
}

void DeferProcess::def_on_enter() {
    def_on_time_ = op_sim_time().value_or(SimTime{});
    (void)op_stat_write(deference_, 1.0);
}

// One interframe gap, timed from the instant the medium went idle.
//
// The reference switches both statistic wires off for the whole gap and switches them on again on
// the way out, so the only thing that can happen in this state is the gap running out. We leave
// them on and ignore what arrives instead - tr_13, the one transition this machine has that the
// reference's does not - because in our kernel a disabled statistic interrupt is dropped before
// the input level behind it is updated, and DEF_OFF is about to read exactly those two levels.
// Delivering and ignoring an edge leaves the levels true and the state machine unmoved, which is
// what the reference gets from disabling the interrupts; dropping it would leave DEF_OFF reading
// the medium as it was one edge ago.
// The gap is armed by the transition into SPACING rather than by entering the state, because
// tr_13 re-enters SPACING and an enter executive runs again on a self loop: arming there would
// start the gap over every time an edge arrived during it.
void DeferProcess::spacing_enter() {
    const SimTime now = op_sim_time().value_or(SimTime{});
    part2_start_ = now + ifs_part1_;
    gap_abandoned_ = false;
    if (auto ev = op_intrpt_schedule_self(now + ifs_, kBusDeferOff)) gap_ev_ = *ev;
}

void DeferProcess::spacing_exit() {
    const process::Interrupt& in = intrpt();
    if (in.type != IntrptType::Stat || in.stat != kDeferCarrierInstat) return;
    if (ifs_part1_ <= SimTime{}) return;  // the whole gap is Part 2: nothing here can move us
    const SimTime now = op_sim_time().value_or(SimTime{});
    sample_carrier();
    if (carrier_sense_) {
        // 802.3 clause 4.2.3.2.1: a carrier inside Part 1 is deferred to. Drop the pending
        // release; the gap will be timed again from the instant the medium next goes idle. The
        // instant Part 2 begins already belongs to Part 2, so the test is strict.
        if (now < part2_start_) {
            (void)op_ev_cancel_if_pending(gap_ev_);
            gap_ev_ = Evhandle{};
            gap_abandoned_ = true;
        }
        return;
    }
    if (gap_abandoned_) {
        part2_start_ = now + ifs_part1_;
        gap_abandoned_ = false;
        if (auto ev = op_intrpt_schedule_self(now + ifs_, kBusDeferOff)) gap_ev_ = *ev;
    }
}

// The three waiting states. Each refreshes exactly the wires its own transitions read, which is
// how the reference reads them: FRM_WAIT needs both, the other two only carrier sense.
void DeferProcess::frm_wait_exit() {
    require_stat_interrupt("FRM_WAIT");
    sample_carrier();
    sample_frame_waiting();
}

void DeferProcess::bsy_wait_exit() {
    require_stat_interrupt("BSY_WAIT");
    sample_carrier();
}

void DeferProcess::free_wait_exit() {
    require_stat_interrupt("FREE_WAIT");
    sample_carrier();
}

void register_bus_models(process::ProcessModelRegistry& reg) {
    (void)reg.add<BusTransmitter>("eth_bus_tx");
    (void)reg.add<BusReceiver>("eth_bus_rx");
    (void)reg.add<BusMedium>("eth_bus_medium");
    (void)reg.add<DeferProcess>("eth_defer_v2");
}

}  // namespace netlab::ethernet
