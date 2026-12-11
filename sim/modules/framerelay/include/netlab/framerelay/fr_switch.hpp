#pragma once
// `fr_switch`: the frame-relay switch process model.
//
// One queue module with one subqueue per port. A frame that arrives on port `p` with DLCI `d` is
// looked up in the switching table as (p, d); on a hit its DLCI is rewritten to the outgoing one
// and it is queued for the outgoing port, on a miss it is destroyed. Between the two the
// congestion machinery runs, in the reference's order:
//
//   1. translate the DLCI,
//   2. set FECN if the *outgoing* port's buffer is congested and BECN if the *incoming* port's
//      buffer is congested - so BECN rides on frames travelling against the congestion, and no
//      separate notification frame is ever generated,
//   3. apply the buffer thresholds: discard everything above `Start discarding all frames`,
//      discard DE-marked frames above `Start discarding DE frames`, and (when
//      `Network action on DE bit` is on) set DE on a frame that arrives above
//      `Enable congestion status`,
//   4. queue it, and serve the port at its line rate.
//
// Which of the three thresholds applies is decided from the buffer's occupancy at the instant
// the frame arrives, and from nothing else: there is NO hysteresis on discarding. A buffer that
// has been over `Start discarding all frames` and falls back to, say, 0.85 of capacity goes
// straight back to discarding only DE frames - it does not stay in the discard-everything state
// until it drops below `Stop discarding all frames`. That is what the reference does too: its
// own `discard_DE_status` and `discard_all_status` flags are written but never read in the
// discard decision, whatever its attribute descriptions promise. The only threshold pair with
// memory is the congested/uncongested one: a port is congested from `Enable congestion status`
// until it falls below `Disable congestion status`, and that flag is what drives FECN and BECN.
// `tests/test_congestion.cpp` pins this, so that nobody "fixes" it into a hysteresis ladder and
// quietly stops matching the reference.
#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <vector>

#include "netlab/framerelay/config.hpp"
#include "netlab/framerelay/formats.hpp"
#include "netlab/framerelay/pvc.hpp"
#include "netlab/framerelay/stats.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"

namespace netlab::framerelay {

inline constexpr std::string_view kModelSwitch = "fr_switch";

// Why a frame was not queued.
enum class SwitchDrop : std::uint8_t {
    NoPvc,          // (incoming port, DLCI) is in no PVC of this switch
    BufferFull,     // at or above `Start discarding all frames`
    DeEligible,     // above `Start discarding DE frames` and the frame carried DE
    QueueRefused,   // the subqueue itself refused it (its hard capacity)
    BadOutputPort,  // the table names a port this switch does not have
};

// Counters the tests read. The reference exposes none of these per port - its only loss
// statistic is the network-wide residual error rate - so they are ours, and
// sim/docs/framerelay.md section 7 says so.
struct SwitchCounters {
    std::uint64_t frames_in = 0;
    std::uint64_t frames_out = 0;
    std::uint64_t bits_in = 0;
    std::uint64_t bits_out = 0;
    std::uint64_t dropped_no_pvc = 0;
    std::uint64_t dropped_buffer_full = 0;
    std::uint64_t dropped_de = 0;
    std::uint64_t dropped_queue_refused = 0;
    std::uint64_t dropped_bad_port = 0;
    std::uint64_t de_set_by_network = 0;
    std::uint64_t fecn_set = 0;
    std::uint64_t becn_set = 0;
    std::uint64_t dropped_total() const {
        return dropped_no_pvc + dropped_buffer_full + dropped_de + dropped_queue_refused + dropped_bad_port;
    }
};

class FrSwitch final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    // Readable from outside the run (the tests do).
    const SwitchCounters& counters() const { return c_; }
    const SwitchTable& switch_table() const { return table_; }
    bool congested(std::int32_t port) const;
    // The configuration the model read out of its own attribute tree in `init`; see the note on
    // `FrAccess::config`.
    const SwitchConfig& config() const { return cfg_; }

private:
    // executives
    void init_enter();
    void idle_exit();

    // conditions
    bool is_frame_arrival();
    bool is_service_complete();

    // work
    void handle_arrival(int in_port);
    void handle_service_complete(int port);
    void start_service(std::int32_t port);
    void drop(packet::Packet& frame, SwitchDrop why);
    std::optional<SwitchDrop> insert_status(packet::Packet& frame, std::int32_t out_port);
    void congestion_param_update(std::int32_t port);
    void set_ecn_bits(packet::Packet& frame, std::int32_t in_port, std::int32_t out_port);
    // Writes `Frame Relay.Network Congestion Status` from the per-port state: 1 while any of this
    // switch's output buffers is congested. Call it after changing `congestion_`.
    void write_congestion();
    void write_rer();
    double buffer_bits(std::int32_t port) const;
    double rate_of(std::int32_t port) const;

    SwitchConfig cfg_{};
    SwitchTable table_{};
    // Per port: congested, i.e. the buffer has been above `Enable congestion status` and has
    // not yet fallen below `Disable congestion status`. This one is read: it drives FECN/BECN.
    std::vector<bool> congestion_;
    // Per port: the buffer has been above `Start discarding DE frames` / `Start discarding all
    // frames` and has not yet fallen below the matching `Stop` threshold. These two are kept
    // for diagnostics and for the state the reference keeps, and they are deliberately NOT read
    // by the discard decision - see the note at the top of this file.
    std::vector<bool> discard_de_;
    std::vector<bool> discard_all_;
    std::vector<bool> serving_;       // per port: a frame is on the line right now
    SwitchCounters c_{};
    // Our own residual-error-rate pair. The reference keeps one network-wide pair in a global
    // variable; see deviation FR-D3.
    std::uint64_t rer_sent_ = 0;
    std::uint64_t rer_destroyed_ = 0;
    bool congestion_written_ = false;
    bool last_congestion_ = false;

    process::Stathandle congestion_sh_{};
    process::Stathandle rer_sh_{};
    process::Stathandle cloud_latency_sh_{};
    process::Stathandle cloud_dropped_sh_{};
    process::Stathandle cloud_rx_bits_sh_{};
    process::Stathandle cloud_tx_bits_sh_{};
    process::Stathandle cloud_rx_pkts_sh_{};
    process::Stathandle cloud_tx_pkts_sh_{};
};

}  // namespace netlab::framerelay
