#pragma once
// Point-to-point transmitter and receiver process models (the `hub_tx_*` / `hub_rx_*` modules of
// the studied node models) and the shared-bus medium.
//
// The transmitter serialises the frames of its channel, holds `point-to-point transmitter.busy`
// at 1 for the transmission delay and hands the frame to the far receiver after the link's
// propagation delay (the stream delay). The receiver holds `point-to-point receiver.busy` at 1
// from first-bit to last-bit arrival and delivers the frame to its module *before* the falling
// edge of that statistic, which is the event order the MAC and the hub FSMs rely on
// (sim/docs/spec-ethernet-arp.md section 6.2, acceptance test 38).
//
// Timing uses netlab::netmodel's pipeline arithmetic (`stages::transmission_delay`) and its
// `dpt_error`/`dpt_ecc` semantics: `ber` bit errors drawn binomially, a frame rejected when the
// error fraction exceeds the receiver's `ecc threshold`. Ethernet links default to ber = 0.
#include <cstdint>
#include <deque>
#include <string_view>

#include "netlab/core/time.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"

namespace netlab::ethernet {

using process::AttrValue;
using process::Binder;
using process::Evhandle;
using process::FsmDef;
using process::ObjId;
using process::Process;
using process::Stathandle;

namespace stat_name {
inline constexpr std::string_view kTxBusy = "point-to-point transmitter.busy";
inline constexpr std::string_view kRxBusy = "point-to-point receiver.busy";
inline constexpr std::string_view kBusBusy = "bus receiver.busy";
inline constexpr std::string_view kBusCollision = "bus receiver.collision status";
}  // namespace stat_name

// Interrupt codes of the transceivers (self and remote).
enum TrxCode : int {
    kTrxTxDone = 101,   // self: end of transmission
    kTrxRxDone = 102,   // self: end of reception
    kTrxAbort = 103,    // remote: the sender aborted (jam); forwarded to the far receiver
};

// `eth_pt_tx`: one channel, input stream 0 from the MAC/hub, output stream 0 to the far receiver.
class PtpTransmitter final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

private:
    void init_enter();
    void idle_exit();
    void start_next();

    double rate_ = kRate100M;
    bool busy_ = false;
    Evhandle done_{};
    Stathandle busy_stat_{};
    std::deque<packet::Packet> queue_;
    ObjId self_ = process::kInvalidObjId;
    ObjId peer_rx_ = process::kInvalidObjId;
    SimTime prop_delay_{};
};

// `eth_pt_rx`: input stream 0 from the far transmitter, output stream 0 to the MAC/hub.
class PtpReceiver final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

private:
    void init_enter();
    void idle_exit();

    double rate_ = kRate100M;
    double ber_ = 0;
    double ecc_threshold_ = 0;
    Stathandle busy_stat_{};
    Evhandle done_{};
    std::deque<packet::Packet> rx_;  // receptions in flight (one on a point-to-point channel)
    ObjId self_ = process::kInvalidObjId;
};

void register_transceiver_models(process::ProcessModelRegistry& reg);

}  // namespace netlab::ethernet
