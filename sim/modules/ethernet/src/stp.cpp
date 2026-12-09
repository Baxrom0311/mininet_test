#include "netlab/ethernet/stp.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <utility>

#include "netlab/ethernet/formats.hpp"

namespace netlab::ethernet {

using namespace process::kp;
using process::IntrptType;

namespace {
// A timer value of 1e100 ("never", used by the simulation-efficiency preset) must not be turned
// into an event time: the picosecond clock would overflow. Such timers are simply not started.
constexpr double kNeverThreshold = 1e6;  // seconds
bool never(double seconds) { return !(seconds < kNeverThreshold) || !std::isfinite(seconds); }
}  // namespace

const FsmDef& BridgeProtocolEntity::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "bridge_protocol_entity";
        d.initial = "init";
        d.states = {
            {"init", false, "init_enter", "init_exit", "bridge and port data, initial port states"},
            {"idle", false, "idle_enter", "idle_exit", "no BPDU in service"},
            {"busy", false, "busy_enter", "busy_exit", "serving one BPDU"},
            {"Timer_pr", true, "timer_enter", "", "decode and run the expired timer"},
        };
        d.transitions = {
            {"init", "idle", "SELF_INIT", "", "tr_0"},
            {"init", "init", "default", "", "tr_init"},
            {"idle", "Timer_pr", "TIMER", "", "tr_1"},
            {"idle", "busy", "BPDU_SERVICE_START", "", "tr_2"},
            {"idle", "idle", "default", "", "tr_3"},
            {"busy", "Timer_pr", "TIMER", "", "tr_4"},
            {"busy", "idle", "SERVICE_COMPLETE_EMPTY", "", "tr_5"},
            {"busy", "busy", "SERVICE_COMPLETE", "", "tr_6"},
            {"busy", "busy", "default", "", "tr_7"},
            {"Timer_pr", "idle", "RETURN_IDLE", "", "tr_8"},
            {"Timer_pr", "busy", "default", "", "tr_9"},
        };
        d.doc = "Spanning tree bridge protocol entity (802.1D and 802.1w).";
        return d;
    }();
    return def;
}

void BridgeProtocolEntity::bind(Binder& b) {
    b.exec("init_enter", &BridgeProtocolEntity::init_enter);
    b.exec("init_exit", &BridgeProtocolEntity::init_exit);
    b.exec("idle_enter", &BridgeProtocolEntity::idle_enter);
    b.exec("idle_exit", &BridgeProtocolEntity::idle_exit);
    b.exec("busy_enter", &BridgeProtocolEntity::busy_enter);
    b.exec("busy_exit", &BridgeProtocolEntity::busy_exit);
    b.exec("timer_enter", &BridgeProtocolEntity::timer_enter);
    b.cond("SELF_INIT", [this] { return intrpt().type == IntrptType::Self; });
    b.cond("TIMER", &BridgeProtocolEntity::c_timer);
    b.cond("BPDU_SERVICE_START", &BridgeProtocolEntity::c_bpdu_service_start);
    b.cond("SERVICE_COMPLETE", [this] {
        return intrpt().type == IntrptType::Self && intrpt().code == kBpduServiceCompletion;
    });
    b.cond("SERVICE_COMPLETE_EMPTY", [this] {
        return intrpt().type == IntrptType::Self && intrpt().code == kBpduServiceCompletion &&
               op_subq_empty(0).value_or(true);
    });
    b.cond("RETURN_IDLE", [this] { return return_state_ == 0; });
}

bool BridgeProtocolEntity::c_timer() const {
    return intrpt().type == IntrptType::Self && intrpt().code >= kTimerHello;
}
bool BridgeProtocolEntity::c_bpdu_service_start() const {
    return invoke_mode() == process::InvokeMode::Direct && !op_subq_empty(0).value_or(true);
}
bool BridgeProtocolEntity::c_queue_empty() const { return op_subq_empty(0).value_or(true); }

void BridgeProtocolEntity::log(std::string line) const { module().network().log_at(module(), std::move(line)); }
double BridgeProtocolEntity::now_s() const { return op_sim_time_sec().value_or(0.0); }

StpPort* BridgeProtocolEntity::port(int port_no) {
    for (StpPort& p : ports_)
        if (p.port_no == port_no) return &p;
    return nullptr;
}
const StpPort* BridgeProtocolEntity::port(int port_no) const {
    for (const StpPort& p : ports_)
        if (p.port_no == port_no) return &p;
    return nullptr;
}
PortInfo* BridgeProtocolEntity::info(int port_no) { return shared_->port_by_number(port_no); }

PortRole BridgeProtocolEntity::role_of(int port_no) const {
    const StpPort* p = port(port_no);
    return p ? p->role : PortRole::Disabled;
}
PortState BridgeProtocolEntity::state_of(int port_no) const {
    const PortInfo* p = shared_ ? shared_->port_by_number(port_no) : nullptr;
    return p ? p->state : PortState::Disabled;
}

// ---- timers -----------------------------------------------------------------------------------

void BridgeProtocolEntity::schedule_timer(int code, SimTime at) {
    stop_timer(code);
    if (auto ev = op_intrpt_schedule_self(at, code)) timers_[code] = *ev;
}

void BridgeProtocolEntity::stop_timer(int code) {
    auto it = timers_.find(code);
    if (it == timers_.end()) return;
    (void)op_ev_cancel_if_pending(it->second);
    timers_.erase(it);
}

bool BridgeProtocolEntity::timer_pending(int code) const {
    auto it = timers_.find(code);
    if (it == timers_.end()) return false;
    return op_ev_pending(it->second).value_or(false);
}

// ---- initialisation ---------------------------------------------------------------------------

void BridgeProtocolEntity::init_enter() {
    if (init_entered_) return;
    init_entered_ = true;
    shared_ = static_cast<BridgeShared*>(parmem());
    self_ = op_id_self().value_or(process::kInvalidObjId);
    if (shared_ == nullptr) return;
    bridge_id_ = shared_->bridge_id;
    designated_root_ = bridge_id_;
    root_path_cost_ = 0;
    root_port_ = 0;
    bridge_max_age_ = max_age_ = shared_->cfg.max_age;
    bridge_hello_ = hello_time_ = shared_->cfg.hello_time;
    bridge_fd_ = forward_delay_ = shared_->cfg.forward_delay;
    topology_change_ = topology_change_detected_ = false;
    topology_change_time_ = shared_->cfg.sim_efficiency ? forward_delay_ : forward_delay_ + max_age_;
    bpdu_service_time_ = SimTime::from_seconds(1.0 / shared_->cfg.bpdu_service_rate);

    if (!shared_->cfg.sim_efficiency) {
        if (!(2 * (forward_delay_ - 1.0) >= max_age_) || !(max_age_ >= 2 * (hello_time_ + 1.0))) {
            (void)op_sim_end("Bridge: spanning tree timer performance checks failed");
            return;
        }
    }

    n_ports_ = shared_->num_ports;
    ports_.clear();
    for (int n = 1; n <= n_ports_; ++n) {
        const PortInfo* pi = shared_->port_by_number(n);
        if (pi == nullptr) continue;
        StpPort p;
        p.port_no = n;
        p.port_id = make_port_id(pi->priority, n);
        p.path_cost = static_cast<double>(pi->cost);
        p.version = rstp() ? 2 : 0;
        p.oper_ptp = pi->link_type == LinkType::PointToPoint ||
                     (pi->link_type == LinkType::AutoDetect && pi->full_duplex);
        p.oper_edge = rstp() && pi->fast_start != FastStart::Disabled;
        initialize_port(p);
        ports_.push_back(p);
    }

    auto reg = [&](std::string_view name, process::StatScope scope) {
        auto h = op_stat_reg(name, OPC_STAT_INDEX_NONE, scope);
        return h ? *h : Stathandle{};
    };
    bpdu_rx_ = reg("Bridge.BPDU Traffic Received (bits/sec)", OPC_STAT_LOCAL);
    bpdu_tx_ = reg("Bridge.BPDU Traffic Sent (bits/sec)", OPC_STAT_LOCAL);
    gbpdu_rx_ = reg("Bridge.BPDU Traffic Received (bits/sec)", OPC_STAT_GLOBAL);
    gbpdu_tx_ = reg("Bridge.BPDU Traffic Sent (bits/sec)", OPC_STAT_GLOBAL);

    if (rstp()) rstp_initial_roles();
    port_state_selection(true);
    if (!never(hello_time_)) schedule_timer(kTimerHello, op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(hello_time_));
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
}

void BridgeProtocolEntity::initialize_port(StpPort& p) {
    become_designated(p);
    PortInfo* pi = info(p.port_no);
    if (pi != nullptr) pi->state = pi->active && pi->oper_up ? PortState::Blocking : PortState::Disabled;
    p.topology_change_acknowledge = false;
    p.config_pending = false;
    p.fd_running = p.msg_age_running = p.hold_running = false;
    p.role = PortRole::Designated;
}

void BridgeProtocolEntity::rstp_initial_roles() {
    for (StpPort& p : ports_) {
        p.role = PortRole::Designated;
        p.synced = true;
        p.proposing = p.oper_ptp && !p.oper_edge;
    }
}

void BridgeProtocolEntity::init_exit() {
    // The first configuration/RST BPDU of every designated, non-disabled port.
    config_bpdu_generation();
}

void BridgeProtocolEntity::idle_enter() {
    if (shared_ != nullptr) shared_->bpe_busy = false;
    return_state_ = 0;
}

void BridgeProtocolEntity::idle_exit() {
    if (shared_ == nullptr) return;
    if (handle_invocation()) return;
    if (invoke_mode() == process::InvokeMode::Direct && !op_subq_empty(0).value_or(true)) {
        const SimTime now = op_sim_time().value_or(SimTime{});
        (void)op_intrpt_schedule_self(now + bpdu_service_time_, kBpduServiceCompletion);
    }
}

void BridgeProtocolEntity::busy_enter() {
    if (shared_ != nullptr) shared_->bpe_busy = true;
    return_state_ = 1;
}

void BridgeProtocolEntity::busy_exit() {
    if (shared_ == nullptr) return;
    if (handle_invocation()) return;
    if (!(intrpt().type == IntrptType::Self && intrpt().code == kBpduServiceCompletion)) return;
    auto pk = op_subq_pk_remove(0, OPC_QPOS_HEAD);
    if (pk) process_bpdu(std::move(*pk));
    if (!op_subq_empty(0).value_or(true)) {
        const SimTime now = op_sim_time().value_or(SimTime{});
        (void)op_intrpt_schedule_self(now + bpdu_service_time_, kBpduServiceCompletion);
    }
}

// A direct invocation with a port number in the argument is the dispatch telling us that the
// port failed or recovered: a down port is disabled, a recovered one re-runs role selection
// through the message-age expiry path, exactly as the studied model does.
bool BridgeProtocolEntity::handle_invocation() {
    if (invoke_mode() != process::InvokeMode::Direct) return false;
    const int* arg = static_cast<const int*>(argmem());
    if (arg == nullptr) return false;
    const int port_no = *arg;
    PortInfo* pi = info(port_no);
    if (pi == nullptr) return false;
    if (!pi->active) return true;  // an inactive port is not re-enabled by a link recovery
    if (!pi->oper_up) {
        make_disabled(port_no);
    } else {
        if (StpPort* p = port(port_no)) {
            p->role = PortRole::Designated;
            become_designated(*p);
        }
        pi->state = PortState::Blocking;
        message_age_timer_expiry(port_no);
    }
    return true;
}

void BridgeProtocolEntity::timer_enter() {
    const int code = intrpt().code;
    timers_.erase(code);
    if (code == kTimerHello) {
        hello_timer_expiry();
    } else if (code == kTimerTcn) {
        tcn_timer_expiry();
    } else if (code == kTimerTopologyChange) {
        topology_change_timer_expiry();
    } else if (n_ports_ > 0) {
        const int offset = code - kTimerForwardDelayBase;
        const int bank = (offset - 1) / n_ports_;
        const int port_no = offset - bank * n_ports_;
        switch (bank) {
            case 0: forward_delay_expiry(port_no); break;
            case 1: message_age_timer_expiry(port_no); break;
            case 2: hold_timer_expiry(port_no); break;
            case 3: root_forward_expiry(port_no); break;
            case 4: designated_forward_expiry(port_no); break;
            default: break;
        }
    }
}

// ---- 802.1D procedures ------------------------------------------------------------------------

void BridgeProtocolEntity::become_designated(StpPort& p) {
    p.designated_root = designated_root_;
    p.designated_cost = root_path_cost_;
    p.designated_bridge = bridge_id_;
    p.designated_port = p.port_id;
}

void BridgeProtocolEntity::root_selection() {
    const StpPort* best = nullptr;
    for (const StpPort& p : ports_) {
        const PortInfo* pi = shared_->port_by_number(p.port_no);
        if (pi == nullptr || pi->state == PortState::Disabled) continue;
        if (is_designated_port(p)) continue;  // we are the designated port of this LAN
        if (p.designated_root >= bridge_id_) continue;
        if (best == nullptr) {
            best = &p;
            continue;
        }
        const double cost = p.designated_cost + p.path_cost;
        const double bcost = best->designated_cost + best->path_cost;
        if (p.designated_root < best->designated_root ||
            (p.designated_root == best->designated_root &&
             (cost < bcost ||
              (cost == bcost && (p.designated_bridge < best->designated_bridge ||
                                 (p.designated_bridge == best->designated_bridge &&
                                  (p.designated_port < best->designated_port ||
                                   (p.designated_port == best->designated_port && p.port_id < best->port_id)))))))) {
            best = &p;
        }
    }
    if (best == nullptr) {
        root_port_ = 0;
        designated_root_ = bridge_id_;
        root_path_cost_ = 0;
        return;
    }
    root_port_ = best->port_no;
    designated_root_ = best->designated_root;
    root_path_cost_ = best->designated_cost + best->path_cost;
}

bool BridgeProtocolEntity::is_designated_port(const StpPort& p) const {
    return p.designated_bridge == bridge_id_ && p.designated_port == p.port_id;
}

bool BridgeProtocolEntity::should_become_designated(const StpPort& p) const {
    if (is_designated_port(p)) return true;
    if (p.designated_root != designated_root_) return true;
    if (root_path_cost_ < p.designated_cost) return true;
    if (root_path_cost_ > p.designated_cost) return false;
    if (bridge_id_ < p.designated_bridge) return true;
    if (bridge_id_ > p.designated_bridge) return false;
    return p.port_id <= p.designated_port;
}

void BridgeProtocolEntity::designated_port_selection() {
    for (StpPort& p : ports_) {
        if (!should_become_designated(p)) continue;
        // 802.1w "update information": only a port whose priority vector actually changes starts
        // the agreement handshake over and has to announce the new vector.
        const bool changed = p.designated_root != designated_root_ || p.designated_cost != root_path_cost_ ||
                             p.designated_bridge != bridge_id_ || p.designated_port != p.port_id;
        if (rstp() && changed) {
            p.synced = false;
            p.proposing = false;
            p.proposed = false;
            p.agreed = false;
            const PortInfo* pi = shared_->port_by_number(p.port_no);
            if (pi != nullptr && pi->state != PortState::Disabled) p.new_info = true;
        }
        become_designated(p);
    }
}

void BridgeProtocolEntity::configuration_update() {
    root_selection();
    designated_port_selection();
}

bool BridgeProtocolEntity::supersedes(const StpPort& p, const BpduMessage& m) const {
    if (m.root_id < p.designated_root) return true;
    if (m.root_id > p.designated_root) return false;
    if (m.root_path_cost < p.designated_cost) return true;
    if (m.root_path_cost > p.designated_cost) return false;
    if (m.bridge_id < p.designated_bridge) return true;
    if (m.bridge_id > p.designated_bridge) return false;
    if (m.bridge_id != bridge_id_) return true;
    return m.port_id <= p.designated_port;
}

void BridgeProtocolEntity::set_port_state(StpPort& p, PortState s) {
    PortInfo* pi = info(p.port_no);
    if (pi != nullptr) pi->state = s;
}

void BridgeProtocolEntity::make_forwarding(StpPort& p) {
    PortInfo* pi = info(p.port_no);
    if (pi == nullptr || pi->state != PortState::Blocking) return;
    pi->state = PortState::Listening;
    p.fd_running = true;
    if (!never(forward_delay_))
        schedule_timer(fd_code(p.port_no), op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(forward_delay_));
}

void BridgeProtocolEntity::make_blocking(StpPort& p) {
    PortInfo* pi = info(p.port_no);
    if (pi == nullptr || pi->state == PortState::Disabled || pi->state == PortState::Blocking) return;
    if (!rstp() && (pi->state == PortState::Forwarding || pi->state == PortState::Learning))
        topology_change_detection();
    const bool was_timing = pi->state == PortState::Listening || pi->state == PortState::Learning;
    pi->state = PortState::Blocking;
    if (was_timing) {
        stop_timer(fd_code(p.port_no));
        p.fd_running = false;
    }
}

void BridgeProtocolEntity::make_disabled(int port_no) {
    StpPort* p = port(port_no);
    PortInfo* pi = info(port_no);
    if (p == nullptr || pi == nullptr) return;
    if (pi->state == PortState::Disabled) return;  // already disabled: nothing to do
    if (!rstp() && (pi->state == PortState::Forwarding || pi->state == PortState::Learning))
        topology_change_detection();
    if (rstp() && p->role == PortRole::Designated) shared_->fdb.flush_port(port_no);
    pi->state = PortState::Disabled;
    p->role = PortRole::Disabled;
    p->recent_root_set = false;
    p->tc_running = false;
    // Every timer of the port goes with it. A pending forward-delay, message-age, hold or
    // rapid-transition event of a port that is down would otherwise fire later and let the port
    // inherit a deadline from before the failure (a flapping port could forward without ever
    // serving a full forward delay) or run the whole role selection for a dead port.
    stop_timer(fd_code(port_no));
    stop_timer(msg_age_code(port_no));
    stop_timer(hold_code(port_no));
    stop_timer(root_fwd_code(port_no));
    stop_timer(desig_fwd_code(port_no));
    p->fd_running = false;
    p->msg_age_running = false;
    p->hold_running = false;
    p->config_pending = false;
    // Fast Start explicitly configured decides operEdge again; `Default` keeps what it learned.
    if (rstp() && pi->fast_start != FastStart::Default) p->oper_edge = pi->fast_start == FastStart::Enabled;
    message_age_timer_expiry(port_no);
}

void BridgeProtocolEntity::port_state_selection(bool initial) {
    if (initial) {
        // `initial_port_state_selection`: the same decision as below, except that a designated
        // port *initialises* its message age timer and that an operEdge port forwards at once
        // under RSTP. Everything else listens and learns, so a port needs two forward delays
        // before it forwards.
        const SimTime now = op_sim_time().value_or(SimTime{});
        for (StpPort& p : ports_) {
            PortInfo* pi = info(p.port_no);
            if (pi == nullptr) continue;
            if (!pi->active || !pi->oper_up || pi->state == PortState::Disabled) {
                pi->state = PortState::Disabled;
                p.role = PortRole::Disabled;
                continue;
            }
            if (p.port_no == root_port_) {
                p.config_pending = false;
                p.topology_change_acknowledge = false;
                p.role = PortRole::Root;
                make_forwarding(p);
            } else if (is_designated_port(p)) {
                p.role = PortRole::Designated;
                if (!never(max_age_)) {
                    p.msg_age_running = true;
                    p.msg_age_start = now;
                }
                if (rstp() && p.oper_edge) {
                    pi->state = PortState::Forwarding;
                } else {
                    make_forwarding(p);
                }
            } else {
                p.config_pending = false;
                p.topology_change_acknowledge = false;
                p.role = rstp() && p.designated_bridge == bridge_id_ ? PortRole::Backup : PortRole::Alternate;
                make_blocking(p);
            }
        }
        return;
    }
    if (rstp()) {
        port_state_and_role_selection(false);
        return;
    }
    for (StpPort& p : ports_) {
        PortInfo* pi = info(p.port_no);
        if (pi == nullptr) continue;
        if (!pi->active || !pi->oper_up || pi->state == PortState::Disabled) {
            // The administrative status is an override: an inactive port is DISABLED for the
            // spanning tree and takes no role, whatever the rest of the algorithm would make
            // of its stored information.
            pi->state = PortState::Disabled;
            p.role = PortRole::Disabled;
            continue;
        }
        if (p.port_no == root_port_) {
            p.config_pending = false;
            p.topology_change_acknowledge = false;
            p.role = PortRole::Root;
            make_forwarding(p);
        } else if (is_designated_port(p)) {
            p.role = PortRole::Designated;
            stop_timer(msg_age_code(p.port_no));
            p.msg_age_running = false;
            make_forwarding(p);
        } else {
            p.config_pending = false;
            p.topology_change_acknowledge = false;
            p.role = PortRole::Alternate;
            make_blocking(p);
        }
    }
}

void BridgeProtocolEntity::forward_delay_expiry(int port_no) {
    StpPort* p = port(port_no);
    PortInfo* pi = info(port_no);
    if (p == nullptr || pi == nullptr) return;
    if (pi->state == PortState::Listening) {
        pi->state = PortState::Learning;
        if (!never(forward_delay_))
            schedule_timer(fd_code(port_no), op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(forward_delay_));
        return;
    }
    if (pi->state == PortState::Learning) {
        pi->state = PortState::Forwarding;
        p->fd_running = false;
        bool any_designated = false;
        for (const StpPort& q : ports_)
            if (q.designated_bridge == bridge_id_ && q.port_no != root_port_) any_designated = true;
        if (any_designated) topology_change_detection();
    }
}

void BridgeProtocolEntity::topology_change_detection() {
    if (designated_root_ == bridge_id_) {
        topology_change_ = true;
        if (!shared_->cfg.sim_efficiency) {
            shared_->current_aging = forward_delay_;
            shared_->fdb.flush_aged(op_sim_time().value_or(SimTime{}), forward_delay_, forward_delay_);
        }
        if (!never(topology_change_time_))
            schedule_timer(kTimerTopologyChange,
                           op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(topology_change_time_));
    } else if (!topology_change_detected_ && !rstp()) {
        transmit_tcn();
        if (!never(hello_time_))
            schedule_timer(kTimerTcn, op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(hello_time_));
    }
    topology_change_detected_ = true;
}

void BridgeProtocolEntity::topology_change_acknowledged() {
    topology_change_detected_ = false;
    stop_timer(kTimerTcn);
    if (!shared_->cfg.sim_efficiency) shared_->current_aging = shared_->cfg.aging_time;
}

void BridgeProtocolEntity::acknowledge_topology_change(StpPort& p) {
    p.topology_change_acknowledge = true;
    transmit_config(p);
}

void BridgeProtocolEntity::topology_change_timer_expiry() {
    topology_change_detected_ = false;
    topology_change_ = false;
    if (!shared_->cfg.sim_efficiency) shared_->current_aging = shared_->cfg.aging_time;
}

void BridgeProtocolEntity::hold_timer_expiry(int port_no) {
    StpPort* p = port(port_no);
    if (p == nullptr) return;
    p->hold_running = false;
    if (p->config_pending) transmit_config(*p);
}

void BridgeProtocolEntity::transmit_config(StpPort& p) {
    PortInfo* pi = info(p.port_no);
    if (pi == nullptr || pi->state == PortState::Disabled || !pi->oper_up) return;
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (!rstp()) {
        if (p.hold_running) {
            p.config_pending = true;
            return;
        }
    } else {
        // RSTP TxHoldCount: at most three BPDUs per second and port, decremented lazily.
        const double elapsed = std::floor(now.seconds()) - std::floor(p.tx_count_update.seconds());
        if (elapsed > 0) {
            p.tx_count = std::max(0, p.tx_count - static_cast<int>(elapsed));
            p.tx_count_update = now;
        }
        if (p.tx_count >= kTxHoldCount) {
            p.config_pending = true;
            const double next_second = std::floor(now.seconds()) + 1.0;
            schedule_timer(hold_code(p.port_no), SimTime::from_seconds(next_second));
            p.hold_running = true;
            return;
        }
    }

    BpduMessage m;
    // The vector comes from the *port*, not from the bridge: on a designated port the two are
    // the same (designated-port selection copied them), but on the root port the port holds the
    // upstream bridge's vector, which is what an 802.1w agreement has to echo back.
    m.root_id = designated_root_;
    m.root_path_cost = p.designated_cost;
    m.bridge_id = p.designated_bridge;
    m.port_id = p.designated_port;
    if (designated_root_ == bridge_id_) {
        m.message_age = 0;
    } else {
        const StpPort* rp = port(root_port_);
        const double age = rp != nullptr ? (now - rp->msg_age_start).seconds() : 0.0;
        m.message_age = std::floor(age + kMaxMsgAgeIncOverest + 0.5);
    }
    m.max_age = max_age_;
    m.hello_time = hello_time_;
    m.forward_delay = forward_delay_;
    m.flags = 0;
    if (p.topology_change_acknowledge) m.flags |= kFlagTca;
    if (rstp() ? p.tc_running : topology_change_) m.flags |= kFlagTc;
    if (!never(max_age_) && m.message_age >= max_age_) {
        p.config_pending = false;
        return;
    }

    const bool rst = rstp() && p.version >= 2;
    if (rst) {
        if (p.synced) m.flags |= kFlagAgreement;
        if (p.proposing) m.flags |= kFlagProposal;
        m.flags |= p.role == PortRole::Root ? kFlagRoleRoot : kFlagRoleDesignated;
        if (pi->state == PortState::Learning || pi->state == PortState::Forwarding) m.flags |= kFlagLearning;
        if (pi->state == PortState::Forwarding) m.flags |= kFlagForwarding;
        m.version = 2;
    }
    send_bpdu(p, m, rst ? kBpduTypeRst : kBpduTypeConfig);
    p.topology_change_acknowledge = false;
    p.config_pending = false;
    p.new_info = false;
    if (rstp()) {
        ++p.tx_count;
    } else {
        p.hold_running = true;
        schedule_timer(hold_code(p.port_no), now + SimTime::from_seconds(kBridgeHoldTime));
    }
}

void BridgeProtocolEntity::transmit_tcn() {
    StpPort* p = port(root_port_);
    if (p == nullptr) return;
    BpduMessage m;
    m.type = kBpduTypeTcn;
    send_bpdu(*p, m, kBpduTypeTcn);
}

void BridgeProtocolEntity::config_bpdu_generation() {
    for (StpPort& p : ports_) {
        const PortInfo* pi = shared_->port_by_number(p.port_no);
        if (pi == nullptr || pi->state == PortState::Disabled) continue;
        if (is_designated_port(p)) transmit_config(p);
    }
}

void BridgeProtocolEntity::record_configuration_information(StpPort& p, const BpduMessage& m) {
    p.designated_root = m.root_id;
    p.designated_cost = m.root_path_cost;
    p.designated_bridge = m.bridge_id;
    p.designated_port = m.port_id;
    const SimTime now = op_sim_time().value_or(SimTime{});
    p.msg_age_start = now - SimTime::from_seconds(m.message_age);
    p.msg_age_running = true;
    double timeout = max_age_ - m.message_age;
    if (rstp()) timeout = std::min(timeout, 3 * hello_time_);
    p.msg_age_timeout = timeout;
    if (!never(timeout) && timeout > 0)
        schedule_timer(msg_age_code(p.port_no), now + SimTime::from_seconds(timeout));
}

void BridgeProtocolEntity::record_config_timeout_values(const BpduMessage& m) {
    max_age_ = m.max_age;
    hello_time_ = m.hello_time;
    forward_delay_ = m.forward_delay;
    if (!shared_->cfg.sim_efficiency) {
        if ((m.flags & kFlagTc) != 0) {
            shared_->current_aging = forward_delay_;
            shared_->fdb.flush_aged(op_sim_time().value_or(SimTime{}), forward_delay_, forward_delay_);
        } else {
            shared_->current_aging = shared_->cfg.aging_time;
        }
    }
    topology_change_ = (m.flags & kFlagTc) != 0;
}

void BridgeProtocolEntity::message_age_timer_expiry(int port_no) {
    StpPort* p = port(port_no);
    if (p == nullptr) return;
    p->msg_age_running = false;
    become_designated(*p);
    configuration_update();
    port_state_selection(false);
    if (designated_root_ == bridge_id_) {
        max_age_ = bridge_max_age_;
        hello_time_ = bridge_hello_;
        forward_delay_ = bridge_fd_;
        if (!rstp()) {
            topology_change_detection();
            stop_timer(kTimerTcn);
            config_bpdu_generation();
        }
        if (!never(hello_time_))
            schedule_timer(kTimerHello, op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(hello_time_));
    }
    if (rstp()) send_new_info();
}

void BridgeProtocolEntity::hello_timer_expiry() {
    if (!rstp()) {
        config_bpdu_generation();
    } else {
        for (StpPort& p : ports_) {
            const PortInfo* pi = shared_->port_by_number(p.port_no);
            if (pi == nullptr || pi->state == PortState::Disabled) continue;
            if (p.new_info || p.role == PortRole::Designated ||
                (p.port_no == root_port_ && p.tc_running))
                transmit_config(p);
        }
    }
    if (!never(hello_time_))
        schedule_timer(kTimerHello, op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(hello_time_));
}

void BridgeProtocolEntity::tcn_timer_expiry() {
    transmit_tcn();
    if (!never(hello_time_))
        schedule_timer(kTimerTcn, op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(hello_time_));
}

// ---- BPDU reception ---------------------------------------------------------------------------

void BridgeProtocolEntity::send_bpdu(StpPort& p, const BpduMessage& m, int type) {
    const PortInfo* pi = shared_->port_by_number(p.port_no);
    if (pi == nullptr || pi->stream < 0) return;
    std::optional<packet::Packet> pk;
    if (type == kBpduTypeTcn) {
        if (auto created = op_pk_create_fmt(fmt_name::kTcnBpdu)) pk = std::move(*created);
        if (!pk) return;
        (void)pk->set_uint("protocol_id", 0);
        (void)pk->set_uint("protocol_version_id", 0);
        (void)pk->set_uint("type", static_cast<std::uint64_t>(kBpduTypeTcn));
        pk->set_abstract_size(kTcnBpduSize);
    } else {
        if (auto created = op_pk_create_fmt(fmt_name::kBpdu)) pk = std::move(*created);
        if (!pk) return;
        (void)pk->set_uint("protocol_id", 0);
        (void)pk->set_uint("protocol_version_id", type == kBpduTypeRst ? 2u : 0u);
        (void)pk->set_uint("type", static_cast<std::uint64_t>(type));
        (void)pk->set_uint("flags", static_cast<std::uint64_t>(m.flags & 0xFF));
        (void)pk->set_int("root_id", static_cast<std::int64_t>(m.root_id));
        (void)pk->set_double("root_path_cost", m.root_path_cost);
        (void)pk->set_int("bridge_id", static_cast<std::int64_t>(m.bridge_id));
        (void)pk->set_uint("port_id", static_cast<std::uint64_t>(m.port_id & 0xFFFF));
        (void)pk->set_double("message_age", m.message_age);
        (void)pk->set_double("max_age", m.max_age);
        (void)pk->set_double("hello_time", m.hello_time);
        (void)pk->set_double("forward_delay", m.forward_delay);
        (void)pk->set_uint("version1_length_set", type == kBpduTypeRst ? 1u : 0u);
        pk->set_abstract_size(type == kBpduTypeRst ? kRstBpduSize : kBpduSize);
    }
    const double bits = static_cast<double>(pk->size_bits());
    if (auto ici = create_ici(fmt_name::kMacRequest)) {
        (void)op_ici_attr_set_int64(*ici, "dest_addr", kBridgeBroadcastAddr);
        (void)op_ici_attr_set_int64(*ici, "src_addr", static_cast<std::int64_t>(bridge_id_));
        // `src_mac_addr` stays unset: a promiscuous bridge-port MAC picks up `src_addr` (so the
        // frame carries the bridge identifier), while a port MAC that is not promiscuous stamps
        // its own address, exactly as the studied model's single BPDU send path does.
        (void)op_ici_attr_set_int64(*ici, "protocol_type", kProtoStp);
        (void)op_ici_install(std::move(*ici));
    }
    (void)op_pk_send_forced(std::move(*pk), pi->stream);
    (void)op_ici_install(std::nullopt);
    ++bpdus_sent_;
    last_sent_[p.port_no] = m;
    (void)op_stat_write(bpdu_tx_, bits);
    (void)op_stat_write(bpdu_tx_, 0.0);
    (void)op_stat_write(gbpdu_tx_, bits);
    (void)op_stat_write(gbpdu_tx_, 0.0);
}

void BridgeProtocolEntity::process_bpdu(packet::Packet pk) {
    const packet::Ici* ind = pk.ici();
    int port_no = 0;
    if (ind != nullptr) port_no = static_cast<int>(op_ici_attr_get_int64(*ind, "port_no").value_or(0));
    StpPort* p = port(port_no);
    PortInfo* pi = info(port_no);
    if (p == nullptr || pi == nullptr || !pi->oper_up || pi->state == PortState::Disabled) {
        (void)op_pk_destroy(pk);
        return;
    }
    const double bits = static_cast<double>(pk.size_bits());
    ++bpdus_received_;
    (void)op_stat_write(bpdu_rx_, bits);
    (void)op_stat_write(bpdu_rx_, 0.0);
    (void)op_stat_write(gbpdu_rx_, bits);
    (void)op_stat_write(gbpdu_rx_, 0.0);

    const std::string format = pk.format() ? pk.format()->name() : std::string{};
    BpduMessage m;
    if (format == fmt_name::kTcnBpdu) {
        m.type = kBpduTypeTcn;
        (void)op_pk_destroy(pk);
        process_tcn_bpdu(*p);
        return;
    }
    if (format != fmt_name::kBpdu) {
        (void)op_pk_destroy(pk);
        return;
    }
    m.version = static_cast<int>(pk.get_uint("protocol_version_id").value_or(0));
    m.type = static_cast<int>(pk.get_uint("type").value_or(0));
    m.flags = static_cast<int>(pk.get_uint("flags").value_or(0));
    m.root_id = static_cast<BridgeId>(pk.get_int("root_id").value_or(0));
    m.root_path_cost = pk.get_double("root_path_cost").value_or(0);
    m.bridge_id = static_cast<BridgeId>(pk.get_int("bridge_id").value_or(0));
    m.port_id = static_cast<int>(pk.get_uint("port_id").value_or(0));
    m.message_age = pk.get_double("message_age").value_or(0);
    m.max_age = pk.get_double("max_age").value_or(20.0);
    m.hello_time = pk.get_double("hello_time").value_or(2.0);
    m.forward_delay = pk.get_double("forward_delay").value_or(15.0);
    (void)op_pk_destroy(pk);

    if (m.type == kBpduTypeTcn) {
        process_tcn_bpdu(*p);
        return;
    }
    // Protocol migration: an RSTP port that hears a different version for more than 3 s migrates.
    if (rstp()) {
        const SimTime now = op_sim_time().value_or(SimTime{});
        const int msg_version = m.version >= 2 ? 2 : 0;
        if (msg_version != p->version &&
            (now - p->protocol_migration_time).seconds() > kRstpPortMigrateTime) {
            p->version = msg_version;
            p->protocol_migration_time = now;
        }
        received_bpdu_process(*p, m);
        return;
    }
    process_config_bpdu(*p, m);
}

void BridgeProtocolEntity::process_tcn_bpdu(StpPort& p) {
    PortInfo* pi = info(p.port_no);
    if (pi == nullptr || pi->state == PortState::Disabled) return;
    if (is_designated_port(p)) {
        topology_change_detection();
        acknowledge_topology_change(p);
    }
}

void BridgeProtocolEntity::process_config_bpdu(StpPort& p, const BpduMessage& m) {
    const bool was_root = designated_root_ == bridge_id_;
    if (supersedes(p, m)) {
        record_configuration_information(p, m);
        configuration_update();
        port_state_selection(false);
        if (was_root && designated_root_ != bridge_id_) {
            stop_timer(kTimerHello);
            if (topology_change_detected_) {
                stop_timer(kTimerTopologyChange);
                transmit_tcn();
                if (!never(hello_time_))
                    schedule_timer(kTimerTcn,
                                   op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(hello_time_));
            }
        }
        if (p.port_no == root_port_) {
            record_config_timeout_values(m);
            config_bpdu_generation();
            if ((m.flags & kFlagTca) != 0) topology_change_acknowledged();
        }
        return;
    }
    if (is_designated_port(p)) transmit_config(p);
}

// ---- 802.1w ------------------------------------------------------------------------------------

void BridgeProtocolEntity::tc_flags_process(StpPort& p, const BpduMessage& m) {
    if ((m.flags & kFlagTca) != 0) {
        p.tc_running = false;
        return;
    }
    if ((m.flags & kFlagTc) == 0) return;
    start_tc_procedure(p);
}

void BridgeProtocolEntity::start_tc_procedure(StpPort& origin) {
    const SimTime now = op_sim_time().value_or(SimTime{});
    (void)now;
    for (StpPort& q : ports_) {
        if (q.port_no == origin.port_no || q.oper_edge) continue;
        if (q.role != PortRole::Root && q.role != PortRole::Designated) continue;
        q.tc_running = true;
        q.new_info = true;
        shared_->fdb.flush_port(q.port_no);
    }
}

bool BridgeProtocolEntity::strict_superiority(const StpPort& p, const BpduMessage& m) const {
    if (m.root_id != p.designated_root) return m.root_id < p.designated_root;
    if (m.root_path_cost != p.designated_cost) return m.root_path_cost < p.designated_cost;
    if (m.bridge_id != p.designated_bridge) return m.bridge_id < p.designated_bridge;
    return m.port_id < p.designated_port;
}

bool BridgeProtocolEntity::equal_vector(const StpPort& p, const BpduMessage& m) const {
    return m.root_id == p.designated_root && m.root_path_cost == p.designated_cost &&
           m.bridge_id == p.designated_bridge && m.port_id == p.designated_port;
}

void BridgeProtocolEntity::received_bpdu_process(StpPort& p, const BpduMessage& m) {
    PortInfo* pi = info(p.port_no);
    if (pi == nullptr) return;
    bool role_transition_needed = false;
    if (p.oper_edge) {
        // Receiving any BPDU on an edge port demotes it, and the port has to synchronise with
        // the rest of the bridged network again.
        p.oper_edge = false;
        p.sync = true;
        p.synced = false;
        role_transition_needed = true;
        if (pi->fast_start == FastStart::Enabled)
            log(std::format("spanning tree: Fast Start disabled on port {} (a BPDU arrived)", p.port_no));
    }
    if (p.role == PortRole::Root || p.role == PortRole::Designated) tc_flags_process(p, m);

    const int role_bits = m.flags & kFlagRoleMask;
    const bool rst = m.type == kBpduTypeRst;
    const bool designated_msg = m.type == kBpduTypeConfig || role_bits == kFlagRoleDesignated;
    const bool root_msg = role_bits == kFlagRoleRoot;
    const bool superior = strict_superiority(p, m);
    const bool new_timers =
        m.max_age != max_age_ || m.hello_time != hello_time_ || m.forward_delay != forward_delay_;
    const bool proposal =
        rst && (m.flags & kFlagProposal) != 0 && role_bits == kFlagRoleDesignated && p.oper_ptp;

    if (designated_msg && (superior || (new_timers && m.bridge_id == p.designated_bridge &&
                                        m.port_id == p.designated_port))) {
        // A superior designated message (or the same designated port with changed timers).
        record_configuration_information(p, m);
        p.synced = false;
        p.proposing = false;
        p.agreed = false;
        if (proposal) p.proposed = true;
        configuration_update();
        port_state_and_role_selection(false);
        role_transition_needed = false;
        if (p.port_no == root_port_) record_config_timeout_values(m);
    } else if (designated_msg && !superior && !new_timers && equal_vector(p, m)) {
        // A repeating designated message: only the proposal flag is news. An *inferior* message
        // must not be recorded - it would replace the port's stored vector with a worse one (and
        // a message that carries our own bridge identifier back would make the port look like
        // our own designated port, so root selection would ignore it).
        if (proposal) {
            p.proposed = true;
            port_state_and_role_selection(true);
            role_transition_needed = false;
        }
        record_configuration_information(p, m);
    } else if (rst && root_msg && (m.flags & kFlagAgreement) != 0 && p.oper_ptp && !superior &&
               m.root_id == p.designated_root) {
        // The peer's root port agrees with our proposal: the designated port may forward.
        p.proposing = false;
        p.agreed = true;
        port_state_and_role_selection(true);
        role_transition_needed = false;
    }
    if (role_transition_needed) port_state_and_role_selection(true);
    send_new_info();
}

double BridgeProtocolEntity::recent_root_while(int except_port, SimTime now) const {
    double most = 0.0;
    if (never(forward_delay_)) return most;
    for (const StpPort& q : ports_) {
        if (q.port_no == except_port || !q.recent_root_set) continue;
        const double left = forward_delay_ - (now - q.recent_root_time).seconds();
        if (left > most) most = left;
    }
    return most;
}

double BridgeProtocolEntity::recent_backup_while(const StpPort& p, SimTime now) const {
    if (!p.recent_backup_set || never(hello_time_)) return 0.0;
    return 2 * hello_time_ - (now - p.recent_backup_time).seconds();
}

// 802.1w 17.10: the new root port starts forwarding at once, the entries of the old root port
// are re-pointed to it and the topology change is propagated.
void BridgeProtocolEntity::make_root_port_forwarding(StpPort& rp, int old_root_port) {
    PortInfo* pi = info(rp.port_no);
    if (pi == nullptr) return;
    if (pi->state != PortState::Blocking) {
        stop_timer(fd_code(rp.port_no));
        rp.fd_running = false;
    }
    stop_timer(root_fwd_code(rp.port_no));
    pi->state = PortState::Forwarding;
    if (old_root_port != 0 && old_root_port != rp.port_no)
        shared_->fdb.swap_port(old_root_port, rp.port_no);
    start_tc_procedure(rp);
    rp.new_info = true;
}

void BridgeProtocolEntity::root_forward_expiry(int port_no) {
    StpPort* p = port(port_no);
    PortInfo* pi = info(port_no);
    if (p == nullptr || pi == nullptr || p->role != PortRole::Root) return;
    if (pi->state == PortState::Forwarding) return;
    const SimTime now = op_sim_time().value_or(SimTime{});
    const double rb = recent_backup_while(*p, now) - kPrecisionRecovery;
    const double rr = recent_root_while(port_no, now) - kPrecisionRecovery;
    if (rb <= 0.0 && rr <= 0.0) {
        stop_timer(fd_code(port_no));
        p->fd_running = false;
        pi->state = PortState::Forwarding;
        start_tc_procedure(*p);
        p->new_info = true;
        send_new_info();
        return;
    }
    const double left = rr > rb ? rr : rb;
    if (!never(forward_delay_)) schedule_timer(root_fwd_code(port_no), now + SimTime::from_seconds(left));
}

// The recent-root timer of a designated port that was waiting for it has expired: it can leave
// listening or learning for forwarding now (the rapid transition it was promised).
void BridgeProtocolEntity::designated_forward_expiry(int port_no) {
    StpPort* p = port(port_no);
    PortInfo* pi = info(port_no);
    if (p == nullptr || pi == nullptr || p->role != PortRole::Designated) return;
    if (pi->state != PortState::Listening && pi->state != PortState::Learning) return;
    stop_timer(fd_code(port_no));
    p->fd_running = false;
    pi->state = PortState::Forwarding;
    start_tc_procedure(*p);
    p->new_info = true;
    send_new_info();
}

void BridgeProtocolEntity::port_state_and_role_selection(bool skip_roles) {
    const SimTime now = op_sim_time().value_or(SimTime{});
    const SimTime fd = never(forward_delay_) ? SimTime{} : SimTime::from_seconds(forward_delay_);
    int old_root = 0;
    if (!skip_roles) {
        root_selection();
        for (StpPort& p : ports_) {
            PortInfo* pi = info(p.port_no);
            if (pi == nullptr) continue;
            // The recent-root and recent-backup times are stamped from the roles the ports hold
            // *now*, before any of them changes.
            if (p.role == PortRole::Root) {
                if (pi->state != PortState::Disabled) {
                    p.recent_root_time = now;
                    p.recent_root_set = true;
                }
                old_root = p.port_no;
            } else if (p.role == PortRole::Backup) {
                p.recent_backup_time = now;
                p.recent_backup_set = true;
            }
            if (!pi->active || !pi->oper_up || pi->state == PortState::Disabled) {
                // Administratively disabled, operationally down or failed: the port takes no
                // role and stays DISABLED, so state and role can never disagree.
                pi->state = PortState::Disabled;
                p.role = PortRole::Disabled;
                p.synced = true;
                continue;
            }
            if (p.port_no == root_port_) {
                p.config_pending = false;
                p.topology_change_acknowledge = false;
                p.role = PortRole::Root;
            } else if (is_designated_port(p)) {
                stop_timer(msg_age_code(p.port_no));
                p.msg_age_running = false;
                make_forwarding(p);  // BLOCKING -> LISTENING with the forward-delay ladder
                p.role = PortRole::Designated;
            } else {
                p.config_pending = false;
                p.topology_change_acknowledge = false;
                make_blocking(p);
                // The entries of the old root port are re-pointed, not flushed.
                if (p.port_no != old_root) shared_->fdb.flush_port(p.port_no);
                p.recent_root_set = false;
                p.role = p.designated_bridge == bridge_id_ ? PortRole::Backup : PortRole::Alternate;
                p.synced = true;
            }
        }
        // Our old root port is down and we have no new one (we became root): nothing can inherit
        // its filtering entries.
        if (old_root != 0 && designated_root_ == bridge_id_ && state_of(old_root) == PortState::Disabled)
            shared_->fdb.flush_port(old_root);
    } else {
        old_root = root_port_;
    }

    StpPort* rp = root_port_ != 0 ? port(root_port_) : nullptr;
    double rb_while = 0.0;
    if (rp != nullptr && designated_root_ != bridge_id_ && state_of(rp->port_no) != PortState::Forwarding) {
        // The root port may forward immediately if it was not a backup port within the last two
        // hello intervals and no other port was a root port within the last forward delay.
        rb_while = recent_backup_while(*rp, now);
        if (rb_while <= 0.0 && recent_root_while(rp->port_no, now) <= 0.0)
            make_root_port_forwarding(*rp, old_root);
    }

    // A proposal on the root port asks every unblocked port to synchronise.
    if (rp != nullptr && designated_root_ != bridge_id_ && rp->proposed && !rp->synced) {
        for (StpPort& q : ports_)
            if (q.role == PortRole::Designated || q.role == PortRole::Root) q.sync = true;
        rp->proposed = false;
    }

    const bool root_forwards = rp == nullptr || state_of(rp->port_no) == PortState::Forwarding;
    for (StpPort& p : ports_) {
        if (p.role != PortRole::Designated) continue;
        PortInfo* pi = info(p.port_no);
        if (pi == nullptr || pi->state == PortState::Disabled) continue;
        // A forwarding or learning designated port is forced back to listening by a pending
        // synchronisation request, or by a new root port that cannot forward yet while this port
        // was a recent root.
        if (!p.oper_edge && (pi->state == PortState::Forwarding || pi->state == PortState::Learning) &&
            ((p.sync && !p.synced) ||
             (p.recent_root_set && p.recent_root_time + fd > now && !root_forwards))) {
            pi->state = PortState::Listening;
            p.fd_running = true;
            if (!never(forward_delay_)) schedule_timer(fd_code(p.port_no), now + fd);
        }
        if ((p.synced && p.sync) ||
            (!p.synced && (pi->state == PortState::Listening || p.agreed || p.oper_edge))) {
            p.synced = true;
            p.sync = false;  // the port has acknowledged the synchronisation request
            p.recent_root_set = false;
        }
        if (pi->state != PortState::Forwarding && !p.sync && (p.agreed || p.oper_edge)) {
            // An agreed (or edge) port transitions rapidly, as soon as its own recent-root timer
            // has expired (or we are the root bridge, or the root port already forwards).
            const bool own_expired =
                !p.recent_root_set ||
                p.recent_root_time + fd <= now + SimTime::from_seconds(kPrecisionRecovery);
            if (own_expired || designated_root_ == bridge_id_ || root_forwards) {
                stop_timer(fd_code(p.port_no));
                p.fd_running = false;
                stop_timer(desig_fwd_code(p.port_no));
                pi->state = PortState::Forwarding;
                if (!p.oper_edge) {
                    start_tc_procedure(p);
                    p.new_info = true;
                }
            } else if (p.recent_root_set) {
                schedule_timer(desig_fwd_code(p.port_no), p.recent_root_time + fd);
            }
        }
        if (!p.oper_edge && pi->state != PortState::Forwarding && p.oper_ptp && !p.proposing && !p.agreed) {
            p.proposing = true;
            p.new_info = true;
        }
    }

    // The designated ports may have reset their recent-root timers above, so the root port gets
    // a second chance; if it still cannot transition rapidly it walks the forward-delay ladder
    // and a root-forward timer is armed for the earliest possible moment.
    if (rp != nullptr && designated_root_ != bridge_id_ && state_of(rp->port_no) != PortState::Forwarding) {
        const double rr = recent_root_while(rp->port_no, now);
        if (rb_while <= 0.0 && rr <= 0.0) {
            make_root_port_forwarding(*rp, old_root);
        } else {
            make_forwarding(*rp);
            const double left = rr > rb_while ? rr : rb_while;
            if (!never(forward_delay_))
                schedule_timer(root_fwd_code(rp->port_no), now + SimTime::from_seconds(left > 0 ? left : 0.0));
        }
    }

    // The root port replies with an agreement once every other port is synced.
    if (rp != nullptr && designated_root_ != bridge_id_ && (rp->proposed || !rp->synced)) {
        bool all_synced = true;
        for (const StpPort& q : ports_)
            if (q.port_no != rp->port_no && !q.synced) all_synced = false;
        if (all_synced) {
            rp->proposed = false;
            rp->sync = false;
            rp->synced = true;
            rp->new_info = true;
        }
    }
}

void BridgeProtocolEntity::send_new_info() {
    for (StpPort& p : ports_) {
        if (!p.new_info) continue;
        const PortInfo* pi = shared_->port_by_number(p.port_no);
        if (pi == nullptr || pi->state == PortState::Disabled) {
            p.new_info = false;
            continue;
        }
        transmit_config(p);
    }
}

}  // namespace netlab::ethernet
