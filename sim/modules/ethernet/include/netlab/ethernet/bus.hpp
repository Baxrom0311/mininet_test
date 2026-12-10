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
    kBusDeferOff = 201,       // self interrupt of eth_defer_v2
};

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

// `eth_defer_v2`: carrier sense in (instat 1) -> deference out (outstat 0), with one interframe
// spacing after the channel falls idle.
class DeferProcess final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

private:
    void init_enter();
    void wait_exit();

    bool in_part2(SimTime now) const { return gap_open_ && now >= gap_part2_start_; }
    bool carrier_on() const;

    double rate_ = kRate10M;
    SimTime ifs_{};         // the whole interframe gap
    SimTime ifs_part1_{};   // 802.3 interFrameSpacingPart1: the deferring part of the gap
    Stathandle deference_{}, def_time_{};
    bool deferring_ = false;
    SimTime defer_start_{};
    // The interframe gap now being timed, if any: `gap_part2_start_` is the instant from which
    // 802.3 clause 4.2.3.2.1 forbids deferring to a new carrier.
    bool gap_open_ = false;
    SimTime gap_part2_start_{};
};

void register_bus_models(process::ProcessModelRegistry& reg);

}  // namespace netlab::ethernet
