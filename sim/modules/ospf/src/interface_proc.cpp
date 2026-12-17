// `ospf_interface_v2`: the interface FSM, the Hello timer, the wait timer and the DR/BDR
// election (spec-ospf.md section 5).
#include <utility>

#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

// ---- the timers (spec 5.7, 5.8) ---------------------------------------------------------------
void interface_hello_timer_set(OspfInterface& intf) {
    OspfModuleData& md = *intf.router->module_data;
    const double now = op_sim_time_sec().value_or(0.0);
    intf.hello_timer = Evhandle{};
    // Spec 5.7: with simulation efficiency on, Hello generation AND the reschedule stop as soon
    // as now + HelloInterval reaches the stop time, so the interface goes quiet.
    if (md.sim_efficiency && (now + intf.hello_interval) >= md.stop_time) return;
    packet::Packet pk = message_hello_create(intf);
    if (pk.valid()) {
        if (md.setup.record_history) intf.hello_times.push_back(op_sim_time().value_or(SimTime{}));
        interface_hello_message_send(intf, std::move(pk));
    }
    const double at = now + intf.hello_interval + ospf_uniform(intf.rng, intf.hello_interval / 10.0);
    auto h = op_intrpt_schedule_call(
        at, 0, [](void* arg) { interface_hello_timer_set(*static_cast<OspfInterface*>(arg)); }, &intf);
    intf.hello_timer = h.value_or(Evhandle{});
}

void interface_wait_timer_set(OspfInterface& intf) {
    const double now = op_sim_time_sec().value_or(0.0);
    const double base = intf.interface_type == InterfaceType::Manet ? 10.0 * intf.hello_interval
                                                                    : intf.router_dead_interval;
    const double at = now + base + ospf_uniform(intf.rng, 1.0);
    // A SELF interrupt: that is why the WAIT_TIMER condition is just "type == self" (spec 5.8).
    auto h = op_intrpt_schedule_self(at, 0);
    intf.wait_timer = h.value_or(Evhandle{});
}

// ---- the FSM table (spec 5.2, 5.4) ------------------------------------------------------------
const FsmDef& OspfInterfaceProc::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "Init";
        d.states = {
            {"Down", false, "down_enter", "down_exit", "the interface is down; teardown on entry"},
            {"Point-to-Point", false, "ptp_enter", "refresh", "a point-to-point or multipoint link"},
            {"DR Other", false, "dr_other_enter", "refresh", "neither DR nor BDR on this segment"},
            {"Waiting", false, "waiting_enter", "refresh", "waiting for the wait timer or a Bkup_Seen"},
            {"Calc DR", true, "calc_dr_enter", "", "runs the election and classifies this router"},
            {"DR", false, "dr_enter", "refresh", "this router is the designated router"},
            {"Backup", false, "backup_enter", "refresh", "this router is the backup designated router"},
            {"Init", true, "bootstrap_enter", "", "process bootstrap: reads the invoke info"},
        };
        d.transitions = {
            {"Down", "Point-to-Point", "UP_AND_PTP", "", "tr_0"},
            {"Down", "DR Other", "UP_NOT_PTP_NOT_ELIGIBLE", "", "tr_1"},
            {"Down", "Waiting", "UP_NOT_PTP_ELIGIBLE", "", "tr_2"},
            {"Down", "Down", "default", "", "tr_down_stay"},
            {"Point-to-Point", "Down", "INTERFACE_DOWN", "", "tr_3"},
            {"Point-to-Point", "Point-to-Point", "default", "", "tr_ptp_stay"},
            {"DR Other", "Down", "INTERFACE_DOWN", "", "tr_8"},
            {"DR Other", "Calc DR", "NEIGHBOR_CHANGE", "", "tr_4"},
            {"DR Other", "DR Other", "default", "", "tr_dro_stay"},
            {"Waiting", "Calc DR", "BACKUP_OR_WAIT_NOT_MANET", "", "tr_12"},
            {"Waiting", "Down", "INTERFACE_DOWN", "", "tr_11"},
            {"Waiting", "DR Other", "WAIT_AND_MANET", "", "tr_20"},
            {"Waiting", "Waiting", "default", "", "tr_wait_stay"},
            {"Calc DR", "DR", "DR", "", "tr_6"},
            {"Calc DR", "DR Other", "DR_OTHER", "", "tr_5"},
            {"Calc DR", "Backup", "BACKUP", "", "tr_9"},
            {"DR", "Calc DR", "NEIGHBOR_CHANGE", "", "tr_7"},
            {"DR", "Down", "INTERFACE_DOWN", "", "tr_13"},
            {"DR", "DR", "default", "", "tr_dr_stay"},
            {"Backup", "Down", "INTERFACE_DOWN", "", "tr_14"},
            {"Backup", "Calc DR", "NEIGHBOR_CHANGE", "", "tr_10"},
            {"Backup", "Backup", "default", "", "tr_bdr_stay"},
            {"Init", "Down", "default", "", "tr_60"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"OspfInterface* intf_",
                        "InterfaceEvent event_",
                        "DrStatus dr_status_"};
        d.doc = "OSPFv2 interface state machine, DR/BDR election and the Hello protocol.";
        return d;
    }();
    return def;
}

void OspfInterfaceProc::bind(Binder& b) {
    b.exec("bootstrap_enter", &OspfInterfaceProc::bootstrap_enter);
    b.exec("down_enter", &OspfInterfaceProc::down_enter);
    b.exec("down_exit", &OspfInterfaceProc::down_exit);
    b.exec("ptp_enter", &OspfInterfaceProc::ptp_enter);
    b.exec("dr_other_enter", &OspfInterfaceProc::dr_other_enter);
    b.exec("waiting_enter", &OspfInterfaceProc::waiting_enter);
    b.exec("calc_dr_enter", &OspfInterfaceProc::calc_dr_enter);
    b.exec("dr_enter", &OspfInterfaceProc::dr_enter);
    b.exec("backup_enter", &OspfInterfaceProc::backup_enter);
    b.exec("refresh", &OspfInterfaceProc::refresh_event);
    b.cond("INTERFACE_DOWN", &OspfInterfaceProc::interface_down);
    b.cond("NEIGHBOR_CHANGE", &OspfInterfaceProc::neighbor_change);
    b.cond("DR", &OspfInterfaceProc::is_dr);
    b.cond("BACKUP", &OspfInterfaceProc::is_backup);
    b.cond("DR_OTHER", &OspfInterfaceProc::is_dr_other);
    b.cond("UP_AND_PTP", [this] { return interface_up() && pt_to_pt(); });
    b.cond("UP_NOT_PTP_NOT_ELIGIBLE", [this] { return interface_up() && !pt_to_pt() && !dr_eligible(); });
    b.cond("UP_NOT_PTP_ELIGIBLE", [this] { return interface_up() && !pt_to_pt() && dr_eligible(); });
    b.cond("BACKUP_OR_WAIT_NOT_MANET", [this] { return (backup_seen() || wait_timer()) && !manet_intf(); });
    b.cond("WAIT_AND_MANET", [this] { return wait_timer() && manet_intf(); });
}

// ---- the executives ---------------------------------------------------------------------------
void OspfInterfaceProc::refresh_event() {
    // Spec 1.1: the event travels in argument memory on the parent-invocation path and in the
    // interrupt code on the direct path.
    if (invoke_mode() == InvokeMode::Direct) {
        if (const auto* info = static_cast<const InterfaceInvokeInfo*>(argmem()); info != nullptr) {
            event_ = info->interface_event;
        }
        return;
    }
    const int code = op_intrpt_code().value_or(-1);
    if (code >= 0 && code < static_cast<int>(kIntfNumEvents)) event_ = static_cast<InterfaceEvent>(code);
}

void OspfInterfaceProc::bootstrap_enter() {
    auto* info = static_cast<InterfaceInvokeInfo*>(argmem());
    if (info == nullptr || info->interface_ptr == nullptr) return;
    intf_ = info->interface_ptr;
    intf_->proc_handle = self();
    intf_->rng = &rng();
    intf_->ospf_version = intf_->router != nullptr ? intf_->router->ospf_version : 2;
    if (info->ip_interface != nullptr) {
        interface_sv_init(*intf_, *info->ip_interface, info->reference_bandwidth);
    }
    // Spec 5.2: at Init the interface joins BOTH AllSPFRouters and AllDRRouters.
    if (intf_->router != nullptr && intf_->router->module_data != nullptr) {
        OspfModuleData& md = *intf_->router->module_data;
        if (md.ip.attached() && intf_->interface_num >= 0) {
            md.ip.multicast_join(intf_->interface_num, all_spf_routers());
            md.ip.multicast_join(intf_->interface_num, all_dr_routers());
        }
    }
    intf_->in_all_dr_group = true;
    // The bootstrap invocation must not run the teardown of the Down state (spec 5.5).
    event_ = InterfaceEvent::Wait;
}

void OspfInterfaceProc::down_enter() {
    if (intf_ == nullptr) return;
    if (event_ != InterfaceEvent::IntfDown) return;  // entry from Init runs nothing
    OspfInterface& intf = *intf_;
    OspfModuleData& md = *intf.router->module_data;
    if (intf.oper_state == InterfaceState::DrOther && md.ip.attached() && intf.interface_num >= 0) {
        md.ip.multicast_join(intf.interface_num, all_dr_routers());  // restore the Init membership
        intf.in_all_dr_group = true;
    }
    interface_state_change(intf, InterfaceState::Down, event_);
    intf.dr_id = Ipv4Address{};
    intf.dr_intf_addr = Ipv4Address{};
    intf.dr_intf_id = -1;
    intf.backup_dr_id = Ipv4Address{};
    intf.backup_dr_intf_addr = Ipv4Address{};
    intf.backup_dr_intf_id = -1;
    intf.prev_dr_id = Ipv4Address{};
    (void)op_ev_cancel_if_pending(intf.hello_timer);
    intf.hello_timer = Evhandle{};
    (void)op_ev_cancel_if_pending(intf.wait_timer);
    intf.wait_timer = Evhandle{};
    (void)op_ev_cancel_if_pending(intf.network_lsa_regen);
    intf.network_lsa_regen = Evhandle{};
    intf.delayed_ack_list.clear();  // the delayed acks are lost
    (void)op_ev_cancel_if_pending(intf.delayed_ack_timer);
    intf.delayed_ack_timer = Evhandle{};
    for (const auto& nbr : intf.neighbors) neighbor_invoke(*nbr, NeighborEvent::KillNbr);
}

void OspfInterfaceProc::down_exit() {
    refresh_event();
    if (intf_ == nullptr) return;
    // Spec 5.6: the first Hello is sent at a uniform offset in [0, 0.1) s. Guarded on the event
    // that actually leaves Down, so a stale Nbr_Change interrupt arriving while the interface is
    // down cannot arm a Hello on it (recorded in sim/docs/ospf.md).
    if (event_ != InterfaceEvent::IntfUp) return;
    OspfInterface& intf = *intf_;
    intf.came_up = op_sim_time().value_or(SimTime{});
    if (intf.connected && !intf.passive_mode) {
        (void)op_ev_cancel_if_pending(intf.hello_timer);
        const double at = op_sim_time_sec().value_or(0.0) + ospf_uniform(intf.rng, 0.1);
        auto h = op_intrpt_schedule_call(
            at, 0, [](void* arg) { interface_hello_timer_set(*static_cast<OspfInterface*>(arg)); }, &intf);
        intf.hello_timer = h.value_or(Evhandle{});
    }
}

void OspfInterfaceProc::ptp_enter() {
    if (intf_ == nullptr) return;
    interface_state_change(*intf_, InterfaceState::PtToPt, event_);
}

void OspfInterfaceProc::dr_other_enter() {
    if (intf_ == nullptr) return;
    OspfInterface& intf = *intf_;
    // Leave AllDRRouters, but only if the state was not already DR Other (spec 5.2).
    if (intf.oper_state != InterfaceState::DrOther) {
        OspfModuleData& md = *intf.router->module_data;
        if (md.ip.attached() && intf.interface_num >= 0) {
            md.ip.multicast_leave(intf.interface_num, all_dr_routers());
        }
        intf.in_all_dr_group = false;
    }
    interface_state_change(intf, InterfaceState::DrOther, event_);
}

void OspfInterfaceProc::waiting_enter() {
    if (intf_ == nullptr) return;
    interface_state_change(*intf_, InterfaceState::Waiting, event_);
    interface_wait_timer_set(*intf_);
}

void OspfInterfaceProc::calc_dr_enter() {
    if (intf_ == nullptr) return;
    (void)interface_dr_elect(*intf_);
    dr_status_ = interface_dr_status(*intf_);
}

void OspfInterfaceProc::dr_enter() {
    if (intf_ == nullptr) return;
    OspfInterface& intf = *intf_;
    OspfModuleData& md = *intf.router->module_data;
    if (md.ip.attached() && intf.interface_num >= 0) {
        md.ip.multicast_join(intf.interface_num, all_dr_routers());
    }
    intf.in_all_dr_group = true;
    interface_state_change(intf, InterfaceState::Dr, event_);
}

void OspfInterfaceProc::backup_enter() {
    if (intf_ == nullptr) return;
    OspfInterface& intf = *intf_;
    OspfModuleData& md = *intf.router->module_data;
    if (md.ip.attached() && intf.interface_num >= 0) {
        md.ip.multicast_join(intf.interface_num, all_dr_routers());
    }
    intf.in_all_dr_group = true;
    interface_state_change(intf, InterfaceState::Backup, event_);
}

// ---- the conditions (spec 5.3) ----------------------------------------------------------------
bool OspfInterfaceProc::interface_up() const { return event_ == InterfaceEvent::IntfUp; }
bool OspfInterfaceProc::interface_down() const { return event_ == InterfaceEvent::IntfDown; }
bool OspfInterfaceProc::neighbor_change() const { return event_ == InterfaceEvent::NbrChange; }

bool OspfInterfaceProc::pt_to_pt() const {
    if (intf_ == nullptr) return false;
    return intf_->interface_type == InterfaceType::PtToPt ||
           intf_->interface_type == InterfaceType::PtToMultiPt;
}

bool OspfInterfaceProc::dr_eligible() const {
    if (intf_ == nullptr) return false;
    return intf_->interface_type == InterfaceType::Manet || intf_->router_priority > 0;
}

bool OspfInterfaceProc::manet_intf() const {
    return intf_ != nullptr && intf_->interface_type == InterfaceType::Manet;
}

bool OspfInterfaceProc::backup_seen() const {
    if (event_ != InterfaceEvent::BkupSeen) return false;
    // Spec 5.3: this predicate cancels the pending wait timer as a side effect.
    if (intf_ != nullptr) {
        (void)op_ev_cancel_if_pending(intf_->wait_timer);
        const_cast<OspfInterface*>(intf_)->wait_timer = Evhandle{};
    }
    return true;
}

bool OspfInterfaceProc::wait_timer() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self;
}

bool OspfInterfaceProc::is_dr() const { return dr_status_ == DrStatus::Dr; }
bool OspfInterfaceProc::is_backup() const { return dr_status_ == DrStatus::Backup; }
bool OspfInterfaceProc::is_dr_other() const { return dr_status_ == DrStatus::Other; }

// ---- the virtual interface (spec 10.8) --------------------------------------------------------
const FsmDef& OspfVirtualInterfaceProc::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "Init";
        d.states = {
            {"Down", false, "down_enter", "down_exit", "the virtual link is down"},
            {"Point to Point", false, "ptp_enter", "refresh", "the virtual link is up"},
            {"Init", true, "bootstrap_enter", "", "process bootstrap"},
        };
        d.transitions = {
            {"Down", "Point to Point", "INTERFACE_UP", "", "tr_0"},
            {"Down", "Down", "default", "", "tr_down_stay"},
            {"Point to Point", "Down", "INTERFACE_DOWN", "", "tr_63"},
            {"Point to Point", "Point to Point", "default", "", "tr_ptp_stay"},
            {"Init", "Down", "default", "", "tr_61"},
        };
        d.doc = "OSPFv2 virtual interface: three states, a Hello timer without jitter.";
        return d;
    }();
    return def;
}

void OspfVirtualInterfaceProc::bind(Binder& b) {
    b.exec("bootstrap_enter", &OspfVirtualInterfaceProc::bootstrap_enter);
    b.exec("down_enter", &OspfVirtualInterfaceProc::down_enter);
    b.exec("down_exit", &OspfVirtualInterfaceProc::down_exit);
    b.exec("ptp_enter", &OspfVirtualInterfaceProc::ptp_enter);
    b.exec("refresh", &OspfVirtualInterfaceProc::refresh_event);
    b.cond("INTERFACE_UP", &OspfVirtualInterfaceProc::interface_up);
    b.cond("INTERFACE_DOWN", &OspfVirtualInterfaceProc::interface_down);
}

namespace {

void virtual_hello_timer_set(OspfInterface& intf) {
    OspfModuleData& md = *intf.router->module_data;
    const double now = op_sim_time_sec().value_or(0.0);
    intf.hello_timer = Evhandle{};
    if (md.sim_efficiency && (now + intf.hello_interval) >= md.stop_time) return;
    packet::Packet pk = message_hello_create(intf);
    if (pk.valid()) {
        if (md.setup.record_history) intf.hello_times.push_back(op_sim_time().value_or(SimTime{}));
        interface_hello_message_send(intf, std::move(pk));
    }
    // Spec 10.8 / 13: no jitter at all on a virtual interface.
    auto h = op_intrpt_schedule_call(
        now + intf.hello_interval, 0,
        [](void* arg) { virtual_hello_timer_set(*static_cast<OspfInterface*>(arg)); }, &intf);
    intf.hello_timer = h.value_or(Evhandle{});
}

}  // namespace

void OspfVirtualInterfaceProc::refresh_event() {
    if (invoke_mode() == InvokeMode::Direct) {
        if (const auto* info = static_cast<const InterfaceInvokeInfo*>(argmem()); info != nullptr) {
            event_ = info->interface_event;
        }
        return;
    }
    const int code = op_intrpt_code().value_or(-1);
    if (code >= 0 && code < static_cast<int>(kIntfNumEvents)) event_ = static_cast<InterfaceEvent>(code);
}

void OspfVirtualInterfaceProc::bootstrap_enter() {
    auto* info = static_cast<InterfaceInvokeInfo*>(argmem());
    if (info == nullptr || info->interface_ptr == nullptr) return;
    intf_ = info->interface_ptr;
    intf_->proc_handle = self();
    intf_->rng = &rng();
    intf_->interface_type = InterfaceType::VirtualLink;
    event_ = info->interface_event;
}

void OspfVirtualInterfaceProc::down_enter() {
    if (intf_ == nullptr) return;
    OspfInterface& intf = *intf_;
    interface_state_change(intf, InterfaceState::Down, event_);
    if (intf.vlink != nullptr) intf.vlink->virtual_interface_up = false;
    (void)op_ev_cancel_if_pending(intf.hello_timer);
    intf.hello_timer = Evhandle{};
    if (event_ == InterfaceEvent::IntfDown && !intf.neighbors.empty()) {
        neighbor_invoke(*intf.neighbors.front(), NeighborEvent::KillNbr);
    }
}

void OspfVirtualInterfaceProc::down_exit() {
    refresh_event();
    if (intf_ == nullptr) return;
    if (event_ != InterfaceEvent::IntfUp) return;
    OspfInterface& intf = *intf_;
    (void)op_ev_cancel_if_pending(intf.hello_timer);
    const double at = op_sim_time_sec().value_or(0.0) + intf.hello_interval;
    auto h = op_intrpt_schedule_call(
        at, 0, [](void* arg) { virtual_hello_timer_set(*static_cast<OspfInterface*>(arg)); }, &intf);
    intf.hello_timer = h.value_or(Evhandle{});
}

void OspfVirtualInterfaceProc::ptp_enter() {
    if (intf_ == nullptr) return;
    interface_state_change(*intf_, InterfaceState::PtToPt, event_);
    if (intf_->vlink != nullptr) intf_->vlink->virtual_interface_up = true;
}

bool OspfVirtualInterfaceProc::interface_up() const { return event_ == InterfaceEvent::IntfUp; }
bool OspfVirtualInterfaceProc::interface_down() const { return event_ == InterfaceEvent::IntfDown; }

}  // namespace netlab::ospf
