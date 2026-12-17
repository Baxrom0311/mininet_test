#include "netlab/ethernet/mac.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

#include "netlab/ethernet/formats.hpp"
#include "netlab/ethernet/topology.hpp"
#include "netlab/ethernet/transceiver.hpp"

namespace netlab::ethernet {

using namespace process::kp;
using process::IntrptType;

namespace {
double attr_dbl(ObjId obj, std::string_view name, double fallback) {
    double v = fallback;
    if (auto r = op_ima_obj_attr_get(obj, name, v); !r) return fallback;
    return v;
}
std::int64_t attr_int(ObjId obj, std::string_view name, std::int64_t fallback) {
    std::int64_t v = fallback;
    if (auto r = op_ima_obj_attr_get(obj, name, v); !r) return fallback;
    return v;
}
bool attr_toggle(ObjId obj, std::string_view name, bool fallback) {
    auto r = op_ima_obj_attr_get_toggle(obj, name);
    return r ? *r : fallback;
}
}  // namespace

const FsmDef& EthernetMac::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "ethernet_mac_v2";
        d.initial = "INIT";
        d.states = {
            {"INIT", false, "init_enter", "init_exit", "find the transceivers, register, resolve the address"},
            {"START", false, "start_enter", "start_exit", "neighbour discovery and duplex consistency"},
            {"UNCONNECTED", false, "unconnected_enter", "unconnected_exit", "absorbing: destroy every packet"},
            {"TX_WAIT", false, "", "txwait_exit", "idle, waiting for a frame from the higher layer"},
            {"FRM_START", true, "frm_start_enter", "", "dequeue the next frame"},
            {"DEF_WAIT", false, "def_wait_enter", "def_wait_exit", "deferring to the medium"},
            {"TX_START", true, "tx_start_enter", "", "hand a copy of the frame to the transmitter"},
            {"TXEV_WAIT", false, "", "txev_wait_exit", "wait for the end of the transmission or a collision"},
            {"COLLISION", false, "collision_enter", "collision_exit", "jam for 32 bit times"},
            {"TX_ABORT", true, "tx_abort_enter", "", "abort the transmission and classify the collision"},
            {"BACKOFF", false, "backoff_enter", "backoff_exit", "truncated binary exponential backoff"},
            {"FRM_END", true, "frm_end_enter", "", "frame finished: burst bookkeeping"},
            {"FDX", false, "", "fdx_exit", "full duplex: FIFO server, no CSMA/CD"},
        };
        // Evaluation order inside a state is the declaration order; the first true wins.
        // INIT and START only advance on their own self interrupt: our kernel orders equal-time
        // events by (priority, source module, sequence) rather than by generation, so a remote
        // interrupt from a hub may arrive before the MAC has finished initialising.
        d.transitions = {
            {"INIT", "UNCONNECTED", "INIT_DONE_UNCONNECTED", "", "tr_init_unconn"},
            {"INIT", "START", "INIT_DONE", "", "tr_init"},
            {"INIT", "INIT", "default", "", "tr_init_wait"},
            {"START", "TX_WAIT", "START_DONE_HDX", "", "tr_start_hdx"},
            {"START", "FDX", "START_DONE_FDX", "", "tr_start_fdx"},
            {"START", "START", "default", "", "tr_start_wait"},
            {"UNCONNECTED", "UNCONNECTED", "default", "", "tr_unconn"},
            {"TX_WAIT", "FRM_START", "FRAME_ARRIVAL_AND_QUEUE", "", "tr_1"},
            {"TX_WAIT", "TX_WAIT", "default", "", "tr_2"},
            {"FRM_START", "TX_START", "DEFERENCE_OFF_OR_BURST", "", "tr_3"},
            {"FRM_START", "DEF_WAIT", "default", "", "tr_4"},
            {"DEF_WAIT", "TX_START", "DEFERENCE_LOW", "", "tr_5"},
            {"DEF_WAIT", "DEF_WAIT", "default", "", "tr_6"},
            {"TX_START", "TXEV_WAIT", "", "", "tr_7"},
            {"TXEV_WAIT", "COLLISION", "COLL_DET_HIGH", "SET_ENTRY", "tr_8"},
            {"TXEV_WAIT", "FRM_END", "XMIT_LOW", "", "tr_9"},
            {"TXEV_WAIT", "TXEV_WAIT", "default", "", "tr_10"},
            {"COLLISION", "TX_ABORT", "JAM_END", "", "tr_11"},
            {"COLLISION", "COLLISION", "default", "SET_REENTRY", "tr_12"},
            {"TX_ABORT", "FRM_END", "EXCESS_OR_LATE_COL", "", "tr_13"},
            {"TX_ABORT", "BACKOFF", "default", "SET_ENTRY", "tr_14"},
            {"BACKOFF", "TX_START", "BACKOFF_END_DEF_OFF", "", "tr_15"},
            {"BACKOFF", "DEF_WAIT", "BACKOFF_END_DEF_ON", "SET_FRM_WAIT", "tr_16"},
            {"BACKOFF", "BACKOFF", "default", "SET_REENTRY", "tr_17"},
            {"FRM_END", "TX_WAIT", "QUEUE_EMPTY", "", "tr_18"},
            {"FRM_END", "FRM_START", "default", "", "tr_19"},
            {"FDX", "FDX", "default", "", "tr_20"},
        };
        d.attributes = {
            {"MAC Parameters.Address", process::AttrValue{std::int64_t{kAutoAssignAddr}}, "",
             "station address; Auto Assigned (-2) lets the pool choose", {{"Auto Assigned", -2.0}}},
            {"MAC Parameters.Operational Mode", process::AttrValue{std::int64_t{1}}, "",
             "0 = Half Duplex, 1 = Full Duplex", {{"Half Duplex", 0.0}, {"Full Duplex", 1.0}}},
            {"MAC Parameters.Promiscuous Mode", process::AttrValue{std::int64_t{0}}, "",
             "accept frames addressed to others (the switch preset enables it)", {}},
            {"MAC Parameters.Frame Bursting", process::AttrValue{std::int64_t{1}}, "",
             "1 Gbps half duplex frame bursting", {}},
            {"effective operational mode", process::AttrValue{std::int64_t{-1}}, "",
             "mode after the consistency rules (read-only, published by the model)", {}},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"EthShared* shared_",
                        "MacSvars* svars_, *neighbour_svars_",
                        "ObjId self_, node_, tx_, rx_, neighbour_mac_",
                        "int strm_to_lower_, strm_to_higher_",
                        "std::int64_t my_address_, my_group_address_",
                        "OpMode mode_",
                        "MediumKind medium_",
                        "bool promiscuous_, bridge_port_",
                        "bool frame_burst_attr_, frame_burst_usable_",
                        "double bit_rate_",
                        "SimTime slot_time_, ifg_, prop_delay_",
                        "std::optional<packet::Packet> current_frame_",
                        "int attempts_, max_backoff_, tx_comp_status_, reentry_, cached_code_",
                        "SimTime frame_start_time_, frag_time_, last_free_, end_of_gap_time_",
                        "Evhandle gap_ev_",
                        "SimTime next_transmission_, burst_start_time_, burst_end_time_",
                        "std::uint64_t packets_bursted_",
                        "bool large_pkt_logged_, endsim_flushed_, init_entered_, start_entered_, start_exit_done_",
                        "std::optional<packet::Ici> ind_ici_",
                        "Stathandle load_pk_, load_pksec_, load_bits_, load_bitsec_",
                        "Stathandle rcv_pk_, rcv_pksec_, rcv_bits_, rcv_bitsec_",
                        "Stathandle coll_, delay_, gdelay_, attempts_stat_",
                        "Stathandle burst_onoff_, burst_dur_, burst_size_, frame_waiting_",
                        "std::int64_t last_tx_src_"};
        d.intrpts.begsim = true;
        // The end-of-run flush of the per-interval statistics (issue E-V8) needs the endsim
        // interrupt; it is handled wherever the MAC can be at rest and is a no-op on coax.
        d.intrpts.endsim = true;
        d.subqueue_count = 1;
        d.doc = "IEEE 802.3 MAC: CSMA/CD half duplex, full duplex FIFO, hub and bus attachment.";
        return d;
    }();
    return def;
}

void EthernetMac::bind(Binder& b) {
    b.exec("init_enter", &EthernetMac::init_enter);
    b.exec("init_exit", &EthernetMac::init_exit);
    b.exec("start_enter", &EthernetMac::start_enter);
    b.exec("start_exit", &EthernetMac::start_exit);
    b.exec("unconnected_enter", &EthernetMac::unconnected_enter);
    b.exec("unconnected_exit", &EthernetMac::unconnected_exit);
    b.exec("txwait_exit", &EthernetMac::txwait_exit);
    b.exec("frm_start_enter", &EthernetMac::frm_start_enter);
    b.exec("def_wait_enter", &EthernetMac::def_wait_enter);
    b.exec("def_wait_exit", &EthernetMac::def_wait_exit);
    b.exec("tx_start_enter", &EthernetMac::tx_start_enter);
    b.exec("txev_wait_exit", &EthernetMac::txev_wait_exit);
    b.exec("collision_enter", &EthernetMac::collision_enter);
    b.exec("collision_exit", &EthernetMac::collision_exit);
    b.exec("tx_abort_enter", &EthernetMac::tx_abort_enter);
    b.exec("backoff_enter", &EthernetMac::backoff_enter);
    b.exec("backoff_exit", &EthernetMac::backoff_exit);
    b.exec("frm_end_enter", &EthernetMac::frm_end_enter);
    b.exec("fdx_exit", &EthernetMac::fdx_exit);
    b.exec("SET_ENTRY", [this] { reentry_ = 0; });
    b.exec("SET_REENTRY", [this] { reentry_ = 1; });
    // A backoff that ends with the medium busy: the frame is waiting again while the station
    // defers, so the deference process knows it must release this station at the end of the gap.
    b.exec("SET_FRM_WAIT", [this] { write_frame_waiting(true); });

    b.cond("INIT_DONE", [this] { return intrpt().type == IntrptType::Self && !c_unconnected(); });
    b.cond("INIT_DONE_UNCONNECTED", [this] { return intrpt().type == IntrptType::Self && c_unconnected(); });
    b.cond("START_DONE_HDX", [this] { return intrpt().type == IntrptType::Self && !c_full_duplex(); });
    b.cond("START_DONE_FDX", [this] { return intrpt().type == IntrptType::Self && c_full_duplex(); });
    b.cond("FRAME_ARRIVAL_AND_QUEUE", [this] { return c_frame_arrival() && !c_queue_empty(); });
    b.cond("DEFERENCE_OFF_OR_BURST", [this] { return c_deference_off() || c_burst_mode_on(); });
    b.cond("DEFERENCE_LOW", &EthernetMac::c_deference_low);
    b.cond("COLL_DET_HIGH", &EthernetMac::c_coll_det_high);
    b.cond("XMIT_LOW", &EthernetMac::c_xmit_low);
    b.cond("JAM_END", &EthernetMac::c_jam_end);
    b.cond("EXCESS_OR_LATE_COL", &EthernetMac::c_excess_or_late);
    b.cond("BACKOFF_END_DEF_OFF", [this] { return c_backoff_end() && c_deference_off(); });
    b.cond("BACKOFF_END_DEF_ON", [this] { return c_backoff_end() && c_deference_on(); });
    b.cond("QUEUE_EMPTY", &EthernetMac::c_queue_empty);
}

// ---- initialisation ---------------------------------------------------------------------------

void EthernetMac::log(std::string line) const {
    module().network().log_at(module(), std::move(line));
}

void EthernetMac::register_statistics() {
    const bool bus = medium_ == MediumKind::Bus;
    const std::string g = bus ? "Ethcoax." : "Ethernet.";
    auto reg = [&](std::string_view name, process::StatScope scope = OPC_STAT_LOCAL) {
        auto h = op_stat_reg(g + std::string(name), OPC_STAT_INDEX_NONE, scope);
        return h ? *h : Stathandle{};
    };
    load_pk_ = reg("Load (packets)");
    load_pksec_ = reg("Load (packets/sec)");
    load_bits_ = reg("Load (bits)");
    load_bitsec_ = reg("Load (bits/sec)");
    rcv_pk_ = reg("Traffic Received (packets)");
    rcv_pksec_ = reg("Traffic Received (packets/sec)");
    rcv_bits_ = reg("Traffic Received (bits)");
    rcv_bitsec_ = reg("Traffic Received (bits/sec)");
    coll_ = reg("Collision Count");
    delay_ = reg("Delay (sec)");
    gdelay_ = reg("Delay (sec)", OPC_STAT_GLOBAL);
    attempts_stat_ = reg("Transmission Attempts");
    if (bus) {
        // The coax MAC is a 10 Mbps model with no frame bursting; its twelfth statistic is the
        // output statistic that tells the deference process whether a frame is waiting.
        frame_waiting_ = reg("Frame Waiting");
        (void)op_stat_write(frame_waiting_, 0.0);
        return;
    }
    burst_onoff_ = reg("Burst ON/OFF");
    burst_dur_ = reg("Burst Duration (sec)");
    burst_size_ = reg("Burst Size (packets)");
    (void)op_stat_write(burst_onoff_, 0.0);
}

void EthernetMac::init_enter() {
    if (init_entered_) return;
    init_entered_ = true;
    self_ = op_id_self().value_or(process::kInvalidObjId);
    node_ = node_of(self_);
    shared_ = EthShared::of(module().network());
    if (shared_ == nullptr) {
        (void)op_sim_end("Ethernet: no shared state installed (EthShared::install)");
        return;
    }
    svars_ = shared_->svars(self_);

    // The transmitter on our lower-layer output stream. Its absence is fatal.
    auto tx = out_stream_to_transceiver(self_);
    if (!tx) {
        (void)op_sim_end("Ethernet MAC: no transmitter on the lower layer stream");
        return;
    }
    tx_ = tx->module;
    strm_to_lower_ = tx->index;
    const std::string kind = transceiver_kind(tx_);
    medium_ = kind == "bus tx" ? MediumKind::Bus : MediumKind::Direct;

    (void)op_pro_registry_register("mac");
    (void)op_pro_registry_attr_set(self(), "protocol", process::AttrValue{std::string("mac")});
    (void)op_pro_registry_attr_set(self(), "mac_type",
                                   process::AttrValue{std::string(medium_ == MediumKind::Bus ? "eth_coax" : "eth_hub")});
    (void)op_pro_registry_attr_set(self(), "module objid", process::AttrValue{std::int64_t{self_}});

    const std::int64_t configured = attr_int(self_, "MAC Parameters.Address", kAutoAssignAddr);
    const bool connected = peer_receiver_of(tx_) != process::kInvalidObjId || medium_ == MediumKind::Bus;
    shared_->addresses().register_mac(self_, configured, connected);

    if (!connected) {
        // A MAC with no link registers in the process registry (so a bridge sees the port) but
        // publishes no statistics at all, as the studied model's INIT branch does.
        mode_ = OpMode::NotConnected;
        (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
        return;
    }

    promiscuous_ = attr_toggle(self_, "MAC Parameters.Promiscuous Mode", false);
    const std::int64_t cfg_mode = attr_int(self_, "MAC Parameters.Operational Mode", 1);
    mode_ = cfg_mode == 0 ? OpMode::HalfDuplex : OpMode::FullDuplex;
    frame_burst_attr_ = attr_toggle(self_, "MAC Parameters.Frame Bursting", true);

    bit_rate_ = attr_dbl(tx_, "data rate", kRate100M);
    if (!valid_link_rate(bit_rate_)) {
        log(std::format("invalid Ethernet link rate {} bit/s, forcing 100 Mbps", bit_rate_));
        bit_rate_ = kRate100M;
        (void)op_ima_obj_attr_set_dbl(tx_, "data rate", bit_rate_);
    }
    if (bit_rate_ == kRate10G && mode_ == OpMode::HalfDuplex) {
        log("10 Gbps Ethernet is full duplex only: forcing full duplex");
        mode_ = OpMode::FullDuplex;
    }
    slot_time_ = bit_time(slot_bits(bit_rate_), bit_rate_);
    ifg_ = bit_time(kIfsSize, bit_rate_);
    prop_delay_ = SimTime::from_seconds(attr_dbl(tx_, "delay", 0.0));

    last_free_ = SimTime::from_ps(-2 * ifg_.ps());
    end_of_gap_time_ = SimTime::from_ps(-1);
    if (auto ici = create_ici(fmt_name::kEthMacInd)) ind_ici_ = std::move(*ici);

    register_statistics();
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
}

void EthernetMac::init_exit() {
    if (intrpt().type == IntrptType::EndSim) {
        flush_endsim_stats();
        return;
    }
    drain_stream();
    if (mode_ == OpMode::NotConnected) return;
    auto& pool = shared_->addresses();
    if (pool.late_registration()) {
        (void)op_sim_end("Ethernet MAC: a MAC registered after the address pool was resolved "
                         "(register every MAC before the run)");
        return;
    }
    if (pool.duplicate_static()) {
        (void)op_sim_end("Ethernet MAC: multiply assigned explicit MAC address");
        return;
    }
    my_address_ = pool.address_of(self_).value_or(kUninitAddr);
}

void EthernetMac::start_enter() {
    if (start_entered_ || mode_ == OpMode::NotConnected) return;
    start_entered_ = true;
    next_transmission_ = SimTime{};

    if (auto rx = in_stream_from_transceiver(self_)) {
        rx_ = rx->module;
        strm_from_lower_ = rx->index;
    }
    if (auto hi = out_stream_to_peer(self_)) strm_to_higher_ = hi->index;
    if (auto hi = in_stream_from_peer(self_)) strm_from_higher_ = hi->index;
    (void)op_pro_registry_attr_set(self(), "hl_stream", process::AttrValue{std::int64_t{strm_from_higher_}});
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
}

void EthernetMac::start_exit() {
    if (intrpt().type == IntrptType::EndSim) {
        flush_endsim_stats();
        return;
    }
    drain_stream();
    if (mode_ == OpMode::NotConnected) return;
    if (start_exit_done_) return;
    start_exit_done_ = true;

    // A bridge/switch process in our node makes us a bridge port.
    bridge_port_ = node_has_protocol(node_, "bridge");

    // Hub attachment: the module our transmitter feeds belongs to a node that runs a hub.
    // (The studied model learns this from the `hub_busy` cell the hub writes into every client
    // during its own time-0 initialisation; asking the registry instead gives the same answer
    // without depending on the order of equal-time events.)
    const ObjId peer_rx = peer_receiver_of(tx_);
    const ObjId peer_node = node_of(peer_rx);
    if (medium_ != MediumKind::Bus && node_has_protocol(peer_node, "eth_hub")) medium_ = MediumKind::Hub;

    if (medium_ == MediumKind::Hub) {
        svars_->hub_busy = 0;
        svars_->time_def_chng = SimTime{};
        if (mode_ == OpMode::FullDuplex) {
            if (bit_rate_ == kRate10G) {
                (void)op_sim_end("Ethernet MAC: 10 Gbps station cannot be attached to a hub");
                return;
            }
            log("full duplex station attached to a hub: switching to half duplex");
            mode_ = OpMode::HalfDuplex;
        }
    } else if (medium_ == MediumKind::Direct) {
        neighbour_mac_ = module_behind_receiver(peer_rx);
        if (neighbour_mac_ != process::kInvalidObjId) {
            auto nb = op_ima_obj_attr_exists(neighbour_mac_, "MAC Parameters.Operational Mode");
            if (nb && *nb) {
                const std::int64_t nb_mode = attr_int(neighbour_mac_, "MAC Parameters.Operational Mode", 1);
                const std::int64_t own_cfg = attr_int(self_, "MAC Parameters.Operational Mode", 1);
                if (nb_mode != own_cfg) {
                    log("duplex mismatch with the neighbour MAC: both ends use full duplex");
                    if (mode_ == OpMode::HalfDuplex) mode_ = OpMode::FullDuplex;
                }
            }
        }
        if (mode_ == OpMode::HalfDuplex && prop_delay_ > slot_time_)
            log("half duplex link propagation delay exceeds the slot time: late collisions are possible");
    }

    if (mode_ == OpMode::FullDuplex) {
        // No statistic interrupts in full duplex (the edge triggers are switched off).
        (void)op_intrpt_disable(IntrptType::Stat, -1);
    }

    frame_burst_usable_ = bit_rate_ == kRate1G && frame_burst_attr_ && mode_ == OpMode::HalfDuplex;

    // The burst status of a direct half-duplex neighbour is read out of its own state cell (the
    // studied model reads its state variable), which is shared memory: the two MACs must
    // therefore live in one partition, like a hub and its stations. The cell is only ever read
    // by a 1 Gbps half-duplex MAC, so only that case binds it - a full-duplex point-to-point
    // link may of course cross a partition boundary.
    if (medium_ == MediumKind::Direct && mode_ == OpMode::HalfDuplex && bit_rate_ == kRate1G &&
        neighbour_mac_ != process::kInvalidObjId) {
        auto nm = op_kp_module_of(neighbour_mac_);
        if (nm && (*nm)->partition() != module().partition()) {
            (void)op_sim_end("Ethernet MAC: a gigabit half duplex MAC and its direct neighbour are in "
                             "different partitions (they share the frame-burst status cell)");
            return;
        }
        neighbour_svars_ = shared_->svars(neighbour_mac_);
    }

    (void)op_ima_obj_attr_set(self_, "effective operational mode",
                              process::AttrValue{static_cast<std::int64_t>(mode_ == OpMode::FullDuplex ? 1 : 0)});
    (void)op_pro_registry_attr_set(self(), "operation_mode",
                                   process::AttrValue{static_cast<std::int64_t>(mode_ == OpMode::FullDuplex ? 1 : 0)});
    (void)op_pro_registry_attr_set(self(), "link_speed", process::AttrValue{bit_rate_});
    (void)op_pro_registry_attr_set(self(), "address", process::AttrValue{my_address_});
    if (bridge_port_) shared_->addresses().set_invalid_destination(my_address_);
}

// A packet that arrives before the MAC is operational (INIT/START) must be taken off its input
// stream: leaving it there would desynchronise the stream's FIFO from the later interrupts.
void EthernetMac::drain_stream() {
    const Interrupt& in = intrpt();
    if (in.type != IntrptType::Stream) return;
    if (auto pk = op_pk_get(in.strm)) {
        (void)op_pk_destroy(*pk);
        log("packet dropped: the MAC is still initialising");
    }
}

void EthernetMac::unconnected_enter() {}

void EthernetMac::unconnected_exit() {
    if (intrpt().type == IntrptType::Stream) {
        if (auto pk = op_pk_get(intrpt().strm)) (void)op_pk_destroy(*pk);
    }
}

// ---- conditions -------------------------------------------------------------------------------

double EthernetMac::instat_or_zero(int index) const {
    auto v = op_stat_local_read(index);
    if (!v || *v == OPC_DBL_INVALID) return 0.0;
    return *v;
}

bool EthernetMac::deference() const {
    const SimTime now = op_sim_time().value_or(SimTime{});
    switch (medium_) {
        case MediumKind::Hub:
            return (svars_->hub_busy == 1 && svars_->time_def_chng <= now) ||
                   (svars_->hub_busy == 0 && svars_->time_def_chng > now);
        case MediumKind::Bus: return instat_or_zero(kBusDeferenceInstat) > 0.0;
        case MediumKind::Direct: break;
    }
    if (instat_or_zero(kReceivingInstat) > 0.0) return true;
    return now < last_free_ + ifg_;
}

bool EthernetMac::c_unconnected() const { return mode_ == OpMode::NotConnected; }
bool EthernetMac::c_full_duplex() const { return mode_ == OpMode::FullDuplex; }
bool EthernetMac::c_deference_off() const { return !deference(); }
bool EthernetMac::c_deference_on() const { return deference(); }

bool EthernetMac::c_frame_arrival() const {
    const Interrupt& in = intrpt();
    return in.type == IntrptType::Stream && in.strm == strm_from_higher_;
}

bool EthernetMac::c_queue_empty() const { return op_q_empty().value_or(true); }

bool EthernetMac::c_deference_low() const {
    const Interrupt& in = intrpt();
    switch (medium_) {
        case MediumKind::Hub:
            return in.type == IntrptType::Remote && in.code == kDeferenceOff && !deference();
        case MediumKind::Bus:
            return in.type == IntrptType::Stat && in.stat == kBusDeferenceInstat && in.stat_value == 0.0;
        case MediumKind::Direct: break;
    }
    return in.type == IntrptType::Self && in.code == kIntframeGapOff;
}

bool EthernetMac::c_burst_mode_on() const { return svars_ && svars_->burst == BurstStatus::On; }

bool EthernetMac::c_coll_det_high() const {
    const Interrupt& in = intrpt();
    switch (medium_) {
        case MediumKind::Hub: return in.type == IntrptType::Remote && in.code == kCollisionOn;
        case MediumKind::Bus:
            // The collision wire carries a LEVEL per tap, so a rising edge only reaches the
            // stations that were already transmitting when the overlap began. A station that
            // STARTS transmitting into a tap that is already in collision sees no edge at all,
            // and `tx_start_enter` therefore raises this self interrupt for it.
            return (in.type == IntrptType::Stat && in.stat == kBusCollisionInstat && in.stat_value == 1.0) ||
                   (in.type == IntrptType::Self && in.code == kCollisionOn);
        case MediumKind::Direct: break;
    }
    return in.type == IntrptType::Stat && in.stat == kReceivingInstat && in.stat_value == 1.0;
}

bool EthernetMac::c_xmit_low() const {
    const Interrupt& in = intrpt();
    const int idx = medium_ == MediumKind::Bus ? kBusTransmittingInstat : kTransmittingInstat;
    return in.type == IntrptType::Stat && in.stat == idx && instat_or_zero(idx) == 0.0;
}

bool EthernetMac::c_jam_end() const {
    return intrpt().type == IntrptType::Self && intrpt().code == kJamOver;
}
bool EthernetMac::c_backoff_end() const {
    return intrpt().type == IntrptType::Self && intrpt().code == kBackoffOver;
}
bool EthernetMac::c_excess_or_late() const {
    return tx_comp_status_ == kStatusExcessColl || tx_comp_status_ == kStatusLateColl;
}

// ---- common interrupt handling ----------------------------------------------------------------

void EthernetMac::process_interrupts(bool set_ifg_timer) {
    const Interrupt& in = intrpt();
    if (in.type == IntrptType::EndSim) {
        flush_endsim_stats();
        return;
    }
    if (in.type == IntrptType::Stream) {
        if (in.strm == strm_from_higher_)
            accept_from_llc();
        else
            accept_from_phys();
        return;
    }
    if (in.type == IntrptType::Stat) {
        const int rcv = medium_ == MediumKind::Bus ? kBusDeferenceInstat : kReceivingInstat;
        if (in.stat == rcv && instat_or_zero(rcv) == 0.0) {
            last_free_ = op_sim_time().value_or(SimTime{});
            if (set_ifg_timer && medium_ == MediumKind::Direct) {
                // At 1 Gbps a bursting neighbour keeps the medium: no gap timing then.
                const bool neighbour_bursting =
                    bit_rate_ == kRate1G && neighbour_svars_ != nullptr && neighbour_svars_->burst == BurstStatus::On;
                if (!neighbour_bursting) schedule_ifg_end();
            }
        }
        return;
    }
    cached_code_ = in.code;
}

void EthernetMac::schedule_ifg_end() {
    const SimTime now = op_sim_time().value_or(SimTime{});
    const SimTime want = last_free_ + ifg_;
    if (end_of_gap_time_ >= now && op_ev_valid(gap_ev_)) {
        if (end_of_gap_time_ == want) return;  // already scheduled for exactly that time
        (void)op_ev_cancel(gap_ev_);
    }
    end_of_gap_time_ = want < now ? now : want;
    if (auto ev = op_intrpt_schedule_self(end_of_gap_time_, kIntframeGapOff)) gap_ev_ = *ev;
}

// ---- transmit path ----------------------------------------------------------------------------

// `Load` and `Traffic Received` are written as *pairs* of samples - the value and a terminating
// 0 - so that a sum-over-time reduction of a per-second statistic comes out right. Which sample
// of a pair goes where differs between the two media, and the difference is observable (issues
// E-V5 and E-V7 of sim/docs/ethernet.md):
//
//   * on a shared coaxial segment `Load` is a LEVEL: the rising edge is written when the MAC
//     accepts the payload and the falling edge only when that frame leaves the medium, so the
//     signal is held for the frame's time on the wire. Its cumulative `(packets)` and `(bits)`
//     twins carry the rising edge alone - one row per frame, no terminating zero;
//   * on a point-to-point link or a hub `Load` is an impulse: value and 0 at the accept instant,
//     on all four variants;
//   * `Traffic Received` is an impulse on both media, but a *decapsulating* reception writes one
//     extra 0 to the two per-second variants (three rows), and on coax the cumulative variants
//     again carry the value alone.
//
// Nothing here is a choice about which shape is nicer: a time-average of a level and of an
// impulse differ by the whole quantity, so the shape is part of the statistic's meaning.
void EthernetMac::write_load_stats(std::uint64_t bits) {
    const double b = static_cast<double>(bits);
    if (medium_ == MediumKind::Bus) {
        (void)op_stat_write(load_pk_, 1.0);
        (void)op_stat_write(load_pksec_, 1.0);
        (void)op_stat_write(load_bits_, b);
        (void)op_stat_write(load_bitsec_, b);
        return;  // the falling edge of the two rate statistics belongs to FRM_END
    }
    (void)op_stat_write(load_pk_, 1.0);
    (void)op_stat_write(load_pk_, 0.0);
    (void)op_stat_write(load_pksec_, 1.0);
    (void)op_stat_write(load_pksec_, 0.0);
    (void)op_stat_write(load_bits_, b);
    (void)op_stat_write(load_bits_, 0.0);
    (void)op_stat_write(load_bitsec_, b);
    (void)op_stat_write(load_bitsec_, 0.0);
}

// The coax MAC's held `Load` level falls when the frame is done with the medium, which is the
// `FRM_END` state - reached both after a successful transmission and after a frame the attempt
// limit or a late collision discarded, so there is exactly one falling edge per rising edge.
void EthernetMac::write_load_falling_edge() {
    if (medium_ != MediumKind::Bus) return;
    (void)op_stat_write(load_bitsec_, 0.0);
    (void)op_stat_write(load_pksec_, 0.0);
}

void EthernetMac::write_received_stats(std::uint64_t bits, bool decapsulated) {
    const double b = static_cast<double>(bits);
    if (medium_ == MediumKind::Bus) {
        (void)op_stat_write(rcv_pk_, 1.0);
        (void)op_stat_write(rcv_pksec_, 1.0);
        (void)op_stat_write(rcv_bits_, b);
        (void)op_stat_write(rcv_bitsec_, b);
        (void)op_stat_write(rcv_bitsec_, 0.0);
        (void)op_stat_write(rcv_pksec_, 0.0);
        return;
    }
    (void)op_stat_write(rcv_pk_, 1.0);
    (void)op_stat_write(rcv_pk_, 0.0);
    (void)op_stat_write(rcv_pksec_, 1.0);
    (void)op_stat_write(rcv_pksec_, 0.0);
    (void)op_stat_write(rcv_bits_, b);
    (void)op_stat_write(rcv_bits_, 0.0);
    (void)op_stat_write(rcv_bitsec_, b);
    (void)op_stat_write(rcv_bitsec_, 0.0);
    if (!decapsulated) return;
    // The third row of the two per-second variants: a station (and a bridge port handing a BPDU
    // or an LACPDU up) writes it, a bridge port relaying a data frame does not.
    (void)op_stat_write(rcv_bitsec_, 0.0);
    (void)op_stat_write(rcv_pksec_, 0.0);
}

// End-of-run flush of the per-interval statistics (issue E-V8). The station / switch-port MAC
// closes both rate groups at `t = duration` so that a time average or a `last` over a window
// ending at the run length reads the level the signal really has there - zero - instead of the
// value of the last real write. The flush runs the same write pattern as an ordinary update with
// an empty packet: the two packet-counting variants therefore carry a 1 and a 0, and the two
// bit-counting ones two zeros. The coax MAC does NOT do this; the difference is measured, not
// assumed (sim/docs/ethernet.md, E-V8).
void EthernetMac::flush_endsim_stats() {
    if (endsim_flushed_ || medium_ == MediumKind::Bus || mode_ == OpMode::NotConnected) return;
    endsim_flushed_ = true;
    (void)op_stat_write(load_pk_, 1.0);
    (void)op_stat_write(load_pk_, 0.0);
    (void)op_stat_write(load_pksec_, 1.0);
    (void)op_stat_write(load_pksec_, 0.0);
    (void)op_stat_write(load_bits_, 0.0);
    (void)op_stat_write(load_bits_, 0.0);
    (void)op_stat_write(load_bitsec_, 0.0);
    (void)op_stat_write(load_bitsec_, 0.0);
    (void)op_stat_write(rcv_pk_, 1.0);
    (void)op_stat_write(rcv_pk_, 0.0);
    (void)op_stat_write(rcv_pksec_, 1.0);
    (void)op_stat_write(rcv_pksec_, 0.0);
    (void)op_stat_write(rcv_bits_, 0.0);
    (void)op_stat_write(rcv_bits_, 0.0);
    (void)op_stat_write(rcv_bitsec_, 0.0);
    (void)op_stat_write(rcv_bitsec_, 0.0);
}

void EthernetMac::accept_from_llc() {
    const Interrupt& in = intrpt();
    auto got = op_pk_get(in.strm);
    if (!got) return;
    packet::Packet pk = std::move(*got);
    if (!in.ici) {
        (void)op_pk_destroy(pk);
        (void)op_sim_end("Ethernet MAC: higher layer packet without an ICI");
        return;
    }
    const packet::Ici& ici = *in.ici;

    int protocol_type = 0;
    // -1 is the template value: the higher layer did not set a protocol type.
    if (auto v = op_ici_attr_get_int64(ici, "protocol_type"); v && *v != -1) protocol_type = static_cast<int>(*v);

    std::optional<netaddr::VlanTag> tag;
    if (auto v = op_ici_attr_get_int64(ici, "vlan_id"); v && *v != 0) {
        netaddr::VlanTag t;
        t.vid = netaddr::VlanId{static_cast<std::uint16_t>(*v)};
        tag = t;
    } else if (auto set = op_ici_attr_get_int64(ici, "vlan_tag_set"); set && *set != 0) {
        netaddr::VlanTag t;
        t.vid = netaddr::VlanId{static_cast<std::uint16_t>(op_ici_attr_get_int64(ici, "vlan_tag").value_or(0))};
        t.pcp = static_cast<std::uint8_t>(op_ici_attr_get_int64(ici, "vlan_tag_pri").value_or(0));
        tag = t;
    }

    write_load_stats(pk.size_bits());

    packet::Packet frame;
    const bool already_frame = pk.format() && pk.format()->name() == fmt_name::kEthernetV2;
    if (!already_frame) {
        if (pk.size_bits() > kMaxDataSize) {
            if (!large_pkt_logged_) {
                large_pkt_logged_ = true;
                log(std::format("packet of {} bits exceeds the maximum Ethernet payload of {} bits: dropped",
                                pk.size_bits(), kMaxDataSize));
            }
            (void)op_pk_destroy(pk);
            // The rising edge of the coax `Load` level has already been written, so close it
            // here: a dropped frame never reaches FRM_END, and a level that only ever rises
            // would make every later time average meaningless.
            write_load_falling_edge();
            return;
        }
        auto created = op_pk_create_fmt(fmt_name::kEthernetV2);
        if (!created) {
            (void)op_pk_destroy(pk);
            return;
        }
        frame = std::move(*created);
        (void)frame.set_uint(eth_fd::kPreamble, 0);
        (void)frame.set_uint(eth_fd::kFieldsSet, 1);
        (void)frame.set_double(eth_fd::kSubmitTime, op_sim_time_sec().value_or(0.0));
        if (tag) set_vlan_tag(frame, *tag);
        (void)op_pk_encap(frame, std::move(pk));
    } else {
        frame = std::move(pk);
        if (tag) set_vlan_tag(frame, *tag);
    }

    auto dest = op_ici_attr_get_int64(ici, "dest_addr");
    if (!dest) {
        (void)op_pk_destroy(frame);
        (void)op_sim_end("Ethernet MAC: request ICI without a destination address");
        return;
    }
    std::int64_t src = my_address_;
    const std::int64_t src_mac = op_ici_attr_get_int64(ici, "src_mac_addr").value_or(-1);
    if (src_mac != -1) {
        src = src_mac;
    } else if (promiscuous_ && bridge_port_) {
        src = op_ici_attr_get_int64(ici, "src_addr").value_or(my_address_);
    }
    (void)frame.set_int(eth_fd::kDstAddr, *dest);
    (void)frame.set_int(eth_fd::kSrcAddr, src);
    last_tx_src_ = src;
    (void)frame.set_int(eth_fd::kType, protocol_type);
    (void)frame.set_int(eth_fd::kLastSentMacId, static_cast<std::int64_t>(self_));
    (void)frame.set_uint(eth_fd::kFieldsSet, 1);
    refresh_frame_size(frame);
    pad_to_minimum(frame);

    if (mode_ == OpMode::FullDuplex) {
        const SimTime now = op_sim_time().value_or(SimTime{});
        const bool queue_was_empty = op_subq_empty(0).value_or(true);
        if (queue_was_empty && now + SimTime::from_ps(1) >= next_transmission_) {
            fdx_send(std::move(frame));
        } else {
            const auto ins = op_subq_pk_insert(0, std::move(frame), OPC_QPOS_TAIL);
            if (!ins || *ins != OPC_QINS_OK) {
                log("full duplex queue insertion failed: frame dropped");
                return;
            }
            if (queue_was_empty) (void)op_intrpt_schedule_self(next_transmission_, kTxEnd);
        }
        return;
    }
    const auto ins = op_subq_pk_insert(0, std::move(frame), OPC_QPOS_TAIL);
    if (!ins || *ins != OPC_QINS_OK) {
        log("queue insertion failed: frame dropped");
        write_load_falling_edge();
    }
}

// `Ethcoax.Frame Waiting`: the output statistic the deference process takes on its instat 0. It
// is 1 while this MAC holds a frame it may start transmitting - one it has taken off the queue
// and not yet put on the wire, or one whose backoff has just run out and which has not been
// retransmitted yet - and 0 otherwise.
//
// It is NOT "the queue is not empty", which is what this model used to publish and nothing read.
// The difference matters now that the deference process reads it: deference is released at the
// end of an interframe gap only for a station that has a frame in hand at that instant, and a
// frame sitting in the queue behind one that is being transmitted is not in hand. The three
// places it changes are the three the reference changes it in: FRM_START takes a frame off the
// queue, TX_START puts it on the wire, and a backoff that ends with the medium busy puts the
// frame back in hand while the station goes on deferring.
void EthernetMac::write_frame_waiting(bool waiting) {
    if (medium_ != MediumKind::Bus) return;
    (void)op_stat_write(frame_waiting_, waiting ? 1.0 : 0.0);
}

void EthernetMac::fdx_send(packet::Packet pk) {
    const SimTime now = op_sim_time().value_or(SimTime{});
    next_transmission_ = now + bit_time(pk.size_bits(), bit_rate_) + ifg_;
    (void)op_pk_send(std::move(pk), strm_to_lower_);
}

// ---- receive path -----------------------------------------------------------------------------

void EthernetMac::accept_from_phys() {
    const Interrupt& in = intrpt();
    auto got = op_pk_get(in.strm);
    if (!got) return;
    packet::Packet frame = std::move(*got);
    if (frame.get_uint(eth_fd::kFieldsSet).value_or(0) == 0) {
        (void)op_pk_destroy(frame);
        (void)op_sim_end("Ethernet MAC: received frame without its header fields");
        return;
    }
    const std::int64_t dst = frame.get_int(eth_fd::kDstAddr).value_or(0);
    const std::int64_t src = frame.get_int(eth_fd::kSrcAddr).value_or(0);
    const int type = static_cast<int>(frame.get_int(eth_fd::kType).value_or(0));
    const std::int64_t last_sender = frame.get_int(eth_fd::kLastSentMacId).value_or(-1);
    const bool from_self = last_sender == static_cast<std::int64_t>(self_);

    if (!bridge_port_ && ind_ici_) {
        const std::int64_t vid = has_vlan_tag(frame) ? get_vlan_tag(frame).vid.value() : 0;
        (void)op_ici_attr_set_int64(*ind_ici_, "vlan_id", vid);
    }

    bool accept = false;
    if (dst == my_address_ || (my_group_address_ != kUnspecifiedAddr && dst == my_group_address_)) {
        accept = true;
    } else if (promiscuous_ && !from_self) {
        // A promiscuous node that is not a bridge (a one-armed router) still refuses BPDUs.
        accept = bridge_port_ || type != kProtoStp;
    } else if ((dst == kBroadcastAddr || dst == kSlowProtocolAddr || is_multicast_addr(dst)) && !from_self) {
        accept = true;
    }
    if (!accept) {
        (void)op_pk_destroy(frame);
        return;
    }

    if (ind_ici_) {
        (void)op_ici_attr_set_int64(*ind_ici_, "src_addr", src);
        (void)op_ici_attr_set_int64(*ind_ici_, "dest_addr", dst);
        (void)op_ici_attr_set_int64(*ind_ici_, "protocol_type", type);
    }

    // Decapsulate for a station, and for the BPDU/LACP frames a bridge port must hand up.
    const bool decap = !bridge_port_ || (type == kProtoStp && dst != kPvstMcastAddr) || type == kProtoLacp;
    const double submit_time = frame.get_double(eth_fd::kSubmitTime).value_or(0.0);
    packet::Packet out;
    if (decap) {
        auto payload = op_pk_decap(frame);
        (void)op_pk_destroy(frame);
        if (!payload) return;
        out = std::move(*payload);
        write_received_stats(out.size_bits(), true);
        // Every decapsulating reception writes the delay, locally and globally: a station, and a
        // bridge port that hands a BPDU or an LACPDU up to its bridge.
        const double delay = op_sim_time_sec().value_or(0.0) - submit_time;
        (void)op_stat_write(delay_, delay);
        (void)op_stat_write(gdelay_, delay);
    } else {
        out = std::move(frame);
        write_received_stats(out.size_bits(), false);
    }

    if (ind_ici_) (void)op_ici_install(*ind_ici_);
    (void)op_pk_send(std::move(out), strm_to_higher_);
    (void)op_ici_install(std::nullopt);
}

// ---- half-duplex states -----------------------------------------------------------------------

void EthernetMac::txwait_exit() { process_interrupts(false); }

void EthernetMac::frm_start_enter() {
    auto pk = op_subq_pk_remove(0, OPC_QPOS_HEAD);
    if (!pk) {
        (void)op_sim_end("Ethernet MAC: no frame at the head of the transmission queue");
        return;
    }
    current_frame_ = std::move(*pk);
    attempts_ = 0;
    tx_comp_status_ = kStatusOk;
    write_frame_waiting(true);
}

void EthernetMac::def_wait_enter() {
    // Not on a hub: if the channel is already free, time the interframe gap ourselves.
    if (medium_ == MediumKind::Direct && instat_or_zero(kReceivingInstat) == 0.0) schedule_ifg_end();
}

void EthernetMac::def_wait_exit() { process_interrupts(true); }

void EthernetMac::tx_start_enter() {
    if (!current_frame_) return;
    auto copy = op_pk_copy(*current_frame_);
    if (!copy) return;
    ++attempts_;
    // The frame is no longer waiting: it is going on the wire now.
    write_frame_waiting(false);
    frame_start_time_ = op_sim_time().value_or(SimTime{});
    const bool bursting = svars_ && svars_->burst == BurstStatus::On;
    if (bit_rate_ == kRate1G && !bursting && copy->size_bits() < kGigabitMinFrameSize)
        (void)op_pk_total_size_set(*copy, kGigabitMinFrameSize);  // carrier extension
    if (bursting) {
        (void)op_pk_send_delayed(std::move(*copy), strm_to_lower_, ifg_);
    } else {
        (void)op_pk_send(std::move(*copy), strm_to_lower_);
        if (frame_burst_usable_) {
            burst_start_time_ = frame_start_time_;
            burst_end_time_ = burst_start_time_ + bit_time(kBurstLengthBits, bit_rate_);
            packets_bursted_ = 0;
        }
    }
    // 802.3 detects a collision while the station's own transmission overlaps another signal on
    // the medium, which includes the case where the overlap was already there when it began:
    // three or more stations released by the two-part interframe gap within one another's
    // propagation distance reach exactly that. The shared medium signals a tap's collision state
    // as a level, so there is no edge for the station that joins an existing collision; tell it
    // here instead, at the instant it starts.
    if (medium_ == MediumKind::Bus && instat_or_zero(kBusCollisionInstat) == 1.0)
        (void)op_intrpt_schedule_self(frame_start_time_, kCollisionOn);
}

void EthernetMac::txev_wait_exit() {
    process_interrupts(false);
    if (c_xmit_low()) {
        (void)op_stat_write(attempts_stat_, static_cast<double>(attempts_));
        last_free_ = op_sim_time().value_or(SimTime{});
    }
}

void EthernetMac::collision_enter() {
    if (reentry_ == 0) {
        (void)op_stat_write(coll_, 1.0);
        const SimTime now = op_sim_time().value_or(SimTime{});
        (void)op_intrpt_schedule_self(now + bit_time(kJamSize, bit_rate_), kJamOver);
        frag_time_ = now - frame_start_time_;
    }
    if (svars_) svars_->burst = BurstStatus::Off;
}

void EthernetMac::collision_exit() { process_interrupts(false); }

void EthernetMac::tx_abort_enter() {
    // The jam sequence has been sent: stop the remainder of the frame. The studied model issues
    // the transmitter channel's "abort" command; we force a remote interrupt into the
    // transmitter process, which is the same synchronous effect.
    if (tx_ != process::kInvalidObjId) (void)op_intrpt_force_remote(kTrxAbort, tx_);
    if (frag_time_ > slot_time_) {
        tx_comp_status_ = kStatusLateColl;
    } else if (attempts_ >= kAttemptLimit) {
        tx_comp_status_ = kStatusExcessColl;
        log("attempt limit exceeded: frame discarded");
    } else {
        tx_comp_status_ = kStatusRetransmit;
    }
    last_free_ = op_sim_time().value_or(SimTime{});
}

void EthernetMac::backoff_enter() {
    if (reentry_ != 0) return;
    if (attempts_ == 1)
        max_backoff_ = 2;
    else if (attempts_ <= kBackoffLimit)
        max_backoff_ *= 2;
    const double draw = op_dist_uniform(static_cast<double>(max_backoff_)).value_or(0.0);
    const std::int64_t slots = static_cast<std::int64_t>(draw);
    const SimTime now = op_sim_time().value_or(SimTime{});
    (void)op_intrpt_schedule_self(now + SimTime::from_ps(slots * slot_time_.ps()), kBackoffOver);
}

void EthernetMac::backoff_exit() { process_interrupts(false); }

void EthernetMac::frm_end_enter() {
    if (current_frame_) {
        (void)op_pk_destroy(*current_frame_);
        current_frame_.reset();
    }
    write_load_falling_edge();
    if (!frame_burst_usable_ || svars_ == nullptr) return;
    const SimTime now = op_sim_time().value_or(SimTime{});
    const bool queue_empty = op_q_empty().value_or(true);
    if (!queue_empty && burst_end_time_ > now + ifg_) {
        if (svars_->burst == BurstStatus::Off) (void)op_stat_write(burst_onoff_, 1.0);
        ++packets_bursted_;
        svars_->burst = BurstStatus::On;
    } else {
        if (svars_->burst == BurstStatus::On) {
            ++packets_bursted_;
            (void)op_stat_write(burst_onoff_, 0.0);
            (void)op_stat_write(burst_dur_, (now - burst_start_time_).seconds());
            (void)op_stat_write(burst_size_, static_cast<double>(packets_bursted_));
        }
        svars_->burst = BurstStatus::Off;
    }
}

// ---- full duplex ------------------------------------------------------------------------------

void EthernetMac::fdx_exit() {
    const Interrupt& in = intrpt();
    if (in.type == IntrptType::EndSim) {
        flush_endsim_stats();
        return;
    }
    if (in.type == IntrptType::Stream) {
        if (in.strm == strm_from_higher_)
            accept_from_llc();
        else
            accept_from_phys();
        return;
    }
    if (in.type == IntrptType::Self && in.code == kTxEnd) {
        auto pk = op_subq_pk_remove(0, OPC_QPOS_HEAD);
        if (!pk) return;
        fdx_send(std::move(*pk));
        if (!op_q_empty().value_or(true)) (void)op_intrpt_schedule_self(next_transmission_, kTxEnd);
    }
}

}  // namespace netlab::ethernet
