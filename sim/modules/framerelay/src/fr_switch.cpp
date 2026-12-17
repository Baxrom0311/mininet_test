#include "netlab/framerelay/fr_switch.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace netlab::framerelay {

using namespace netlab::process;
using namespace netlab::process::kp;

const FsmDef& FrSwitch::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelSwitch);
        d.initial = "init";
        // The reference's switch has the same shape: a forced init, an unforced idle every
        // transition returns to, one forced state for a data-frame arrival and one for the end
        // of a frame's service on the line.
        d.states = {
            {"init", true, "init_enter", "", "reads the attributes, builds the switching table, registers statistics"},
            {"idle", false, "", "idle_exit", "the operational state"},
        };
        d.transitions = {
            {"init", "idle", "default", "", "tr_0"},
            {"idle", "idle", "FRAME_ARRIVAL", "", "tr_1"},
            {"idle", "idle", "SVC_COMPLETION", "", "tr_2"},
            {"idle", "idle", "default", "", "tr_3"},
        };
        d.attributes = {
            {"Port Count", AttrValue{static_cast<std::int64_t>(2)}, "", "ports (and subqueues) of this switch", {}},
            {"Buffer Capacity (for each subqueue)",
             AttrValue{static_cast<std::int64_t>(kDefaultBufferCapacityBits)},
             "bits",
             "the most one output buffer holds",
             {}},
            {"Network action on DE bit",
             AttrValue{static_cast<std::int64_t>(1)},
             "",
             "set DE on a frame that arrives while the output buffer is congested",
             {{"disabled", 0}, {"enabled", 1}}},
            {"Enable congestion status",
             AttrValue{kDefaultEnableCongestion},
             "of the buffer capacity",
             "above this the buffer is congested",
             {}},
            {"Start discarding DE frames",
             AttrValue{kDefaultStartDiscardingDe},
             "of the buffer capacity",
             "above this, arriving DE frames are discarded",
             {}},
            {"Start discarding all frames",
             AttrValue{kDefaultStartDiscardingAll},
             "of the buffer capacity",
             "above this, every arriving frame is discarded",
             {}},
            {"Stop discarding all frames",
             AttrValue{kDefaultStopDiscardingAll},
             "of the buffer capacity",
             "below this, the buffer stops discarding every frame",
             {}},
            {"Stop discarding DE frames",
             AttrValue{kDefaultStopDiscardingDe},
             "of the buffer capacity",
             "below this, the buffer stops discarding DE frames",
             {}},
            {"Disable congestion status",
             AttrValue{kDefaultDisableCongestion},
             "of the buffer capacity",
             "below this the buffer is uncongested again",
             {}},
            {"default data rate", AttrValue{kRateT1}, "bits/sec", "line rate of a port without its own row", {}},
            {"cloud statistics",
             AttrValue{static_cast<std::int64_t>(1)},
             "",
             "also register the Frame Relay Cloud local statistics",
             {}},
        };
        // Our own state, in our own names and types -- see the convention in
        // sim/docs/model-authoring.md. This list used to carry the reference's three per-subqueue
        // status flags with its own C declarations, which was the one place in this module where
        // a reference *declaration* rather than a *fact* was reproduced (section 7 of
        // sim/docs/framerelay.md raised it); the clean-room rule in sim/CONTRACT.md settles it.
        d.state_vars = {"SwitchConfig cfg_",
                        "SwitchTable table_",
                        "std::vector<bool> congestion_",
                        "std::vector<bool> discard_de_, discard_all_",
                        "std::vector<bool> serving_",
                        "SwitchCounters c_",
                        "std::uint64_t rer_sent_, rer_destroyed_",
                        "bool congestion_written_, last_congestion_"};
        // The model must be invoked once before any frame arrives, or the FSM would spend the
        // first stream interrupt entering its initial state and the frame that caused it would
        // never be read out of the stream.
        d.intrpts.begsim = true;
        d.subqueue_count = 0;  // the module's own `subqueues` attribute decides; one per port
        d.doc =
            "Switches frame-relay frames between ports along static PVCs, rewriting the DLCI per hop, and takes "
            "part in congestion control by setting FECN, BECN and DE and by discarding above the buffer thresholds.";
        return d;
    }();
    return def;
}

void FrSwitch::bind(Binder& b) {
    b.exec("init_enter", &FrSwitch::init_enter);
    b.exec("idle_exit", &FrSwitch::idle_exit);
    b.cond("FRAME_ARRIVAL", &FrSwitch::is_frame_arrival);
    b.cond("SVC_COMPLETION", &FrSwitch::is_service_complete);
}

bool FrSwitch::is_frame_arrival() { return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Stream; }

bool FrSwitch::is_service_complete() {
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Self) return false;
    const int code = op_intrpt_code().value_or(0);
    return code >= kCodeServiceComplete && code < kCodeServiceComplete + cfg_.port_count;
}

void FrSwitch::init_enter() {
    const ObjId self = op_id_self().value_or(kInvalidObjId);
    cfg_ = read_switch_config(self);
    if (cfg_.port_count < 0) cfg_.port_count = 0;

    for (const std::string& p : cfg_.thresholds.problems()) {
        op_sim_error(OPC_SIM_ERROR_WARNING, "fr_switch: congestion thresholds are not a monotone ladder", p);
    }

    for (const SwitchRowConfig& r : cfg_.table) {
        if (auto e = table_.add(r.in_port, r.in_dlci, r.out_port, r.out_dlci)) {
            const char* why = *e == TableErrc::Duplicate      ? "the incoming (port, DLCI) is already mapped"
                              : *e == TableErrc::DlciOutOfRange ? "a DLCI is outside the user range 16..1007"
                                                                : "a port index is negative";
            op_sim_error(OPC_SIM_ERROR_WARNING, "fr_switch: PVC switching table row refused", why);
        }
    }

    const auto n = static_cast<std::size_t>(cfg_.port_count);
    congestion_.assign(n, false);
    discard_de_.assign(n, false);
    discard_all_.assign(n, false);
    serving_.assign(n, false);

    if (auto h = op_stat_reg(stat_name::kNetworkCongestionStatus, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL)) {
        congestion_sh_ = *h;
        // The reference writes the initial, uncongested value once at registration.
        (void)op_stat_write(congestion_sh_, 0.0);
        congestion_written_ = true;
        last_congestion_ = false;
    }
    if (auto h = op_stat_reg(stat_name::kResidualErrorRate, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL)) rer_sh_ = *h;
    if (cfg_.cloud_statistics) {
        if (auto h = op_stat_reg(stat_name::kCloudLatency, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) cloud_latency_sh_ = *h;
        if (auto h = op_stat_reg(stat_name::kCloudDroppedPacketsSec, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL))
            cloud_dropped_sh_ = *h;
        if (auto h = op_stat_reg(stat_name::kCloudReceivedBitsSec, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL))
            cloud_rx_bits_sh_ = *h;
        if (auto h = op_stat_reg(stat_name::kCloudForwardedBitsSec, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL))
            cloud_tx_bits_sh_ = *h;
        if (auto h = op_stat_reg(stat_name::kCloudReceivedPacketsSec, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL))
            cloud_rx_pkts_sh_ = *h;
        if (auto h = op_stat_reg(stat_name::kCloudForwardedPacketsSec, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL))
            cloud_tx_pkts_sh_ = *h;
    }
}

void FrSwitch::idle_exit() {
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Stream) {
        handle_arrival(op_intrpt_strm().value_or(-1));
    } else if (t == IntrptType::Self) {
        const int code = op_intrpt_code().value_or(0);
        if (code >= kCodeServiceComplete && code < kCodeServiceComplete + cfg_.port_count) {
            handle_service_complete(code - kCodeServiceComplete);
        }
    }
}

double FrSwitch::buffer_bits(std::int32_t port) const {
    return op_subq_stat(port, OPC_QSTAT_BITSIZE).value_or(0.0);
}

double FrSwitch::rate_of(std::int32_t port) const {
    const auto k = static_cast<std::size_t>(port);
    if (port >= 0 && k < cfg_.port_rate_bps.size() && cfg_.port_rate_bps[k] > 0) return cfg_.port_rate_bps[k];
    return cfg_.default_rate_bps > 0 ? cfg_.default_rate_bps : kRateT1;
}

bool FrSwitch::congested(std::int32_t port) const {
    const auto k = static_cast<std::size_t>(port);
    return port >= 0 && k < congestion_.size() && congestion_[k];
}

void FrSwitch::write_congestion() {
    // A 0/1 status series describing THIS SWITCH: 1 while any of its output buffers is congested,
    // which is what the statistic is registered as. Taking the just-evaluated port's verdict
    // instead would make a frame bound for a quiet port clear the series while another port was
    // still over its threshold, turning a step function into a per-frame alternation.
    //
    // Only a change is written, so the series stays a step function; the reference writes one
    // sample per evaluation, which makes the sample count depend on the traffic (deviation FR-D5).
    if (!op_stat_valid(congestion_sh_)) return;
    const bool congested_now = std::any_of(congestion_.begin(), congestion_.end(), [](bool b) { return b; });
    if (congestion_written_ && last_congestion_ == congested_now) return;
    (void)op_stat_write(congestion_sh_, congested_now ? 1.0 : 0.0);
    congestion_written_ = true;
    last_congestion_ = congested_now;
}

void FrSwitch::write_rer() {
    if (!op_stat_valid(rer_sh_) || rer_sent_ == 0) return;
    const double sent = static_cast<double>(rer_sent_);
    const double destroyed = static_cast<double>(rer_destroyed_);
    (void)op_stat_write(rer_sh_, 1.0 - ((sent - destroyed) / sent));
}

void FrSwitch::drop(packet::Packet& frame, SwitchDrop why) {
    switch (why) {
        case SwitchDrop::NoPvc: c_.dropped_no_pvc += 1; break;
        case SwitchDrop::BufferFull: c_.dropped_buffer_full += 1; break;
        case SwitchDrop::DeEligible: c_.dropped_de += 1; break;
        case SwitchDrop::QueueRefused: c_.dropped_queue_refused += 1; break;
        case SwitchDrop::BadOutputPort: c_.dropped_bad_port += 1; break;
    }
    rer_destroyed_ += 1;
    write_rer();
    if (op_stat_valid(cloud_dropped_sh_)) {
        (void)op_stat_write(cloud_dropped_sh_, 1.0);
        (void)op_stat_write(cloud_dropped_sh_, 0.0);
    }
    (void)op_pk_destroy(frame);
}

void FrSwitch::set_ecn_bits(packet::Packet& frame, std::int32_t in_port, std::int32_t out_port) {
    // Congestion in the direction the frame is going: tell the receiver (FECN).
    if (congested(out_port) && !fecn_of(frame)) {
        set_fecn(frame, true);
        c_.fecn_set += 1;
        write_congestion();
    }
    // Congestion in the direction the frame came from: tell the sender, by riding on a frame
    // that is already travelling that way (BECN). Nothing is generated for this.
    if (congested(in_port) && !becn_of(frame)) {
        set_becn(frame, true);
        c_.becn_set += 1;
        write_congestion();
    }
}

std::optional<SwitchDrop> FrSwitch::insert_status(packet::Packet& frame, std::int32_t out_port) {
    const auto k = static_cast<std::size_t>(out_port);
    if (out_port < 0 || k >= congestion_.size()) return SwitchDrop::BadOutputPort;
    const double cap = static_cast<double>(cfg_.buffer_capacity_bits);
    const double used = buffer_bits(out_port);
    const double start_all = cfg_.thresholds.start_discarding_all * cap;
    const double start_de = cfg_.thresholds.start_discarding_de * cap;
    const double enable = cfg_.thresholds.enable_congestion * cap;

    if (used >= start_all) {
        discard_all_[k] = true;
        discard_de_[k] = true;
        congestion_[k] = true;
        write_congestion();
        return SwitchDrop::BufferFull;
    }
    if (used >= start_de) {
        discard_de_[k] = true;
        congestion_[k] = true;
        write_congestion();
        if (de_of(frame)) return SwitchDrop::DeEligible;
        if (cfg_.network_action_on_de) {
            set_de(frame, true);
            c_.de_set_by_network += 1;
        }
        return std::nullopt;
    }
    if (used >= enable) {
        congestion_[k] = true;
        write_congestion();
        if (cfg_.network_action_on_de) {
            set_de(frame, true);
            c_.de_set_by_network += 1;
        }
        return std::nullopt;
    }
    // Below `Enable congestion status` on the way UP. It is not an exit from the congested state:
    // the ladder's exit is `Disable congestion status`, which only the falling edge in
    // `congestion_param_update` tests, so `congestion_[k]` is left as it stands.
    write_congestion();
    return std::nullopt;
}

void FrSwitch::congestion_param_update(std::int32_t port) {
    const auto k = static_cast<std::size_t>(port);
    if (port < 0 || k >= congestion_.size()) return;
    const double cap = static_cast<double>(cfg_.buffer_capacity_bits);
    const double used = buffer_bits(port);
    if (used < cfg_.thresholds.disable_congestion * cap) {
        congestion_[k] = false;
        discard_de_[k] = false;
        discard_all_[k] = false;
        write_congestion();
        return;
    }
    // Still above `Disable congestion status`: the hysteresis ladder only lowers the discard
    // states. `congestion_[k]` is left as it stands - a buffer that never rose past `Enable
    // congestion status` is not congested just because it is above the exit threshold.
    write_congestion();
    if (used < cfg_.thresholds.stop_discarding_de * cap) {
        discard_de_[k] = false;
        discard_all_[k] = false;
    } else if (used < cfg_.thresholds.stop_discarding_all * cap) {
        discard_all_[k] = false;
    }
}

void FrSwitch::handle_arrival(int in_port) {
    auto got = op_pk_get(in_port);
    if (!got) return;
    packet::Packet frame = std::move(*got);
    const std::uint64_t bits = op_pk_total_size_get(frame).value_or(frame.size_bits());
    c_.frames_in += 1;
    c_.bits_in += bits;
    rer_sent_ += 1;
    if (op_stat_valid(cloud_rx_bits_sh_)) {
        (void)op_stat_write(cloud_rx_bits_sh_, static_cast<double>(bits));
        (void)op_stat_write(cloud_rx_bits_sh_, 0.0);
    }
    if (op_stat_valid(cloud_rx_pkts_sh_)) {
        (void)op_stat_write(cloud_rx_pkts_sh_, 1.0);
        (void)op_stat_write(cloud_rx_pkts_sh_, 0.0);
    }

    const std::int32_t in_dlci = dlci_of(frame);
    const auto entry = table_.lookup(in_port, in_dlci);
    if (!entry) {
        // The reference logs this and destroys the frame: it does not flood it, does not answer
        // the sender and does not learn the mapping.
        op_sim_error(OPC_SIM_ERROR_DIAGNOSTIC, "fr_switch: no PVC for the arriving frame",
                     "incoming port " + std::to_string(in_port) + ", DLCI " + std::to_string(in_dlci));
        drop(frame, SwitchDrop::NoPvc);
        return;
    }

    // 1. the DLCI is link-local: rewrite it for the next hop.
    set_dlci(frame, entry->out_dlci);
    // 2. the two notification bits.
    set_ecn_bits(frame, in_port, entry->out_port);
    // 3. the buffer thresholds.
    if (auto why = insert_status(frame, entry->out_port)) {
        drop(frame, *why);
        return;
    }
    // 4. queue it for the outgoing port.
    const auto ins = op_subq_pk_insert(entry->out_port, std::move(frame), OPC_QPOS_TAIL);
    if (!ins || *ins != OPC_QINS_OK) {
        // The subqueue refused it; the packet was consumed by the failed insert.
        c_.dropped_queue_refused += 1;
        rer_destroyed_ += 1;
        write_rer();
        return;
    }
    if (!serving_[static_cast<std::size_t>(entry->out_port)]) start_service(entry->out_port);
}

void FrSwitch::start_service(std::int32_t port) {
    const auto k = static_cast<std::size_t>(port);
    if (port < 0 || k >= serving_.size()) return;
    if (op_subq_empty(port).value_or(true)) {
        serving_[k] = false;
        return;
    }
    const auto head = op_subq_pk_access(port, OPC_QPOS_HEAD);
    if (!head || *head == nullptr) {
        serving_[k] = false;
        return;
    }
    const std::uint64_t bits = (*head)->size_bits();
    serving_[k] = true;
    const SimTime tx = SimTime::from_seconds(static_cast<double>(bits) / rate_of(port));
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}) + tx, kCodeServiceComplete + port);
}

void FrSwitch::handle_service_complete(int port) {
    const auto k = static_cast<std::size_t>(port);
    if (port < 0 || k >= serving_.size()) return;
    auto out = op_subq_pk_remove(port, OPC_QPOS_HEAD);
    serving_[k] = false;
    if (out) {
        const std::uint64_t bits = out->size_bits();
        c_.frames_out += 1;
        c_.bits_out += bits;
        if (op_stat_valid(cloud_latency_sh_)) {
            const SimTime now = op_sim_time().value_or(SimTime{});
            const SimTime created = op_pk_creation_time_get(*out).value_or(now);
            (void)op_stat_write(cloud_latency_sh_, (now - created).seconds());
        }
        if (op_stat_valid(cloud_tx_bits_sh_)) {
            (void)op_stat_write(cloud_tx_bits_sh_, static_cast<double>(bits));
            (void)op_stat_write(cloud_tx_bits_sh_, 0.0);
        }
        if (op_stat_valid(cloud_tx_pkts_sh_)) {
            (void)op_stat_write(cloud_tx_pkts_sh_, 1.0);
            (void)op_stat_write(cloud_tx_pkts_sh_, 0.0);
        }
        (void)op_pk_send(std::move(*out), port);
    }
    // The buffer has just become shorter: the falling edge of the hysteresis ladder.
    congestion_param_update(port);
    start_service(port);
}

}  // namespace netlab::framerelay
