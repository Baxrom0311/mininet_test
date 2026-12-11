#pragma once
// `wlan_mac`: the IEEE 802.11 DCF as a process model.
//
// Scope: DCF only. CSMA/CA with physical carrier sense off the receiver's received-power
// statistic, the NAV and virtual carrier sense, SIFS/DIFS/EIFS/slot timing, the contention
// window with binary exponential backoff, ACKs with the short and long retry limits, the
// RTS/CTS exchange with its threshold, the fragmentation threshold, and the beacon and
// association minimum for an infrastructure BSS plus ad-hoc mode.
//
// NOT in scope, deliberately: PCF (no CFP, no polling), 802.11e / EDCA / HCF / block ack,
// 802.11n, roaming between access points, WEP, power save. sim/docs/wireless.md section 8 lists
// what each omission costs.
//
// The FSM state names, the structure of its deference and backoff decisions, the statistic
// names and the attribute names are MEASURED from the reference's own MAC process model; the
// code behind them is this module's own (sim/docs/wireless.md section 9).
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"
#include "netlab/wireless/constants.hpp"
#include "netlab/wireless/frames.hpp"

namespace netlab::wireless {

using process::Binder;
using process::Evhandle;
using process::FsmDef;
using process::ObjId;
using process::Process;
using process::Stathandle;

// Interrupt codes of the MAC. Self codes only.
enum MacCode : int {
    kDeferenceOff = 401,   // the medium has been idle long enough
    kBackoffElapsed = 402, // the backoff counter reached zero
    kFrameTimeout = 403,   // the expected CTS or ACK did not arrive
    kBeaconTime = 404,     // an access point's next beacon
    kNavReset = 405,       // the NAV set from an RTS may be released early
    kCwElapsed = 406,      // the post-transmission contention window ended
};

// Stream indices of the MAC module.
inline constexpr int kStrmFromHigher = 0;
inline constexpr int kStrmFromPhy = 1;
inline constexpr int kStrmToPhy = 0;
inline constexpr int kStrmToHigher = 1;
// Input statistic indices, in the reference's own order (MEASURED, fact 6).
inline constexpr int kInstatRxPower = 0;
inline constexpr int kInstatTxBusy = 1;

enum class BssRole : std::uint8_t { AdHoc = 0, Station, AccessPoint };

class WlanMac final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    // Introspection for tests only; the model never reads these.
    std::int64_t address() const { return my_address_; }
    std::int64_t bss_id() const { return bss_id_; }
    BssRole role() const { return role_; }
    const PhyParams& phy() const { return phy_; }
    int cw() const { return cw_; }
    double backoff_slots() const { return backoff_slots_; }
    bool receiver_busy() const { return receiver_busy_; }
    SimTime nav() const { return nav_; }
    std::size_t queue_size() const { return hld_.size(); }
    std::uint64_t frames_sent() const { return frames_sent_; }
    std::uint64_t frames_received() const { return frames_received_; }
    std::uint64_t acks_sent() const { return acks_sent_; }
    std::uint64_t rts_sent() const { return rts_sent_; }
    std::uint64_t cts_sent() const { return cts_sent_; }
    std::uint64_t retries() const { return retry_events_; }
    std::uint64_t dropped_retry() const { return dropped_retry_; }
    std::uint64_t dropped_overflow() const { return dropped_overflow_; }
    std::uint64_t msdus_delivered() const { return msdus_delivered_; }
    std::uint64_t bits_delivered() const { return bits_delivered_; }
    std::uint64_t fragments_sent() const { return fragments_sent_; }
    std::uint64_t beacons_sent() const { return beacons_sent_; }
    // How many times this station's NAV was advanced by a frame addressed to somebody else -
    // virtual carrier sense doing its job.
    std::uint64_t nav_updates_from_others() const { return nav_updates_; }
    // The reservation the last CTS this station sent carried.
    SimTime last_cts_duration() const { return cts_duration_; }
    std::uint64_t backoff_arms() const { return backoff_arms_; }
    // MSDUs this station took off the air and put back on it for another member of its BSS.
    std::uint64_t relayed() const { return relayed_; }
    std::uint64_t backoff_freezes() const { return backoff_freezes_; }
    std::uint64_t backoff_completions() const { return backoff_completions_; }
    // Frames the ecc stage marked undecodable, which is what makes the station wait an EIFS.
    std::uint64_t bad_frames() const { return bad_frames_; }
    bool waiting_eifs() const { return wait_eifs_; }
    // Partial reassembly buffers thrown away because a new MSDU started or the one in the buffer
    // outlived `Max Receive Lifetime`.
    std::uint64_t reassembly_discards() const { return reassembly_discards_; }
    // Sum of the sizes of the MSDU bodies actually handed to the higher layer. It must equal
    // `bits_delivered()`, which counts what the sender said the MSDU was; a mismatch means a
    // reassembly delivered the wrong packet.
    std::uint64_t body_bits_delivered() const { return body_bits_delivered_; }
    // The indication the MAC last installed for the higher layer (what `ip` and `arp` read).
    struct Indication {
        std::int64_t dest_addr = kUnsetAddr;
        std::int64_t src_addr = kUnsetAddr;
        std::int32_t protocol_type = -1;
    };
    const Indication& last_indication() const { return last_indication_; }
    bool associated() const { return ap_address_ != kApUnconnected; }
    std::int64_t ap_address() const { return ap_address_; }
    const std::vector<double>& drawn_backoffs() const { return drawn_backoffs_; }
    std::string_view state_name() const { return engine().state_name(); }

private:
    // ---- states -----------------------------------------------------------------------------
    void init_enter();
    void bss_init_enter();
    void idle_exit();
    void defer_enter();
    void defer_exit();
    void bkoff_needed_enter();
    void backoff_enter();
    void backoff_exit();
    void transmit_enter();
    void transmit_exit();
    void frm_end_enter();
    void wait_response_exit();

    // ---- conditions -------------------------------------------------------------------------
    bool c_frame_to_transmit() const;
    bool c_medium_is_idle() const;
    bool c_deference_off() const;
    bool c_perform_backoff() const;
    bool c_backoff_completed() const;
    bool c_transmission_complete() const;
    bool c_wait_for_frame() const;
    bool c_response_done() const;

    // ---- helpers ----------------------------------------------------------------------------
    void register_statistics();
    void read_attributes();
    void handle_common_interrupt();
    void note_medium_state();
    void accept_from_higher();
    void accept_from_phy();
    void process_data_frame(packet::Packet& pk, FrameType type);
    void process_control_frame(packet::Packet& pk, FrameType type);
    // An erroneous reception: the station must wait an EIFS instead of a DIFS.
    void note_bad_frame();
    void deliver_to_higher(packet::Packet body, SimTime arrival, std::uint64_t bits,
                           std::int64_t src, std::int32_t protocol);
    void enqueue_relay(packet::Packet body, std::int64_t final_dest, SimTime arrival,
                       std::uint64_t bits, std::int64_t origin, std::int32_t protocol);
    void prepare_next_frame();
    void fragment_current();
    void report_fragment_overflow(std::uint64_t wanted);
    void send_frame(packet::Packet pk, bool control, std::uint64_t mac_bits, double rate);
    packet::Packet build_data_frame(const packet::Packet& body, std::int64_t dest, std::int64_t final_dest,
                                    bool more_frag, int frag_number, bool retry, SimTime duration);
    packet::Packet build_control_frame(FrameType type, std::int64_t rx_addr, SimTime duration);
    packet::Packet build_beacon();
    packet::Packet build_association();
    void schedule_deference();
    void cancel_deference();
    void start_backoff(bool fresh);
    void freeze_backoff();
    void reset_cw();
    void grow_cw();
    void on_success();
    void on_failure(bool short_frame);
    void drop_current(bool retry_limit);
    SimTime ack_timeout() const;
    SimTime cts_timeout() const;
    SimTime data_duration(bool more_frag, std::uint64_t next_frag_mac_bits) const;
    SimTime rts_duration(std::uint64_t data_mac_bits, bool more_frag,
                         std::uint64_t next_frag_mac_bits) const;
    bool medium_idle_now() const;
    SimTime deference_target() const;
    void write_load(std::uint64_t bits);
    void note_sent(FrameType t, std::uint64_t bits);
    void note_rcvd(FrameType t, std::uint64_t bits);
    void log(std::string line) const;

    // ---- identity and configuration ----------------------------------------------------------
    ObjId self_ = process::kInvalidObjId;
    ObjId node_ = process::kInvalidObjId;
    std::int64_t my_address_ = kUnsetAddr;
    std::int64_t bss_id_ = kBssidNotUsed;
    BssRole role_ = BssRole::AdHoc;
    PhyParams phy_{};
    double data_rate_ = 1'000'000.0;        // the configured Data Rate
    double control_rate_ = 1'000'000.0;     // lowest mandatory rate of the technology
    double channel_rate_ = 1'000'000.0;     // the transmitter channel's rate
    // Both thresholds are kept in OCTETS and signed, because -1 is the measured "None".
    std::int64_t rts_threshold_octets_ = kDefaultRtsThresholdOctets;
    std::int64_t frag_threshold_octets_ = kDefaultFragThresholdOctets;
    int short_retry_limit_ = kDefaultShortRetryLimit;
    int long_retry_limit_ = kDefaultLongRetryLimit;
    double rx_power_threshold_w_ = 0.0;
    std::uint64_t buffer_bits_ = 0;         // 0 = unlimited
    SimTime beacon_interval_ = kDefaultBeaconInterval;
    SimTime max_receive_lifetime_ = kDefaultMaxReceiveLifetime;

    // ---- medium state ------------------------------------------------------------------------
    bool receiver_busy_ = false;
    SimTime rcv_idle_time_{};      // when the receiver last went idle
    SimTime nav_{};                // absolute time the NAV expires
    bool wait_eifs_ = false;       // an erroneous frame was seen: wait EIFS, not DIFS
    bool tx_busy_ = false;
    bool tx_complete_seen_ = false;
    // A transition from an unforced state to itself re-runs that state's enter executive, which
    // is correct FSM semantics and a trap for any enter executive with a side effect. TRANSMIT
    // hands a frame to the PHY and BACKOFF arms a timer, so both are guarded: the Ethernet model
    // learned the same lesson and carries the same kind of flag.
    bool transmitting_ = false;

    // ---- the frame in service ----------------------------------------------------------------
    struct Msdu {
        packet::Packet body;
        std::int64_t dest = kBroadcastAddr;
        SimTime arrival;
        std::uint64_t bits = 0;
        std::uint64_t id = 0;
        // Set when this MSDU came off the air and is being relayed by an access point, so its
        // arrival time (and so the Delay it eventually produces) is the original sender's.
        bool relayed = false;
        // MEASURED (fact 33): the higher layer's protocol number travels with the MSDU in the
        // queue entry (the reference's own queue entry carries `protocol_type` and
        // `origination_address` the same way) and is handed back to the receiving higher layer
        // in the indication. Without them `arp` cannot tell an ARP frame from an IP one and
        // cannot learn who sent it.
        std::int32_t protocol = -1;
        std::int64_t origin = kUnsetAddr;   // kUnsetAddr = this station
    };
    std::deque<Msdu> hld_;                  // higher-layer data queue
    std::optional<Msdu> current_;           // the MSDU being transmitted
    std::vector<packet::Packet> fragments_; // its fragments, in order
    std::vector<std::uint64_t> frag_bits_;  // MAC body bits of each fragment
    std::size_t frag_index_ = 0;
    bool media_access_measured_ = false;

    int short_retry_count_ = 0;
    int long_retry_count_ = 0;
    int cw_ = 31;
    double backoff_slots_ = kBackoffSlotsUnset;
    SimTime backoff_target_{};
    Evhandle backoff_ev_{}, defer_ev_{}, timeout_ev_{}, beacon_ev_{}, nav_ev_{};
    bool backoff_pending_ = false;
    bool need_backoff_ = false;
    FrameType expected_ = FrameType::None;
    FrameType response_to_send_ = FrameType::None;
    std::int64_t response_to_ = kUnsetAddr;
    double response_rate_ = 1'000'000.0;
    bool rts_in_flight_ = false;
    // Whether the MSDU in hand is above the RTS threshold, which is what decides WHICH retry
    // counter a failure increments. MEASURED (fact 31):
    //   if (last tx was an RTS || the frame did not require RTS) short++; else long++;
    // so an unprotected data frame counts as SHORT and only an RTS-protected one counts as LONG.
    bool rts_required_ = false;
    bool cts_received_ = false;
    bool ack_received_ = false;
    bool response_timeout_ = false;
    // When the response we owe (or the frame that follows a CTS) may go out: the end of the
    // frame that triggered it plus a SIFS. The deference clock cannot be used for this, because
    // it measures idleness and the medium is still busy when the frame is handed to us.
    SimTime response_due_{};
    std::uint64_t nav_updates_ = 0;
    std::uint64_t relayed_ = 0;
    // Set when a running backoff is frozen and cleared when it is armed again. It has to be a
    // flag of its own and not "backoff_pending_ is false": the transition condition is evaluated
    // AFTER the exit executive that freezes, so a condition written on backoff_pending_ sees the
    // freeze already undone and the station never reaches DEFER.
    bool backoff_frozen_ = false;
    std::uint64_t backoff_arms_ = 0;
    std::uint64_t backoff_freezes_ = 0;
    std::uint64_t backoff_completions_ = 0;
    SimTime cts_duration_{};                // the reservation a CTS we owe must carry
    // Per-source reassembly. A buffer belongs to exactly one MSDU: it is thrown away when a
    // fragment number 0 arrives (a new MSDU has started, so whatever is held can never be
    // completed), when the sequence number changes, and when it has been held longer than
    // `Max Receive Lifetime` - which is what that measured attribute is for (fact 34).
    struct Reassembly {
        std::vector<packet::Packet> frags;
        std::uint32_t seq = 0;
        std::uint32_t next_frag = 0;
        SimTime first_seen;
    };
    std::map<std::int64_t, Reassembly> reassembly_;  // per source
    bool sending_response_ = false;
    bool sending_beacon_ = false;
    bool sending_association_ = false;
    std::uint32_t seq_counter_ = 0;
    std::uint32_t current_seq_ = 0;
    std::int64_t ap_address_ = kApUnconnected;
    std::map<std::int64_t, std::uint32_t> last_seq_;   // duplicate detection, per source
    std::map<std::int64_t, bool> associated_stations_;  // access point side

    // ---- counters and statistics -------------------------------------------------------------
    std::uint64_t frames_sent_ = 0, frames_received_ = 0, fragments_sent_ = 0;
    std::uint64_t acks_sent_ = 0, rts_sent_ = 0, cts_sent_ = 0, beacons_sent_ = 0;
    std::uint64_t retry_events_ = 0, dropped_retry_ = 0, dropped_overflow_ = 0;
    std::uint64_t msdus_delivered_ = 0, bits_delivered_ = 0, msdu_counter_ = 0;
    std::uint64_t body_bits_delivered_ = 0;
    std::uint64_t bad_frames_ = 0, reassembly_discards_ = 0;
    Indication last_indication_{};
    std::vector<double> drawn_backoffs_;

    Stathandle load_bits_, load_pk_, throughput_, delay_, mac_delay_, retrans_, backoff_stat_;
    Stathandle queue_size_, data_sent_bits_, data_sent_pk_, data_rcvd_bits_, data_rcvd_pk_;
    Stathandle ctrl_sent_bits_, ctrl_sent_pk_, ctrl_rcvd_bits_, ctrl_rcvd_pk_;
    Stathandle mgmt_sent_bits_, mgmt_sent_pk_, mgmt_rcvd_bits_, mgmt_rcvd_pk_;
    Stathandle drop_retry_bits_, drop_retry_pk_, drop_of_bits_, drop_of_pk_, ap_conn_;
    Stathandle g_throughput_, g_delay_, g_load_, g_mac_delay_, g_retrans_, g_drop_retry_, g_drop_of_;
};

void register_mac_model(process::ProcessModelRegistry& reg);

}  // namespace netlab::wireless
