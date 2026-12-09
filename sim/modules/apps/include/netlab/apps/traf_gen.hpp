#pragma once
// The traffic generators of the `traf_gen` model family (spec 15): `simple_source` (a constant
// packet source driven by two distributions) and `bursty_source` (an ON/OFF source).
//
// The process module ships a textbook `simple_source` of its own (netlab::process::models);
// this one carries the real model's attribute set, symbols, interrupt codes and statistics, so
// the two are registered under the same name in different networks, never in the same one.
#include <cstdint>
#include <optional>
#include <string>

#include "netlab/apps/dist.hpp"
#include "netlab/process/process.hpp"
#include "netlab/process/types.hpp"

namespace netlab::apps {

using netlab::process::Evhandle;
using netlab::process::kInvalidObjId;
using netlab::process::ObjId;
using netlab::process::Stathandle;

const process::FsmDef& simple_source_table();
const process::FsmDef& bursty_source_table();

// `simple_source`: interrupt codes START 0, PACKET_GENERATE 1, STOP 2. The first packet leaves
// at the start time itself (the init -> generate transition carries the "generate packet"
// executive), then packets follow at the drawn interarrival spacing.
class SimpleSource final : public process::Process {
public:
    const process::FsmDef& fsm() const override { return simple_source_table(); }
    void bind(process::Binder& b) override;

    static constexpr int kCodeStart = 0;
    static constexpr int kCodeGenerate = 1;
    static constexpr int kCodeStop = 2;
    static constexpr double kInfinity = -1.0;  // the number behind the symbol `Infinity`

private:
    void init_enter();
    void generate_enter();
    void stop_enter();
    void generate_packet();
    bool is_start() const;
    bool is_generate() const;
    bool is_stop() const;
    bool is_disabled() const;

    DistAttr interarrival_, size_;
    std::string format_;
    double start_ = 10.0, stop_ = kInfinity;
    double last_interarrival_ = 0;
    Evhandle next_{};
    Stathandle bits_sec_, pkts_sec_, size_stat_, interarrival_stat_;
};

// `bursty_source`: interrupt codes START 0, INACTIVE_TO_ACTIVE 10, REMAIN_ACTIVE 20,
// ACTIVE_TO_INACTIVE 30.
class BurstySource final : public process::Process {
public:
    const process::FsmDef& fsm() const override { return bursty_source_table(); }
    void bind(process::Binder& b) override;

    static constexpr int kCodeStart = 0;
    static constexpr int kCodeOffToOn = 10;
    static constexpr int kCodeOnToOn = 20;
    static constexpr int kCodeOnToOff = 30;
    static constexpr double kNever = -1.0;  // the number behind the symbol `Never`
    static constexpr double kPrecisionGuard = 1e-12;

private:
    void init_enter();
    void off_enter();
    void on_enter();
    static bool is_self(int code);
    bool is_start() const;
    bool is_off_to_on() const;
    bool is_on_to_on() const;
    bool is_on_to_off() const;

    DistAttr on_time_, off_time_, interarrival_, size_;
    // `Segmentation Size` is read and carried but not applied yet (see sim/docs/apps.md).
    double stop_ = kNever, segmentation_ = -1;
    SimTime off_state_start_{};
    Stathandle status_, bits_, bits_sec_, pkts_, pkts_sec_;
    Stathandle gbits_, gbits_sec_, gpkts_, gpkts_sec_;
};

}  // namespace netlab::apps
