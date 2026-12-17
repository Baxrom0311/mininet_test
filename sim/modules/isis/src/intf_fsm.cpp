// The `isis_interface_fsm` process (spec-isis.md section 5): the circuit state machine, one
// process per (interface, level).
#include <format>

#include "netlab/isis/interface.hpp"
#include "netlab/isis/ls.hpp"
#include "netlab/isis/processes.hpp"
#include "netlab/isis/system.hpp"

namespace netlab::isis {

using namespace netlab::process;
using namespace netlab::process::kp;

const FsmDef& IsisInterfaceFsm::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "Init";
        d.states = {
            {"Init", true, "init_enter", "", "state variables from the invoke argument"},
            {"Down", false, "down_enter", "common_exit", "the circuit is not usable"},
            {"Waiting", false, "waiting_enter", "common_exit", "waiting out the wait interval"},
            {"Calc DIS", true, "calc_dis_enter", "", "run the DIS election and leave at once"},
            {"Point-to-Point", false, "p2p_enter", "common_exit", "steady state of a p2p circuit"},
            {"DIS", false, "dis_enter", "dis_exit", "we are the DIS of this LAN"},
            {"DIS-Other", false, "dis_other_enter", "common_exit", "someone else is the DIS"},
        };
        d.transitions = {
            {"Init", "Down", "", "", "tr_10"},
            {"Down", "Point-to-Point", "INTERFACE_UP_P2P", "", "tr_25"},
            {"Down", "Waiting", "INTERFACE_UP_LAN", "", "tr_44"},
            {"Down", "Down", "default", "", "tr_49"},
            {"Waiting", "Calc DIS", "WAIT_TIMER", "", "tr_27"},
            {"Waiting", "Down", "INTERFACE_DOWN", "fsm_down", "tr_43"},
            {"Waiting", "Waiting", "ISIS_MESSAGE_RCVD", "", "tr_63"},
            {"Waiting", "Waiting", "default", "", "tr_68"},
            {"Calc DIS", "DIS", "DIS", "", "tr_29"},
            {"Calc DIS", "DIS-Other", "DIS_OTHER", "", "tr_36"},
            {"Point-to-Point", "Down", "INTERFACE_DOWN", "fsm_down", "tr_26"},
            {"Point-to-Point", "Point-to-Point", "ISIS_MESSAGE_RCVD", "", "tr_66"},
            {"DIS", "Calc DIS", "NEIGHBOR_CHANGE", "", "tr_30"},
            {"DIS", "Down", "INTERFACE_DOWN", "fsm_down", "tr_46"},
            {"DIS", "DIS", "ISIS_MESSAGE_RCVD", "", "tr_65"},
            {"DIS-Other", "Calc DIS", "NEIGHBOR_CHANGE", "", "tr_38"},
            {"DIS-Other", "Down", "INTERFACE_DOWN", "fsm_down", "tr_39"},
            {"DIS-Other", "DIS-Other", "ISIS_MESSAGE_RCVD", "", "tr_64"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"IntfFsm* fsm_",
                        "Interface* intf_",
                        "System* sys_",
                        "int event_code_",
                        "std::unique_ptr<Pdu> event_pdu_"};
        d.doc = "IS-IS circuit state machine: Down / Waiting / Calc DIS / Point-to-Point / DIS / DIS-Other.";
        return d;
    }();
    return def;
}

void IsisInterfaceFsm::bind(Binder& b) {
    b.exec("init_enter", &IsisInterfaceFsm::init_enter);
    b.exec("down_enter", &IsisInterfaceFsm::down_enter);
    b.exec("waiting_enter", &IsisInterfaceFsm::waiting_enter);
    b.exec("calc_dis_enter", &IsisInterfaceFsm::calc_dis_enter);
    b.exec("p2p_enter", &IsisInterfaceFsm::p2p_enter);
    b.exec("dis_enter", &IsisInterfaceFsm::dis_enter);
    b.exec("dis_exit", &IsisInterfaceFsm::dis_exit);
    b.exec("dis_other_enter", &IsisInterfaceFsm::dis_other_enter);
    b.exec("common_exit", &IsisInterfaceFsm::common_exit);
    b.exec("fsm_down", &IsisInterfaceFsm::fsm_down);
    // `INTERFACE_UP && PT_TO_PT` and `INTERFACE_UP && !PT_TO_PT` as the model spells them.
    b.cond("INTERFACE_UP_P2P", [this] { return interface_up() && pt_to_pt(); });
    b.cond("INTERFACE_UP_LAN", [this] { return interface_up() && !pt_to_pt(); });
    b.cond("INTERFACE_DOWN", &IsisInterfaceFsm::interface_down);
    b.cond("ISIS_MESSAGE_RCVD", &IsisInterfaceFsm::message_rcvd);
    b.cond("NEIGHBOR_CHANGE", &IsisInterfaceFsm::neighbor_change);
    b.cond("WAIT_TIMER", &IsisInterfaceFsm::wait_timer_cond);
    b.cond("DIS", &IsisInterfaceFsm::is_dis);
    b.cond("DIS_OTHER", &IsisInterfaceFsm::is_dis_other);
}

// ---- conditions --------------------------------------------------------------------------------

bool IsisInterfaceFsm::interface_up() const { return event_code_ == code::kInterfaceUp; }
bool IsisInterfaceFsm::interface_down() const { return event_code_ == code::kInterfaceDown; }
bool IsisInterfaceFsm::message_rcvd() const { return event_code_ == code::kMessageRcvd; }
bool IsisInterfaceFsm::neighbor_change() const { return event_code_ == code::kNeighborChange; }
bool IsisInterfaceFsm::wait_timer_cond() const { return event_code_ == code::kWaitTimer; }
bool IsisInterfaceFsm::pt_to_pt() const { return intf_ != nullptr && intf_->type == IntfType::P2P; }
bool IsisInterfaceFsm::is_dis() const { return fsm_ != nullptr && fsm_->dis_status == DisStatus::Dis; }
bool IsisInterfaceFsm::is_dis_other() const {
    return fsm_ != nullptr && fsm_->dis_status == DisStatus::DisOther;
}

// ---- event bookkeeping -------------------------------------------------------------------------

void IsisInterfaceFsm::current_event() {
    // A direct invocation carries its code in the argument block; a scheduled interrupt (the
    // wait timer, the neighbour-change notification) carries it in the interrupt.
    event_pdu_.reset();
    if (invoke_mode() == InvokeMode::Direct && argmem() != nullptr) {
        auto* info = static_cast<InvokeInfo*>(argmem());
        event_code_ = info->code;
        if (info->code == code::kMessageRcvd && info->data != nullptr) {
            auto* data = static_cast<LevelPacketData*>(info->data);
            event_pdu_ = std::move(data->pdu);
        }
        return;
    }
    event_code_ = op_intrpt_code().value_or(0);
}

void IsisInterfaceFsm::common_exit() { current_event(); }

// ---- states ------------------------------------------------------------------------------------

void IsisInterfaceFsm::init_enter() {
    current_event();
    if (event_code_ != code::kInit || argmem() == nullptr) return;
    auto* info = static_cast<InvokeInfo*>(argmem());
    fsm_ = static_cast<IntfFsm*>(info->data);
    if (fsm_ == nullptr) return;
    intf_ = fsm_->intf;
    sys_ = fsm_->system;
    if (intf_ != nullptr && intf_->type == IntfType::Broadcast) {
        // The placeholder DIS system id of spec 5.1 and the derived DIS hello interval.
        fsm_->dis_sysid = Id::from_hex(kDefaultSysIdStr).value_or(Id{});
        // And our own LAN id, which is what a router alone on a LAN advertises until the first
        // election runs. The spec does not say so explicitly, but without it the first IIHs
        // carry an empty LAN ID field and a neighbour latches that empty id in `Up`, so the
        // election that follows installs an empty LAN id as the pseudonode (sim/docs/isis.md).
        if (sys_ != nullptr) fsm_->lan_id = Id::lan_id(sys_->system_id, intf_->circuit_id());
        fsm_->lan_iih_send_interval = fsm_->lan_iih_interval;
        fsm_->lan_dis_iih_interval =
            fsm_->lan_iih_interval / static_cast<double>(fsm_->hello_multiplier == 0 ? 1 : fsm_->hello_multiplier);
    }
    fsm_->psnp_required = false;
}

void IsisInterfaceFsm::down_enter() {
    if (event_code_ == code::kMessageRcvd && event_pdu_ != nullptr) {
        // A PDU that arrives on an interface in Down is discarded with a log entry (spec 5.2).
        discard_with_log("the PDU arrived on an interface whose IS-IS circuit state is Down");
    }
    state_change(IntfState::Down);
}

void IsisInterfaceFsm::waiting_enter() {
    state_change(IntfState::Waiting);
    if (event_code_ == code::kInterfaceUp && intf_ != nullptr && intf_->connected) {
        lan_iih_timer_set(*fsm_);  // sends an IIH now and arms the periodic timer
        wait_timer_set(*fsm_);     // single shot
    }
    if (event_code_ == code::kMessageRcvd) lan_message_process();
}

void IsisInterfaceFsm::calc_dis_enter() {
    state_change(IntfState::CalcDis);
    fsm_->prev_dis_sysid = fsm_->dis_sysid;
    fsm_->dis_status = dis_elect(*fsm_);
    ++sys_->counters.elections;
}

void IsisInterfaceFsm::p2p_enter() {
    if (event_code_ == code::kMessageRcvd) p2p_message_process();
    state_change(IntfState::P2P);
    if (event_code_ == code::kInterfaceUp && intf_ != nullptr && intf_->connected) {
        ish_timer_set(*intf_, *sys_);  // sends an ISH now and arms the periodic timer
        // A point-to-point circuit coming up asks the root for a new LSP at this level at once,
        // with no delay of its own (spec 5.5); spec 4.2 then applies the 0.1 s damping.
        post_intf_change();
    }
}

void IsisInterfaceFsm::dis_enter() {
    if (event_code_ == code::kMessageRcvd) lan_message_process();
    state_change(IntfState::Dis);
    if (fsm_->prev_state == IntfState::Dis) return;  // not a fresh arrival
    // 1-3: the DIS sends its hellos at hello interval / hello multiplier.
    if (op_ev_valid(fsm_->lan_iih_timer) && op_ev_pending(fsm_->lan_iih_timer).value_or(false)) {
        (void)op_ev_cancel(fsm_->lan_iih_timer);
    }
    fsm_->lan_iih_timer = Evhandle{};
    fsm_->lan_iih_send_interval = fsm_->lan_dis_iih_interval;
    lan_iih_timer_set(*fsm_);
    // 4: the pseudonode LSP of this circuit.
    (void)ls_psn_lsp_generate(*sys_, *fsm_);
    // 5: a new self LSP when the DIS changed, otherwise a route calculation.
    if (Id::compare_with_length(fsm_->dis_sysid, fsm_->prev_dis_sysid) != 0) {
        post_intf_change();
    } else {
        schedule_route_calc(*sys_, sys_->node_ip_support, kRteCalcDelaySeconds);
    }
}

void IsisInterfaceFsm::dis_exit() {
    // The slow hello rate is restored on every event, so a router that stops being DIS is back
    // on it (spec 5.6).
    if (fsm_ != nullptr) fsm_->lan_iih_send_interval = fsm_->lan_iih_interval;
    current_event();
}

void IsisInterfaceFsm::dis_other_enter() {
    if (event_code_ == code::kMessageRcvd) lan_message_process();
    state_change(IntfState::DisOther);
    if (fsm_->prev_state == IntfState::DisOther) return;
    if (op_ev_valid(fsm_->lan_iih_timer) && op_ev_pending(fsm_->lan_iih_timer).value_or(false)) {
        (void)op_ev_cancel(fsm_->lan_iih_timer);
    }
    fsm_->lan_iih_timer = Evhandle{};
    // The interval is NOT restored here: that is the DIS exit executive's job (spec 5.6).
    lan_iih_timer_set(*fsm_);
    // No pseudonode LSP, and no `else` branch: nothing happens when the DIS did not change.
    if (Id::compare_with_length(fsm_->dis_sysid, fsm_->prev_dis_sysid) != 0) post_intf_change();
}

// ---- helpers -----------------------------------------------------------------------------------

void IsisInterfaceFsm::state_change(IntfState new_state) {
    if (fsm_ == nullptr) return;
    // The parent interface's coarse state, which `interface_pdu_send` and LSP generation test
    // (spec 5.2).
    if (intf_ != nullptr) intf_->state = new_state == IntfState::Down ? IntfState::Down : IntfState::Up;
    fsm_->prev_state = fsm_->state;
    fsm_->state = new_state;
}

void IsisInterfaceFsm::fsm_down() {
    if (fsm_ == nullptr) return;
    fsm_->dis_sysid = Id{};  // the DIS system-id buffer is destroyed, the shell kept
    interface_timers_cancel(*fsm_);
    kill_all_neighbors();
}

void IsisInterfaceFsm::kill_all_neighbors() {
    while (!fsm_->neighbors.empty()) neighbor_destroy(*fsm_, fsm_->neighbors.front().get());
    fsm_->num_up_neighbors = 0;
}

void IsisInterfaceFsm::discard_with_log(std::string_view reason) {
    if (event_pdu_ == nullptr) return;
    isisnl_discard_packet(sys_->log, sys_->node_name, event_pdu_->header, reason);
    event_pdu_.reset();
}

void IsisInterfaceFsm::post_intf_change() {
    if (sys_ == nullptr || fsm_ == nullptr) return;
    const int code = fsm_->level == IntfLevel::L2 ? code::kLsL2IntfChange : code::kLsL1IntfChange;
    post_to_root(*sys_, op_sim_time().value_or(SimTime{}), code);
    ++sys_->counters.ls_intf_change_posted;
}

void IsisInterfaceFsm::lan_message_process() {
    if (event_pdu_ == nullptr) return;
    if (is_iih(event_pdu_->header.pdu_type)) {
        lan_iih_pdu_rcvd(*fsm_, std::move(event_pdu_));
        return;
    }
    message_received(std::move(event_pdu_));
}

void IsisInterfaceFsm::p2p_message_process() {
    if (event_pdu_ == nullptr) return;
    const PduType type = event_pdu_->header.pdu_type;
    if (type == PduType::P2PIsh) {
        (void)ish_pdu_rcvd(*fsm_, *event_pdu_);
        event_pdu_.reset();
        return;
    }
    if (type == PduType::P2PIih) {
        // The MT TLV decides whether this is an IIH to act on or a mismatch that kills the
        // adjacency; with no neighbour yet the PDU is simply destroyed, because only an ISH
        // creates a neighbour (spec 5.7).
        IpSupport support = IpSupport::Ipv4;
        if (const Tlv* tlv = event_pdu_->find(TlvType::IihMt); tlv != nullptr) {
            if (const MtInfo* mt = tlv->mt(); mt != nullptr) support = mt->ip_ver_support;
        }
        const bool intersects = supports(support_and(support, intf_->ip_support), IpSupport::Ipv4) ||
                                supports(support_and(support, intf_->ip_support), IpSupport::Ipv6);
        if (fsm_->neighbors.empty()) {
            event_pdu_.reset();
            return;
        }
        Neighbor* nbr = fsm_->neighbors.front().get();
        if (!nbr->proc.valid()) {
            event_pdu_.reset();
            return;
        }
        InvokeInfo info{intersects ? code::kIihRcvd : code::kKillNbr, event_pdu_.release()};
        (void)op_pro_invoke(nbr->proc, &info);
        // The neighbour process clears `data` when it takes the PDU; anything left is ours.
        event_pdu_.reset(static_cast<Pdu*>(info.data));
        return;
    }
    message_received(std::move(event_pdu_));
}

void IsisInterfaceFsm::message_received(std::unique_ptr<Pdu> pdu) {
    if (pdu == nullptr) return;
    // The interface handles LSPs and sequence-number PDUs ITSELF, with no neighbour lookup and
    // no adjacency-state check at all (spec 5.7). This is why three pieces of the neighbour FSM
    // are dead code, and why database synchronisation can start before the hello protocol has
    // converged.
    const PduType type = pdu->header.pdu_type;
    if (is_snp(type)) {
        ls_snp_pdu_rcvd(*sys_, *fsm_, *pdu);
        return;  // the PDU is destroyed with `pdu`
    }
    if (is_lsp(type)) {
        ls_lsp_pdu_rcvd(*sys_, *fsm_, std::move(pdu));
        return;
    }
    // Anything else is destroyed.
}

}  // namespace netlab::isis
