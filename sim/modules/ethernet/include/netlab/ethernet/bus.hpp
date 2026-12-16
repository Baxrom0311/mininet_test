#pragma once
// Shared coax Ethernet (the `ethcoax` models): the bus medium, the bus transceivers and
// `eth_defer_v2`, the deference process driven by statistic wires.
// See sim/docs/spec-ethernet-arp.md section 8.
//
// The medium is one process module per bus. Every tap hands it a frame at the *start* of the
// transmission (zero-delay stream, so the bus and its taps share a partition) together with the
// transmission delay; the medium then produces, for every tap, the carrier-sense and collision
// statistics at the right times (pairwise propagation delay = |offset_i - offset_j|, where the
// per-tap offset is the tap's distance from the bus origin expressed in seconds) and delivers
// the frame to the taps that heard it without an overlap.
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"

namespace netlab::ethernet {

using process::Binder;
using process::Evhandle;
using process::FsmDef;
using process::ObjId;
using process::Process;
using process::Stathandle;

enum BusCode : int {
    kBusBoundaryBase = 1000,  // self interrupts of the medium: boundary id
    kBusDeferOff = 201,       // self interrupt of eth_defer_v2: the interframe gap has run out
};

// The deference process's two input statistic wires.
inline constexpr int kDeferFrameWaitingInstat = 0;  // `Ethcoax.Frame Waiting`, from the MAC
inline constexpr int kDeferCarrierInstat = 1;       // the medium's per-tap carrier sense

// `eth_bus_tx`: serialises transmissions on the bus and reports `transmitter.busy`.
class BusTransmitter final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

private:
    void init_enter();
    void idle_exit();
    void start_next();

    double rate_ = kRate10M;
    bool busy_ = false;
    Evhandle done_{};
    Stathandle busy_stat_{};
    std::deque<packet::Packet> queue_;
    ObjId self_ = process::kInvalidObjId;
    ObjId medium_ = process::kInvalidObjId;
};

// `eth_bus_rx`: hands a frame the medium delivered to the MAC.
class BusReceiver final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

private:
    void idle_exit();
};

// The bus medium.
class BusMedium final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    std::uint64_t collisions() const { return collisions_; }
    std::uint64_t delivered() const { return delivered_; }
    // Introspection for tests: how many distinct boundary interrupt codes were ever needed.
    int boundary_ids_allocated() const { return next_boundary_ - kBusBoundaryBase; }

private:
    struct Tap {
        int index = 0;
        ObjId tx = process::kInvalidObjId;  // the tap's bus transmitter (our input stream)
        SimTime offset{};                   // distance from the bus origin, in seconds
        int busy = 0;                       // number of transmissions currently audible
        bool collision = false;
    };
    struct Transmission {
        int id = 0;
        int tap = 0;
        SimTime start{}, end{};
        std::optional<packet::Packet> pk;
        bool aborted = false;
        int pending = 0;  // boundaries still to come
    };
    struct Boundary {
        int id = 0;
        int transmission = 0;
        int tap = 0;
        bool on = false;  // true: carrier on, false: carrier off (end of reception)
        Evhandle ev{};
    };

    void init_enter();
    void idle_exit();
    void on_boundary(int id);
    // Interrupt code of a reception boundary. Codes are recycled through a free list: every
    // frame consumes two per tap and the ids are interrupt codes, so a counter that only grew
    // would overflow (undefined behaviour, and a wrapped code would be dispatched as something
    // else) after a few hours of simulated time on a busy segment.
    int alloc_boundary_id();
    void release_boundary_id(int id);
    void carrier_on(Tap& t, int transmission);
    void carrier_off(Tap& t, int transmission);
    void write_tap_stats(const Tap& t);
    int tap_of_module(ObjId module) const;

    ObjId self_ = process::kInvalidObjId;
    double rate_ = kRate10M;
    SimTime ifs_{};
    std::vector<Tap> taps_;
    std::map<int, Transmission> tx_;
    std::map<int, Boundary> boundaries_;
    std::vector<Stathandle> carrier_;   // "bus receiver.busy <i>"
    std::vector<Stathandle> collision_; // "bus receiver.collision status <i>"
    int next_tx_ = 1;
    int next_boundary_ = kBusBoundaryBase;
    std::vector<int> free_boundaries_;
    std::uint64_t collisions_ = 0, delivered_ = 0;
};

// `eth_defer_v2`: the deference process of the coaxial MAC. It carries no packets; its whole
// interface is three statistic wires.
//
//   instat 0   frame waiting   `Ethcoax.Frame Waiting`, written by the MAC: 1 while the MAC holds
//                              a frame it has taken off its queue and has not yet put on the wire
//   instat 1   carrier sense   the medium's per-tap `busy` level
//   outstat 0  `deference`     the level the MAC reads: 1 = do not start a transmission
//
// and one more statistic it only records, `Ethcoax.Deference Time (sec)`: the running total of the
// time this station has spent deferring.
//
// Seven states, and the division of labour between them is the point. Deference is raised when the
// medium goes busy with nothing of ours waiting, and it is lowered one interframe gap after the
// medium goes idle again - but a station that has a frame waiting when that gap runs out is
// released whatever carrier sense then says, which is what IEEE 802.3 clause 4.2.3.2.1 a)
// requires and what issue E-V6 of sim/docs/ethernet.md is about.
class DeferProcess final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

private:
    // State executives.
    void init_enter();
    void def_off_enter();
    void def_on_enter();
    void spacing_enter();
    void spacing_exit();
    void frm_wait_exit();
    void bsy_wait_exit();
    void free_wait_exit();

    // Transition conditions. The two levels they read are sampled by the exit executive of the
    // state being left, exactly as the reference samples them, so a condition never reads a wire
    // the state it belongs to has not refreshed.
    bool c_waiting_and_idle() const { return frame_waiting_ && !carrier_sense_; }
    bool c_idle_and_nothing_waiting() const { return !frame_waiting_ && !carrier_sense_; }
    bool c_frame_waiting_low_and_idle() const { return frame_waiting_low() && !carrier_sense_; }
    bool c_busy_without_frame_edge() const { return !on_frame_waiting_wire() && carrier_sense_; }
    bool c_busy_high() const { return on_carrier_wire() && carrier_sense_; }
    bool c_busy_low() const { return on_carrier_wire() && !carrier_sense_; }
    bool c_spacing_elapsed() const;

    bool on_carrier_wire() const;
    bool on_frame_waiting_wire() const;
    bool frame_waiting_low() const { return on_frame_waiting_wire() && !frame_waiting_; }
    // The level on an input statistic wire, 0 while nothing has been written to it yet.
    double instat_level(int index) const;
    void sample_carrier() { carrier_sense_ = instat_level(kDeferCarrierInstat) != 0.0; }
    void sample_frame_waiting() { frame_waiting_ = instat_level(kDeferFrameWaitingInstat) != 0.0; }
    // The reference ends the run when one of these three states is woken by anything but a
    // statistic interrupt; so do we, naming the state.
    void require_stat_interrupt(std::string_view state);

    double rate_ = kRate10M;
    SimTime ifs_{};        // the whole interframe gap
    SimTime ifs_part1_{};  // 802.3 interFrameSpacingPart1: the deferring part of the gap
    Stathandle deference_{}, def_time_{};
    // The interval being timed, and the running total the statistic reports.
    SimTime def_on_time_{}, def_off_time_{}, total_deference_{};
    // The two wire levels, refreshed where the reference refreshes them.
    bool frame_waiting_ = false, carrier_sense_ = false;
    // The interframe gap being timed in SPACING: the pending release, and the instant from which
    // a carrier is no longer deferred to (`interframe spacing part1` past the gap's start).
    Evhandle gap_ev_{};
    SimTime part2_start_{};
    bool gap_abandoned_ = false;
};

void register_bus_models(process::ProcessModelRegistry& reg);

}  // namespace netlab::ethernet
