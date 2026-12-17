// The `isis_neighbor_fsm` process (spec-isis.md section 6): the adjacency state machine, one
// process per neighbour per (interface, level).
#include <format>

#include "netlab/isis/interface.hpp"
#include "netlab/isis/ls.hpp"
#include "netlab/isis/processes.hpp"
#include "netlab/isis/system.hpp"

namespace netlab::isis {

using namespace netlab::process;
using namespace netlab::process::kp;

const FsmDef& IsisNeighborFsm::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "Init";
        d.states = {
            {"Init", true, "init_enter", "", "state variables from the invoke argument"},
            {"Down", false, "down_enter", "", "terminal: the process destroys itself on entry"},
            {"Initializing", false, "initializing_enter", "common_exit", "the adjacency is coming up"},
            {"Up", false, "up_enter", "up_exit", "the adjacency is usable"},
        };
        d.transitions = {
            {"Init", "Initializing", "", "", "tr_55"},
            {"Initializing", "Up", "P2P_IIH_OR_TWO_WAY", "", "tr_49"},
            {"Initializing", "Down", "KILL_NBR", "", "tr_59"},
            {"Initializing", "Initializing", "ONE_WAY_OR_MESSAGE", "", "tr_62"},
            {"Up", "Initializing", "LAN_ONE_WAY_RCVD", "", "tr_51"},
            {"Up", "Down", "KILL_NBR", "", "tr_56"},
            {"Up", "Up", "IIH_TWO_WAY_OR_MESSAGE", "", "tr_58"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"Neighbor* nbr_",
                        "IntfFsm* fsm_",
                        "Interface* intf_",
                        "System* sys_",
                        "int event_code_",
                        "std::unique_ptr<Pdu> event_pdu_"};
        d.doc = "IS-IS adjacency state machine: Initializing / Up / Down.";
        return d;
    }();
    return def;
}

void IsisNeighborFsm::bind(Binder& b) {
    b.exec("init_enter", &IsisNeighborFsm::init_enter);
    b.exec("initializing_enter", &IsisNeighborFsm::initializing_enter);
    b.exec("up_enter", &IsisNeighborFsm::up_enter);
    b.exec("up_exit", &IsisNeighborFsm::up_exit);
    b.exec("down_enter", &IsisNeighborFsm::down_enter);
    b.exec("common_exit", &IsisNeighborFsm::common_exit);
    b.cond("P2P_IIH_OR_TWO_WAY", [this] { return p2p_iih_rcvd() || lan_two_way(); });
    b.cond("KILL_NBR", &IsisNeighborFsm::kill_nbr);
    // `ISIS_MESSAGE_RCVD` is unreachable: nothing ever invokes a neighbour process with that
    // code (spec 5.7, 6). The conditions are reproduced as the model declares them.
    b.cond("ONE_WAY_OR_MESSAGE", [this] { return lan_one_way() || message_rcvd(); });
    b.cond("LAN_ONE_WAY_RCVD", &IsisNeighborFsm::lan_one_way);
    b.cond("IIH_TWO_WAY_OR_MESSAGE",
           [this] { return p2p_iih_rcvd() || lan_two_way() || message_rcvd(); });
}

// ---- conditions --------------------------------------------------------------------------------

bool IsisNeighborFsm::p2p_iih_rcvd() const { return event_code_ == code::kIihRcvd; }
bool IsisNeighborFsm::lan_two_way() const { return event_code_ == code::kLanTwoWay; }
bool IsisNeighborFsm::lan_one_way() const { return event_code_ == code::kLanOneWay; }
bool IsisNeighborFsm::message_rcvd() const { return event_code_ == code::kMessageRcvd; }
bool IsisNeighborFsm::kill_nbr() const { return event_code_ == code::kKillNbr; }

// ---- event bookkeeping -------------------------------------------------------------------------

void IsisNeighborFsm::current_event() {
    event_pdu_.reset();
    if (invoke_mode() == InvokeMode::Direct && argmem() != nullptr) {
        auto* info = static_cast<InvokeInfo*>(argmem());
        event_code_ = info->code;
        const bool carries_pdu = info->code == code::kIihRcvd || info->code == code::kLanTwoWay ||
                                 info->code == code::kLanOneWay || info->code == code::kMessageRcvd;
        if (carries_pdu && info->data != nullptr) {
            // Ownership transfers to the neighbour process (spec 10.5).
            event_pdu_.reset(static_cast<Pdu*>(info->data));
            info->data = nullptr;
        }
        return;
    }
    event_code_ = op_intrpt_code().value_or(0);
}

void IsisNeighborFsm::common_exit() { current_event(); }

// ---- states ------------------------------------------------------------------------------------

void IsisNeighborFsm::init_enter() {
    current_event();
    if (event_code_ != code::kInit || argmem() == nullptr) return;
    auto* info = static_cast<InvokeInfo*>(argmem());
    nbr_ = static_cast<Neighbor*>(info->data);
    if (nbr_ == nullptr) return;
    fsm_ = nbr_->fsm;
    intf_ = fsm_ != nullptr ? fsm_->intf : nullptr;
    sys_ = fsm_ != nullptr ? fsm_->system : nullptr;
}

void IsisNeighborFsm::initializing_enter() {
    if (nbr_ == nullptr) return;
    if (intf_ != nullptr && intf_->type == IntfType::P2P && fsm_ != nullptr) {
        // On a point-to-point circuit the periodic IIH chain is driven from here (spec 6.2).
        p2p_iih_timer_set(*fsm_);
    }
    if (event_code_ == code::kMessageRcvd) {
        initializing_message_process(true);  // dead code: LSPs never reach a neighbour process
    }
    if (event_code_ == code::kLanOneWay) {
        initializing_message_process(false);  // dropped silently, with no other effect at all
    }
    state_change(NbrState::Initializing);
}

void IsisNeighborFsm::up_enter() {
    if (nbr_ == nullptr) return;
    if (event_code_ == code::kIihRcvd || event_code_ == code::kLanTwoWay) up_iih_received();
    if (event_code_ == code::kMessageRcvd) {
        // Dead code in the model: byte for byte the interface FSM's dispatch (spec 6.3).
        if (event_pdu_ != nullptr) {
            const PduType type = event_pdu_->header.pdu_type;
            if (is_snp(type)) {
                ls_snp_pdu_rcvd(*sys_, *fsm_, *event_pdu_);
                event_pdu_.reset();
            } else if (is_lsp(type)) {
                ls_lsp_pdu_rcvd(*sys_, *fsm_, std::move(event_pdu_));
            } else {
                event_pdu_.reset();
            }
        }
    }
    const NbrState before = nbr_->state;
    state_change(NbrState::Up);
    if (before != NbrState::Initializing) return;
    ++fsm_->num_up_neighbors;
    if (fsm_->num_up_neighbors != 1) return;
    // The CSNP and PSNP timers are per (interface, level) and start on the FIRST adjacency of
    // that circuit-level, on broadcast and point-to-point circuits alike (spec 6.3).
    csnp_timer_set(*fsm_);
    psnp_timer_set(*fsm_);
}

void IsisNeighborFsm::up_exit() {
    current_event();
    if (nbr_ == nullptr || fsm_ == nullptr) return;
    if (event_code_ != code::kLanOneWay && event_code_ != code::kKillNbr) return;
    if (fsm_->num_up_neighbors > 0) --fsm_->num_up_neighbors;
    if (fsm_->num_up_neighbors != 0) return;
    if (op_ev_valid(fsm_->csnp_timer) && op_ev_pending(fsm_->csnp_timer).value_or(false)) {
        (void)op_ev_cancel(fsm_->csnp_timer);
    }
    fsm_->csnp_timer = Evhandle{};
    if (op_ev_valid(fsm_->psnp_timer) && op_ev_pending(fsm_->psnp_timer).value_or(false)) {
        (void)op_ev_cancel(fsm_->psnp_timer);
    }
    fsm_->psnp_timer = Evhandle{};
}

void IsisNeighborFsm::down_enter() {
    if (nbr_ != nullptr) {
        if (op_ev_valid(nbr_->hold_timer) && op_ev_pending(nbr_->hold_timer).value_or(false)) {
            (void)op_ev_cancel(nbr_->hold_timer);
        }
        nbr_->hold_timer = Evhandle{};
        state_change(NbrState::Down);
    }
    event_pdu_.reset();
    // The process destroys itself from inside its own enter executive; the engine defers the
    // teardown until the invocation unwinds (spec 6.6).
    (void)op_pro_destroy_options(self(), 0);
}

// ---- helpers -----------------------------------------------------------------------------------

void IsisNeighborFsm::state_change(NbrState new_state) {
    if (nbr_ == nullptr || fsm_ == nullptr) return;
    nbr_->prev_state = nbr_->state;
    nbr_->state = new_state;
    if (nbr_->prev_state == nbr_->state) return;  // the first entry into Initializing notifies nobody
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (intf_ != nullptr && intf_->type == IntfType::Broadcast) {
        // A broadcast circuit re-runs the DIS election.
        if (fsm_->proc.valid()) (void)op_intrpt_schedule_process(fsm_->proc, now, code::kNeighborChange);
        if (sys_ != nullptr) ++sys_->counters.neighbor_change_posted;
        return;
    }
    // A point-to-point circuit asks the root for a new LSP at this level.
    const int code = fsm_->level == IntfLevel::L2 ? code::kLsL2NbrChange : code::kLsL1NbrChange;
    post_to_root(*sys_, now, code);
    if (sys_ != nullptr) ++sys_->counters.ls_nbr_change_posted;
}

void IsisNeighborFsm::up_iih_received() {
    if (event_pdu_ == nullptr || nbr_ == nullptr) return;
    const Pdu& pdu = *event_pdu_;
    hold_timer_reset(*nbr_, pdu.holding_time);
    if (intf_ != nullptr && intf_->type == IntfType::Broadcast) {
        // Refreshed from every IIH (spec 6.5).
        nbr_->priority = pdu.priority;
        nbr_->lan_id = pdu.lan_id;
    }
    neighbor_absorb_iih(*nbr_, pdu);
    event_pdu_.reset();
}

void IsisNeighborFsm::initializing_message_process(bool write_log) {
    if (event_pdu_ == nullptr) return;
    if (write_log && sys_ != nullptr) {
        isisnl_discard_packet(sys_->log, sys_->node_name, event_pdu_->header,
                              "the PDU arrived from a neighbour whose adjacency is only Initializing");
    }
    event_pdu_.reset();
}

}  // namespace netlab::isis
