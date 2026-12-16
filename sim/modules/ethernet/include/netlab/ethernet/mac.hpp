#pragma once
// `ethernet_mac_v2`: the IEEE 802.3 MAC as a process model (queue module, one subqueue).
// Half duplex with CSMA/CD (deference, collision detection, jam, truncated binary exponential
// backoff, attempt and late-collision limits, frame bursting at 1 Gbps), full duplex as a FIFO
// server, hub attachment, shared-bus (ethcoax) attachment, reception filter, VLAN tag handling
// and the statistics of sim/docs/spec-ethernet-arp.md section 5.3.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "netlab/core/time.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/ethernet/shared.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"

namespace netlab::ethernet {

using process::Binder;
using process::Evhandle;
using process::FsmDef;
using process::Interrupt;
using process::ObjId;
using process::Process;
using process::Stathandle;

class EthernetMac final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    // Introspection for tests (never used by the model itself).
    std::int64_t address() const { return my_address_; }
    OpMode mode() const { return mode_; }
    MediumKind medium() const { return medium_; }
    bool on_hub() const { return medium_ == MediumKind::Hub; }
    int attempts() const { return attempts_; }
    int max_backoff() const { return max_backoff_; }
    bool bridge_port() const { return bridge_port_; }
    double bit_rate() const { return bit_rate_; }
    SimTime slot_time() const { return slot_time_; }
    BurstStatus burst_status() const { return svars_ ? svars_->burst : BurstStatus::Off; }
    // Source address the MAC stamped into the last frame it accepted from its higher layer.
    std::int64_t last_tx_src() const { return last_tx_src_; }
    std::uint64_t packets_bursted() const { return packets_bursted_; }

private:
    // enter / exit executives
    void init_enter();
    void init_exit();
    void start_enter();
    void start_exit();
    void drain_stream();
    void unconnected_enter();
    void unconnected_exit();
    void txwait_exit();
    void frm_start_enter();
    void def_wait_enter();
    void def_wait_exit();
    void tx_start_enter();
    void txev_wait_exit();
    void collision_enter();
    void collision_exit();
    void tx_abort_enter();
    void backoff_enter();
    void backoff_exit();
    void frm_end_enter();
    void fdx_exit();

    // conditions
    bool c_unconnected() const;
    bool c_full_duplex() const;
    bool c_frame_arrival() const;
    bool c_queue_empty() const;
    bool c_deference_off() const;
    bool c_deference_on() const;
    bool c_deference_low() const;
    bool c_burst_mode_on() const;
    bool c_coll_det_high() const;
    bool c_xmit_low() const;
    bool c_jam_end() const;
    bool c_backoff_end() const;
    bool c_excess_or_late() const;

    // helpers
    void register_statistics();
    void write_frame_waiting(bool waiting);
    void process_interrupts(bool set_ifg_timer);
    void accept_from_llc();
    void accept_from_phys();
    void fdx_send(packet::Packet pk);
    void schedule_ifg_end();
    bool deference() const;
    double instat_or_zero(int index) const;
    SimTime ifg() const { return ifg_; }
    void write_load_stats(std::uint64_t bits);
    void write_load_falling_edge();
    void write_received_stats(std::uint64_t bits, bool decapsulated);
    void flush_endsim_stats();
    void log(std::string line) const;

    EthShared* shared_ = nullptr;
    MacSvars* svars_ = nullptr;        // our own cells (a hub writes them)
    MacSvars* neighbour_svars_ = nullptr;  // direct half-duplex peer (burst status)

    ObjId self_ = process::kInvalidObjId;
    ObjId node_ = process::kInvalidObjId;
    ObjId tx_ = process::kInvalidObjId;
    ObjId rx_ = process::kInvalidObjId;
    ObjId neighbour_mac_ = process::kInvalidObjId;
    int strm_to_lower_ = -1, strm_from_lower_ = -1;
    int strm_to_higher_ = -1, strm_from_higher_ = -1;

    std::int64_t my_address_ = kUninitAddr;
    std::int64_t my_group_address_ = kUnspecifiedAddr;
    OpMode mode_ = OpMode::FullDuplex;
    MediumKind medium_ = MediumKind::Direct;
    bool promiscuous_ = false;
    bool bridge_port_ = false;
    bool frame_burst_attr_ = true;
    bool frame_burst_usable_ = false;
    double bit_rate_ = kRate100M;
    SimTime slot_time_{};
    SimTime ifg_{};
    SimTime prop_delay_{};

    std::optional<packet::Packet> current_frame_;
    int attempts_ = 0;
    int max_backoff_ = 2;
    int tx_comp_status_ = kStatusOk;
    int reentry_ = 0;
    int cached_code_ = -1;
    SimTime frame_start_time_{};
    SimTime frag_time_{};
    SimTime last_free_{};
    SimTime end_of_gap_time_{};
    Evhandle gap_ev_{};
    SimTime next_transmission_{};
    SimTime burst_start_time_{};
    SimTime burst_end_time_{};
    std::uint64_t packets_bursted_ = 0;
    bool large_pkt_logged_ = false;
    bool endsim_flushed_ = false;
    // Our kernel orders equal-time events by (priority, source module, sequence) rather than by
    // OPNET's interrupt generations, so a remote interrupt (a hub's time-0 Deference_Off) can
    // reach the MAC while it still sits in INIT or START. The state then loops back to itself and
    // the enter executive must not run a second time.
    bool init_entered_ = false;
    bool start_entered_ = false;
    bool start_exit_done_ = false;

    std::optional<packet::Ici> ind_ici_;

    Stathandle load_pk_, load_pksec_, load_bits_, load_bitsec_;
    Stathandle rcv_pk_, rcv_pksec_, rcv_bits_, rcv_bitsec_;
    Stathandle coll_, delay_, gdelay_, attempts_stat_;
    Stathandle burst_onoff_, burst_dur_, burst_size_;
    Stathandle frame_waiting_;  // coax MAC only: the output statistic the defer process reads
    std::int64_t last_tx_src_ = kUninitAddr;
};

}  // namespace netlab::ethernet
