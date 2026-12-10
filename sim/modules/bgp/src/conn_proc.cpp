// spec-bgp.md section 4, 5, 6 and 9.12: the per-peer child's executives.
#include <algorithm>

#include "netlab/bgp/processes.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::bgp {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

constexpr std::string_view kIciConnId = "conn_id";
constexpr std::string_view kIciStatus = "status";

TcpConnStatus status_of(const packet::Ici& ici) {
    const auto v = ici.get_int(kIciStatus);
    if (!v) return TcpConnStatus::None;
    switch (static_cast<int>(*v)) {
        case tcp::TCPC_IND_SEG_FWD: return TcpConnStatus::OpenRequested;
        case tcp::TCPC_IND_ESTAB: return TcpConnStatus::Established;
        case tcp::TCPC_IND_CLOSED: return TcpConnStatus::Closed;
        case tcp::TCPC_IND_ABORTED: return TcpConnStatus::Aborted;
        case tcp::TCPC_IND_FIN_RECEIVED: return TcpConnStatus::FinReceived;
        default: return TcpConnStatus::None;
    }
}

}  // namespace

BgpConn::~BgpConn() {
    *alive_ = false;
    // A pending keepalive callback must not reach a destroyed process (5.2).
    (void)op_ev_cancel_if_pending(keepalive_event_);
    (void)op_ev_cancel_if_pending(connect_retry_event_);
    (void)op_ev_cancel_if_pending(hold_event_);
    (void)op_ev_cancel_if_pending(restart_event_);
}

// ---- conditions (4.1) ---------------------------------------------------------------------------

bool BgpConn::c_restart() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
           op_intrpt_code().value_or(0) == BGPC_RESTART_TIMER_EXPIRY;
}

bool BgpConn::c_scan_found_neighbor_up() const {
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    return (t == IntrptType::Procedure || t == IntrptType::Process) &&
           op_intrpt_code().value_or(0) == BGPC_SCAN_NEIGHBOR_DOWN;
}

bool BgpConn::c_recovery() const {
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Recover) return true;
    if ((t == IntrptType::Self || t == IntrptType::Process) &&
        op_intrpt_code().value_or(0) == BGPC_RECOVERY_WAIT_EXPIRY) {
        return true;
    }
    return c_scan_found_neighbor_up();
}

bool BgpConn::c_restart_or_recovery() const { return c_restart() || c_recovery(); }

bool BgpConn::c_hold_timer_expiry() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
           op_intrpt_code().value_or(0) == BGPC_HOLD_TIMER_EXPIRY;
}

bool BgpConn::c_max_retry_count_reached() const {
    return connect_retry_count_ > MAX_CONNECT_RETRY_COUNT && transp_conn_status_ != TcpConnStatus::Established;
}

bool BgpConn::c_connect_retry_timer_expiry() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
           op_intrpt_code().value_or(0) == BGPC_CONNECT_RETRY_TIMER_EXPIRY && !c_max_retry_count_reached();
}

bool BgpConn::c_error_notification() const {
    const void* arg = argmem();
    if (arg == nullptr) return false;
    return static_cast<const IntrptInfo*>(arg)->msg_type == PacketType::Notification;
}

bool BgpConn::c_as_number_mismatch() const { return as_number_mismatch_; }

bool BgpConn::c_node_failure() const { return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Fail; }

bool BgpConn::c_fast_fallover() const {
    // The reference tests only the interrupt CODE, not the type (12.5).
    return op_intrpt_code().value_or(0) == IPC_INTRPT_TYPE_LINK_FAIL;
}

bool BgpConn::c_close_dup_conn() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Process &&
           op_intrpt_code().value_or(0) == BGPC_DUPLICATE_CONN_CLOSE;
}

bool BgpConn::c_error() const {
    return c_error_notification() || c_hold_timer_expiry() || c_close_dup_conn() ||
           unexpected_signal_received_ || as_number_mismatch_ || c_node_failure() || c_fast_fallover();
}

bool BgpConn::c_open() const {
    const void* arg = argmem();
    if (arg == nullptr) return false;
    return static_cast<const IntrptInfo*>(arg)->msg_type == PacketType::Open && !as_number_mismatch_;
}

bool BgpConn::c_keep_alive() const {
    const void* arg = argmem();
    if (arg == nullptr) return false;
    return static_cast<const IntrptInfo*>(arg)->msg_type == PacketType::KeepAlive;
}

bool BgpConn::c_tcp_conn_established() const {
    return transp_conn_status_ == TcpConnStatus::Established &&
           op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Remote;
}

bool BgpConn::c_tcp_conn_failure() const {
    const bool st = transp_conn_status_ == TcpConnStatus::Aborted || transp_conn_status_ == TcpConnStatus::Closed;
    return st && op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Remote &&
           !c_max_retry_count_reached();
}

bool BgpConn::c_tcp_abort() const {
    return transp_conn_status_ == TcpConnStatus::Aborted &&
           op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Remote;
}

bool BgpConn::c_error_or_max_retry() const { return c_error() || c_max_retry_count_reached(); }
bool BgpConn::c_error_or_tcp_abort() const { return c_error() || c_tcp_abort(); }

// ---- helpers ------------------------------------------------------------------------------------

tcp::TcpApi* BgpConn::api() const { return const_cast<tcp::TcpApi*>(&tcp_); }

tcp::TcpApi::Connection BgpConn::tcp_conn() const {
    tcp::TcpApi::Connection c;
    if (conn_ == nullptr) return c;
    c.conn_id = conn_->tcp_connection_id;
    c.local_key = conn_->tcp_local_key;
    return c;
}

bool BgpConn::sim_efficiency() const {
    return conn_ != nullptr && conn_->local_info != nullptr && conn_->local_info->sim.sim_efficiency_enabled;
}

double BgpConn::jitter(double limit) { return rng().uniform01() * limit; }

void BgpConn::set_state(ConnState s) {
    if (conn_ != nullptr) conn_->bgp_connection_state = s;
    tag_set();
}

void BgpConn::tag_set() {
    if (conn_ == nullptr || !op_sim_debug()) return;
    // 17.4: "<STATE> [ <CONNTYPE> (<peer id>) -> <peer address> AS <peer AS> ]". The
    // route-reflector client label is commented out in the reference, so the trailing field is
    // always empty.
    std::string tag(conn_state_name(conn_->bgp_connection_state));
    tag += " [ ";
    tag += conn_type_name(conn_->bgp_connection_type);
    tag += " (" + std::to_string(conn_->peer_id) + ") -> " + conn_->neighbor_ip_address.to_string();
    tag += " AS " + std::to_string(conn_->neighbor_as_number) + " ]";
    (void)op_pro_tag_set(self(), tag);
}

void BgpConn::read_transport_status() {
    const packet::Ici* ici = op_intrpt_ici().value_or(nullptr);
    if (ici == nullptr) return;
    transp_conn_status_ = status_of(*ici);
    note_transport_status();
}

void BgpConn::note_transport_status() {
    if (conn_ == nullptr) return;
    if (transp_conn_status_ == TcpConnStatus::Closed || transp_conn_status_ == TcpConnStatus::Aborted) {
        conn_->transport_gone = true;
    }
}

// ---- 5 the timers -------------------------------------------------------------------------------

void BgpConn::timer_start(TimerType t) {
    if (conn_ == nullptr) return;
    const SimTime now = op_sim_time().value_or(SimTime{});
    switch (t) {
        case TimerType::ConnectRetry: {
            if (is_connect_retry_timer_set_ && op_ev_valid(connect_retry_event_) &&
                op_intrpt_code().value_or(0) != BGPC_CONNECT_RETRY_TIMER_EXPIRY) {
                // 5.1: scheduling over a live timer is a model bug, not a tolerated case.
                (void)op_sim_error(OPC_SIM_ERROR_ABORT, "bgp: ConnectRetry timer armed twice", "");
                return;
            }
            connect_retry_event_ =
                op_intrpt_schedule_self(now + SimTime::from_seconds(conn_->connect_retry_timer_value),
                                        BGPC_CONNECT_RETRY_TIMER_EXPIRY)
                    .value_or(Evhandle{});
            is_connect_retry_timer_set_ = true;
            return;
        }
        case TimerType::Hold: {
            if (sim_efficiency()) return;  // 5.3
            if (is_hold_timer_set_ && op_ev_valid(hold_event_) &&
                op_intrpt_code().value_or(0) != BGPC_HOLD_TIMER_EXPIRY) {
                (void)op_sim_error(OPC_SIM_ERROR_ABORT, "bgp: Hold timer armed twice", "");
                return;
            }
            hold_event_ = op_intrpt_schedule_self(now + SimTime::from_seconds(conn_->hold_timer_value),
                                                  BGPC_HOLD_TIMER_EXPIRY)
                              .value_or(Evhandle{});
            is_hold_timer_set_ = true;
            return;
        }
        case TimerType::KeepAlive: {
            if (sim_efficiency()) return;  // 5.3
            if (is_keepalive_timer_set_ && op_ev_valid(keepalive_event_) &&
                op_intrpt_code().value_or(0) != BGPC_KEEP_ALIVE_TIMER_EXPIRY) {
                (void)op_sim_error(OPC_SIM_ERROR_ABORT, "bgp: KeepAlive timer armed twice", "");
                return;
            }
            // 4.1: JITTER = 1 - U(0, 0.25), so the multiplier lies in (0.75, 1.0].
            const double mult = keepalive_jitter_multiplier(jitter(BGPC_KEEPALIVE_JITTER_LIMIT));
            // 5.2: a CALLBACK, not a self interrupt. The kernel calls the send procedure
            // directly, which re-arms the timer itself, so KEEP_ALIVE_TIMER_EXPIRY never
            // appears as an FSM event.
            auto alive = alive_;
            BgpConn* self_ptr = this;
            keepalive_event_ =
                op_intrpt_schedule_call(now + SimTime::from_seconds(conn_->keepalive_timer_sec * mult),
                                        BGPC_KEEP_ALIVE_TIMER_EXPIRY,
                                        [alive, self_ptr](void*) {
                                            if (!*alive) return;
                                            self_ptr->send_keepalive_message();
                                        },
                                        nullptr)
                    .value_or(Evhandle{});
            is_keepalive_timer_set_ = true;
            return;
        }
        case TimerType::Restart: {
            // The Restart timer has no double-arm check.
            restart_event_ = op_intrpt_schedule_self(now + SimTime::from_seconds(RESTART_TIMER_VALUE),
                                                     BGPC_RESTART_TIMER_EXPIRY)
                                 .value_or(Evhandle{});
            is_restart_timer_set_ = true;
            return;
        }
    }
}

void BgpConn::timer_stop(TimerType t) {
    switch (t) {
        case TimerType::ConnectRetry:
            if (is_connect_retry_timer_set_ && op_ev_valid(connect_retry_event_)) {
                (void)op_ev_cancel_if_pending(connect_retry_event_);
            }
            is_connect_retry_timer_set_ = false;
            return;
        case TimerType::Hold:
            if (is_hold_timer_set_ && op_ev_valid(hold_event_)) (void)op_ev_cancel_if_pending(hold_event_);
            is_hold_timer_set_ = false;
            return;
        case TimerType::KeepAlive:
            // For KeepAlive the pending check is omitted in the reference.
            if (is_keepalive_timer_set_ && op_ev_valid(keepalive_event_)) (void)op_ev_cancel(keepalive_event_);
            is_keepalive_timer_set_ = false;
            return;
        case TimerType::Restart:
            if (is_restart_timer_set_ && op_ev_valid(restart_event_)) {
                (void)op_ev_cancel_if_pending(restart_event_);
            }
            is_restart_timer_set_ = false;
            return;
    }
}

void BgpConn::timer_reset(TimerType t) {
    timer_stop(t);
    timer_start(t);
}

// ---- message sending ----------------------------------------------------------------------------

void BgpConn::send_open_message() {
    if (conn_ == nullptr || conn_->local_info == nullptr) return;
    LocalSystemInfo& local = *conn_->local_info;
    // 7.3: the confederation id hides the member AS from a true eBGP peer.
    const AsNumber advertised = local.in_confederation() && conn_->bgp_connection_type == ConnType::Ebgp
                                    ? local.confed_id
                                    : local.as_number;
    auto pk = open_packet_create(advertised, conn_->hold_timer_value, local.my_bgp_identifier);
    if (!pk) return;
    if (local.stats != nullptr) local.stats->traffic_sent(pk->size_bits(), PacketType::Open);
    ++opens_sent_;
    (void)api()->send(tcp_conn(), std::move(*pk));
}

void BgpConn::send_keepalive_message() {
    if (conn_ == nullptr || conn_->local_info == nullptr) return;
    auto pk = keepalive_packet_create();
    if (!pk) return;
    if (conn_->local_info->stats != nullptr) {
        conn_->local_info->stats->traffic_sent(pk->size_bits(), PacketType::KeepAlive);
    }
    ++keepalives_sent_;
    (void)api()->send(tcp_conn(), std::move(*pk));
    // The callback re-arms the timer itself (5.2).
    is_keepalive_timer_set_ = false;
    timer_start(TimerType::KeepAlive);
}

void BgpConn::send_notification(ErrorCode code) {
    if (conn_ == nullptr || conn_->local_info == nullptr) return;
    auto pk = notification_packet_create(code);
    if (!pk) return;
    if (conn_->local_info->stats != nullptr) {
        conn_->local_info->stats->traffic_sent(pk->size_bits(), PacketType::Notification);
    }
    ++notifications_sent_;
    (void)api()->send(tcp_conn(), std::move(*pk));
}

void BgpConn::send_update(UpdateOut&& u) {
    if (conn_ == nullptr || conn_->local_info == nullptr) return;
    LocalSystemInfo& local = *conn_->local_info;
    auto pk = update_packet_create(std::move(u.withdrawn), std::move(u.nlri), std::move(u.attrs),
                                   local.deviations);
    if (!pk) return;
    if (local.stats != nullptr) local.stats->traffic_sent(pk->size_bits(), PacketType::Update);
    ++updates_sent_;
    // An UPDATE owns its prefixes and path attributes on the heap, and only a BGP process ever
    // frees them: handing it to a transport that is known to be gone would lose them, because
    // the transport destroys the packet without knowing about the payload. The statistics above
    // have already been written, so this is the reference's behaviour minus the leak (6.5).
    if (transport_known_gone()) {
        message_destroy(*pk);
        return;
    }
    (void)api()->send(tcp_conn(), std::move(*pk));
}

bool BgpConn::transport_known_gone() const {
    if (conn_ == nullptr) return true;
    if (conn_->transport_gone) return true;
    if (conn_->tcp_connection_id < 0) return true;
    return transp_conn_status_ == TcpConnStatus::Closed || transp_conn_status_ == TcpConnStatus::Aborted;
}

void BgpConn::tcp_receive_one() {
    // 6: the model pulls ONE message at a time.
    (void)api()->receive(tcp_conn(), 1);
}

void BgpConn::tcp_close() {
    (void)api()->close(tcp_conn());
    if (conn_ != nullptr) conn_->transport_gone = true;
}

// ---- Init ---------------------------------------------------------------------------------------

void BgpConn::init_enter() {
    conn_ = static_cast<ConnInfo*>(parmem());
    (void)tcp_.attach();
    connect_retry_count_ = 0;
    transp_conn_status_ = TcpConnStatus::None;
    as_number_mismatch_ = false;
    unexpected_signal_received_ = false;
}

// ---- 4.4 / 4.5 IDLE -----------------------------------------------------------------------------

void BgpConn::idle_enter() {
    if (conn_ == nullptr) return;
    // The whole body runs only when the previous state was not already Idle.
    if (conn_->bgp_connection_state != ConnState::Idle) {
        connect_retry_count_ = 0;
        timer_stop(TimerType::ConnectRetry);
        timer_stop(TimerType::KeepAlive);
        timer_stop(TimerType::Hold);
        const bool hold_expiry = c_hold_timer_expiry();
        const bool fallover = op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Remote &&
                              op_intrpt_code().value_or(0) == IPC_INTRPT_TYPE_LINK_FAIL;
        if (hold_expiry || fallover) {
            if (hold_expiry) {
                send_notification(ErrorCode::HoldTimeExpiry);
                conn_->error_code = ErrorCode::HoldTimeExpiry;
            } else {
                // Fast external fallover: the link is already down, so no NOTIFICATION is sent.
                conn_->error_code = ErrorCode::FastFallover;
            }
            tcp_close();
            conn_->unreachable_rte_list = all_exchanged_rte_withdraw(*conn_);
            if (conn_->unreachable_rte_list) {
                conn_->unreachable_rte_exists = true;
                if (conn_->local_info != nullptr) {
                    // Poke the parent at the current time with our peer id as the code.
                    auto parent_handle = parent();
                    if (parent_handle.valid()) {
                        (void)op_intrpt_schedule_process(parent_handle, op_sim_time().value_or(SimTime{}),
                                                         conn_->peer_id);
                    }
                }
            }
            if (conn_->locally_initiated) timer_start(TimerType::Restart);
        } else if (c_max_retry_count_reached()) {
            conn_->error_code = ErrorCode::MaxRetries;  // nothing to withdraw
        } else if (op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Fail) {
            // Nothing.
        } else if (op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Remote &&
                   op_intrpt_code().value_or(-1) == BGPC_TCP_ABORT) {
            timer_stop(TimerType::Hold);
            conn_->unreachable_rte_list = all_exchanged_rte_withdraw(*conn_);
            if (conn_->unreachable_rte_list) conn_->unreachable_rte_exists = true;
            conn_->error_code = ErrorCode::TcpAbort;
            if (conn_->locally_initiated) timer_start(TimerType::Restart);
        } else if (c_error_notification()) {
            tcp_close();
            conn_->unreachable_rte_list = all_exchanged_rte_withdraw(*conn_);
            if (conn_->unreachable_rte_list) {
                conn_->unreachable_rte_exists = true;
                auto parent_handle = parent();
                if (parent_handle.valid()) {
                    (void)op_intrpt_schedule_process(parent_handle, op_sim_time().value_or(SimTime{}),
                                                     conn_->peer_id);
                }
            }
            if (conn_->locally_initiated) timer_start(TimerType::Restart);
        } else {
            // A collision close or a peer reset. No Restart timer in this branch at all, so such
            // a connection never retries on its own (4.4).
            timer_stop(TimerType::Hold);
            conn_->unreachable_rte_list = all_exchanged_rte_withdraw(*conn_);
            if (conn_->unreachable_rte_list) conn_->unreachable_rte_exists = true;
            conn_->error_code = ErrorCode::Cease;
        }
    }
    set_state(ConnState::Idle);
}

void BgpConn::idle_exit() {
    if (conn_ == nullptr) return;
    if (!c_restart_or_recovery()) {
        const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
        auto* info = static_cast<IntrptInfo*>(argmem());
        if (t == IntrptType::Stream && info != nullptr && info->msg_pkptr != nullptr) {
            message_destroy(*info->msg_pkptr);
        } else if (t == IntrptType::Fail) {
            timer_stop(TimerType::Restart);
        }
        // Anything else received in IDLE is simply ignored.
        return;
    }
    timer_stop(TimerType::Restart);
    // Force a fresh TCP connection.
    conn_->tcp_connection_id = -1;
    conn_->tcp_local_key = -1;
    conn_->transport_gone = false;
}

// ---- 4.6 / 4.7 CONNECT --------------------------------------------------------------------------

void BgpConn::connect_enter() {
    if (conn_ == nullptr) return;
    set_state(ConnState::Connect);
    const bool fresh = conn_->tcp_connection_id < 0;
    const bool retry = op_intrpt_code().value_or(0) == BGPC_CONNECT_RETRY_TIMER_EXPIRY;
    if (fresh || retry) {
        tcp::TcpApi::OpenOptions o;
        o.rem_addr = conn_->neighbor_ip_address.v4;
        o.rem_port = BGPC_TCP_RESERVED_PORT;
        if (conn_->update_source_addr.is_valid) o.local_addr = conn_->update_source_addr.v4;
        if (auto c = api()->open(/*active=*/true, o)) {
            conn_->tcp_connection_id = c->conn_id;
            conn_->tcp_local_key = c->local_key;
            conn_->transport_gone = false;
        }
        ++active_opens_;
        timer_start(TimerType::ConnectRetry);
        ++connect_retry_count_;
    }
}

void BgpConn::connect_exit() {
    if (conn_ == nullptr) return;
    if (op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
        op_intrpt_code().value_or(0) == BGPC_CONNECT_RETRY_TIMER_EXPIRY) {
        is_connect_retry_timer_set_ = false;
        if (c_max_retry_count_reached() && conn_->local_info != nullptr) {
            conn_->local_info->log(LogKind::MaxConnectRetryCountReached,
                                   conn_->neighbor_ip_address.to_string());
        }
        return;
    }
    if (c_node_failure()) {
        timer_stop(TimerType::ConnectRetry);
        return;
    }
    timer_stop(TimerType::ConnectRetry);
    read_transport_status();
    if ((transp_conn_status_ == TcpConnStatus::Aborted || transp_conn_status_ == TcpConnStatus::Closed) &&
        c_max_retry_count_reached() && conn_->local_info != nullptr) {
        conn_->local_info->log(LogKind::MaxConnectRetryCountReached, conn_->neighbor_ip_address.to_string());
    }
}

// ---- 4.8 / 4.9 ACTIVE ---------------------------------------------------------------------------

void BgpConn::active_enter() {
    if (conn_ == nullptr) return;
    set_state(ConnState::Active);
    if (is_hold_timer_set_) timer_stop(TimerType::Hold);
    timer_start(TimerType::ConnectRetry);
    if (conn_->local_info != nullptr) {
        conn_->local_info->log(LogKind::TransportOpenUnsuccessful,
                               conn_->neighbor_ip_address.to_string() + " retry in " +
                                   std::to_string(conn_->connect_retry_timer_value) + "s");
    }
}

void BgpConn::active_exit() {
    if (op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
        op_intrpt_code().value_or(0) == BGPC_CONNECT_RETRY_TIMER_EXPIRY) {
        is_connect_retry_timer_set_ = false;
        return;
    }
    timer_stop(TimerType::ConnectRetry);
    if (op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Remote) read_transport_status();
}

// ---- 6.4 LOCAL_INTF_FIND ------------------------------------------------------------------------

void BgpConn::local_intf_find() {
    if (conn_ == nullptr || conn_->local_info == nullptr) return;
    // An Update Source was configured: nothing to do.
    if (conn_->update_source_addr.is_valid) return;
    // 6.4: the source address is whatever local address the transport chose. In a correctly
    // configured node that is this node's own address on the network that reaches the peer, so
    // the interface table answers the same question; the lookup's only other effect is the log
    // entry. There is no loopback preference and no iBGP special case.
    SpeakerRuntime* rt = speaker_of(op_id_self().value_or(kInvalidObjId));
    if (rt != nullptr) {
        for (const BgpSetup::InterfaceAddr& n : rt->setup.interfaces) {
            if (!n.network().contains(conn_->neighbor_ip_address.v4)) continue;
            conn_->update_source_addr = Addr::v4_of(n.address);
            return;
        }
        // An eBGP peer that is not on a directly connected subnet needs multihop (17.2).
        if (conn_->bgp_connection_type == ConnType::Ebgp &&
            conn_->local_info->router.confed_id == BGPC_INVALID_CONFED_ID) {
            conn_->local_info->log(LogKind::NonDirectlyConnectedEbgpNeighbor,
                                   conn_->neighbor_ip_address.to_string());
        }
    }
    conn_->local_info->log(LogKind::ConnNoLocalInterface, conn_->neighbor_ip_address.to_string());
}

// ---- 4.10 / 4.11 OPEN_SENT ----------------------------------------------------------------------

void BgpConn::open_sent_enter() {
    if (conn_ == nullptr || conn_->local_info == nullptr) return;
    set_state(ConnState::OpenSent);
    tcp_receive_one();
    // If the peer AS is unknown AND this router is in a confederation, the OPEN is withheld
    // until the peer's OPEN reveals the remote AS (4.10).
    if (conn_->neighbor_as_number != 0 || !conn_->local_info->in_confederation()) send_open_message();
    // The initial Hold timer is hard-coded to 240 s and is scheduled DIRECTLY, bypassing
    // bgp_timer_start -- so it is armed even in simulation-efficiency mode (4.10, 5.3).
    const SimTime initial_deadline =
        op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(BGPC_INITIAL_HOLD_TIMER_VALUE);
    hold_event_ = op_intrpt_schedule_self(initial_deadline, BGPC_HOLD_TIMER_EXPIRY).value_or(Evhandle{});
    is_hold_timer_set_ = true;
    ++initial_hold_arms_;
    initial_hold_deadline_ = initial_deadline;
    connect_retry_count_ = 0;
}

void BgpConn::open_sent_exit() {
    if (conn_ == nullptr || conn_->local_info == nullptr) return;
    LocalSystemInfo& local = *conn_->local_info;
    if (c_close_dup_conn()) {
        send_notification(ErrorCode::Cease);
        tcp_close();
        return;
    }
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Stream || t == IntrptType::Procedure || t == IntrptType::Process) {
        auto* info = static_cast<IntrptInfo*>(argmem());
        if (info == nullptr || info->msg_pkptr == nullptr) return;
        packet::Packet& pk = *info->msg_pkptr;
        const PacketType type = info->msg_type;
        tcp_receive_one();
        if (type == PacketType::Open) {
            const auto fields = open_fields_of(pk);
            if (fields) {
                conn_->neighbor_bgp_id = fields->bgp_id;
                const AsNumber remote_as = fields->my_as;
                if (conn_->neighbor_as_number == 0 && remote_as != 0) {
                    conn_->neighbor_as_number = remote_as;
                    conn_->bgp_connection_type = connection_type_set(local, remote_as);
                    if (local.in_confederation()) send_open_message();  // the deferred OPEN
                }
                if (remote_as != conn_->neighbor_as_number || remote_as == 0) {
                    // Reported with Cease, NOT with an OPEN-message error and the RFC's
                    // "Bad Peer AS" subcode (4.11).
                    send_notification(ErrorCode::Cease);
                    tcp_close();
                    local.log(LogKind::AsNumberMismatchError,
                              conn_->neighbor_ip_address.to_string() + " expected " +
                                  std::to_string(conn_->neighbor_as_number) + " received " +
                                  std::to_string(remote_as));
                    as_number_mismatch_ = true;
                    message_destroy(pk);
                    return;
                }
                (void)neighbor_hold_time_value_set(*conn_, fields->hold_time);
            }
        } else if (type != PacketType::Notification) {
            unexpected_signal_received_ = true;
        }
        message_destroy(pk);
        return;
    }
    if (t == IntrptType::Remote) read_transport_status();
    // Failure and self interrupts do nothing; the transition takes the FSM to IDLE.
}

// ---- 4.12 / 4.13 OPEN_CONFIRM -------------------------------------------------------------------

void BgpConn::open_confirm_enter() {
    if (conn_ == nullptr) return;
    set_state(ConnState::OpenConfirm);
    // Sending the KEEPALIVE also (re)starts the KeepAlive timer (5.2).
    send_keepalive_message();
    timer_reset(TimerType::Hold);
}

void BgpConn::open_confirm_exit() {
    if (conn_ == nullptr) return;
    if (c_close_dup_conn()) {
        send_notification(ErrorCode::Cease);
        tcp_close();
        return;
    }
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Stream || t == IntrptType::Procedure || t == IntrptType::Process) {
        auto* info = static_cast<IntrptInfo*>(argmem());
        if (info == nullptr || info->msg_pkptr == nullptr) return;
        tcp_receive_one();
        if (info->msg_type != PacketType::KeepAlive && info->msg_type != PacketType::Notification) {
            unexpected_signal_received_ = true;
        }
        message_destroy(*info->msg_pkptr);
        return;
    }
    if (t == IntrptType::Remote) read_transport_status();
}

// ---- 4.14 / 4.15 ESTABLISHED --------------------------------------------------------------------

void BgpConn::established_enter() {
    if (conn_ == nullptr || conn_->local_info == nullptr) return;
    // The body runs only on the OPEN_CONFIRM -> ESTABLISHED edge.
    if (conn_->bgp_connection_state != ConnState::OpenConfirm) return;
    set_state(ConnState::Established);
    advertise_initial_table();
    timer_reset(TimerType::KeepAlive);
    timer_reset(TimerType::Hold);
}

void BgpConn::advertise_initial_table() {
    if (conn_ == nullptr || conn_->local_info == nullptr) return;
    LocalSystemInfo& local = *conn_->local_info;
    std::vector<UpdateOut> updates;
    if (local.external_as_node && conn_->route_file_name != kRouteFileNotUsed) {
        std::vector<std::string> lines;
        std::optional<netaddr::Ipv4Address> loopback;
        if (SpeakerRuntime* rt = speaker_of(op_id_self().value_or(kInvalidObjId)); rt != nullptr) {
            if (conn_->config_row < rt->setup.route_file_lines.size()) {
                lines = rt->setup.route_file_lines[conn_->config_row];
            }
            loopback = rt->setup.first_loopback;
            if (lines.empty()) local.log(LogKind::RouteFileDoesNotExist, conn_->route_file_name);
        }
        const auto entries = route_file_parse(local, lines);
        updates = route_list_advertise(local, *conn_, entries, loopback);
    } else {
        updates = local_tbl_advertise(local, *conn_);
    }
    for (UpdateOut& u : updates) send_update(std::move(u));
}

void BgpConn::established_exit() {
    if (conn_ == nullptr) return;
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    switch (t) {
        case IntrptType::Process: {
            auto* info = static_cast<IntrptInfo*>(argmem());
            if (info != nullptr && info->msg_pkptr != nullptr) break;  // handled below
            handle_new_route_indication();
            return;
        }
        case IntrptType::Remote: {
            if (op_intrpt_code().value_or(0) == IPC_INTRPT_TYPE_LINK_FAIL) return;
            const packet::Ici* ici = op_intrpt_ici().value_or(nullptr);
            if (ici == nullptr) return;
            const int id = static_cast<int>(ici->get_int(kIciConnId).value_or(-1));
            if (id == conn_->tcp_connection_id) {
                transp_conn_status_ = status_of(*ici);
                note_transport_status();
            } else {
                // Some OTHER peer's TCP went down.
                handle_new_route_indication();
            }
            return;
        }
        case IntrptType::Stream:
        case IntrptType::Procedure: {
            auto* info = static_cast<IntrptInfo*>(argmem());
            if (info == nullptr) {
                // Another peer received an UPDATE, or an MRAI-delayed UPDATE is now due.
                handle_new_route_indication();
                return;
            }
            if (info->msg_pkptr == nullptr) return;
            packet::Packet& pk = *info->msg_pkptr;
            tcp_receive_one();
            if (info->msg_type == PacketType::Update) {
                handle_update_message(pk);
                timer_reset(TimerType::Hold);
            } else if (info->msg_type == PacketType::KeepAlive) {
                // The Hold timer is reset by UPDATE and KEEPALIVE, and NOT by a NOTIFICATION or
                // an OPEN (4.15).
                timer_reset(TimerType::Hold);
            }
            message_destroy(pk);
            return;
        }
        default: return;
    }
    // A process interrupt that did carry a message: treat it as the stream case.
    auto* info = static_cast<IntrptInfo*>(argmem());
    if (info == nullptr || info->msg_pkptr == nullptr) return;
    packet::Packet& pk = *info->msg_pkptr;
    tcp_receive_one();
    if (info->msg_type == PacketType::Update) {
        handle_update_message(pk);
        timer_reset(TimerType::Hold);
    } else if (info->msg_type == PacketType::KeepAlive) {
        timer_reset(TimerType::Hold);
    }
    message_destroy(pk);
}

void BgpConn::handle_update_message(packet::Packet& pk) {
    if (conn_ == nullptr || conn_->local_info == nullptr) return;
    const std::optional<UpdatePayload> payload = update_payload_of(pk);
    if (!payload) return;
    update_message_handle(*conn_->local_info, *conn_, update_info_get(*payload));
}

void BgpConn::handle_new_route_indication() {
    if (conn_ == nullptr) return;
    // An MRAI deadline may have arrived; move every due route into the hand-off list first.
    (void)mrai_delayed_process(*conn_, op_sim_time().value_or(SimTime{}));
    std::vector<UpdateOut> updates = new_route_indication_handle(*conn_);
    for (UpdateOut& u : updates) send_update(std::move(u));
}

}  // namespace netlab::bgp
