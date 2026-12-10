#include "netlab/wireless/mac.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace netlab::wireless {

using namespace process::kp;
using process::IntrptType;
using process::StatScope;

namespace {

constexpr std::string_view kModel = "wlan_mac";

// The reference guards every interframe-space comparison with a small tolerance so that a
// boundary that should be met exactly is not missed by a floating-point epsilon. Our time is
// integral picoseconds, so no tolerance is needed and this is zero; it is named because the
// comparisons below are the reference's and the reader should see where its epsilon sat.
constexpr SimTime kPrecisionRecovery = SimTime::from_ps(0);

double attr_dbl(ObjId obj, std::string_view name, double fallback) {
    if (auto r = op_ima_obj_attr_get_dbl(obj, name)) return *r;
    return fallback;
}
std::int64_t attr_int(ObjId obj, std::string_view name, std::int64_t fallback) {
    std::int64_t v = fallback;
    if (auto r = op_ima_obj_attr_get(obj, name, v); !r) return fallback;
    return v;
}
std::string attr_str(ObjId obj, std::string_view name, std::string fallback) {
    if (auto r = op_ima_obj_attr_get_str(obj, name)) return *r;
    return fallback;
}

PhyType phy_from_string(std::string_view s) {
    if (s == "Frequency Hopping" || s == "fhss") return PhyType::Fhss;
    if (s == "Direct Sequence" || s == "dsss" || s == "11b") return PhyType::DsssLong;
    if (s == "Direct Sequence Short" || s == "dsss-short") return PhyType::DsssShort;
    if (s == "Infrared" || s == "infra-red") return PhyType::InfraRed;
    if (s == "OFDM (802.11a)" || s == "11a") return PhyType::Ofdm11a;
    if (s == "Extended Rate PHY (802.11g)" || s == "11g" || s == "erp-ofdm") return PhyType::ErpOfdm11g;
    return PhyType::DsssLong;
}

// Duration fields are 16 bits of whole microseconds, as in the standard: round up so the
// reservation is never short.
std::uint64_t duration_us(SimTime t) {
    if (t.ps() <= 0) return 0;
    const std::int64_t us = (t.ps() + 999'999) / 1'000'000;
    return static_cast<std::uint64_t>(std::min<std::int64_t>(us, 65535));
}
SimTime from_duration_us(std::uint64_t us) { return SimTime::from_us(static_cast<std::int64_t>(us)); }

[[maybe_unused]] std::uint64_t bytes_of(std::uint64_t bits) { return (bits + 7) / 8; }

}  // namespace

// ---- the FSM table ---------------------------------------------------------------------------

const FsmDef& WlanMac::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModel);
        d.doc = "IEEE 802.11 DCF. State names and the structure of the deference, backoff and "
                "frame-end decisions follow the reference's own MAC process model; the code is "
                "ours. DCF only: no PCF, no 802.11e, no 802.11n.";
        d.initial = "INIT";
        d.states = {
            {"INIT", true, "init_enter", "", "Reads the Wireless LAN Parameters and registers the statistics."},
            {"BSS_INIT", true, "bss_init_enter", "",
             "Joins the BSS: an access point starts beaconing, a station waits for a beacon."},
            {"IDLE", false, "", "idle_exit",
             "Waits for data from the higher layer or a frame from the PHY."},
            {"DEFER", false, "defer_enter", "defer_exit",
             "Defers until the medium has been free for an interframe space (SIFS for a response, "
             "otherwise DIFS, or EIFS after an erroneous frame) and the NAV has expired."},
            {"BKOFF_NEEDED", true, "bkoff_needed_enter", "",
             "Decides whether this frame needs a backoff before it may be sent."},
            {"BACKOFF", false, "backoff_enter", "backoff_exit",
             "Counts down the backoff, freezing while the medium is busy."},
            {"TRANSMIT", false, "transmit_enter", "transmit_exit",
             "Hands the frame to the transmitter and waits for the busy statistic to fall."},
            {"FRM_END", true, "frm_end_enter", "",
             "Decides the next unforced state after a transmission."},
            {"WAIT_FOR_RESPONSE", false, "", "wait_response_exit",
             "Waits for the CTS or ACK the frame just sent requires."},
        };
        d.transitions = {
            {"INIT", "BSS_INIT", "", "", "tr_init"},
            {"BSS_INIT", "IDLE", "", "", "tr_bss_init"},
            {"IDLE", "TRANSMIT", "c_frame_and_idle", "", "tr_idle_tx"},
            {"IDLE", "DEFER", "c_frame_to_transmit", "", "tr_idle_defer"},
            {"IDLE", "IDLE", "default", "", "tr_idle_idle"},
            {"DEFER", "BKOFF_NEEDED", "c_deference_off", "", "tr_defer_bkoff"},
            {"DEFER", "DEFER", "default", "", "tr_defer_defer"},
            {"BKOFF_NEEDED", "BACKOFF", "c_perform_backoff", "", "tr_bkoff_backoff"},
            {"BKOFF_NEEDED", "TRANSMIT", "default", "", "tr_bkoff_tx"},
            {"BACKOFF", "TRANSMIT", "c_backoff_completed", "", "tr_backoff_tx"},
            {"BACKOFF", "DEFER", "c_backoff_frozen", "", "tr_backoff_defer"},
            {"BACKOFF", "BACKOFF", "default", "", "tr_backoff_backoff"},
            {"TRANSMIT", "FRM_END", "c_transmission_complete", "", "tr_tx_frm_end"},
            {"TRANSMIT", "TRANSMIT", "default", "", "tr_tx_tx"},
            {"FRM_END", "WAIT_FOR_RESPONSE", "c_wait_for_frame", "", "tr_frm_end_wait"},
            {"FRM_END", "DEFER", "c_frame_to_transmit", "", "tr_frm_end_defer"},
            {"FRM_END", "IDLE", "default", "", "tr_frm_end_idle"},
            {"WAIT_FOR_RESPONSE", "FRM_END", "c_response_done", "", "tr_wait_frm_end"},
            {"WAIT_FOR_RESPONSE", "WAIT_FOR_RESPONSE", "default", "", "tr_wait_wait"},
        };
        d.attributes = {
            {std::string(attr::kAddress), std::int64_t{kUnsetAddr}, "", "MAC address; -2 = auto", {}},
            {std::string(attr::kBssIdentifier), std::int64_t{kBssidNotUsed}, "", "BSS identifier; -1 = not used", {}},
            {std::string(attr::kAccessPointFunctionality), std::int64_t{0}, "", "1 = this station is the AP", {}},
            {std::string(attr::kPhysicalCharacteristics), std::string("Direct Sequence"), "", "PHY technology", {}},
            {std::string(attr::kDataRate), 1'000'000.0, "bps", "data-frame rate", {}},
            {std::string(attr::kRtsThreshold), kDefaultRtsThresholdOctets, "octets",
             "MSDUs whose size plus the MPDU header exceeds this use RTS/CTS; -1 = None", {}},
            {std::string(attr::kFragThreshold), kDefaultFragThresholdOctets, "octets",
             "MSDUs above this are fragmented; -1 = None", {}},
            {std::string(attr::kShortRetryLimit), std::int64_t{kDefaultShortRetryLimit}, "", "", {}},
            {std::string(attr::kLongRetryLimit), std::int64_t{kDefaultLongRetryLimit}, "", "", {}},
            {std::string(attr::kRxPowerThreshold), kDefaultRxPowerThresholdDbm, "dBm",
             "a reception below this is not decoded and does not signal carrier", {}},
            {std::string(attr::kBufferSize), std::int64_t{0}, "bits", "higher-layer queue limit; 0 = unlimited", {}},
            {std::string(attr::kApBeaconInterval), kDefaultBeaconInterval.seconds(), "s", "", {}},
            {std::string(attr::kMaxReceiveLifetime), kDefaultMaxReceiveLifetime.seconds(), "s", "", {}},
        };
        d.intrpts.begsim = true;
        return d;
    }();
    return def;
}

void WlanMac::bind(Binder& b) {
    b.exec("init_enter", &WlanMac::init_enter);
    b.exec("bss_init_enter", &WlanMac::bss_init_enter);
    b.exec("idle_exit", &WlanMac::idle_exit);
    b.exec("defer_enter", &WlanMac::defer_enter);
    b.exec("defer_exit", &WlanMac::defer_exit);
    b.exec("bkoff_needed_enter", &WlanMac::bkoff_needed_enter);
    b.exec("backoff_enter", &WlanMac::backoff_enter);
    b.exec("backoff_exit", &WlanMac::backoff_exit);
    b.exec("transmit_enter", &WlanMac::transmit_enter);
    b.exec("transmit_exit", &WlanMac::transmit_exit);
    b.exec("frm_end_enter", &WlanMac::frm_end_enter);
    b.exec("wait_response_exit", &WlanMac::wait_response_exit);

    b.cond("c_frame_to_transmit", &WlanMac::c_frame_to_transmit);
    b.cond("c_frame_and_idle", std::function<bool()>([this] { return c_frame_to_transmit() && c_medium_is_idle(); }));
    b.cond("c_deference_off", &WlanMac::c_deference_off);
    b.cond("c_perform_backoff", &WlanMac::c_perform_backoff);
    b.cond("c_backoff_completed", &WlanMac::c_backoff_completed);
    b.cond("c_backoff_frozen", std::function<bool()>([this] { return backoff_frozen_; }));
    b.cond("c_transmission_complete", &WlanMac::c_transmission_complete);
    b.cond("c_wait_for_frame", &WlanMac::c_wait_for_frame);
    b.cond("c_response_done", &WlanMac::c_response_done);
}

// ---- INIT / BSS_INIT -------------------------------------------------------------------------

void WlanMac::init_enter() {
    self_ = op_id_self().value_or(process::kInvalidObjId);
    node_ = module().node();
    read_attributes();
    register_statistics();
    reset_cw();
    rcv_idle_time_ = module().now();
}

void WlanMac::read_attributes() {
    my_address_ = attr_int(self_, attr::kAddress, kUnsetAddr);
    if (my_address_ == kUnsetAddr) my_address_ = static_cast<std::int64_t>(self_);
    bss_id_ = attr_int(self_, attr::kBssIdentifier, kBssidNotUsed);
    const bool ap = attr_int(self_, attr::kAccessPointFunctionality, 0) != 0;
    role_ = ap ? BssRole::AccessPoint : (bss_id_ == kBssidNotUsed ? BssRole::AdHoc : BssRole::Station);
    data_rate_ = attr_dbl(self_, attr::kDataRate, 1'000'000.0);
    phy_ = phy_params(phy_from_string(attr_str(self_, attr::kPhysicalCharacteristics, "Direct Sequence")),
                      data_rate_);
    control_rate_ = phy_.min_mandatory_rate_bps;
    // The channel rate the medium charges against. The transmitter channel is configured with
    // the data rate, so that is the denominator of every charged size.
    channel_rate_ = data_rate_;
    // MEASURED: the RTS threshold is read in octets and multiplied by 8 exactly as the
    // fragmentation threshold is, with the same -1 ("None") sentinel.
    rts_threshold_octets_ = attr_int(self_, attr::kRtsThreshold, kDefaultRtsThresholdOctets);
    frag_threshold_octets_ = attr_int(self_, attr::kFragThreshold, kDefaultFragThresholdOctets);
    // -1 is the only non-positive value either threshold may take. A zero or negative threshold
    // is not "never" - it would make every MSDU exceed it, and for the fragmentation threshold
    // the fragment count is `size / threshold`, so zero is a division by zero. The reference's
    // attribute range does not admit it; here it is refused loudly instead of crashing.
    auto sane_threshold = [this](std::int64_t v, std::string_view name) {
        if (v == kThresholdNone || v > 0) return v;
        module().network().report({process::RunError::Kind::Kp, self_,
                                   std::string(name) + " must be positive or -1 (None), not " +
                                       std::to_string(v) + "; treating it as None",
                                   module().now()});
        return static_cast<std::int64_t>(kThresholdNone);
    };
    rts_threshold_octets_ = sane_threshold(rts_threshold_octets_, attr::kRtsThreshold);
    frag_threshold_octets_ = sane_threshold(frag_threshold_octets_, attr::kFragThreshold);
    short_retry_limit_ = static_cast<int>(attr_int(self_, attr::kShortRetryLimit, kDefaultShortRetryLimit));
    long_retry_limit_ = static_cast<int>(attr_int(self_, attr::kLongRetryLimit, kDefaultLongRetryLimit));
    // MEASURED (fact 7): the threshold is an attribute in dBm and the model converts it with
    // 10^(dBm/10)/1000 before comparing it with the received-power statistic in W.
    const double dbm = attr_dbl(self_, attr::kRxPowerThreshold, kDefaultRxPowerThresholdDbm);
    rx_power_threshold_w_ = std::pow(10.0, dbm / 10.0) / 1000.0;
    buffer_bits_ = static_cast<std::uint64_t>(std::max<std::int64_t>(0, attr_int(self_, attr::kBufferSize, 0)));
    const double bi = attr_dbl(self_, attr::kApBeaconInterval, kDefaultBeaconInterval.seconds());
    beacon_interval_ = SimTime::from_seconds(bi);
    max_receive_lifetime_ =
        SimTime::from_seconds(attr_dbl(self_, attr::kMaxReceiveLifetime, kDefaultMaxReceiveLifetime.seconds()));
}

void WlanMac::register_statistics() {
    auto local = [](std::string_view n) { return op_stat_reg(n, process::kStatIndexNone, StatScope::Local); };
    auto global = [](std::string_view n) { return op_stat_reg(n, process::kStatIndexNone, StatScope::Global); };
    if (auto h = local(stat::kLoadBits)) load_bits_ = *h;
    if (auto h = local(stat::kLoadPackets)) load_pk_ = *h;
    if (auto h = local(stat::kThroughput)) throughput_ = *h;
    if (auto h = local(stat::kDelay)) delay_ = *h;
    if (auto h = local(stat::kMediaAccessDelay)) mac_delay_ = *h;
    if (auto h = local(stat::kRetransmissionAttempts)) retrans_ = *h;
    if (auto h = local(stat::kBackoffSlots)) backoff_stat_ = *h;
    if (auto h = local(stat::kQueueSize)) queue_size_ = *h;
    if (auto h = local(stat::kDataTrafficSentBits)) data_sent_bits_ = *h;
    if (auto h = local(stat::kDataTrafficSentPackets)) data_sent_pk_ = *h;
    if (auto h = local(stat::kDataTrafficRcvdBits)) data_rcvd_bits_ = *h;
    if (auto h = local(stat::kDataTrafficRcvdPackets)) data_rcvd_pk_ = *h;
    if (auto h = local(stat::kControlTrafficSentBits)) ctrl_sent_bits_ = *h;
    if (auto h = local(stat::kControlTrafficSentPackets)) ctrl_sent_pk_ = *h;
    if (auto h = local(stat::kControlTrafficRcvdBits)) ctrl_rcvd_bits_ = *h;
    if (auto h = local(stat::kControlTrafficRcvdPackets)) ctrl_rcvd_pk_ = *h;
    if (auto h = local(stat::kMgmtTrafficSentBits)) mgmt_sent_bits_ = *h;
    if (auto h = local(stat::kMgmtTrafficSentPackets)) mgmt_sent_pk_ = *h;
    if (auto h = local(stat::kMgmtTrafficRcvdBits)) mgmt_rcvd_bits_ = *h;
    if (auto h = local(stat::kMgmtTrafficRcvdPackets)) mgmt_rcvd_pk_ = *h;
    if (auto h = local(stat::kDroppedRetryBits)) drop_retry_bits_ = *h;
    if (auto h = local(stat::kDroppedRetryPackets)) drop_retry_pk_ = *h;
    if (auto h = local(stat::kDroppedOverflowBits)) drop_of_bits_ = *h;
    if (auto h = local(stat::kDroppedOverflowPackets)) drop_of_pk_ = *h;
    if (auto h = local(stat::kApConnectivity)) ap_conn_ = *h;
    if (auto h = global(stat::kGlobalThroughput)) g_throughput_ = *h;
    if (auto h = global(stat::kGlobalDelay)) g_delay_ = *h;
    if (auto h = global(stat::kGlobalLoad)) g_load_ = *h;
    if (auto h = global(stat::kGlobalMediaAccessDelay)) g_mac_delay_ = *h;
    if (auto h = global(stat::kGlobalRetransmissionAttempts)) g_retrans_ = *h;
    if (auto h = global(stat::kGlobalDroppedRetryBits)) g_drop_retry_ = *h;
    if (auto h = global(stat::kGlobalDroppedOverflowBits)) g_drop_of_ = *h;
    if (queue_size_.valid()) op_stat_write(queue_size_, 0.0);
    if (ap_conn_.valid()) op_stat_write(ap_conn_, role_ == BssRole::AccessPoint ? 1.0 : 0.0);
}

void WlanMac::bss_init_enter() {
    if (role_ == BssRole::AccessPoint && beacon_interval_.ps() > 0) {
        // The first beacon goes out one interval into the run, as a target beacon transmit time.
        if (auto h = op_intrpt_schedule_self(module().now() + beacon_interval_, kBeaconTime)) beacon_ev_ = *h;
    }
}

// ---- medium state ----------------------------------------------------------------------------

void WlanMac::note_medium_state() {
    // MEASURED (fact 7): physical carrier sense is "the received-power statistic exceeds the
    // reception power threshold". The statistic is written by the receiver at the PROPAGATED
    // time, so a nearer station senses the carrier strictly earlier than a further one.
    const auto v = op_stat_local_read(kInstatRxPower);
    if (!v) return;
    const bool busy = *v > rx_power_threshold_w_;
    if (busy == receiver_busy_) return;
    receiver_busy_ = busy;
    if (!busy) rcv_idle_time_ = module().now();
}

bool WlanMac::medium_idle_now() const {
    const SimTime now = module().now();
    // A response (an ACK or a CTS) and the frame that follows a CTS go out a SIFS after the
    // frame that caused them, whatever the medium is doing: that is the whole point of the short
    // interframe space, and MEASURED - the reference's deference condition exempts an ACK from
    // the receiver-busy test.
    if (response_to_send_ != FrameType::None || cts_received_)
        return now + kPrecisionRecovery >= response_due_;
    if (receiver_busy_) return false;
    const SimTime space = wait_eifs_ ? eifs(phy_) : phy_.difs();
    if (now + kPrecisionRecovery < rcv_idle_time_ + space) return false;
    // The NAV is an absolute time and the station must also wait an interframe space after it.
    if (now + kPrecisionRecovery < nav_ + phy_.difs()) return false;
    return true;
}

SimTime WlanMac::deference_target() const {
    const SimTime now = module().now();
    if (response_to_send_ != FrameType::None || cts_received_)
        return response_due_ < now ? now : response_due_;
    const SimTime space = wait_eifs_ ? eifs(phy_) : phy_.difs();
    SimTime t = rcv_idle_time_ + space;
    const SimTime nav_target = nav_ + phy_.difs();
    if (nav_target > t) t = nav_target;
    return t < now ? now : t;
}

void WlanMac::schedule_deference() {
    cancel_deference();
    if (receiver_busy_ && response_to_send_ == FrameType::None && !cts_received_) {
        // Nothing to wait for yet: the deference clock restarts when the medium goes idle.
        return;
    }
    const SimTime t = deference_target();
    // MEASURED (fact 32): the EIFS flag is consumed here, and the station needs a backoff after
    // an EIFS. Consuming it is safe because `note_bad_frame` also pushed the NAV out to
    // `rcv_idle + EIFS - DIFS`, so the `nav + DIFS` term of the deference target keeps the same
    // absolute answer on every later recomputation - which is exactly the device the reference
    // uses for it.
    if (wait_eifs_) {
        wait_eifs_ = false;
        need_backoff_ = true;
    }
    if (auto h = op_intrpt_schedule_self(t, kDeferenceOff)) defer_ev_ = *h;
}

void WlanMac::cancel_deference() {
    if (op_ev_valid(defer_ev_)) (void)op_ev_cancel(defer_ev_);
    defer_ev_ = Evhandle{};
}

// ---- common interrupt handling ---------------------------------------------------------------

void WlanMac::handle_common_interrupt() {
    const auto type = op_intrpt_type();
    if (!type) return;
    switch (*type) {
        case IntrptType::Stat: {
            const int index = op_intrpt_stat().value_or(-1);
            if (index == kInstatRxPower) {
                const bool was = receiver_busy_;
                note_medium_state();
                if (!was && receiver_busy_) {
                    // The medium just went busy: a running backoff freezes.
                    if (backoff_pending_) freeze_backoff();
                } else if (was && !receiver_busy_) {
                    schedule_deference();
                }
            } else if (index == kInstatTxBusy) {
                const double v = op_stat_local_read(kInstatTxBusy).value_or(0.0);
                const bool busy = v > 0.5;
                if (tx_busy_ && !busy) tx_complete_seen_ = true;
                tx_busy_ = busy;
            }
            break;
        }
        case IntrptType::Stream: {
            const int strm = op_intrpt_strm().value_or(-1);
            if (strm == kStrmFromHigher)
                accept_from_higher();
            else if (strm == kStrmFromPhy)
                accept_from_phy();
            break;
        }
        case IntrptType::Self: {
            switch (op_intrpt_code().value_or(-1)) {
                case kBeaconTime:
                    sending_beacon_ = true;
                    if (role_ == BssRole::AccessPoint && beacon_interval_.ps() > 0)
                        if (auto h = op_intrpt_schedule_self(module().now() + beacon_interval_, kBeaconTime))
                            beacon_ev_ = *h;
                    break;
                case kNavReset:
                    nav_ = module().now();
                    break;
                default:
                    break;
            }
            break;
        }
        default:
            break;
    }
}

// ---- the higher layer ------------------------------------------------------------------------

void WlanMac::accept_from_higher() {
    auto got = op_pk_get(kStrmFromHigher);
    if (!got) return;
    packet::Packet body = std::move(*got);
    const std::uint64_t bits = body.size_bits();

    // MEASURED (fact 12): Load is written when the frame arrives from the higher layer, as the
    // value followed immediately by 0.0, so a time-average reduction sees an impulse and not a
    // level that is held for ever.
    write_load(bits);

    std::int64_t dest = kBroadcastAddr;
    int protocol = -1;
    if (const auto& in = intrpt(); in.ici) {
        if (auto v = op_ici_attr_get_int64(*in.ici, "dest_addr")) dest = *v;
        if (auto v = op_ici_attr_get_int64(*in.ici, "protocol_type")) protocol = static_cast<int>(*v);
    }

    if (buffer_bits_ != 0) {
        std::uint64_t queued = 0;
        for (const Msdu& m : hld_) queued += m.bits;
        if (queued + bits > buffer_bits_) {
            ++dropped_overflow_;
            if (drop_of_bits_.valid()) {
                op_stat_write(drop_of_bits_, static_cast<double>(bits));
                op_stat_write(drop_of_bits_, 0.0);
            }
            if (drop_of_pk_.valid()) {
                op_stat_write(drop_of_pk_, 1.0);
                op_stat_write(drop_of_pk_, 0.0);
            }
            if (g_drop_of_.valid()) {
                op_stat_write(g_drop_of_, static_cast<double>(bits));
                op_stat_write(g_drop_of_, 0.0);
            }
            op_pk_destroy(body);
            return;
        }
    }

    Msdu m;
    // MEASURED (fact 13): the end-to-end Delay statistic is `now - the packet's stamp time`, so
    // the clock starts when the MAC takes the MSDU in.
    (void)op_pk_stamp(body);
    m.body = std::move(body);
    m.dest = dest;
    m.arrival = module().now();
    m.bits = bits;
    m.id = ++msdu_counter_;
    m.protocol = static_cast<std::int32_t>(protocol);
    m.origin = my_address_;
    hld_.push_back(std::move(m));
    if (queue_size_.valid()) op_stat_write(queue_size_, static_cast<double>(hld_.size()));
}

void WlanMac::write_load(std::uint64_t bits) {
    if (load_pk_.valid()) {
        op_stat_write(load_pk_, 1.0);
        op_stat_write(load_pk_, 0.0);
    }
    if (load_bits_.valid()) {
        op_stat_write(load_bits_, static_cast<double>(bits));
        op_stat_write(load_bits_, 0.0);
    }
    if (g_load_.valid()) {
        op_stat_write(g_load_, static_cast<double>(bits));
        op_stat_write(g_load_, 0.0);
    }
}

// ---- reception -------------------------------------------------------------------------------

void WlanMac::note_bad_frame() {
    // MEASURED (fact 32): a reception the ecc stage could not accept makes the station defer for
    // an EIFS rather than a DIFS (802.11 9.2.3.4: the EIFS protects the ACK that may follow a
    // frame this station could not decode). The reference sets a flag AND pushes the NAV to
    // `rcv_idle_time + EIFS - DIFS`, so the EIFS survives the flag being consumed; it then needs
    // a backoff before transmitting again.
    ++bad_frames_;
    wait_eifs_ = true;
    need_backoff_ = true;
    // The frame is handed up at the instant its last bit arrived, which is the instant the
    // receiver's power falls, so `now` is the receiver's idle time.
    const SimTime target = module().now() + eifs(phy_) - phy_.difs();
    if (target > nav_) nav_ = target;
}

void WlanMac::accept_from_phy() {
    auto got = op_pk_get(kStrmFromPhy);
    if (!got) return;
    packet::Packet pk = std::move(*got);
    const std::string fmt_of_pk = pk.format() ? pk.format()->name() : std::string{};
    // MEASURED (fact 32): the receiver hands up an erroneous frame too, with the ecc stage's
    // `Accept` field cleared, and the MAC discards it without processing - but not before
    // arming the EIFS. A station that never learns a reception failed waits only a DIFS after a
    // collision, which is both wrong and cheaper than the standard.
    const std::string_view accept_field =
        fmt_of_pk == fmt_name::kWlanControl ? cfd::kAccept : fd::kAccept;
    if (pk.get_int(accept_field).value_or(1) == 0) {
        note_bad_frame();
        op_pk_destroy(pk);
        return;
    }
    // An error-free frame ends an EIFS that is still running (802.11 9.2.3.4).
    if (wait_eifs_) {
        wait_eifs_ = false;
        nav_ = module().now();
    }
    ++frames_received_;
    const std::string& name = fmt_of_pk;
    const bool control = name == fmt_name::kWlanControl;
    const auto type_v = control ? pk.get_uint(cfd::kType) : pk.get_uint(fd::kType);
    const auto type = static_cast<FrameType>(type_v.value_or(static_cast<std::uint64_t>(FrameType::None)));
    note_rcvd(type, pk.size_bits());
    if (control)
        process_control_frame(pk, type);
    else
        process_data_frame(pk, type);
}

void WlanMac::process_control_frame(packet::Packet& pk, FrameType type) {
    const std::int64_t rx_addr = pk.get_int(cfd::kRxAddr).value_or(kUnsetAddr);
    const std::int64_t tx_addr = pk.get_int(cfd::kTxAddr).value_or(kUnsetAddr);
    const SimTime dur = from_duration_us(pk.get_uint(cfd::kDuration).value_or(0));
    const SimTime now = module().now();

    if (rx_addr != my_address_) {
        // Virtual carrier sense: a frame for somebody else still reserves the medium.
        const SimTime until = now + dur;
        if (until > nav_) { nav_ = until; ++nav_updates_; }
        if (type == FrameType::Rts) {
            // 802.11 9.2.5.4: a NAV set from an RTS is released if no frame follows, so that a
            // station that could not hear the CTS does not stay silent for the whole reservation.
            if (op_ev_valid(nav_ev_)) (void)op_ev_cancel(nav_ev_);
            const SimTime reset = now + phy_.sifs + SimTime::from_ps(phy_.slot_time.ps() * 2) +
                                  air_time(phy_, kCtsBits, control_rate_, true);
            if (auto h = op_intrpt_schedule_self(reset, kNavReset)) nav_ev_ = *h;
        }
        op_pk_destroy(pk);
        return;
    }

    switch (type) {
        case FrameType::Rts:
            // Answer with a CTS after SIFS, reserving the rest of the exchange.
            response_to_send_ = FrameType::Cts;
            response_to_ = tx_addr;
            response_rate_ = control_rate_;
            response_due_ = now + phy_.sifs;
            // The CTS carries the RTS's reservation less the SIFS and the CTS itself.
            {
                const SimTime rest = dur - phy_.sifs - air_time(phy_, kCtsBits, control_rate_, true);
                cts_duration_ = rest.ps() > 0 ? rest : SimTime{};
            }
            break;
        case FrameType::Cts:
            if (rts_in_flight_ && expected_ == FrameType::Cts) {
                expected_ = FrameType::None;
                rts_in_flight_ = false;
                if (op_ev_valid(timeout_ev_)) (void)op_ev_cancel(timeout_ev_);
                timeout_ev_ = Evhandle{};
                // The data frame follows the CTS after a SIFS and without a new backoff.
                cts_received_ = true;
                response_due_ = now + phy_.sifs;
            }
            break;
        case FrameType::Ack:
            if (expected_ == FrameType::Ack) {
                expected_ = FrameType::None;
                if (op_ev_valid(timeout_ev_)) (void)op_ev_cancel(timeout_ev_);
                timeout_ev_ = Evhandle{};
                ack_received_ = true;
            }
            break;
        default:
            break;
    }
    op_pk_destroy(pk);
}

void WlanMac::process_data_frame(packet::Packet& pk, FrameType type) {
    const std::int64_t a1 = pk.get_int(fd::kAddress1).value_or(kUnsetAddr);
    const std::int64_t a2 = pk.get_int(fd::kAddress2).value_or(kUnsetAddr);
    const std::int64_t a3 = pk.get_int(fd::kAddress3).value_or(kUnsetAddr);
    const SimTime now = module().now();

    if (type == FrameType::Beacon) {
        const std::int64_t bss = a3;
        if (role_ == BssRole::Station && bss == bss_id_ && ap_address_ != a2) {
            ap_address_ = a2;
            if (ap_conn_.valid()) op_stat_write(ap_conn_, 1.0);
            sending_association_ = true;
        }
        op_pk_destroy(pk);
        return;
    }

    if (type == FrameType::Action) {
        // The association minimum: an access point records the station.
        if (role_ == BssRole::AccessPoint && a1 == my_address_) associated_stations_[a2] = true;
        op_pk_destroy(pk);
        return;
    }

    const bool for_us = a1 == my_address_;
    const bool broadcast = a1 == kBroadcastAddr;
    if (!for_us && !broadcast) {
        const SimTime until = now + from_duration_us(pk.get_uint(fd::kDuration).value_or(0));
        if (until > nav_) { nav_ = until; ++nav_updates_; }
        op_pk_destroy(pk);
        return;
    }

    // An addressed (not broadcast) data frame is acknowledged after SIFS.
    if (for_us) {
        response_to_send_ = FrameType::Ack;
        response_to_ = a2;
        response_rate_ = control_rate_;
        response_due_ = now + phy_.sifs;
    }

    const std::uint32_t seq = static_cast<std::uint32_t>(pk.get_uint(fd::kSequenceControl).value_or(0));
    const auto prev = last_seq_.find(a2);
    const bool duplicate = prev != last_seq_.end() && prev->second == seq;
    last_seq_[a2] = seq;
    if (duplicate) {
        op_pk_destroy(pk);
        return;
    }

    const bool more_frag = pk.get_uint(fd::kMoreFrag).value_or(0) != 0;
    auto body = pk.get_packet(fd::kFrameBody);
    const SimTime arrival = SimTime::from_seconds(pk.get_double(fd::kArrivalTime).value_or(0.0));
    const std::uint64_t msdu_bits = pk.get_uint(fd::kMsduBits).value_or(0);
    const std::uint64_t msdu_id = pk.get_uint(fd::kMsduId).value_or(0);
    const std::int32_t protocol = static_cast<std::int32_t>(pk.get_int(fd::kProtocolType).value_or(-1));
    // Who sent the MSDU, as against who transmitted this frame: on the second hop of a relay
    // address_2 is the access point and the origin field is the station.
    const std::int64_t origin = pk.get_int(fd::kOriginAddr).value_or(a2);
    // The sequence-control field holds the sequence number above the 4-bit fragment number.
    const std::uint32_t frag_num = seq & kFragNumMask;
    const std::uint32_t seq_num = seq >> kFragNumBits;

    // An access point whose BSS holds the final destination relays the MSDU instead of handing
    // it up: in an infrastructure BSS every frame between two members crosses the air twice.
    // The relayed MSDU goes on the AP's own transmit queue and contends like any other.
    const bool relay = role_ == BssRole::AccessPoint && for_us && a3 != my_address_ &&
                       a3 != kUnsetAddr && a3 != kBroadcastAddr;

    if (body) {
        // A partial reassembly is only usable for the MSDU it was started for. Anything else -
        // a fragment number 0 (a new MSDU began, so the held fragments can never be completed),
        // a different sequence number, a gap in the fragment numbers, or a buffer older than
        // `Max Receive Lifetime` (fact 34) - makes it rubbish, and keeping it would deliver the
        // WRONG packet to the higher layer the next time an unfragmented frame arrived from this
        // source: the first held fragment would be handed up as if it were the whole MSDU.
        auto it = reassembly_.find(a2);
        if (it != reassembly_.end()) {
            Reassembly& r = it->second;
            const bool expired =
                max_receive_lifetime_.ps() > 0 && now - r.first_seen > max_receive_lifetime_;
            if (r.frags.empty() || frag_num == 0 || r.seq != seq_num || frag_num != r.next_frag ||
                expired) {
                for (packet::Packet& f : r.frags) op_pk_destroy(f);
                if (!r.frags.empty()) ++reassembly_discards_;
                reassembly_.erase(it);
                it = reassembly_.end();
            }
        }
        const bool continuing = it != reassembly_.end();
        if (more_frag || continuing) {
            Reassembly& r = reassembly_[a2];
            if (r.frags.empty()) {
                r.seq = seq_num;
                r.first_seen = now;
            }
            r.next_frag = frag_num + 1;
            r.frags.push_back(std::move(*body));
            if (!more_frag) {
                // The whole MSDU has arrived; the first fragment carries the original packet.
                packet::Packet whole = std::move(r.frags.front());
                for (std::size_t i = 1; i < r.frags.size(); ++i) op_pk_destroy(r.frags[i]);
                reassembly_.erase(a2);
                // Fragment 0 carries the real MSDU with its abstract size cut down to the
                // fragment's share, so reassembly has to put the MSDU's size back. Clearing the
                // override is not enough: an MSDU from a traffic source is a FORMAT-LESS
                // abstract packet, whose record size is 0, so clearing it handed the higher
                // layer a packet of ZERO bits - invisible in `Delay` and `Throughput`, which are
                // written from the frame's own `msdu_bits`, and fatal to any higher layer that
                // reads the size it was given.
                whole.set_abstract_size(std::nullopt);
                if (msdu_bits != 0 && whole.size_bits() != msdu_bits)
                    whole.set_abstract_size(msdu_bits);
                if (relay)
                    enqueue_relay(std::move(whole), a3, arrival, msdu_bits, origin, protocol);
                else
                    deliver_to_higher(std::move(whole), arrival, msdu_bits, origin, protocol);
            }
        } else if (relay) {
            enqueue_relay(std::move(*body), a3, arrival, msdu_bits, origin, protocol);
        } else {
            deliver_to_higher(std::move(*body), arrival, msdu_bits, origin, protocol);
        }
    }
    (void)msdu_id;
    op_pk_destroy(pk);
}

void WlanMac::enqueue_relay(packet::Packet body, std::int64_t final_dest, SimTime arrival,
                            std::uint64_t bits, std::int64_t origin, std::int32_t protocol) {
    const std::uint64_t n = bits != 0 ? bits : body.size_bits();
    // The relayed MSDU keeps the ORIGINAL sender's stamp, so the Delay statistic the receiving
    // station writes measures the whole path - station to AP to station - and not just the
    // second hop. That is what an end-to-end delay has to mean in an infrastructure BSS.
    if (buffer_bits_ != 0) {
        std::uint64_t queued = 0;
        for (const Msdu& q : hld_) queued += q.bits;
        if (queued + n > buffer_bits_) {
            ++dropped_overflow_;
            if (drop_of_bits_.valid()) {
                op_stat_write(drop_of_bits_, static_cast<double>(n));
                op_stat_write(drop_of_bits_, 0.0);
            }
            if (drop_of_pk_.valid()) {
                op_stat_write(drop_of_pk_, 1.0);
                op_stat_write(drop_of_pk_, 0.0);
            }
            op_pk_destroy(body);
            return;
        }
    }
    Msdu q;
    q.body = std::move(body);
    q.dest = final_dest;
    q.arrival = arrival;
    q.bits = n;
    q.id = ++msdu_counter_;
    q.relayed = true;
    // The relay keeps the ORIGINAL sender's address and protocol number, so the station that
    // finally receives the MSDU is told who sent it and what it is - the reference's relay path
    // passes the originating station's address through its queue entry the same way.
    q.origin = origin;
    q.protocol = protocol;
    hld_.push_back(std::move(q));
    ++relayed_;
    if (queue_size_.valid()) op_stat_write(queue_size_, static_cast<double>(hld_.size()));
}

void WlanMac::deliver_to_higher(packet::Packet body, SimTime arrival, std::uint64_t bits,
                                std::int64_t src, std::int32_t protocol) {
    const SimTime now = module().now();
    const std::uint64_t n = bits != 0 ? bits : body.size_bits();
    ++msdus_delivered_;
    bits_delivered_ += n;
    body_bits_delivered_ += body.size_bits();
    // MEASURED (fact 12/13): Throughput is the bits handed to the higher layer, written as the
    // value then 0.0; Delay is now - the stamp the sending MAC put on the packet.
    if (throughput_.valid()) {
        op_stat_write(throughput_, static_cast<double>(n));
        op_stat_write(throughput_, 0.0);
    }
    if (g_throughput_.valid()) {
        op_stat_write(g_throughput_, static_cast<double>(n));
        op_stat_write(g_throughput_, 0.0);
    }
    SimTime stamped = arrival;
    if (auto st = op_pk_stamp_time_get(body)) stamped = *st;
    const double d = (now - stamped).seconds();
    if (delay_.valid()) op_stat_write(delay_, d);
    if (g_delay_.valid()) op_stat_write(g_delay_, d);

    // MEASURED (fact 33): the indication carries dest_addr, the ORIGINATING station's address
    // and the higher layer's protocol number. `arp` demultiplexes on protocol_type and learns
    // the neighbour's hardware address from src_addr, so neither may be a placeholder: before
    // this they were -1 and 0, which is why the IP-over-WLAN claim in section 7 could not have
    // held.
    last_indication_ = Indication{my_address_, src, protocol};
    if (auto ici = op_ici_create(ici_name::kEthMacInd)) {
        (void)op_ici_attr_set_int64(*ici, "dest_addr", my_address_);
        (void)op_ici_attr_set_int64(*ici, "src_addr", src);
        (void)op_ici_attr_set_int32(*ici, "protocol_type", protocol);
        (void)op_ici_install(std::move(*ici));
    }
    (void)op_pk_send(std::move(body), kStrmToHigher);
    (void)op_ici_install(std::nullopt);
}

void WlanMac::note_sent(FrameType t, std::uint64_t bits) {
    auto pair = [bits](Stathandle& b, Stathandle& p) {
        if (b.valid()) {
            op_stat_write(b, static_cast<double>(bits));
            op_stat_write(b, 0.0);
        }
        if (p.valid()) {
            op_stat_write(p, 1.0);
            op_stat_write(p, 0.0);
        }
    };
    if (is_control(t))
        pair(ctrl_sent_bits_, ctrl_sent_pk_);
    else if (is_management(t))
        pair(mgmt_sent_bits_, mgmt_sent_pk_);
    else
        pair(data_sent_bits_, data_sent_pk_);
}

void WlanMac::note_rcvd(FrameType t, std::uint64_t bits) {
    auto pair = [bits](Stathandle& b, Stathandle& p) {
        if (b.valid()) {
            op_stat_write(b, static_cast<double>(bits));
            op_stat_write(b, 0.0);
        }
        if (p.valid()) {
            op_stat_write(p, 1.0);
            op_stat_write(p, 0.0);
        }
    };
    if (is_control(t))
        pair(ctrl_rcvd_bits_, ctrl_rcvd_pk_);
    else if (is_management(t))
        pair(mgmt_rcvd_bits_, mgmt_rcvd_pk_);
    else
        pair(data_rcvd_bits_, data_rcvd_pk_);
}

// ---- states ----------------------------------------------------------------------------------

void WlanMac::idle_exit() { handle_common_interrupt(); }

void WlanMac::defer_enter() { schedule_deference(); }

void WlanMac::defer_exit() { handle_common_interrupt(); }

void WlanMac::bkoff_needed_enter() {
    // MEASURED: a response (ACK or CTS) never backs off, and neither does the first attempt at a
    // frame that found the medium idle for a DIFS. A backoff is needed when the medium was busy
    // when we wanted to send, after any failure, and after a successful transmission (the
    // post-transmission contention window).
    if (response_to_send_ != FrameType::None) {
        need_backoff_ = false;
        return;
    }
    if (cts_received_) {
        // The data frame of an RTS/CTS exchange follows the CTS after SIFS, with no backoff.
        need_backoff_ = false;
        return;
    }
    need_backoff_ = need_backoff_ || short_retry_count_ + long_retry_count_ > 0;
}

void WlanMac::backoff_enter() {
    // Same guard: re-entering must not re-arm the timer, which would stretch the backoff by the
    // remaining slots every time an interrupt arrived.
    if (backoff_pending_) return;
    // The backoff counter only runs while the medium is idle: arming it during a busy period
    // would undo the freeze that put us here, and the timer would then expire in the middle of
    // somebody else's frame. When that happens the station has to go back through DEFER, wait
    // its interframe space, and resume from there.
    if (!medium_idle_now()) {
        backoff_frozen_ = true;
        return;
    }
    start_backoff(backoff_slots_ == kBackoffSlotsUnset);
}

void WlanMac::backoff_exit() { handle_common_interrupt(); }

void WlanMac::start_backoff(bool fresh) {
    const SimTime now = module().now();
    if (fresh) {
        // MEASURED (fact 14): the slot count is floor(uniform(cw + 1)), i.e. a uniform integer in
        // [0, cw], drawn from the process's own stream; the drawn value is what the
        // `Backoff Slots (slots)` statistic records.
        const double limit = static_cast<double>(cw_) + 1.0;
        const double u = op_dist_uniform(limit).value_or(0.0);
        backoff_slots_ = std::floor(u);
        if (backoff_slots_ < 0.0) backoff_slots_ = 0.0;
        drawn_backoffs_.push_back(backoff_slots_);
    }
    // MEASURED (fact 14, corrected): the statistic write sits OUTSIDE the "draw a fresh value"
    // branch in the reference, next to the timer, so it records the slot count of EVERY arming -
    // a resumed backoff reports the slots that are left. Writing only the fresh draws makes this
    // statistic a sample of the uniform distribution, which it is not; `drawn_backoffs()` is
    // what a test wanting the draws should read.
    if (backoff_stat_.valid()) op_stat_write(backoff_stat_, backoff_slots_);
    backoff_target_ = now + SimTime::from_ps(static_cast<std::int64_t>(backoff_slots_) * phy_.slot_time.ps());
    backoff_pending_ = true;
    backoff_frozen_ = false;
    ++backoff_arms_;
    if (auto h = op_intrpt_schedule_self(backoff_target_, kBackoffElapsed)) backoff_ev_ = *h;
}

void WlanMac::freeze_backoff() {
    if (!backoff_pending_) return;
    ++backoff_freezes_;
    const SimTime now = module().now();
    if (op_ev_valid(backoff_ev_)) (void)op_ev_cancel(backoff_ev_);
    backoff_ev_ = Evhandle{};
    backoff_pending_ = false;
    // MEASURED (fact 14): the slots that remain are ceil((target - now) / slot_time): a partly
    // elapsed slot is kept whole, so the station never gains time from a freeze.
    const std::int64_t rem_ps = backoff_target_.ps() - now.ps();
    if (rem_ps <= 0) {
        backoff_slots_ = 0.0;
        return;
    }
    backoff_slots_ = std::ceil(static_cast<double>(rem_ps) / static_cast<double>(phy_.slot_time.ps()));
}

void WlanMac::reset_cw() { cw_ = phy_.cw_min; }

void WlanMac::grow_cw() {
    const int next = cw_ * 2 + 1;
    cw_ = next > phy_.cw_max ? phy_.cw_max : next;
}

void WlanMac::transmit_enter() {
    // Guard against the self-loop re-entering: TRANSMIT stays the current state until the
    // transmitter's busy statistic falls, and every interrupt that arrives meanwhile runs this
    // enter executive again.
    if (transmitting_) return;
    transmitting_ = true;
    const SimTime now = module().now();
    cancel_deference();
    backoff_pending_ = false;
    backoff_frozen_ = false;
    backoff_slots_ = kBackoffSlotsUnset;

    // A pending response has absolute priority: it is why we deferred only a SIFS.
    if (response_to_send_ != FrameType::None) {
        const FrameType t = response_to_send_;
        response_to_send_ = FrameType::None;
        SimTime dur{};
        if (t == FrameType::Cts) {
            dur = cts_duration_;
            ++cts_sent_;
        } else {
            ++acks_sent_;
        }
        packet::Packet pk = build_control_frame(t, response_to_, dur);
        const std::uint64_t bits = t == FrameType::Cts ? kCtsBits : kAckBits;
        sending_response_ = true;
        send_frame(std::move(pk), true, bits, control_rate_);
        note_sent(t, bits);
        return;
    }

    if (sending_beacon_) {
        sending_beacon_ = false;
        packet::Packet pk = build_beacon();
        ++beacons_sent_;
        const std::uint64_t bits = kDataHeaderBits + kBeaconDsParamSetBits + kBeaconSupportedRatesBits;
        send_frame(std::move(pk), false, bits, control_rate_);
        note_sent(FrameType::Beacon, bits);
        return;
    }

    if (sending_association_) {
        sending_association_ = false;
        packet::Packet pk = build_association();
        const std::uint64_t bits = kDataHeaderBits + 8;
        send_frame(std::move(pk), false, bits, control_rate_);
        note_sent(FrameType::Action, bits);
        return;
    }

    if (!current_) prepare_next_frame();
    if (!current_ || fragments_.empty()) return;

    const std::uint64_t body_bits = frag_bits_[frag_index_];
    const std::uint64_t mac_bits = kDataHeaderBits + body_bits;
    const bool more_frag = frag_index_ + 1 < fragments_.size();
    const std::uint64_t next_bits =
        more_frag ? kDataHeaderBits + frag_bits_[frag_index_ + 1] : 0;

    // RTS/CTS. MEASURED (fact 30): the comparison is
    // (MSDU size + MPDU header) > threshold, in bits, with the threshold in octets times 8 and
    // -1 meaning never; it uses the WHOLE MSDU's size and not the fragment's, and a broadcast
    // MSDU is never protected because there is nobody to send the CTS.
    const bool want_rts = rts_required_ && !cts_received_;
    if (want_rts && !rts_in_flight_) {
        const SimTime dur = rts_duration(mac_bits, more_frag, next_bits);
        packet::Packet pk = build_control_frame(FrameType::Rts, current_->dest, dur);
        rts_in_flight_ = true;
        expected_ = FrameType::Cts;
        ++rts_sent_;
        send_frame(std::move(pk), true, kRtsBits, control_rate_);
        note_sent(FrameType::Rts, kRtsBits);
        return;
    }

    cts_received_ = false;
    response_due_ = SimTime{};
    const std::int64_t immediate = (role_ == BssRole::Station && ap_address_ != kApUnconnected &&
                                    current_->dest != kBroadcastAddr)
                                       ? ap_address_
                                       : current_->dest;
    const SimTime dur = current_->dest == kBroadcastAddr ? SimTime{} : data_duration(more_frag, next_bits);
    packet::Packet pk = build_data_frame(fragments_[frag_index_], immediate, current_->dest, more_frag,
                                         static_cast<int>(frag_index_), short_retry_count_ + long_retry_count_ > 0,
                                         dur);

    // MEASURED (fact 15): the media access delay is recorded when the FIRST fragment starts its
    // FIRST transmission, i.e. the time from the MSDU being handed to the DCF to the moment it
    // reaches the air. It is written once per MSDU, not once per attempt.
    if (frag_index_ == 0 && !media_access_measured_) {
        media_access_measured_ = true;
        const double md = (now - current_->arrival).seconds();
        if (mac_delay_.valid()) op_stat_write(mac_delay_, md);
        if (g_mac_delay_.valid()) op_stat_write(g_mac_delay_, md);
    }

    expected_ = current_->dest == kBroadcastAddr ? FrameType::None : FrameType::Ack;
    ++fragments_sent_;
    send_frame(std::move(pk), false, mac_bits, data_rate_);
    note_sent(FrameType::Data, mac_bits);
}

void WlanMac::transmit_exit() { handle_common_interrupt(); }

void WlanMac::send_frame(packet::Packet pk, bool control, std::uint64_t mac_bits, double rate) {
    charge_air_time(pk, phy_, mac_bits, rate, channel_rate_, control);
    tx_busy_ = true;
    tx_complete_seen_ = false;
    ++frames_sent_;
    (void)op_pk_send(std::move(pk), kStrmToPhy);
}

void WlanMac::prepare_next_frame() {
    if (hld_.empty()) return;
    current_ = std::move(hld_.front());
    hld_.pop_front();
    if (queue_size_.valid()) op_stat_write(queue_size_, static_cast<double>(hld_.size()));
    current_seq_ = seq_counter_;
    seq_counter_ = (seq_counter_ + 1) % kSeqNumWrap;
    short_retry_count_ = 0;
    long_retry_count_ = 0;
    frag_index_ = 0;
    media_access_measured_ = false;
    reset_cw();
    fragment_current();
}

void WlanMac::fragment_current() {
    fragments_.clear();
    frag_bits_.clear();
    rts_required_ = false;
    if (!current_) return;
    const std::uint64_t total = current_->bits;
    // MEASURED (facts 29 and 30, corrected): the reference applies both thresholds when the
    // MSDU's destination is unicast OR the station is a non-AP member of an infrastructure BSS,
    // because such a station sends even a broadcast MSDU to its access point - a unicast MAC
    // destination that acknowledges it. This module sends a broadcast MSDU straight onto the air
    // in every role, so it exempts it in every role; the two agree for an ad-hoc station and an
    // access point and differ for a BSS member's broadcast. Open item 14.
    const bool unicast_on_air = current_->dest >= 0;
    rts_required_ = rts_threshold_octets_ > 0 && unicast_on_air &&
                    total + kDataHeaderBits > static_cast<std::uint64_t>(rts_threshold_octets_) * 8;
    // MEASURED (fact 29): the threshold is an attribute in OCTETS which the model
    // multiplies by 8 to get bits, -1 means "None", the comparison is against the MSDU's own size
    // and NOT against the MAC frame's, and each fragment but the last carries exactly the
    // threshold in bits. `read_attributes` has already refused a non-positive threshold that is
    // not the sentinel, so `limit` below cannot be zero.
    const bool fragmenting = frag_threshold_octets_ > 0 && unicast_on_air &&
                             total > static_cast<std::uint64_t>(frag_threshold_octets_) * 8;
    if (!fragmenting) {
        fragments_.push_back(current_->body);
        frag_bits_.push_back(total);
        return;
    }
    const std::uint64_t limit = static_cast<std::uint64_t>(frag_threshold_octets_) * 8;
    // MEASURED: num_fragments = total / limit, remainder = total - num * limit; a non-zero
    // remainder adds one more fragment, and a zero remainder makes the last fragment a full one.
    std::uint64_t num = total / limit;
    std::uint64_t remainder = total - num * limit;
    if (remainder != 0)
        ++num;
    else
        remainder = limit;
    // MEASURED: more than 16 fragments per MSDU is an error in the reference, which prints a
    // diagnostic naming "Large Packet Processing". Here it drops the MSDU and says so.
    if (num > kMaxFragmentsPerMsdu) {
        report_fragment_overflow(num);
        fragments_.push_back(current_->body);
        frag_bits_.push_back(total);
        return;
    }
    // The first fragment carries the real packet, so the receiver can reassemble by keeping it;
    // the rest are clones of the right abstract size, which is what the air time is charged on.
    for (std::uint64_t i = 0; i < num; ++i) {
        const std::uint64_t take = (i + 1 == num) ? remainder : limit;
        packet::Packet frag = (i == 0)
                                  ? current_->body
                                  : current_->body.clone(
                                        module().network().packet_ids(module().partition()));
        frag.set_abstract_size(take);
        fragments_.push_back(std::move(frag));
        frag_bits_.push_back(take);
    }
}

void WlanMac::report_fragment_overflow(std::uint64_t wanted) {
    module().network().report({process::RunError::Kind::Kp, self_,
            "an MSDU needs " + std::to_string(wanted) + " fragments and at most " +
                std::to_string(kMaxFragmentsPerMsdu) +
                " are allowed; raise the fragmentation threshold or lower the packet size",
            module().now()});
}

packet::Packet WlanMac::build_data_frame(const packet::Packet& body, std::int64_t dest,
                                         std::int64_t final_dest, bool more_frag, int frag_number,
                                         bool retry, SimTime duration) {
    auto fmt = module().network().formats().find(fmt_name::kWlanMac);
    packet::Packet pk = packet::Packet::create(module().network().packet_ids(module().partition()),
                                               module().now(), fmt);
    (void)pk.set_uint(fd::kPlcp, kPlcpOverheadBits);
    (void)pk.set_uint(fd::kType, static_cast<std::uint64_t>(FrameType::Data));
    (void)pk.set_uint(fd::kToDs, role_ == BssRole::Station ? 1u : 0u);
    (void)pk.set_uint(fd::kFromDs, role_ == BssRole::AccessPoint ? 1u : 0u);
    (void)pk.set_uint(fd::kMoreFrag, more_frag ? 1u : 0u);
    (void)pk.set_uint(fd::kRetry, retry ? 1u : 0u);
    (void)pk.set_uint(fd::kDuration, duration_us(duration));
    (void)pk.set_int(fd::kAddress1, dest);
    (void)pk.set_int(fd::kAddress2, my_address_);
    (void)pk.set_int(fd::kAddress3, final_dest);
    (void)pk.set_uint(fd::kSequenceControl,
                      (static_cast<std::uint64_t>(current_seq_) << kFragNumBits) |
                          (static_cast<std::uint64_t>(frag_number) & kFragNumMask));
    (void)pk.set_uint(fd::kMsduId, current_ ? current_->id : 0);
    (void)pk.set_uint(fd::kMsduBits, current_ ? current_->bits : 0);
    (void)pk.set_double(fd::kArrivalTime, current_ ? current_->arrival.seconds() : 0.0);
    (void)pk.set_int(fd::kProtocolType, current_ ? current_->protocol : -1);
    (void)pk.set_int(fd::kOriginAddr,
                     (current_ && current_->origin != kUnsetAddr) ? current_->origin : my_address_);
    // Every frame leaves with Accept set: it is the receiver's ecc stage that clears it.
    (void)pk.set_int(fd::kAccept, 1);
    (void)pk.set_packet(fd::kFrameBody, body);
    return pk;
}

packet::Packet WlanMac::build_control_frame(FrameType type, std::int64_t rx_addr, SimTime duration) {
    auto fmt = module().network().formats().find(fmt_name::kWlanControl);
    packet::Packet pk = packet::Packet::create(module().network().packet_ids(module().partition()),
                                               module().now(), fmt);
    (void)pk.set_uint(cfd::kPlcp, kPlcpOverheadBits);
    (void)pk.set_uint(cfd::kType, static_cast<std::uint64_t>(type));
    (void)pk.set_uint(cfd::kDuration, duration_us(duration));
    (void)pk.set_int(cfd::kRxAddr, rx_addr);
    (void)pk.set_int(cfd::kTxAddr, my_address_);
    (void)pk.set_int(cfd::kAccept, 1);
    return pk;
}

packet::Packet WlanMac::build_beacon() {
    auto fmt = module().network().formats().find(fmt_name::kWlanMac);
    packet::Packet pk = packet::Packet::create(module().network().packet_ids(module().partition()),
                                               module().now(), fmt);
    (void)pk.set_uint(fd::kPlcp, kPlcpOverheadBits);
    (void)pk.set_uint(fd::kType, static_cast<std::uint64_t>(FrameType::Beacon));
    (void)pk.set_int(fd::kAddress1, kBroadcastAddr);
    (void)pk.set_int(fd::kAddress2, my_address_);
    (void)pk.set_int(fd::kAddress3, bss_id_);
    (void)pk.set_double(fd::kBeaconTimestamp, module().now().seconds());
    (void)pk.set_double(fd::kBeaconInterval, beacon_interval_.seconds());
    (void)pk.set_int(fd::kAccept, 1);
    return pk;
}

packet::Packet WlanMac::build_association() {
    auto fmt = module().network().formats().find(fmt_name::kWlanMac);
    packet::Packet pk = packet::Packet::create(module().network().packet_ids(module().partition()),
                                               module().now(), fmt);
    (void)pk.set_uint(fd::kPlcp, kPlcpOverheadBits);
    (void)pk.set_uint(fd::kType, static_cast<std::uint64_t>(FrameType::Action));
    // The association bit goes in its own field: `Accept` belongs to the ecc stage (fact 32).
    (void)pk.set_uint(fd::kAssociation, static_cast<std::uint64_t>(kAssociationBit));
    (void)pk.set_int(fd::kAccept, 1);
    (void)pk.set_int(fd::kAddress1, ap_address_);
    (void)pk.set_int(fd::kAddress2, my_address_);
    (void)pk.set_int(fd::kAddress3, bss_id_);
    return pk;
}

// ---- frame end and responses -----------------------------------------------------------------

void WlanMac::frm_end_enter() {
    // FRM_END is the one place that consumes the outcome of a transmission or of a wait for a
    // response. The exit executive of WAIT_FOR_RESPONSE must NOT consume it, because the
    // transition condition is evaluated after that executive has run.
    tx_complete_seen_ = false;
    transmitting_ = false;
    const SimTime now = module().now();

    if (sending_response_) {
        // An ACK or a CTS has left; nothing follows it.
        sending_response_ = false;
        return;
    }
    if (response_timeout_) {
        response_timeout_ = false;
        const bool was_rts = rts_in_flight_;
        rts_in_flight_ = false;
        expected_ = FrameType::None;
        // MEASURED (fact 31): a failed RTS, or a failed data frame that did not require RTS,
        // counts against the SHORT retry limit; only an RTS-protected data frame counts long.
        on_failure(was_rts || !rts_required_);
        return;
    }
    if (ack_received_) {
        ack_received_ = false;
        if (frag_index_ + 1 < fragments_.size()) {
            // The next fragment follows the ACK after a SIFS and without a new backoff
            // (802.11 9.2.5.5): the station keeps the medium for the whole MSDU.
            ++frag_index_;
            short_retry_count_ = 0;
            need_backoff_ = false;
            cts_received_ = true;  // reuses the "continue after SIFS" path
            response_due_ = now + phy_.sifs;
        } else {
            on_success();
        }
        return;
    }
    if (cts_received_) {
        // The CTS arrived; the data frame is next, and transmit_enter will send it.
        expected_ = FrameType::None;
        return;
    }
    if (expected_ != FrameType::None) {
        const SimTime t = now + (expected_ == FrameType::Cts ? cts_timeout() : ack_timeout());
        if (auto h = op_intrpt_schedule_self(t, kFrameTimeout)) timeout_ev_ = *h;
        return;
    }
    // A broadcast frame is never acknowledged: it is done the moment it has left.
    if (current_ && current_->dest == kBroadcastAddr) {
        if (frag_index_ + 1 < fragments_.size())
            ++frag_index_;
        else
            on_success();
    }
}

void WlanMac::wait_response_exit() {
    if (op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
        op_intrpt_code().value_or(-1) == kFrameTimeout) {
        timeout_ev_ = Evhandle{};
        response_timeout_ = true;
        return;
    }
    handle_common_interrupt();
}

void WlanMac::on_success() {
    // MEASURED (fact 16): Retransmission Attempts is written on success, as the number of
    // retries the frame needed (short + long), so 0 for a frame that got through first time.
    const double attempts = static_cast<double>(short_retry_count_ + long_retry_count_);
    if (retrans_.valid()) op_stat_write(retrans_, attempts);
    if (g_retrans_.valid()) op_stat_write(g_retrans_, attempts);
    if (current_) {
        for (std::size_t i = 1; i < fragments_.size(); ++i) op_pk_destroy(fragments_[i]);
    }
    fragments_.clear();
    frag_bits_.clear();
    frag_index_ = 0;
    current_.reset();
    short_retry_count_ = 0;
    long_retry_count_ = 0;
    expected_ = FrameType::None;
    cts_received_ = false;
    ack_received_ = false;
    response_timeout_ = false;
    response_due_ = SimTime{};
    reset_cw();
    // The post-transmission contention window: the next frame contends again.
    need_backoff_ = true;
}

void WlanMac::on_failure(bool short_frame) {
    ++retry_events_;
    if (short_frame)
        ++short_retry_count_;
    else
        ++long_retry_count_;
    cts_received_ = false;
    // MEASURED (fact 17): the frame is discarded when either counter reaches its limit.
    if (short_retry_count_ >= short_retry_limit_ || long_retry_count_ >= long_retry_limit_) {
        drop_current(true);
        return;
    }
    grow_cw();
    need_backoff_ = true;
    backoff_slots_ = kBackoffSlotsUnset;
}

void WlanMac::drop_current(bool retry_limit) {
    const std::uint64_t bits = current_ ? current_->bits : 0;
    if (retry_limit) {
        ++dropped_retry_;
        if (drop_retry_bits_.valid()) {
            op_stat_write(drop_retry_bits_, static_cast<double>(bits));
            op_stat_write(drop_retry_bits_, 0.0);
        }
        if (drop_retry_pk_.valid()) {
            op_stat_write(drop_retry_pk_, 1.0);
            op_stat_write(drop_retry_pk_, 0.0);
        }
        if (g_drop_retry_.valid()) {
            op_stat_write(g_drop_retry_, static_cast<double>(bits));
            op_stat_write(g_drop_retry_, 0.0);
        }
    }
    for (packet::Packet& f : fragments_) op_pk_destroy(f);
    fragments_.clear();
    frag_bits_.clear();
    frag_index_ = 0;
    current_.reset();
    short_retry_count_ = 0;
    long_retry_count_ = 0;
    expected_ = FrameType::None;
    cts_received_ = false;
    ack_received_ = false;
    response_timeout_ = false;
    response_due_ = SimTime{};
    reset_cw();
    need_backoff_ = true;
}

// ---- timing ----------------------------------------------------------------------------------

SimTime WlanMac::ack_timeout() const {
    return phy_.sifs + phy_.slot_time + air_time(phy_, kAckBits, control_rate_, true);
}

SimTime WlanMac::cts_timeout() const {
    return phy_.sifs + phy_.slot_time + air_time(phy_, kCtsBits, control_rate_, true);
}

SimTime WlanMac::data_duration(bool more_frag, std::uint64_t next_frag_mac_bits) const {
    SimTime d = phy_.sifs + air_time(phy_, kAckBits, control_rate_, true);
    if (more_frag)
        d = d + phy_.sifs + air_time(phy_, next_frag_mac_bits, data_rate_, false) + phy_.sifs +
            air_time(phy_, kAckBits, control_rate_, true);
    return d;
}

SimTime WlanMac::rts_duration(std::uint64_t data_mac_bits, bool more_frag,
                              std::uint64_t next_frag_mac_bits) const {
    return phy_.sifs + air_time(phy_, kCtsBits, control_rate_, true) + phy_.sifs +
           air_time(phy_, data_mac_bits, data_rate_, false) + data_duration(more_frag, next_frag_mac_bits);
}

// ---- conditions ------------------------------------------------------------------------------

bool WlanMac::c_frame_to_transmit() const {
    return response_to_send_ != FrameType::None || sending_beacon_ || sending_association_ ||
           current_.has_value() || !hld_.empty();
}

bool WlanMac::c_medium_is_idle() const { return medium_idle_now(); }

bool WlanMac::c_deference_off() const {
    const auto type = op_intrpt_type();
    if (!type || *type != IntrptType::Self) return false;
    const int code = op_intrpt_code().value_or(-1);
    if (code != kDeferenceOff && code != kNavReset) return false;
    // MEASURED: an ACK goes out even if the receiver is busy again; anything else waits.
    return !receiver_busy_ || response_to_send_ == FrameType::Ack ||
           response_to_send_ == FrameType::Cts;
}

bool WlanMac::c_perform_backoff() const { return need_backoff_ && response_to_send_ == FrameType::None; }

bool WlanMac::c_backoff_completed() const {
    const auto type = op_intrpt_type();
    if (!type || *type != IntrptType::Self) return false;
    if (op_intrpt_code().value_or(-1) != kBackoffElapsed) return false;
    ++const_cast<WlanMac*>(this)->backoff_completions_;
    if (!medium_idle_now()) {
        // The medium went busy between the arming and the expiry without the station noticing -
        // it should not be able to, but if it ever does the station defers rather than talks
        // over the top of somebody.
        const_cast<WlanMac*>(this)->backoff_frozen_ = true;
        return false;
    }
    return true;
}

bool WlanMac::c_transmission_complete() const { return tx_complete_seen_; }

bool WlanMac::c_wait_for_frame() const { return expected_ != FrameType::None; }

bool WlanMac::c_response_done() const { return ack_received_ || cts_received_ || response_timeout_; }

void WlanMac::log(std::string line) const {
    module().network().log_at(module(), std::string(kModel) + ": " + std::move(line));
}

void register_mac_model(process::ProcessModelRegistry& reg) { (void)reg.add<WlanMac>(std::string(kModel)); }

}  // namespace netlab::wireless
