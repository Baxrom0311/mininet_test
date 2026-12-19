#include "netlab/framerelay/access.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace netlab::framerelay {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

// `kCodeMeasurementInterval + pvc` must not run into `kCodeServiceComplete + port`.
constexpr int kIntervalCodeBase = kCodeMeasurementInterval;
constexpr int kMaxIntervalCodes = kMaxPvcsPerModule;
static_assert(kCodeMeasurementInterval + kMaxPvcsPerModule <= kCodeServiceComplete);

// Welford, so a long run does not lose the variance to cancellation.
void accumulate(std::uint64_t& n, double& mean, double& m2, double x) {
    n += 1;
    const double d = x - mean;
    mean += d / static_cast<double>(n);
    m2 += d * (x - mean);
}
double variance_of(std::uint64_t n, double m2) { return n >= 2 ? m2 / static_cast<double>(n - 1) : 0.0; }

const AccessPvcCounters kNoCounters{};
const PolicerCounters kNoPolicerCounters{};

}  // namespace

const FsmDef& FrAccess::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelAccess);
        d.initial = "init";
        // The reference's access device is a manager process with one child per PVC, whose FSM
        // is init -> idle with one forced state per event kind (to_network, to_appl, enqueue,
        // timer_reset). We keep one process with the same event kinds, because a child process
        // per PVC would buy nothing here and cost an invocation per frame.
        d.states = {
            {"init", true, "init_enter", "", "reads the PVC table, starts the Tc timers, registers statistics"},
            {"idle", false, "", "idle_exit", "the operational state"},
        };
        d.transitions = {
            {"init", "idle", "default", "", "tr_0"},
            {"idle", "idle", "FROM_APPL", "", "tr_1"},
            {"idle", "idle", "FROM_NETWORK", "", "tr_2"},
            {"idle", "idle", "TIMER_RESET", "", "tr_3"},
            {"idle", "idle", "SVC_COMPLETION", "", "tr_4"},
            {"idle", "idle", "default", "", "tr_5"},
        };
        d.attributes = {
            {"default data rate", AttrValue{kRateT1}, "bits/sec", "line rate of a port without its own row", {}},
            {"Maximum Frame Size",
             AttrValue{static_cast<std::int64_t>(kDefaultMaxFrameOctets)},
             "bytes",
             "largest frame the network carries, the frame's own overhead included",
             {}},
            {"SNAP Encapsulation",
             AttrValue{static_cast<std::int64_t>(0)},
             "",
             "carry IP over SNAP (NLPID 0x80 + OUI + PID) instead of NLPID 0xCC",
             {{"disabled", 0}, {"enabled", 1}}},
            {"PVC Statistic Limit",
             AttrValue{static_cast<std::int64_t>(kDefaultPvcStatisticLimit)},
             "",
             "per-PVC statistics are registered for PVC indices below this",
             {}},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"AccessConfig cfg_",
                        "std::vector<PvcState> pvcs_",
                        "std::vector<bool> serving_",
                        "std::uint64_t no_pvc_, rer_sent_, global_delay_n_",
                        "double global_delay_mean_",
                        "process::Stathandle g_delay_, g_load_bits_, g_tput_bits_, g_rer_"};
        // The model must be invoked once before any frame arrives, or the FSM would spend the
        // first stream interrupt entering its initial state and the frame that caused it would
        // never be read out of the stream.
        d.intrpts.begsim = true;
        d.subqueue_count = 0;  // the module's own `subqueues` attribute decides; one per port
        d.doc =
            "Encapsulates higher-layer packets into frame-relay frames on a PVC, enforces CIR/Bc/Be either by "
            "policing (DE inside Be, discard beyond Bc + Be) or by shaping, and strips arriving frames.";
        return d;
    }();
    return def;
}

void FrAccess::bind(Binder& b) {
    b.exec("init_enter", &FrAccess::init_enter);
    b.exec("idle_exit", &FrAccess::idle_exit);
    b.cond("FROM_APPL", &FrAccess::is_higher_layer_arrival);
    b.cond("FROM_NETWORK", &FrAccess::is_network_arrival);
    b.cond("TIMER_RESET", &FrAccess::is_interval_timer);
    b.cond("SVC_COMPLETION", &FrAccess::is_service_complete);
}

const AccessPvcCounters& FrAccess::counters(std::size_t pvc) const {
    return pvc < pvcs_.size() ? pvcs_[pvc].c : kNoCounters;
}
const PolicerCounters& FrAccess::policer_counters(std::size_t pvc) const {
    return pvc < pvcs_.size() ? pvcs_[pvc].policer.counters() : kNoPolicerCounters;
}
const Policer* FrAccess::policer(std::size_t pvc) const {
    return pvc < pvcs_.size() ? &pvcs_[pvc].policer : nullptr;
}

void FrAccess::init_enter() {
    const ObjId self = op_id_self().value_or(kInvalidObjId);
    cfg_ = read_access_config(self);
    const SimTime now = op_sim_time().value_or(SimTime{});

    if (cfg_.pvcs.size() > static_cast<std::size_t>(kMaxIntervalCodes)) {
        // One self-interrupt code per PVC's Tc timer, and the code space between the interval
        // base and the service-completion base is what bounds it. Say so rather than silently
        // mixing two PVCs' timers.
        op_sim_error(OPC_SIM_ERROR_ABORT, "fr_access: too many PVCs on one access module",
                     "at most " + std::to_string(kMaxIntervalCodes) + " are supported");
        return;
    }

    if (static_cast<std::int64_t>(cfg_.max_frame_octets) < kMinMaxFrameOctets) {
        // The reference ends the simulation here: a Frame Relay network has to be able to carry
        // at least a 262-octet frame. We warn and carry on with the configured value rather
        // than aborting a run, but the model must not look as if it accepted it silently.
        op_sim_error(OPC_SIM_ERROR_WARNING, "fr_access: Maximum Frame Size is below the required minimum",
                     std::to_string(cfg_.max_frame_octets) + " octets configured, " +
                         std::to_string(kMinMaxFrameOctets) + " is the smallest a network must carry");
    }

    pvcs_.resize(cfg_.pvcs.size());
    for (std::size_t k = 0; k < cfg_.pvcs.size(); ++k) {
        PvcState& p = pvcs_[k];
        p.cfg = cfg_.pvcs[k];
        if (!dlci_is_user(p.cfg.dlci)) {
            // The reference logs a misconfigured DLCI and then assigns one over its signalling.
            // There is no signalling here to assign with, so the PVC is kept exactly as
            // configured and only the warning is raised: a reserved DLCI is a configuration
            // mistake the modeller has to fix, and swallowing the PVC would hide it behind a
            // changed PVC count. What follows from keeping it is that no switch table can hold
            // the DLCI - `SwitchTable::add` refuses anything outside 16..1007 - so the frames
            // are counted as sent here and dropped with no PVC at the first switch.
            op_sim_error(OPC_SIM_ERROR_WARNING, "fr_access: PVC has no usable DLCI",
                         "PVC " + std::to_string(k) + " DLCI " + std::to_string(p.cfg.dlci) +
                             " is outside 16..1007");
        }
        p.policer = Policer(p.cfg.rate, now);
        p.drate_for_util = p.policer.mode() == RateMode::Policed ? p.cfg.rate.cir_bps : rate_of(p.cfg.port);
        p.byte_increment =
            p.cfg.byte_increment < 0 ? auto_byte_increment(p.cfg.rate) : p.cfg.byte_increment;
        p.traffic_limit =
            p.cfg.traffic_limit < 0 ? auto_traffic_limit(p.cfg.rate, p.byte_increment) : p.cfg.traffic_limit;
        // The reference starts the shaping credit at zero: a shaping PVC can send nothing until
        // the first measurement interval has gone by (fact F3).
        p.credit_bytes = 0;
        register_pvc_stats(p, k);
        // The first Tc interrupt is one interval after the process starts, which anchors the
        // interval lattice at the start of the run rather than at the first frame (fact F3).
        const SimTime tc = p.policer.interval();
        if (tc != SimTime::max() && tc.ps() > 0) {
            (void)op_intrpt_schedule_self(now + tc, kIntervalCodeBase + static_cast<int>(k));
        }
    }

    std::int32_t ports = 1;
    for (const PvcState& p : pvcs_) ports = std::max(ports, p.cfg.port + 1);
    serving_.assign(static_cast<std::size_t>(ports), false);

    if (auto h = op_stat_reg(stat_name::kDelay, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL)) g_delay_ = *h;
    if (auto h = op_stat_reg(stat_name::kDelayVariance, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL)) g_delay_var_ = *h;
    if (auto h = op_stat_reg(stat_name::kLoadBits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL)) g_load_bits_ = *h;
    if (auto h = op_stat_reg(stat_name::kLoadBitsSec, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL)) g_load_bits_sec_ = *h;
    if (auto h = op_stat_reg(stat_name::kLoadPackets, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL)) g_load_pkts_ = *h;
    if (auto h = op_stat_reg(stat_name::kLoadPacketsSec, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL)) g_load_pkts_sec_ = *h;
    if (auto h = op_stat_reg(stat_name::kThroughputBits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL)) g_tput_bits_ = *h;
    if (auto h = op_stat_reg(stat_name::kThroughputBitsSec, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL))
        g_tput_bits_sec_ = *h;
    if (auto h = op_stat_reg(stat_name::kThroughputPackets, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL)) g_tput_pkts_ = *h;
    if (auto h = op_stat_reg(stat_name::kThroughputPacketsSec, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL))
        g_tput_pkts_sec_ = *h;
    if (auto h = op_stat_reg(stat_name::kResidualErrorRate, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL)) g_rer_ = *h;
}

void FrAccess::register_pvc_stats(PvcState& p, std::size_t index) {
    if (static_cast<std::int32_t>(index) >= cfg_.pvc_statistic_limit) return;
    const int i = static_cast<int>(index);
    auto reg = [i](std::string_view name) {
        return op_stat_reg(name, i, OPC_STAT_LOCAL).value_or(Stathandle{});
    };
    p.delay = reg(stat_name::kPvcDelay);
    p.delay_var = reg(stat_name::kPvcDelayVariance);
    p.load_bits_h = reg(stat_name::kPvcLoadBits);
    p.load_bits_sec = reg(stat_name::kPvcLoadBitsSec);
    p.load_pkts = reg(stat_name::kPvcLoadPackets);
    p.load_pkts_sec = reg(stat_name::kPvcLoadPacketsSec);
    p.tput_bits_h = reg(stat_name::kPvcThroughputBits);
    p.tput_bits_sec = reg(stat_name::kPvcThroughputBitsSec);
    p.tput_pkts = reg(stat_name::kPvcThroughputPackets);
    p.tput_pkts_sec = reg(stat_name::kPvcThroughputPacketsSec);
    p.out_util = reg(stat_name::kPvcOutboundUtilization);
    p.in_util = reg(stat_name::kPvcInboundUtilization);
    p.becn = reg(stat_name::kPvcBecnStatus);
    p.fecn = reg(stat_name::kPvcFecnStatus);
    p.de = reg(stat_name::kPvcDeStatus);
    p.rer = reg(stat_name::kPvcResidualErrorRate);
    p.buc = reg(stat_name::kPvcBitUsageCounter);
    p.stats_registered = true;
    // The reference annotates every per-PVC statistic with the PVC's name, which is what makes
    // a dimensioned series readable in a result file.
    if (!p.cfg.name.empty()) {
        for (const Stathandle* h : {&p.delay, &p.delay_var, &p.load_bits_h, &p.load_bits_sec, &p.load_pkts,
                                    &p.load_pkts_sec, &p.tput_bits_h, &p.tput_bits_sec, &p.tput_pkts,
                                    &p.tput_pkts_sec, &p.out_util, &p.in_util, &p.becn, &p.fecn, &p.de, &p.rer,
                                    &p.buc}) {
            if (op_stat_valid(*h)) (void)op_stat_annotate(*h, p.cfg.name);
        }
    }
}

double FrAccess::rate_of(std::int32_t port) const {
    const auto k = static_cast<std::size_t>(port);
    if (port >= 0 && k < cfg_.port_rate_bps.size() && cfg_.port_rate_bps[k] > 0) return cfg_.port_rate_bps[k];
    return cfg_.default_rate_bps > 0 ? cfg_.default_rate_bps : kRateT1;
}

// ---- event dispatch ----------------------------------------------------------------------------

bool FrAccess::is_higher_layer_arrival() {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Stream &&
           op_intrpt_strm().value_or(-1) == 0;
}
bool FrAccess::is_network_arrival() {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Stream &&
           op_intrpt_strm().value_or(-1) > 0;
}
bool FrAccess::is_interval_timer() {
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Self) return false;
    const int code = op_intrpt_code().value_or(0);
    return code >= kIntervalCodeBase && code < kIntervalCodeBase + static_cast<int>(pvcs_.size());
}
bool FrAccess::is_service_complete() {
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Self) return false;
    const int code = op_intrpt_code().value_or(0);
    return code >= kCodeServiceComplete && code < kCodeServiceComplete + static_cast<int>(serving_.size());
}

void FrAccess::idle_exit() {
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Stream) {
        const int strm = op_intrpt_strm().value_or(-1);
        if (strm == 0) {
            handle_higher_layer();
        } else if (strm > 0) {
            handle_network(strm - 1);
        }
        return;
    }
    if (t != IntrptType::Self) return;
    const int code = op_intrpt_code().value_or(0);
    if (code >= kIntervalCodeBase && code < kIntervalCodeBase + static_cast<int>(pvcs_.size())) {
        handle_interval(static_cast<std::size_t>(code - kIntervalCodeBase));
    } else if (code >= kCodeServiceComplete && code < kCodeServiceComplete + static_cast<int>(serving_.size())) {
        handle_service_complete(code - kCodeServiceComplete);
    }
}

// ---- PVC lookup --------------------------------------------------------------------------------

std::optional<std::size_t> FrAccess::pvc_by_index_or_dlci(const packet::Ici* req) const {
    if (pvcs_.empty()) return std::nullopt;
    if (req != nullptr) {
        const std::int64_t idx = req->get_int("pvc index").value_or(-1);
        if (idx >= 0) {
            // A PVC index this module does not have is a configuration error, and silently
            // using PVC 0 instead would put the traffic on another PVC's DLCI with another
            // PVC's CIR. Answer the same way the DLCI form below does: there is no such PVC.
            if (static_cast<std::size_t>(idx) >= pvcs_.size()) return std::nullopt;
            return static_cast<std::size_t>(idx);
        }
        const std::int64_t dlci = req->get_int("dlci").value_or(kDlciAutoAssign);
        if (dlci != kDlciAutoAssign) {
            for (std::size_t k = 0; k < pvcs_.size(); ++k) {
                if (pvcs_[k].cfg.dlci == static_cast<std::int32_t>(dlci)) return k;
            }
            return std::nullopt;  // a named PVC that does not exist is not silently PVC 0
        }
    }
    return std::size_t{0};
}

std::optional<std::size_t> FrAccess::pvc_by_port_dlci(std::int32_t port, std::int32_t dlci) const {
    for (std::size_t k = 0; k < pvcs_.size(); ++k) {
        if (pvcs_[k].cfg.port == port && pvcs_[k].cfg.dlci == dlci) return k;
    }
    return std::nullopt;
}

// ---- outbound ----------------------------------------------------------------------------------

void FrAccess::handle_higher_layer() {
    auto got = op_pk_get(0);
    if (!got) return;
    packet::Packet payload = std::move(*got);

    const packet::Ici* req = op_intrpt_ici().value_or(nullptr);
    const auto which = pvc_by_index_or_dlci(req);
    if (!which) {
        no_pvc_ += 1;
        (void)op_pk_destroy(payload);
        return;
    }
    PvcState& p = pvcs_[*which];
    p.c.frames_offered += 1;

    Encapsulation enc = cfg_.snap_encapsulation ? Encapsulation::Snap : Encapsulation::Nlpid;
    std::uint8_t nlpid = kNlpidIpv4;
    std::uint16_t pid = kSnapPidIpv4;
    if (req != nullptr) {
        if (req->get_uint("snap").value_or(0) != 0) enc = Encapsulation::Snap;
        const std::int64_t n = req->get_int("nlpid").value_or(-1);
        if (n >= 0 && n <= 0xFF) nlpid = static_cast<std::uint8_t>(n);
    }

    auto frame = op_pk_create_fmt(fmt_name::kFrFrame);
    if (!frame) {
        (void)op_pk_destroy(payload);
        return;
    }
    const std::uint64_t payload_bits = payload.size_bits();
    if (!init_frame(*frame, p.cfg.dlci, std::move(payload), enc, nlpid, pid)) {
        // The only way this fails is a DLCI that does not fit the field - which includes the
        // auto-assign value of -1 that a PVC row with no `DLC Identifier` carries. `init_enter`
        // has already warned about it once; count every frame it costs rather than losing them
        // where no counter and no statistic can see them.
        p.c.frames_bad_dlci += 1;
        rer_destroyed_ += 1;
        op_sim_error(OPC_SIM_ERROR_DIAGNOSTIC, "fr_access: PVC has no encodable DLCI, frame dropped",
                     "PVC " + std::to_string(*which) + " DLCI " + std::to_string(p.cfg.dlci));
        (void)op_pk_destroy(*frame);
        return;
    }
    const std::uint64_t bits = frame->size_bits();
    if (bits > static_cast<std::uint64_t>(cfg_.max_frame_octets) * 8) {
        // No segmentation (deviation FR-D4): a payload that does not fit is dropped and said to
        // be dropped, rather than silently truncated.
        p.c.frames_oversize += 1;
        op_sim_error(OPC_SIM_ERROR_DIAGNOSTIC, "fr_access: payload does not fit the maximum frame size",
                     std::to_string(payload_bits) + " payload bits on PVC " + std::to_string(*which));
        (void)op_pk_destroy(*frame);
        return;
    }

    if (p.cfg.traffic_shaping) {
        if (p.cfg.shaping_queue_frames > 0 && p.shaping_queue.size() >= p.cfg.shaping_queue_frames) {
            p.c.frames_queue_full += 1;
            rer_destroyed_ += 1;
            write_global_rer();
            (void)op_pk_destroy(*frame);
            return;
        }
        p.shaping_queue.push_back(std::move(*frame));
        shape(p, *which);
        return;
    }
    offer_to_network(p, *which, std::move(*frame));
}

void FrAccess::write_pvc_rer(PvcState& p) {
    if (!op_stat_valid(p.rer)) return;
    if (p.policer.mode() != RateMode::Policed) return;
    const PolicerCounters& pc = p.policer.counters();
    if (pc.frames_offered == 0) return;
    (void)op_stat_write(p.rer, static_cast<double>(pc.frames_discarded) / static_cast<double>(pc.frames_offered));
}

void FrAccess::write_global_rer() {
    if (!op_stat_valid(g_rer_) || rer_sent_ == 0) return;
    // `frms_stat_rer_value_obtain` (frms_support_v2.ex.c:189) is
    // `1 - ((frames_sent - frames_destroyed) / frames_sent)`: destroyed over SENT, with a
    // destroyed frame in the numerator and not in the denominator. `num_frames_destroyed` is
    // bumped in the discard path (frms_frad_conn_v2.pr.c:1070, right after `op_pk_destroy`) and
    // `num_frames_sent` only after the `op_pk_send` at the end of `frms_send_frame_to_network`
    // (:1466), which a discarded frame never reaches. The series is therefore deliberately
    // unbounded above 1, and the reference's own comment at :180-188 says why: it is a LOWER
    // bound on loss -- "assuming that all the frames that are not yet delivered will not be
    // destroyed" -- not a fraction of the offered traffic.
    //
    // Dividing by `sent + destroyed` made this a fraction of what was offered, which is a
    // different quantity and never exceeds 1. `FrSwitch::write_rer` already used the reference's
    // form, so until this was fixed the two halves of this module disagreed with each other while
    // writing to the same global statistic. Finding F3.
    const double sent = static_cast<double>(rer_sent_);
    const double destroyed = static_cast<double>(rer_destroyed_);
    (void)op_stat_write(g_rer_, 1.0 - ((sent - destroyed) / sent));
}

void FrAccess::offer_to_network(PvcState& p, std::size_t index, packet::Packet frame) {
    const SimTime now = op_sim_time().value_or(SimTime{});
    const std::uint64_t bits = frame.size_bits();
    const PolicerVerdict v = p.policer.offer(now, bits);
    // The reference writes the per-PVC residual error rate once for every frame that went
    // through the conformance test - not only for the ones it dropped - and the ratio is over
    // the frames that were tested, so a frame refused earlier (an oversize payload) is in
    // neither the numerator nor the denominator. A zero-CIR PVC is never tested at all and its
    // series stays empty.
    write_pvc_rer(p);
    if (v == PolicerVerdict::Discard) {
        p.c.frames_discarded += 1;
        rer_destroyed_ += 1;
        write_global_rer();
        (void)op_pk_destroy(frame);
        return;
    }
    if (v == PolicerVerdict::Excess) {
        set_de(frame, true);
        p.c.frames_tagged += 1;
    }
    send_to_network(p, index, std::move(frame));
}

void FrAccess::shape(PvcState& p, std::size_t index) {
    // Shaping sends whatever the credit covers, in order, and leaves the rest queued. The
    // credit is in bytes and the comparison is on whole bytes, as the reference's is.
    //
    // A zero-CIR PVC is never credit-gated, whether traffic shaping is configured on it or not:
    // the reference's transmit handler tests for the zero-CIR case *before* it looks at the
    // credit, and sends the frame straight out with DE set. It has to, because a zero-CIR PVC
    // has no measurement interval to grow credit over - a credit-gated zero-CIR PVC would never
    // send anything at all. `offer_to_network` is that path: the policer answers `Excess` for
    // every frame of a zero-CIR PVC, which sets DE and forwards.
    const bool credit_gated = p.policer.mode() == RateMode::Policed;
    while (!p.shaping_queue.empty()) {
        if (!credit_gated) {
            packet::Packet frame = std::move(p.shaping_queue.front());
            p.shaping_queue.pop_front();
            offer_to_network(p, index, std::move(frame));
            continue;
        }
        const std::int64_t need = static_cast<std::int64_t>(p.shaping_queue.front().size_bits() / 8);
        if (need > p.credit_bytes) return;
        packet::Packet frame = std::move(p.shaping_queue.front());
        p.shaping_queue.pop_front();
        p.credit_bytes -= need;
        send_to_network(p, index, std::move(frame));
    }
}

void FrAccess::send_to_network(PvcState& p, std::size_t index, packet::Packet frame) {
    (void)index;
    const SimTime now = op_sim_time().value_or(SimTime{});
    const std::uint64_t bits = frame.size_bits();
    p.c.frames_sent += 1;
    p.c.bits_sent += bits;
    rer_sent_ += 1;

    // Load is written when the frame is handed to the network, which is what the reference's
    // load statistic measures: traffic offered on this PVC, not traffic that got through.
    // The local rate forms are a square wave over the frame's own transmission time: the value
    // when the frame is handed to the line and zero when it finishes, because the "/sec" form is
    // derived by integrating that wave over the collection bucket. A zero-width spike would
    // integrate to nothing. `Outbound Utilization` is the same wave carrying a **percentage** of
    // the rate the PVC is measured against - its CIR, or the line rate for a zero-CIR PVC.
    // (The global series are instantaneous spikes instead, which is also what the reference
    // does with them; see `write_global_load`.)
    const SimTime tx_end = now + SimTime::from_seconds(static_cast<double>(bits) / rate_of(p.cfg.port));
    if (op_stat_valid(p.load_bits_h)) (void)op_stat_write(p.load_bits_h, static_cast<double>(bits));
    if (op_stat_valid(p.load_pkts)) (void)op_stat_write(p.load_pkts, 1.0);
    if (op_stat_valid(p.load_bits_sec)) {
        (void)op_stat_write(p.load_bits_sec, static_cast<double>(bits));
        (void)op_stat_write_t(p.load_bits_sec, 0.0, tx_end);
    }
    if (op_stat_valid(p.load_pkts_sec)) {
        (void)op_stat_write(p.load_pkts_sec, 1.0);
        (void)op_stat_write_t(p.load_pkts_sec, 0.0, tx_end);
    }
    if (op_stat_valid(p.out_util) && p.drate_for_util > 0) {
        (void)op_stat_write(p.out_util, 100.0 * static_cast<double>(bits) / p.drate_for_util);
        (void)op_stat_write_t(p.out_util, 0.0, tx_end);
    }
    write_global_load(bits);

    const std::int32_t port = p.cfg.port;
    const auto ins = op_subq_pk_insert(port, std::move(frame), OPC_QPOS_TAIL);
    if (!ins || *ins != OPC_QINS_OK) {
        // The port's buffer refused it and the failed insert consumed the packet. It never
        // reached the line, so take back the "sent" accounting this function did above -
        // otherwise the frame would be counted as both sent and destroyed, and the residual
        // error rate would have a frame in its denominator that nothing ever carried.
        p.c.frames_sent -= 1;
        p.c.bits_sent -= bits;
        rer_sent_ -= 1;
        rer_destroyed_ += 1;
        write_global_rer();
        return;
    }
    const auto k = static_cast<std::size_t>(port);
    if (k < serving_.size() && !serving_[k]) start_service(port);
}

void FrAccess::write_global_load(std::uint64_t bits) {
    if (op_stat_valid(g_load_bits_)) (void)op_stat_write(g_load_bits_, static_cast<double>(bits));
    if (op_stat_valid(g_load_pkts_)) (void)op_stat_write(g_load_pkts_, 1.0);
    if (op_stat_valid(g_load_bits_sec_)) {
        (void)op_stat_write(g_load_bits_sec_, static_cast<double>(bits));
        (void)op_stat_write(g_load_bits_sec_, 0.0);
    }
    if (op_stat_valid(g_load_pkts_sec_)) {
        (void)op_stat_write(g_load_pkts_sec_, 1.0);
        (void)op_stat_write(g_load_pkts_sec_, 0.0);
    }
}

void FrAccess::start_service(std::int32_t port) {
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
    serving_[k] = true;
    const SimTime tx = SimTime::from_seconds(static_cast<double>((*head)->size_bits()) / rate_of(port));
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}) + tx, kCodeServiceComplete + port);
}

void FrAccess::handle_service_complete(std::int32_t port) {
    const auto k = static_cast<std::size_t>(port);
    if (port < 0 || k >= serving_.size()) return;
    auto out = op_subq_pk_remove(port, OPC_QPOS_HEAD);
    serving_[k] = false;
    if (out) (void)op_pk_send(std::move(*out), port + 1);
    start_service(port);
}

void FrAccess::handle_interval(std::size_t which) {
    if (which >= pvcs_.size()) return;
    PvcState& p = pvcs_[which];
    const SimTime now = op_sim_time().value_or(SimTime{});
    const std::uint64_t reached = p.policer.close_interval(now);
    // The sample the reference writes at the end of every interval: the value the counter
    // reached, not the value it was reset to.
    if (op_stat_valid(p.buc)) (void)op_stat_write(p.buc, static_cast<double>(reached));

    if (p.cfg.traffic_shaping) {
        p.credit_bytes += p.byte_increment;
        if (p.credit_bytes > p.traffic_limit) p.credit_bytes = p.traffic_limit;
        shape(p, which);
    }
    const SimTime tc = p.policer.interval();
    if (tc != SimTime::max() && tc.ps() > 0) {
        (void)op_intrpt_schedule_self(now + tc, kIntervalCodeBase + static_cast<int>(which));
    }
}

// ---- inbound -----------------------------------------------------------------------------------

void FrAccess::handle_network(int port) {
    auto got = op_pk_get(port + 1);
    if (!got) return;
    packet::Packet frame = std::move(*got);
    const std::int32_t dlci = dlci_of(frame);
    const std::uint64_t bits = frame.size_bits();
    const SimTime now = op_sim_time().value_or(SimTime{});
    // `Frame Relay PVC.Delay (sec)` and `Frame Relay.Delay (sec)` are the *application*
    // packet's end-to-end delay: the reference measures from the creation time of the payload
    // it is about to hand up, not of the frame that carried it. The two differ by however long
    // the packet spent above the sending FRAD before it was encapsulated, which for anything
    // with a stack above it is not zero.
    const packet::Packet* inner = frame.payload();
    const SimTime created =
        (inner != nullptr ? op_pk_creation_time_get(*inner) : op_pk_creation_time_get(frame)).value_or(now);
    const double delay = (now - created).seconds();
    const bool fecn = fecn_of(frame);
    const bool becn = becn_of(frame);
    const bool de = de_of(frame);

    const auto which = pvc_by_port_dlci(port, dlci);
    if (!which) {
        // An arriving DLCI this FRAD has no PVC for: the same answer the switch gives - destroy
        // it, count it, say so once.
        no_pvc_ += 1;
        rer_destroyed_ += 1;
        write_global_rer();
        op_sim_error(OPC_SIM_ERROR_DIAGNOSTIC, "fr_access: frame on an unknown DLCI",
                     "port " + std::to_string(port) + ", DLCI " + std::to_string(dlci));
        (void)op_pk_destroy(frame);
        return;
    }
    PvcState& p = pvcs_[*which];
    p.c.frames_received += 1;
    p.c.bits_received += bits;
    p.c.received_with_fecn += fecn ? 1 : 0;
    p.c.received_with_becn += becn ? 1 : 0;
    p.c.received_with_de += de ? 1 : 0;

    // The receive side is the same square wave, placed where the frame actually was on the
    // line: it starts when the first bit arrived and ends now, when the last one did.
    const SimTime rx_span = SimTime::from_seconds(static_cast<double>(bits) / rate_of(port));
    const SimTime rx_start = now > rx_span ? now - rx_span : SimTime{};
    if (op_stat_valid(p.tput_bits_h)) (void)op_stat_write(p.tput_bits_h, static_cast<double>(bits));
    if (op_stat_valid(p.tput_pkts)) (void)op_stat_write(p.tput_pkts, 1.0);
    if (op_stat_valid(p.tput_bits_sec)) {
        (void)op_stat_write_t(p.tput_bits_sec, static_cast<double>(bits), rx_start);
        (void)op_stat_write(p.tput_bits_sec, 0.0);
    }
    if (op_stat_valid(p.tput_pkts_sec)) {
        (void)op_stat_write_t(p.tput_pkts_sec, 1.0, rx_start);
        (void)op_stat_write(p.tput_pkts_sec, 0.0);
    }
    if (op_stat_valid(p.in_util) && p.drate_for_util > 0) {
        (void)op_stat_write_t(p.in_util, 100.0 * static_cast<double>(bits) / p.drate_for_util, rx_start);
        (void)op_stat_write(p.in_util, 0.0);
    }
    if (op_stat_valid(p.delay)) (void)op_stat_write(p.delay, delay);
    accumulate(p.delay_n, p.delay_mean, p.delay_m2, delay);
    if (op_stat_valid(p.delay_var)) (void)op_stat_write(p.delay_var, variance_of(p.delay_n, p.delay_m2));
    // Status series, one sample per arriving frame, each 0 or 1 - not a count.
    if (op_stat_valid(p.fecn)) (void)op_stat_write(p.fecn, fecn ? 1.0 : 0.0);
    if (op_stat_valid(p.becn)) (void)op_stat_write(p.becn, becn ? 1.0 : 0.0);
    if (op_stat_valid(p.de)) (void)op_stat_write(p.de, de ? 1.0 : 0.0);
    write_global_throughput(bits, delay);

    auto payload = frame.decapsulate();
    const std::int64_t nlpid = static_cast<std::int64_t>(frame.get_uint(fr_fd::kNlpid).value_or(kNlpidIpv4));
    (void)op_pk_destroy(frame);
    if (!payload) return;

    if (auto ind = op_ici_create(fmt_name::kFrInd)) {
        (void)op_ici_attr_set_int32(*ind, "dlci", dlci);
        (void)op_ici_attr_set_int32(*ind, "pvc index", static_cast<std::int32_t>(*which));
        (void)op_ici_attr_set_int32(*ind, "stream index in", port);
        (void)ind->set_uint("fecn", fecn ? 1u : 0u);
        (void)ind->set_uint("becn", becn ? 1u : 0u);
        (void)ind->set_uint("de", de ? 1u : 0u);
        (void)op_ici_attr_set_int32(*ind, "nlpid", static_cast<std::int32_t>(nlpid));
        (void)op_ici_install(std::move(*ind));
    }
    (void)op_pk_send(std::move(*payload), 0);
    (void)op_ici_install(std::nullopt);
}

void FrAccess::write_global_throughput(std::uint64_t bits, double delay_sec) {
    if (op_stat_valid(g_tput_bits_)) (void)op_stat_write(g_tput_bits_, static_cast<double>(bits));
    if (op_stat_valid(g_tput_pkts_)) (void)op_stat_write(g_tput_pkts_, 1.0);
    if (op_stat_valid(g_tput_bits_sec_)) {
        (void)op_stat_write(g_tput_bits_sec_, static_cast<double>(bits));
        (void)op_stat_write(g_tput_bits_sec_, 0.0);
    }
    if (op_stat_valid(g_tput_pkts_sec_)) {
        (void)op_stat_write(g_tput_pkts_sec_, 1.0);
        (void)op_stat_write(g_tput_pkts_sec_, 0.0);
    }
    if (op_stat_valid(g_delay_)) (void)op_stat_write(g_delay_, delay_sec);
    accumulate(global_delay_n_, global_delay_mean_, global_delay_m2_, delay_sec);
    if (op_stat_valid(g_delay_var_))
        (void)op_stat_write(g_delay_var_, variance_of(global_delay_n_, global_delay_m2_));
}

}  // namespace netlab::framerelay
