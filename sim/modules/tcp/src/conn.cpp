#include "netlab/tcp/conn.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

#include "netlab/process/kp.hpp"
#include "netlab/tcp/api.hpp"
#include "statw.hpp"

namespace netlab::tcp {

using namespace netlab::process;
using namespace netlab::process::kp;
using detail::stat_write;
using detail::stat_write_rate;

namespace {

std::int64_t ceil_div(std::int64_t a, std::int64_t b) {
    if (b <= 0) return a;
    return a >= 0 ? (a + b - 1) / b : -((-a) / b);
}
std::int64_t floor_div(std::int64_t a, std::int64_t b) {
    if (b <= 0) return a;
    return a >= 0 ? a / b : -(((-a) + b - 1) / b);
}

}  // namespace

// ---- FSM table ---------------------------------------------------------------------------------

const FsmDef& TcpConn::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "tcp_conn_v3";
        d.initial = "init";
        d.states = {
            {"init", true, "conn_init", "", "parent memory, variables, buffers, ISS"},
            {"LISTEN", false, "listen_enter", "state_exit", ""},
            {"SYN_RCVD", false, "syn_rcvd_enter", "state_exit", ""},
            {"SYN_SENT", false, "syn_sent_enter", "state_exit", ""},
            {"ESTAB", false, "estab_enter", "state_exit", ""},
            {"FINWAIT1", false, "finwait1_enter", "state_exit", ""},
            {"FINWAIT2", false, "finwait2_enter", "state_exit", ""},
            {"TIME_WAIT", false, "time_wait_enter", "state_exit", ""},
            {"CLOSING", false, "closing_enter", "state_exit", ""},
            {"CLOSE_WAIT", false, "close_wait_enter", "state_exit", ""},
            {"LAST_ACK", false, "last_ack_enter", "state_exit", ""},
            {"CLOSED", false, "closed_enter", "state_exit", ""},
        };
        // Declaration order is evaluation order; the default arc is always consulted last.
        d.transitions = {
            {"init", "LISTEN", "OPEN_PASSIVE", "", "tr_0"},
            {"init", "SYN_SENT", "OPEN_ACTIVE", "SEND_SYN", "tr_1"},
            {"LISTEN", "SYN_RCVD", "RCV_SYN", "SEND_SYN_ACK", "tr_2"},
            {"LISTEN", "SYN_SENT", "SEND", "SEND_SYN", "tr_3"},
            {"LISTEN", "CLOSED", "CLOSE", "", "tr_4"},
            {"LISTEN", "SYN_SENT", "OPEN_ACTIVE", "SEND_SYN", "tr_5"},
            {"LISTEN", "LISTEN", "default", "", "tr_6"},
            {"SYN_RCVD", "ESTAB", "RCV_ACK_OF_SYN", "SEND_ACK", "tr_7"},
            {"SYN_RCVD", "FINWAIT1", "CLOSE", "RSND_SYN_FIN", "tr_8"},
            {"SYN_RCVD", "LISTEN", "PASSIVE_RESET", "", "tr_9"},
            {"SYN_RCVD", "CLOSE_WAIT", "RCV_FIN", "RSND_SYN_ACK", "tr_10"},
            {"SYN_RCVD", "CLOSE_WAIT", "RCV_FIN_ACK_OF_SYN", "SEND_ACK", "tr_11"},
            {"SYN_RCVD", "SYN_RCVD", "default", "", "tr_12"},
            {"SYN_SENT", "SYN_RCVD", "RCV_SYN", "RSND_SYN_ACK", "tr_13"},
            {"SYN_SENT", "ESTAB", "RCV_SYN_ACK", "SEND_ACK", "tr_14"},
            {"SYN_SENT", "CLOSED", "CLOSE", "", "tr_15"},
            {"SYN_SENT", "CLOSE_WAIT", "RCV_FIN_ACK_OF_SYN", "SEND_ACK", "tr_16"},
            {"SYN_SENT", "SYN_SENT", "default", "", "tr_17"},
            {"ESTAB", "FINWAIT1", "CLOSE", "SEND_FIN", "tr_18"},
            {"ESTAB", "CLOSE_WAIT", "RCV_FIN", "SEND_ACK", "tr_19"},
            {"ESTAB", "ESTAB", "default", "", "tr_20"},
            {"FINWAIT1", "CLOSING", "RCV_FIN", "SEND_ACK", "tr_21"},
            {"FINWAIT1", "FINWAIT2", "RCV_ACK_OF_FIN", "", "tr_22"},
            {"FINWAIT1", "TIME_WAIT", "RCV_FIN_ACK_OF_FIN", "SEND_ACK", "tr_23"},
            {"FINWAIT1", "FINWAIT1", "default", "", "tr_24"},
            {"FINWAIT2", "TIME_WAIT", "RCV_FIN", "SEND_ACK", "tr_25"},
            {"FINWAIT2", "FINWAIT2", "default", "", "tr_26"},
            {"TIME_WAIT", "CLOSED", "TIMEOUT", "", "tr_27"},
            {"TIME_WAIT", "TIME_WAIT", "default", "", "tr_28"},
            {"CLOSING", "TIME_WAIT", "RCV_ACK_OF_FIN", "", "tr_29"},
            {"CLOSING", "CLOSING", "default", "", "tr_30"},
            {"CLOSE_WAIT", "LAST_ACK", "CLOSE", "SEND_FIN", "tr_31"},
            {"CLOSE_WAIT", "CLOSE_WAIT", "default", "", "tr_32"},
            {"LAST_ACK", "CLOSED", "RCV_ACK_OF_FIN", "", "tr_33"},
            {"LAST_ACK", "LAST_ACK", "default", "", "tr_34"},
            // `CLOSED` is terminal: its enter executive destroys the process, so it declares no
            // outgoing arc (the reference model marks the transition as missing there). The table
            // therefore holds exactly the reference's 35 arcs.
        };
        d.doc = "OPNET-style TCP connection: RFC 793 state machine plus the data-transfer logic";
        return d;
    }();
    return def;
}

void TcpConn::bind(Binder& b) {
    b.exec("conn_init", &TcpConn::init_enter);
    b.exec("listen_enter", &TcpConn::listen_enter);
    b.exec("syn_rcvd_enter", &TcpConn::syn_rcvd_enter);
    b.exec("syn_sent_enter", &TcpConn::syn_sent_enter);
    b.exec("estab_enter", &TcpConn::estab_enter);
    b.exec("finwait1_enter", &TcpConn::finwait1_enter);
    b.exec("finwait2_enter", &TcpConn::finwait2_enter);
    b.exec("time_wait_enter", &TcpConn::time_wait_enter);
    b.exec("closing_enter", &TcpConn::closing_enter);
    b.exec("close_wait_enter", &TcpConn::close_wait_enter);
    b.exec("last_ack_enter", &TcpConn::last_ack_enter);
    b.exec("closed_enter", &TcpConn::closed_enter);
    b.exec("state_exit", &TcpConn::state_exit);
    b.exec("SEND_SYN", &TcpConn::arc_send_syn);
    b.exec("SEND_SYN_ACK", &TcpConn::arc_send_syn_ack);
    b.exec("RSND_SYN_ACK", &TcpConn::arc_rsnd_syn_ack);
    b.exec("SEND_ACK", &TcpConn::arc_send_ack);
    b.exec("SEND_FIN", &TcpConn::arc_send_fin);
    b.exec("RSND_SYN_FIN", &TcpConn::arc_rsnd_syn_fin);
    b.cond("OPEN_ACTIVE", &TcpConn::c_open_active);
    b.cond("OPEN_PASSIVE", &TcpConn::c_open_passive);
    b.cond("SEND", &TcpConn::c_send);
    b.cond("CLOSE", &TcpConn::c_close);
    b.cond("RCV_SYN", &TcpConn::c_rcv_syn);
    b.cond("RCV_SYN_ACK", &TcpConn::c_rcv_syn_ack);
    b.cond("RCV_ACK_OF_SYN", &TcpConn::c_rcv_ack_of_syn);
    b.cond("RCV_FIN", &TcpConn::c_rcv_fin);
    b.cond("RCV_ACK_OF_FIN", &TcpConn::c_rcv_ack_of_fin);
    b.cond("RCV_FIN_ACK_OF_FIN", &TcpConn::c_rcv_fin_ack_of_fin);
    b.cond("RCV_FIN_ACK_OF_SYN", &TcpConn::c_rcv_fin_ack_of_syn);
    b.cond("PASSIVE_RESET", &TcpConn::c_passive_reset);
    b.cond("TIMEOUT", &TcpConn::c_timeout);
}

TcpConn::~TcpConn() {
    gate_->self = nullptr;
    if (attached() && module().executing()) cancel_timers();
}

// ---- small helpers -----------------------------------------------------------------------------

SimTime TcpConn::now() const { return attached() ? module().now() : SimTime{}; }

void TcpConn::log(const std::string& text) const {
    if (!attached()) return;
    ProcessorModule& m = module();
    m.network().log_at(m, std::format("tcp_conn_v3 conn {}: {}", tcb_ ? tcb_->conn_id : -1, text));
}

void TcpConn::record_state(const char* name) {
    if (tcb_) tcb_->state_name = name;
}

std::uint32_t TcpConn::unsent_bytes() const { return seq_len(snd_end_, snd_max_); }
std::uint32_t TcpConn::unack_bytes() const { return seq_len(snd_max_, snd_una_); }
std::uint32_t TcpConn::reassembly_bytes() const { return seq_len(rcv_nxt_, rcv_buf_seq_); }

void TcpConn::drop_acknowledged() {
    while (!snd_msgs_.empty() && seq_leq(snd_msgs_.front().start + snd_msgs_.front().len, snd_una_))
        snd_msgs_.pop_front();
}

void TcpConn::write_flight() {
    const double flight = static_cast<double>(unack_bytes());
    if (cs()) stat_write(cs()->flight, flight);
}
void TcpConn::write_cwnd() {
    if (cs()) stat_write(cs()->cwnd, static_cast<double>(cwnd_));
}

// ---- init --------------------------------------------------------------------------------------

// The initial sequence number: either the attribute or the model's 250 kHz clock.
Seq TcpConn::choose_iss() const {
    if (p_.initial_seq_num != TCPC_ISS_AUTO_COMPUTE)
        return static_cast<Seq>(static_cast<std::uint32_t>(p_.initial_seq_num));
    return static_cast<Seq>(static_cast<std::uint64_t>(std::fmod(now().seconds() * 250000.0, 4294967296.0)));
}

// Every variable that lives in the send sequence space is rebased on the ISS. They must not be
// left at 0: all of them are compared with modulo-2^32 sequence tests, so a 0 that is not a real
// sequence number reads as "about 2^31 bytes behind" for any ISS above 2^31 and makes urgent
// data, Karn's algorithm and SACK recovery fire on a connection that has sent nothing.
void TcpConn::reset_snd_seq_state(Seq iss) {
    snd_seq_valid_ = true;
    iss_ = iss;
    snd_una_ = iss;
    snd_nxt_ = snd_max_ = snd_end_ = iss + 1;
    snd_recover_ = iss;
    snd_up_ = iss;
    snd_wl2_ = iss;
    // `max_retrans_seq_` = ISS, so `rtt_seq <= max_retrans_seq` (Karn's "the timed segment was
    // retransmitted") is false for every byte of the connection until something is resent.
    max_retrans_seq_ = iss;
    recovery_end_ = iss;
    last_retran_end_ = iss;
    rtt_seq_ = iss;
}

// The same for the receive sequence space, rebased on the IRS.
void TcpConn::reset_rcv_seq_state(Seq irs) {
    irs_ = irs;
    rcv_nxt_ = rcv_buf_seq_ = last_ack_sent_ = irs + 1;
    rcv_up_ = irs + 1;
}

void TcpConn::init_enter() {
    auto* mem = static_cast<TcpChildMem*>(parmem());
    if (!mem || !mem->tcb || !mem->shared) {
        log("missing parent memory");
        return;
    }
    tcb_ = mem->tcb;
    shared_ = mem->shared;
    p_ = shared_->params;
    gate_->self = this;
    conn_start_ = now();

    // Event of the first invocation (the manager passes it as argument memory).
    if (auto* e = static_cast<TcpEvent*>(argmem())) {
        ev_.event = e->event;
        ev_.num_pks = e->num_pks;
        ev_.flags = e->flags;
        ev_.congestion_experienced = e->congestion_experienced;
        ev_.pk = std::move(e->pk);
        e->pk.reset();
    }

    snd_mss_ = p_.mss == TCPC_MSS_AUTO_ASSIGNED ? kDefaultMss : static_cast<std::uint32_t>(p_.mss);
    max_ack_delay_ = SimTime::from_seconds(p_.max_ack_delay);
    srtt_ = p_.initial_rto / 2.0;
    rttvar_ = 0.0;
    current_rto_ = p_.initial_rto;
    recompute_buffers();
    cwnd_ = initial_window_;
    ssthresh_ = kMaxWindowUnscaled;
    flavour_ = p_.flavour(false);
    use_data_limits_ = false;

    if (ev_.event == ev::OPEN_ACTIVE) {
        if (p_.mss == TCPC_MSS_AUTO_ASSIGNED) mss_auto_assign();
        reset_snd_seq_state(choose_iss());
        rcv_wnd_ = rcv_buff_;
    }
}

void TcpConn::recompute_buffers() {
    if (p_.recv_buffer == -1)
        rcv_buff_ = std::min<std::uint32_t>(4u * snd_mss_, kMaxWindowUnscaled);
    else
        rcv_buff_ = static_cast<std::uint32_t>(p_.recv_buffer);
    if (p_.slow_start_initial_count == -1)
        initial_window_ = std::min<std::uint32_t>(4u * snd_mss_, std::max<std::uint32_t>(2u * snd_mss_, 4380u));
    else
        initial_window_ = static_cast<std::uint32_t>(p_.slow_start_initial_count) * snd_mss_;
}

void TcpConn::mss_auto_assign() {
    // MTU of the node's first IP interface minus the IPv4 and TCP header; 1460 without one.
    std::uint32_t mtu = 1500;
    if (attached()) {
        ProcessorModule& m = module();
        if (auto v = op_ima_obj_attr_get_int32(m.node(), "first interface mtu")) mtu = static_cast<std::uint32_t>(*v);
    }
    snd_mss_ = mtu > 40 ? mtu - 40 : kDefaultMss;
    recompute_buffers();
    cwnd_ = initial_window_;
}

// ---- state enter executives ---------------------------------------------------------------------

void TcpConn::listen_enter() {
    record_state("LISTEN");
    passive_ = true;
    syn_rcvd_flag_ = false;
    backoff_ = 1;
    current_rto_ = p_.initial_rto;
    use_data_limits_ = false;
    if (tcb_) tcb_->ecn_status = 0;
    if (tcb_ && tcb_->local_port == TCPC_PORT_UNSPEC) {
        log("passive open without a local port");
        conn_abort(false);
        return;
    }
    if (ev_.event == ev::ABORT || ev_.event == ev::ABORT_NO_RST) {
        conn_abort(false);
        return;
    }
    if (ev_.event == ev::PASSIVE_RESET) app_notify(TCPC_IND_ABORTED);
}

void TcpConn::syn_rcvd_enter() {
    record_state("SYN_RCVD");
    if (ev_.event == ev::ABORT) {
        send_rst(snd_nxt_);
        conn_abort(false);
        return;
    }
    if (ev_.event == ev::ABORT_NO_RST) {
        conn_abort(false);
        return;
    }
}

void TcpConn::syn_sent_enter() {
    record_state("SYN_SENT");
    passive_ = false;
    if (!tcb_) return;
    if (tcb_->local_port == TCPC_PORT_UNSPEC || tcb_->rem_port == TCPC_PORT_UNSPEC || tcb_->rem_addr.is_unspecified()) {
        log("active open without a full address pair");
        conn_abort(false);
        return;
    }
    if (ev_.event == ev::ABORT || ev_.event == ev::ABORT_NO_RST) conn_abort(false);
}

void TcpConn::estab_enter() {
    record_state("ESTAB");
    if (!estab_notified_) {
        app_notify(TCPC_IND_ESTAB);
        estab_notified_ = true;
    }
    conn_estab_ = true;
    if (ev_.event == ev::ABORT) {
        send_rst(snd_nxt_);
        conn_abort(false);
        return;
    }
    if (ev_.event == ev::ABORT_NO_RST) {
        conn_abort(false);
        return;
    }
    passive_ = false;
    use_data_limits_ = true;
    deliver_received_data();
    process_send_buffers();
}

void TcpConn::finwait1_enter() {
    record_state("FINWAIT1");
    if (!estab_notified_) {
        app_notify(TCPC_IND_ESTAB);
        estab_notified_ = true;
    }
    if (ev_.event == ev::ABORT) {
        send_rst(snd_nxt_);
        conn_abort(false);
        return;
    }
    if (ev_.event == ev::ABORT_NO_RST) {
        conn_abort(false);
        return;
    }
    deliver_received_data();
    process_send_buffers();
}

void TcpConn::finwait2_enter() {
    record_state("FINWAIT2");
    if (!estab_notified_) {
        app_notify(TCPC_IND_ESTAB);
        estab_notified_ = true;
    }
    cancel_retrans_timer();
    if (ev_.event == ev::ABORT) {
        send_rst(snd_nxt_);
        conn_abort(false);
        return;
    }
    if (ev_.event == ev::ABORT_NO_RST) {
        conn_abort(false);
        return;
    }
    deliver_received_data();
}

void TcpConn::time_wait_enter() {
    record_state("TIME_WAIT");
    cancel_retrans_timer();
    const bool aborting = ev_.event == ev::ABORT || ev_.event == ev::ABORT_NO_RST;
    if (!app_closed_notified_) {
        app_notify(aborting ? TCPC_IND_ABORTED : TCPC_IND_CLOSED);
        app_closed_notified_ = true;
    }
    if (aborting) {
        conn_abort(false);
        return;
    }
    cancel_retrans_timer();
    // The exit executive cancelled any pending TIME_WAIT timer, so every event restarts the wait.
    if (auto h = op_intrpt_schedule_self(now() + kTimeWait, ev::TIMEOUT_TIME_WAIT)) time_wait_evh_ = *h;
}

void TcpConn::closing_enter() {
    record_state("CLOSING");
    if (ev_.event == ev::ABORT || ev_.event == ev::ABORT_NO_RST) {
        conn_abort(false);
        return;
    }
    deliver_received_data();
    process_send_buffers();
}

void TcpConn::close_wait_enter() {
    record_state("CLOSE_WAIT");
    if (ev_.event == ev::ABORT) {
        send_rst(snd_nxt_);
        conn_abort(false);
        return;
    }
    if (ev_.event == ev::ABORT_NO_RST) {
        conn_abort(false);
        return;
    }
    deliver_received_data();
    process_send_buffers();
    bool complete_left = false;
    for (const RcvMsg& m : rcv_msgs_)
        if (seq_leq(m.end_seq, rcv_nxt_)) complete_left = true;
    if (!complete_left && !fin_received_notified_) {
        app_notify(TCPC_IND_FIN_RECEIVED);
        fin_received_notified_ = true;
    }
}

void TcpConn::last_ack_enter() {
    record_state("LAST_ACK");
    if (ev_.event == ev::ABORT || ev_.event == ev::ABORT_NO_RST) {
        conn_abort(false);
        return;
    }
    process_send_buffers();
}

void TcpConn::closed_enter() {
    record_state("CLOSED");
    conn_terminate(TCPC_IND_CLOSED);
}

// ---- arc executives -----------------------------------------------------------------------------

void TcpConn::arc_send_syn() { send_syn(false); }
void TcpConn::arc_send_syn_ack() { send_syn(true); }

void TcpConn::arc_rsnd_syn_ack() {
    // A SYN resend that does not count as a retransmission attempt and does not back the RTO off.
    if (flavour_ != Flavour::new_reno) snd_recover_ = snd_max_;
    ssthresh_ = std::max<std::uint32_t>(unack_bytes() / 2, 2 * snd_mss_);
    cwnd_ = snd_mss_;
    write_cwnd();
    // A measurement covering the resent range is abandoned (always, with Karn's algorithm).
    if ((rtt_active_ && seq_geq(rtt_seq_, snd_una_)) || p_.karn) rtt_active_ = false;
    if (shared_) {
        stat_write(shared_->stats.retrans, 1);
        stat_write(shared_->stats.g_retrans, 1);
    }
    if (cs()) stat_write(cs()->retrans, 1);
    send_syn(syn_rcvd_flag_);
    max_retrans_seq_ = snd_nxt_ - 1;
}

// The arc action only *schedules* an acknowledgement; `ack_needed` is set by the segment
// processing (data, FIN, an unacceptable segment), so a pure ACK of a SYN never comes from here.
void TcpConn::arc_send_ack() { ack_schedule(); }

void TcpConn::arc_send_fin() {
    snd_fin_valid_ = true;
    snd_fin_seq_ = snd_end_;
    max_ack_delay_ = SimTime{};  // immediate ACKs for the rest of the connection
    if (unsent_bytes() == 0 && unack_bytes() == 0) {
        (void)op_ev_cancel_if_pending(ack_evh_);
        send_fin_segment();
    }
}

void TcpConn::arc_rsnd_syn_fin() {
    arc_send_fin();
    arc_rsnd_syn_ack();
}

// ---- event analysis and per-state processing ----------------------------------------------------

void TcpConn::state_exit() {
    // Event analysis: the manager invokes us directly with an event record; our own timers and
    // the TIME_WAIT timer arrive as interrupts.
    if (invoke_mode() == InvokeMode::Direct) {
        if (auto* e = static_cast<TcpEvent*>(argmem())) {
            ev_.event = e->event;
            ev_.num_pks = e->num_pks;
            ev_.flags = e->flags;
            ev_.congestion_experienced = e->congestion_experienced;
            ev_.pk = std::move(e->pk);
            e->pk.reset();
        }
    } else {
        ev_ = TcpEvent{};
        ev_.event = intrpt().code;
    }
    fast_retrans_this_event_ = false;
    unsent_shrank_ = false;
    seq_pk_ = nullptr;
    if (!tcb_ || !shared_) return;
    if (ev_.congestion_experienced && (tcb_->ecn_status & ecn::supported)) tcb_->ecn_status |= ecn::send_ece;

    const std::string state = tcb_->state_name;
    if (state == "TIME_WAIT" && ev_.event != ev::TIMEOUT_TIME_WAIT) (void)op_ev_cancel_if_pending(time_wait_evh_);

    // Both arcs that leave LISTEN for SYN_SENT (a SEND or an active OPEN on a listening
    // connection id) send a SYN, which needs a remote address and port. The arc action runs
    // before the destination state's enter executive, so the check cannot live in
    // `syn_sent_enter`: turn the event into ABORT_NO_RST here, so the LISTEN self loop aborts
    // the connection and nothing leaves the node.
    if (state == "LISTEN" && (ev_.event == ev::SEND || ev_.event == ev::OPEN_ACTIVE) &&
        (tcb_->rem_port == TCPC_PORT_UNSPEC || tcb_->rem_addr.is_unspecified())) {
        log("send or active open on a listening connection without a full address pair");
        if (ev_.pk) {
            (void)op_pk_destroy(*ev_.pk);
            ev_.pk.reset();
        }
        ev_.event = ev::ABORT_NO_RST;
        return;
    }
    // The address pair is there, so the connection is about to become an active one: seed the
    // send sequence space before the SEND below appends to it, so the queued bytes land above
    // the ISS and not at sequence number 0.
    if (state == "LISTEN" && (ev_.event == ev::SEND || ev_.event == ev::OPEN_ACTIVE) && !snd_seq_valid_) {
        if (p_.mss == TCPC_MSS_AUTO_ASSIGNED) mss_auto_assign();
        reset_snd_seq_state(choose_iss());
    }

    switch (ev_.event) {
        case ev::RECEIVE:
            num_pks_req_ += ev_.num_pks;
            if (state == "CLOSE_WAIT") deliver_received_data();
            return;
        case ev::SEND: {
            if (!ev_.pk) return;
            packet::Packet pk = std::move(*ev_.pk);
            ev_.pk.reset();
            std::uint64_t bits = pk.size_bits();
            if (bits == 0) {
                log("zero-size application packet");
                (void)op_pk_destroy(pk);
                return;
            }
            const std::uint32_t bytes = static_cast<std::uint32_t>((bits + 7) / 8);
            if (state == "LISTEN" || state == "SYN_SENT") {
                if ((ev_.flags & TCPC_OPT_FIN) != 0) {
                    (void)op_pk_destroy(pk);
                    ev_.event = ev::CLOSE;
                    return;
                }
            }
            (void)op_pk_stamp(pk);
            SndMsg msg;
            msg.start = snd_end_;
            msg.len = bytes;
            msg.pk = std::move(pk);
            snd_end_ = snd_end_ + bytes;
            if ((ev_.flags & TCPC_OPT_URG) != 0) snd_up_ = snd_end_;
            snd_msgs_.push_back(std::move(msg));
            if ((ev_.flags & TCPC_OPT_FIN) != 0) {
                ev_.event = ev::CLOSE;  // SEND with FIN behaves like SEND followed by CLOSE
                return;
            }
            ev_.event = ev::SEND;
            return;
        }
        case ev::SEG_ARRIVAL: break;
        default: return;
    }

    // ---- SEG_ARRIVAL
    if (!ev_.pk) return;
    packet::Packet pk = std::move(*ev_.pk);
    ev_.pk.reset();
    SegFields f = read_segment(pk);
    ack_needed_ = false;
    seq_pk_ = &pk;

    // The segment delay is written for a SYN and for every segment that passes the sequence test
    // (the latter inside seq_check).
    if (shared_ && (state == "LISTEN" || state == "SYN_SENT")) write_segment_delay(pk);

    if (state == "LISTEN") {
        if (f.has(flag::rst)) {
            (void)op_pk_destroy(pk);
            ev_.event = ev::NONE;
            return;
        }
        if (!f.has(flag::syn)) {
            (void)op_pk_destroy(pk);
            ev_.event = ev::NONE;
            return;
        }
        reset_snd_seq_state(choose_iss());
        if (p_.mss == TCPC_MSS_AUTO_ASSIGNED) mss_auto_assign();
        syn_options_process(f, true);
        if (ev_.event == ev::NONE) {  // the application rejected the connection
            (void)op_pk_destroy(pk);
            return;
        }
        {
            SegFields data_fields = f;
            data_fields.flags &= ~flag::syn;
            if (data_fields.data_len > 0) {
                data_fields.seq = f.seq + 1;
                --data_fields.data_len;
            }
            segment_receive(data_fields, pk);
        }
        (void)op_pk_destroy(pk);
        if (rcv_fin_valid_ && rcv_fin_seq_ == rcv_nxt_) {
            rcv_nxt_ = rcv_nxt_ + 1;
            rcv_fin_valid_ = false;
            ack_needed_ = true;
            ev_.event = ev::RCV_FIN;
        } else {
            ev_.event = ev::RCV_SYN;
        }
        return;
    }

    if (state == "SYN_SENT") {
        if (f.has(flag::ack)) {
            const bool covers = seq_lt(iss_, f.ack) && seq_leq(f.ack, snd_nxt_);
            if (!covers) {
                if (!f.has(flag::rst)) send_rst(f.ack);
                (void)op_pk_destroy(pk);
                ev_.event = ev::NONE;
                return;
            }
            if (f.has(flag::rst)) {
                (void)op_pk_destroy(pk);
                ev_.event = ev::ABORT;
                if (shared_) stat_write(shared_->stats.aborts_rst_rcvd, 1);
                return;
            }
        } else if (f.has(flag::rst)) {
            (void)op_pk_destroy(pk);
            ev_.event = ev::NONE;
            return;
        }
        if (!f.has(flag::syn)) {
            (void)op_pk_destroy(pk);
            ev_.event = ev::NONE;
            return;
        }
        syn_options_process(f, false);
        // The ACK of the received SYN goes through the delayed-ACK timer at the current time, so
        // it is a separate event that can still be piggybacked on data (section 5.1).
        {
            auto g = gate_;
            auto h = op_intrpt_schedule_call(now(), kTimerAck,
                                             [g](void*) {
                                                 if (g->self) g->self->on_ack_timeout();
                                             },
                                             nullptr);
            if (h) ack_evh_ = *h;
        }
        if (f.has(flag::ack)) {
            (void)ack_check(f);
            SegFields data_fields = f;
            data_fields.flags &= ~flag::syn;
            if (data_fields.data_len > 0) {
                data_fields.seq = f.seq + 1;
                --data_fields.data_len;
            }
            segment_receive(data_fields, pk);
            (void)op_pk_destroy(pk);
            if (rcv_fin_valid_ && rcv_fin_seq_ == rcv_nxt_) {
                rcv_nxt_ = rcv_nxt_ + 1;
                rcv_fin_valid_ = false;
                ack_needed_ = true;
                ev_.event = ev::RCV_FIN_ACK_OF_SYN;
            } else {
                ev_.event = ev::RCV_SYN_ACK;
            }
            return;
        }
        (void)op_pk_destroy(pk);  // simultaneous open: the SYN carries no acknowledgement
        ev_.event = ev::RCV_SYN;
        return;
    }

    if (state == "SYN_RCVD") {
        // SYN_RCVD has its own segment handling: it completes the option negotiation, cancels the
        // SYN-ACK retransmission timer and advances SND.UNA itself instead of running the
        // generic ACK test.
        if (!seq_check(f)) {
            (void)op_pk_destroy(pk);
            ev_.event = ev::NONE;
            return;
        }
        if (f.has(flag::rst)) {
            if (shared_) stat_write(shared_->stats.aborts_rst_rcvd, 1);
            if (passive_) {
                passive_reset();
                ev_.event = ev::PASSIVE_RESET;
            } else {
                ev_.event = ev::ABORT;
            }
            (void)op_pk_destroy(pk);
            return;
        }
        if (!syn_check(f)) {
            (void)op_pk_destroy(pk);
            return;
        }
        ts_process(f);
        if (f.data_len > 0) segment_receive(f, pk);
        if (f.has(flag::ack)) {
            snd_wnd_ = f.rcv_win << snd_scale_;
            snd_wl1_ = f.seq;
            snd_wl2_ = f.ack;
            if (cs()) stat_write(cs()->rem_win, static_cast<double>(snd_wnd_));
            if (seq_leq(snd_una_, f.ack) && seq_leq(f.ack, snd_nxt_)) {
                (void)op_ev_cancel_if_pending(retrans_evh_);
                (void)op_ev_cancel_if_pending(max_retrans_evh_);
                snd_una_ = f.ack;
                syn_acked_ = true;
                ev_.event = ev::RCV_ACK_OF_SYN;
                if (!estab_notified_) {
                    app_notify(TCPC_IND_ESTAB);
                    estab_notified_ = true;
                }
                conn_estab_ = true;
            } else {
                send_rst(f.ack);  // unacceptable acknowledgement
            }
        }
        bool fin_here = false;
        if (rcv_fin_valid_ && rcv_fin_seq_ == rcv_nxt_) {
            rcv_nxt_ = rcv_nxt_ + 1;
            rcv_fin_valid_ = false;
            ack_needed_ = true;
            fin_here = true;
            ev_.event = ev_.event == ev::RCV_ACK_OF_SYN ? ev::RCV_FIN_ACK_OF_SYN : ev::RCV_FIN;
        }
        if (!fin_here && ack_needed_) ack_schedule();
        if (ev_.event == ev::SEG_ARRIVAL) ev_.event = ev::NONE;
        (void)op_pk_destroy(pk);
        return;
    }

    // Synchronised states.
    bool probe = false;
    if (!seq_check(f)) {
        probe = rcv_wnd_ == 0 && f.seq == rcv_nxt_;
        if (!probe) {
            (void)op_pk_destroy(pk);
            ev_.event = ev::NONE;
            return;
        }
    }
    if (!rst_check(f)) {
        (void)op_pk_destroy(pk);
        return;  // rst_check set the event (ABORT_NO_RST or PASSIVE_RESET)
    }
    if (!syn_check(f)) {
        (void)op_pk_destroy(pk);
        return;
    }
    if (!ack_check(f)) {
        (void)op_pk_destroy(pk);
        if (ev_.event == ev::SEG_ARRIVAL) ev_.event = ev::NONE;
        return;
    }
    if (probe) {
        (void)op_pk_destroy(pk);
        if (ev_.event == ev::SEG_ARRIVAL) ev_.event = ev::NONE;
        return;
    }
    ts_process(f);
    const bool payload_state = state == "ESTAB" || state == "FINWAIT1" || state == "FINWAIT2";
    if (payload_state) segment_receive(f, pk);
    // An acceptable segment in TIME_WAIT is a retransmission of the peer's FIN: acknowledge it
    // (the enter executive of the self loop then restarts the 2MSL wait).
    if (state == "TIME_WAIT") ack_needed_ = true;
    (void)op_pk_destroy(pk);

    // FIN processing: everything before the FIN has been received.
    bool fin_event = false;
    if (rcv_fin_valid_ && rcv_fin_seq_ == rcv_nxt_ && payload_state) {
        rcv_nxt_ = rcv_nxt_ + 1;
        ack_needed_ = true;
        rcv_fin_valid_ = false;
        fin_event = true;
        if (ev_.event == ev::RCV_ACK_OF_FIN)
            ev_.event = ev::RCV_FIN_ACK_OF_FIN;
        else if (ev_.event == ev::RCV_ACK_OF_SYN)
            ev_.event = ev::RCV_FIN_ACK_OF_SYN;
        else
            ev_.event = ev::RCV_FIN;
    }
    // The FIN transitions acknowledge through their arc action, so do not schedule one here.
    if (!fin_event && ack_needed_) ack_schedule();
    if (ev_.event == ev::SEG_ARRIVAL) ev_.event = ev::NONE;
}

// ---- segment classification --------------------------------------------------------------------

void TcpConn::write_segment_delay(const packet::Packet& pk) {
    if (!shared_) return;
    const double delay = (now() - pk.attrs().stamp_time).seconds();
    stat_write(shared_->stats.seg_delay, delay);
    stat_write(shared_->stats.g_seg_delay, delay);
    if (cs()) stat_write(cs()->seg_delay, delay);
}

bool TcpConn::seq_check(SegFields& f) {
    Seq seq = f.seq;
    std::uint32_t len = f.data_len;
    if (f.has(flag::syn)) {
        ++seq;
        if (len > 0) --len;
    }
    const bool in_window = seq_geq(seq, rcv_nxt_) && seq_lt(seq, rcv_nxt_ + rcv_wnd_);
    const bool zero_window_probe = len == 0 && rcv_wnd_ == 0 && seq == rcv_nxt_;
    const bool tail_in_window = len > 0 && seq_geq(seq + len - 1, rcv_nxt_) && seq_lt(seq + len - 1, rcv_nxt_ + rcv_wnd_);
    const bool one_byte_probe = len == 1 && seq == rcv_nxt_;
    const bool fin_pending_a = snd_fin_valid_ && rcv_nxt_ == seq + len;
    const bool fin_pending_b = snd_fin_valid_ && rcv_nxt_ == seq + 1;
    if (in_window || zero_window_probe || tail_in_window || one_byte_probe || fin_pending_a || fin_pending_b) {
        if (cs()) stat_write(cs()->rcv_seq, static_cast<double>(seq));
        if (seq_pk_) write_segment_delay(*seq_pk_);
        return true;
    }
    ack_needed_ = true;
    ack_schedule();
    return false;
}

bool TcpConn::rst_check(const SegFields& f) {
    if (!f.has(flag::rst)) return true;
    if (shared_) stat_write(shared_->stats.aborts_rst_rcvd, 1);
    if (passive_ && tcb_ && tcb_->state_name == "SYN_RCVD") {
        // A RST on a passive connection does not destroy the process: it returns to LISTEN.
        passive_reset();
        ev_.event = ev::PASSIVE_RESET;
        return false;
    }
    ev_.event = ev::ABORT_NO_RST;
    return false;
}

bool TcpConn::syn_check(SegFields& f) {
    if (!f.has(flag::syn)) return true;
    if (f.seq != irs_) {
        ev_.event = ev::ABORT_NO_RST;  // in-window SYN aborts without a RST
        return false;
    }
    ++f.seq;
    if (f.data_len > 0) --f.data_len;
    f.flags &= ~flag::syn;
    return true;
}

bool TcpConn::ack_check(SegFields& f) {
    if (!f.has(flag::ack)) return false;
    if (cs()) stat_write(cs()->rcv_ack, static_cast<double>(f.ack));
    ecn_ack_process(f);
    const Seq old_una = snd_una_;
    const std::uint32_t snd_wnd_new = f.rcv_win << snd_scale_;

    // ACK of our SYN (SYN_RCVD).
    if (snd_una_ == iss_ && seq_lt(iss_, f.ack) && seq_leq(f.ack, snd_nxt_)) {
        snd_una_ = iss_ + 1;
        syn_acked_ = true;
        if (ev_.event == ev::SEG_ARRIVAL) ev_.event = ev::RCV_ACK_OF_SYN;
    }

    // `data_len` is the sequence-space length (payload plus the FIN; the SYN has already been
    // stripped), so a FIN-only segment counts as carrying something.
    if (seq_lt(f.ack, snd_una_)) {
        if (dup_ack_cnt_ < static_cast<std::uint32_t>(p_.dup_ack_threshold)) dup_ack_cnt_ = 0;
        return f.data_len > 0;
    }
    if (f.ack == snd_una_) {
        const bool window_changed = snd_wnd_new != snd_wnd_;
        if (f.data_len > 0 || window_changed) {
            sack_option_process(f, 0, old_una);
            if (dup_ack_cnt_ < static_cast<std::uint32_t>(p_.dup_ack_threshold)) dup_ack_cnt_ = 0;
        } else if (seq_gt(snd_max_, snd_una_)) {
            ++dup_ack_cnt_;
            sack_option_process(f, 0, old_una);
            if (dup_ack_cnt_ == static_cast<std::uint32_t>(p_.dup_ack_threshold) && flavour_ != Flavour::basic) {
                if (sack_active_) {
                    if (seq_leq(recovery_end_, f.ack)) {
                        recovery_end_ = fin_sent_ ? snd_max_ - 1 : snd_max_;
                        last_retran_end_ = snd_una_;
                        fast_retransmit();
                    }
                } else if (flavour_ == Flavour::new_reno && seq_lt(f.ack, snd_recover_)) {
                    cwnd_ += snd_mss_;
                    write_cwnd();
                } else {
                    fast_retransmit();
                }
            } else if (dup_ack_cnt_ > static_cast<std::uint32_t>(p_.dup_ack_threshold) &&
                       (flavour_ == Flavour::reno || flavour_ == Flavour::new_reno) && !in_sack_recovery()) {
                cwnd_ += snd_mss_;
                write_cwnd();
            }
        } else {
            return false;
        }
    } else if (seq_gt(f.ack, seq_max(snd_nxt_, snd_max_))) {
        ack_needed_ = true;
        ack_schedule();
        log("ACK of unsent data");
        return false;
    } else {
        // New data acknowledged.
        const std::uint32_t acked = seq_len(f.ack, snd_una_);
        if (fin_sent_ && seq_gt(f.ack, snd_fin_seq_)) {
            fin_acked_ = true;
            if (ev_.event == ev::SEG_ARRIVAL) ev_.event = ev::RCV_ACK_OF_FIN;
        }
        snd_una_ = f.ack;
        drop_acknowledged();
        if (seq_lt(snd_nxt_, snd_una_)) snd_nxt_ = snd_una_;
        if (snd_una_ == snd_max_) snd_nxt_ = snd_max_;
        if (seq_geq(snd_una_, snd_up_)) snd_up_ = snd_una_;
        write_flight();
        const bool newreno_partial = flavour_ == Flavour::new_reno && seq_lt(snd_una_, snd_recover_);
        rtt_update(f);
        sack_option_process(f, acked, old_una);
        sack_cumulative_ack(f.ack, acked, old_una);
        cwnd_update(acked, f.has(flag::ece), f.ack);
        if (newreno_partial) newreno_partial_ack();
        dup_ack_cnt_ = 0;
        reset_retrans_on_ack();
    }

    // Window update.
    // RFC 793's rule for ignoring an old window advertisement; a zero window is re-opened by
    // the next in-order segment, which the persist probe elicits.
    if (seq_lt(snd_wl1_, f.seq) || (snd_wl1_ == f.seq && seq_leq(snd_wl2_, f.ack))) {
        snd_wnd_ = snd_wnd_new;
        snd_wl1_ = f.seq;
        snd_wl2_ = f.ack;
        if (cs()) stat_write(cs()->rem_win, static_cast<double>(snd_wnd_));
        if (snd_wnd_ > 0) (void)op_ev_cancel_if_pending(persist_evh_);
    }
    if (snd_una_ == snd_max_ && snd_wnd_ == 0 && !op_ev_pending(persist_evh_).value_or(false)) start_persist_timer();
    return true;
}

void TcpConn::syn_options_process(const SegFields& f, bool listener) {
    reset_rcv_seq_state(f.seq);
    syn_rcvd_flag_ = true;

    // ECN negotiation.
    if (listener) {
        if ((p_.ecn == OptStatus::enabled || p_.ecn == OptStatus::passive) && f.has(flag::ece) && f.has(flag::cwr))
            tcb_->ecn_status |= ecn::supported;
    } else if ((tcb_->ecn_status & ecn::supported) != 0 && !f.has(flag::ece)) {
        tcb_->ecn_status = 0;
    }

    if (listener) {
        // Connection indication to the application; it may reject the connection.
        auto ind = op_ici_create(tcb_->inet_support ? kOpenIndInetIci : kOpenIndIci);
        if (ind) {
            (void)ind->set_int("conn id", tcb_->conn_id);
            (void)ind->set_uint("rem addr", tcb_->rem_addr.value());
            (void)ind->set_int("local port", tcb_->local_port);
            (void)ind->set_int("accept status", TCPC_IND_CONNXN_ACCEPT);
            (void)ind->set_int("rem port", tcb_->rem_port);
            (void)ind->set_int("ICI type", 1);
            (void)op_ici_install(*ind);
            (void)op_intrpt_force_remote(TCPC_IND_CONNECT_REQUEST, tcb_->app_objid);
            (void)op_ici_install(std::nullopt);
            const int accept = static_cast<int>(ind->get_int("accept status").value_or(TCPC_IND_CONNXN_ACCEPT));
            (void)op_ici_destroy(*ind);
            if (accept == TCPC_IND_CONNXN_REJECT) {
                send_rst(snd_nxt_);
                ev_.event = ev::NONE;
                return;
            }
        }
    }

    // Window scaling.
    const bool want_scale = p_.window_scaling == OptStatus::enabled ||
                            (p_.window_scaling == OptStatus::passive && listener);
    scale_rcvd_ = f.option(opt::window_scale);
    if (want_scale && scale_rcvd_) {
        snd_scale_ = std::min<std::uint32_t>(f.window_scale, kMaxWindowScale);
        scale_active_ = true;
    } else {
        snd_scale_ = 0;
        rcv_scale_ = 0;
        scale_active_ = false;
    }
    if (!scale_active_ && rcv_buff_ > kMaxWindowUnscaled) {
        log("receive buffer truncated to 65535 (no window scaling)");
        rcv_buff_ = kMaxWindowUnscaled;
    } else if (scale_active_ && rcv_buff_ > kMaxWindowScaled) {
        rcv_buff_ = kMaxWindowScaled;
    }
    if (scale_active_) {
        // The shift we advertised, not a fresh computation: `rcv_buff_` may still be adjusted
        // below (Windows/Solaris rounding), and the peer decodes our window with the shift it
        // was told.
        if (!scale_sent_) {
            std::uint32_t s = 0;
            while (s < kMaxWindowScale && (static_cast<std::uint64_t>(kMaxWindowUnscaled) << s) < rcv_buff_) ++s;
            requested_rcv_scale_ = s;
        }
        rcv_scale_ = requested_rcv_scale_;
    }
    ssthresh_ = scale_active_ ? kMaxWindowScaled : kMaxWindowUnscaled;

    // MSS option.
    if (f.option(opt::mss) && f.mss > 0) snd_mss_ = std::min<std::uint32_t>(snd_mss_, f.mss);
    if (p_.recv_buffer != -1) {
        snd_mss_ = std::min<std::uint32_t>(snd_mss_, rcv_buff_);
        if (p_.recv_buffer_adjust == BufferAdjust::windows_based) {
            const std::uint32_t mult = (rcv_buff_ + snd_mss_ - 1) / snd_mss_;
            rcv_buff_ = snd_mss_ * (mult % 2 == 0 ? mult : mult + 1);
        } else if (p_.recv_buffer_adjust == BufferAdjust::solaris_based) {
            rcv_buff_ = snd_mss_ * ((rcv_buff_ + snd_mss_ - 1) / snd_mss_);
        }
    } else {
        rcv_buff_ = std::min<std::uint32_t>(4u * snd_mss_, kMaxWindowUnscaled);
    }
    if (p_.slow_start_initial_count == -1)
        initial_window_ = std::min<std::uint32_t>(4u * snd_mss_, std::max<std::uint32_t>(2u * snd_mss_, 4380u));
    else
        initial_window_ = static_cast<std::uint32_t>(p_.slow_start_initial_count) * snd_mss_;
    cwnd_ = initial_window_;
    rcv_wnd_ = rcv_buff_;

    // Timestamps and SACK.
    ts_rcvd_ = f.option(opt::timestamps);
    const bool want_ts = p_.timestamp == OptStatus::enabled || (p_.timestamp == OptStatus::passive && listener);
    ts_active_ = want_ts && ts_rcvd_;
    if (ts_active_) {
        // Both sides use timestamps: remember the peer's clock, and time every round trip from
        // the echoed value from here on.
        ts_recent_ = f.ts_value;
        last_ack_sent_ = rcv_nxt_;
        rtt_active_ = true;
        rtt_seq_ = iss_;
        rtt_base_ = now();
    }
    sack_permit_rcvd_ = f.option(opt::sack_permitted);
    const bool want_sack = p_.sack == OptStatus::enabled || (p_.sack == OptStatus::passive && listener);
    sack_active_ = want_sack && sack_permit_rcvd_;
    if (sack_active_) {
        sack_permit_sent_ = true;
        flavour_ = p_.flavour(true);
    }

    snd_wnd_ = f.rcv_win;
    snd_wl1_ = f.seq;
    snd_wl2_ = f.ack;
    if (cs()) stat_write(cs()->rem_win, static_cast<double>(snd_wnd_));
    ts_process(f);
    if (snd_wnd_ < 2 * snd_mss_ && max_ack_delay_ > SimTime{} && tcb_->local_port != kBgpPort && shared_)
        shared_->notifications.push_back(
            std::format("conn {}: remote receive window {} below 2 MSS", tcb_->conn_id, snd_wnd_));
    write_cwnd();
}

// ---- receive path -------------------------------------------------------------------------------

// Appends the application packets a segment carries to the reassembly buffer, dropping every
// packet whose last byte is at or below `covered`: that packet was complete before this segment
// arrived, so it is already queued here or already with the application. This is the clipping of
// the already-received prefix that section 5.4 requires of an overlapping retransmission.
void TcpConn::reassembly_append(std::vector<DataPiece>& pieces, Seq covered) {
    const std::size_t first = rcv_msgs_.size();
    for (DataPiece& d : pieces) {
        if (!d.pk.valid()) continue;
        if (seq_leq(d.end_seq, covered)) {
            (void)op_pk_destroy(d.pk);
            continue;
        }
        RcvMsg m;
        m.end_seq = d.end_seq;
        m.len = static_cast<std::uint32_t>((d.pk.size_bits() + 7) / 8);
        m.pk = std::move(d.pk);
        rcv_msgs_.push_back(std::move(m));
    }
    // The appended packets are in increasing `end_seq` order and start above everything already
    // in the buffer, so the buffer stays sorted; merge only if that ever stops holding.
    if (first == 0 || first == rcv_msgs_.size()) return;
    bool ordered = true;
    for (std::size_t i = first; i < rcv_msgs_.size(); ++i)
        if (seq_lt(rcv_msgs_[i].end_seq, rcv_msgs_[i - 1].end_seq)) ordered = false;
    if (!ordered)
        std::inplace_merge(rcv_msgs_.begin(), rcv_msgs_.begin() + static_cast<std::ptrdiff_t>(first),
                           rcv_msgs_.end(),
                           [](const RcvMsg& a, const RcvMsg& b) { return seq_lt(a.end_seq, b.end_seq); });
}

// Stores an out-of-order segment in the sorted list. A record already covering the whole range is
// kept and the new one dropped; otherwise the application packets the stored records already hold
// are dropped from the new one, so no packet can be reassembled twice.
void TcpConn::ooo_insert(Seq seq, std::uint32_t len, std::vector<DataPiece> pieces) {
    const Seq end = seq + len;
    auto pos = std::lower_bound(ooo_.begin(), ooo_.end(), seq,
                                [una = rcv_nxt_](const OooRec& r, Seq v) {
                                    return seq_len(r.seq, una) < seq_len(v, una);
                                });
    // Fully covered by the record at or before the insertion point?
    for (auto it = ooo_.begin(); it != ooo_.end(); ++it) {
        if (seq_leq(it->seq, seq) && seq_geq(it->seq + it->len, end)) {
            for (DataPiece& d : pieces)
                if (d.pk.valid()) (void)op_pk_destroy(d.pk);
            return;
        }
    }
    // Drop the packets an overlapping record already holds.
    for (DataPiece& d : pieces) {
        if (!d.pk.valid()) continue;
        bool known = seq_leq(d.end_seq, rcv_nxt_);
        for (const OooRec& r : ooo_) {
            if (known) break;
            for (const DataPiece& have : r.data)
                if (have.end_seq == d.end_seq) {
                    known = true;
                    break;
                }
        }
        if (known) (void)op_pk_destroy(d.pk);
    }
    std::erase_if(pieces, [](const DataPiece& d) { return !d.pk.valid(); });
    OooRec rec;
    rec.seq = seq;
    rec.len = len;
    rec.data = std::move(pieces);
    ooo_.insert(pos, std::move(rec));
    if (sack_active_) sack_list_add(seq, end);
}

void TcpConn::segment_receive(SegFields& f, packet::Packet& pk) {
    if (f.has(flag::urg)) {
        const Seq up = f.seq + f.urgent_pointer;
        if (seq_gt(up, rcv_up_)) rcv_up_ = up;
    }
    std::uint32_t len = f.data_len;
    if (f.has(flag::fin)) {
        if (len > 0) --len;
        rcv_fin_valid_ = true;
        rcv_fin_seq_ = f.seq + len;
    }
    if (len == 0) return;
    std::vector<DataPiece> pieces = take_segment_data(pk);
    const Seq seq = f.seq;
    if (seq_leq(seq, rcv_nxt_)) {
        const Seq old_nxt = rcv_nxt_;
        if (seq_geq(seq + len, rcv_nxt_)) {
            rcv_nxt_ = seq + len;
        } else {
            for (DataPiece& d : pieces)
                if (d.pk.valid()) (void)op_pk_destroy(d.pk);
            send_pure_ack();  // fully redundant data
            return;
        }
        // Everything up to `old_nxt` was received before, so only the packets ending above it are
        // new (`seq < old_nxt` is an overlapping retransmission).
        reassembly_append(pieces, old_nxt);
        // Drain the out-of-order list.
        bool filled = false;
        bool progress = true;
        while (progress) {
            progress = false;
            for (auto it = ooo_.begin(); it != ooo_.end();) {
                if (seq_leq(it->seq + it->len, rcv_nxt_)) {
                    for (DataPiece& d : it->data)
                        if (d.pk.valid()) (void)op_pk_destroy(d.pk);
                    it = ooo_.erase(it);
                    continue;
                }
                if (seq_leq(it->seq, rcv_nxt_)) {
                    const Seq covered = rcv_nxt_;
                    rcv_nxt_ = seq_max(rcv_nxt_, it->seq + it->len);
                    reassembly_append(it->data, covered);
                    it = ooo_.erase(it);
                    filled = true;
                    progress = true;
                    continue;
                }
                ++it;
            }
        }
        if (sack_active_) sack_list_trim();
        if (filled && seq_gt(rcv_nxt_, old_nxt + len)) {
            ack_needed_ = true;
            send_pure_ack();
        }
    } else {
        ooo_insert(seq, len, std::move(pieces));
        ack_needed_ = true;
        send_pure_ack();
        return;
    }
    window_update_after_data();
    if (seq_geq(rcv_nxt_, rcv_buf_seq_)) ack_needed_ = true;
}

void TcpConn::window_update_after_data() {
    const double t = p_.recv_buffer_threshold;
    if (t == 0.0) {
        rcv_wnd_ = rcv_buff_;
        return;
    }
    if (t < 0) {
        const std::uint32_t used = reassembly_bytes();
        rcv_wnd_ = used >= rcv_buff_ ? 0 : rcv_buff_ - used;
        return;
    }
    const std::uint32_t used = reassembly_bytes();
    const std::uint32_t limit = static_cast<std::uint32_t>(static_cast<double>(rcv_buff_) * t);
    if (rcv_buff_ > used && limit > 0) {
        const std::uint32_t free_bytes = rcv_buff_ - (used % limit);
        const std::uint32_t floor_win = std::min<std::uint32_t>(rcv_buff_ / 2, snd_mss_);
        rcv_wnd_ = free_bytes >= floor_win ? free_bytes : 0;
    } else {
        bool complete = false;
        for (const RcvMsg& m : rcv_msgs_)
            if (seq_leq(m.end_seq, rcv_nxt_)) complete = true;
        rcv_wnd_ = complete ? 0 : snd_mss_;
    }
}

void TcpConn::deliver_received_data() {
    if (!tcb_) return;
    std::vector<packet::Packet> batch;
    bool urgent = false;
    while (!rcv_msgs_.empty() && seq_leq(rcv_msgs_.front().end_seq, rcv_nxt_)) {
        const bool urgent_pending = seq_geq(rcv_up_, rcv_buf_seq_) && rcv_up_ != rcv_buf_seq_;
        if (num_pks_req_ <= 0 && !urgent_pending) break;
        RcvMsg m = std::move(rcv_msgs_.front());
        rcv_msgs_.pop_front();
        const double delay = (now() - m.pk.attrs().stamp_time).seconds();
        if (shared_) {
            stat_write(shared_->stats.delay, delay);
            stat_write(shared_->stats.g_delay, delay);
            stat_write(shared_->stats.traffic_bytes, static_cast<double>(m.len));
            stat_write(shared_->stats.traffic_pkts, 1);
            stat_write_rate(shared_->stats.traffic_bytes_sec, static_cast<double>(m.len));
            stat_write_rate(shared_->stats.traffic_pkts_sec, 1);
        }
        if (cs()) {
            stat_write(cs()->delay, delay);
            stat_write(cs()->traffic_bytes, static_cast<double>(m.len));
            stat_write(cs()->traffic_pkts, 1);
            stat_write_rate(cs()->traffic_bytes_sec, static_cast<double>(m.len));
            stat_write_rate(cs()->traffic_pkts_sec, 1);
        }
        if (urgent_pending) urgent = true;
        rcv_buf_seq_ = rcv_buf_seq_ + m.len;
        --num_pks_req_;
        batch.push_back(std::move(m.pk));
    }
    if (batch.empty()) return;
    auto status = op_ici_create(kStatusIci);
    for (std::size_t i = 0; i < batch.size(); ++i) {
        const bool last = i + 1 == batch.size();
        if (last && status) {
            (void)status->set_int("conn_id", tcb_->conn_id);
            (void)status->set_int("status", TCPC_IND_SEG_FWD);
            (void)status->set_int("urgent", urgent ? 1 : 0);
            (void)status->set_int("ICI type", 2);
            (void)status->set_int("packet count", static_cast<std::int64_t>(batch.size()));
            (void)op_ici_install(*status);
            (void)op_pk_send(std::move(batch[i]), tcb_->strm_index);
            (void)op_ici_install(std::nullopt);
        } else {
            (void)op_pk_send_quiet(std::move(batch[i]), tcb_->strm_index);
        }
    }
    if (status) (void)op_ici_destroy(*status);
    // Invariant: the application has been handed exactly the bytes below RCV.NXT, so the
    // reassembly occupancy `seq_len(rcv_nxt_, rcv_buf_seq_)` is a real byte count and not an
    // unsigned wrap-around.
    if (seq_gt(rcv_buf_seq_, rcv_nxt_)) log("internal: delivered data passed RCV.NXT");
    // With the frozen-right-edge threshold (-1) the delivered bytes re-open the window, which is
    // what recomputing it from the reassembly occupancy does.
    window_update_after_data();
}

// ---- send path ----------------------------------------------------------------------------------

std::uint32_t TcpConn::option_bytes_data() const {
    std::uint32_t bytes = 0;
    if (ts_active_) bytes += kTimestampOptionBytes;
    if (sack_active_ && !sack_list_.empty()) {
        const std::uint32_t max_blocks = ts_active_ ? kSackMaxBlocks - 1 : kSackMaxBlocks;
        const std::uint32_t blocks = std::min<std::uint32_t>(max_blocks, static_cast<std::uint32_t>(sack_list_.size()));
        bytes += kKindLengthBytes + kSackBlockBytes * blocks;
    }
    return bytes;
}

std::uint32_t TcpConn::next_seg_size() const {
    const std::uint32_t buf = unsent_bytes();
    std::uint32_t size = 0;
    const std::uint32_t win = std::min<std::uint32_t>(snd_wnd_, cwnd_);
    const Seq limit = snd_una_ + win;
    const std::uint32_t avail = seq_gt(limit, snd_nxt_) ? seq_len(limit, snd_nxt_) : 0u;
    if (sack_active_ && in_sack_recovery() && buf > 0) {
        if (cwnd_ <= static_cast<std::uint32_t>(std::max<std::int64_t>(pipe_, 0)) || snd_wnd_ <= unack_bytes())
            return 0;
        const std::uint32_t by_cwnd = cwnd_ - static_cast<std::uint32_t>(std::max<std::int64_t>(pipe_, 0));
        const std::uint32_t by_wnd = snd_wnd_ - unack_bytes();
        std::uint32_t allowed = std::min(by_cwnd, by_wnd);
        if (allowed >= snd_mss_)
            size = snd_mss_;
        else if (buf > allowed)
            return 0;
        else
            size = allowed;
    } else {
        if (buf == 0) return 0;
        if (avail < snd_mss_ && buf > avail) return 0;  // sender silly-window avoidance
        if (avail >= snd_mss_ && buf >= snd_mss_) {
            size = snd_mss_;
        } else {
            const bool nagle_block = (p_.nagle == NagleMode::enabled_rfc && seq_gt(snd_nxt_, snd_una_)) ||
                                     (p_.nagle == NagleMode::per_send && seq_gt(snd_max_, snd_una_));
            if (nagle_block) return 0;
            size = std::min(avail, buf);
        }
    }
    const std::uint32_t ov = option_bytes_data();
    if (size + ov > snd_mss_) size = ov >= snd_mss_ ? 0 : snd_mss_ - ov;
    return size;
}

// The send store is append-ordered, i.e. sorted by sequence number relative to SND.UNA, so the
// packets a segment carries are a contiguous run: find its first element instead of rescanning
// the whole store for every segment (which made the send path quadratic in the queue depth).
void TcpConn::collect_data(Seq start, std::uint32_t len, std::vector<DataPiece>& out) const {
    if (snd_msgs_.empty()) return;
    const Seq end = start + len;
    // Offsets are taken from the oldest queued packet, which is at or below every sequence
    // number the store covers, so they increase monotonically along the store.
    const Seq base = snd_msgs_.front().start;
    const std::uint32_t start_off = seq_lt(start, base) ? 0u : seq_len(start, base);
    auto it = std::lower_bound(snd_msgs_.begin(), snd_msgs_.end(), start_off,
                               [base](const SndMsg& m, std::uint32_t off) {
                                   return seq_len(m.start + m.len, base) <= off;
                               });
    for (; it != snd_msgs_.end(); ++it) {
        const Seq msg_end = it->start + it->len;
        if (!seq_leq(msg_end, end)) break;
        out.push_back(DataPiece{msg_end, it->pk});
    }
}

void TcpConn::send_segment(SegFields& f, std::vector<DataPiece> data, bool is_retransmission) {
    if (!tcb_) return;
    f.src_port = tcb_->local_port;
    f.dest_port = tcb_->rem_port;
    f.local_key = tcb_->local_key;
    f.remote_key = tcb_->remote_key;
    if ((f.flags & flag::ack) != 0) {
        f.ack = syn_rcvd_flag_ ? rcv_nxt_ : irs_ + 1;
        last_ack_sent_ = f.ack;
    }
    f.rcv_win = std::min<std::uint32_t>(rcv_wnd_ >> rcv_scale_, kMaxWindowUnscaled);
    if (ts_active_) {
        f.set_option(opt::timestamps);
        const double tick = p_.timestamp_clock_tick_ms / 1000.0;
        f.ts_value = static_cast<std::uint32_t>((now() - conn_start_).seconds() / (tick > 0 ? tick : 1.0));
        f.ts_echo = ts_recent_;
    }
    if (sack_active_ && !sack_list_.empty() && (f.flags & flag::syn) == 0) {
        const std::uint32_t max_blocks = ts_active_ ? kSackMaxBlocks - 1 : kSackMaxBlocks;
        f.set_option(opt::sack);
        for (std::size_t i = 0; i < sack_list_.size() && i < max_blocks; ++i) f.sack.push_back(sack_list_[i]);
    }
    // The FIN rule of the reference's single segment-output procedure, which this function is:
    // a ZERO-LENGTH segment offered one past an unacknowledged FIN of ours - a pure
    // acknowledgement built after our own FIN went out and before the peer acknowledged it - is
    // turned back into a RETRANSMISSION of that FIN. The FIN flag goes on, the sequence number
    // goes back to SND.FIN_SEQ and the segment occupies one sequence number again, so the two
    // models put the same sequence number on the wire for the last segment of a close that
    // crosses. SND.NXT is deliberately NOT touched: it already counts the FIN's byte (see
    // `send_fin_segment`), and the reference's own call sites pass `&snd_nxt` and get
    // `seq + seg_len` = the same value back.
    //
    // The other half of the rule - a segment that REACHES the FIN's sequence number carries the
    // FIN with it - lives in the callers (`send_data` with `with_fin`, `send_fin_segment`),
    // because they also own the send sequence variables the piggyback moves.
    //
    // This is a deviation from the RFCs and we take it on purpose, because parity with the
    // reference model is this project's goal: RFC 793 section 3.9 and RFC 9293 section 3.10.7.4
    // prescribe `<SEQ=SND.NXT><ACK=RCV.NXT><CTL=ACK>` here, i.e. a pure ACK one past the FIN.
    // Both segments are legal on the wire and both acknowledge the same RCV.NXT, but they carry
    // different sequence numbers, which `TCP Connection.Sent Segment Sequence Number` shows.
    // sim/docs/tcp.md issue 16 and sim/docs/spec-tcp.md section 13 item 22 state both behaviours.
    if ((f.flags & flag::rst) == 0 && snd_fin_valid_ && !fin_acked_ && f.data_len == 0 &&
        f.seq == snd_fin_seq_ + 1) {
        f.flags |= flag::fin;
        f.seq = snd_fin_seq_;
        f.data_len = 1;
        fin_sent_ = true;
    }
    if ((tcb_->ecn_status & ecn::send_ece) != 0) f.flags |= flag::ece;
    if ((tcb_->ecn_status & ecn::send_cwr) != 0 && f.data_bytes() > 0) {
        f.flags |= flag::cwr;
        tcb_->ecn_status &= ~ecn::send_cwr;
        tcb_->ecn_status |= ecn::cwr_sent;
    }
    auto seg = create_segment(f, std::move(data));
    if (!seg) return;
    (void)op_pk_stamp(*seg);
    auto req = op_ici_create(kEncapReqIci);
    if (!req) {
        (void)op_pk_destroy(*seg);
        return;
    }
    const bool ecn_capable = (tcb_->ecn_status & ecn::supported) != 0;
    (void)req->set_string("dest_addr", tcb_->rem_addr.to_string());
    (void)req->set_string("src_addr", tcb_->local_addr.to_string());
    (void)req->set_int("Type of Service", tcb_->type_of_service < 0 ? 0 : tcb_->type_of_service);
    (void)req->set_int("vrf_index", tcb_->routing_instance);
    (void)req->set_int("ECN", ecn_capable && f.data_bytes() > 0 && !is_retransmission ? 1 : 0);
    (void)op_ici_install(*req);
    (void)op_pk_send_forced(std::move(*seg), TCPC_OUTSTRM_NETWORK);
    (void)op_ici_install(std::nullopt);
    (void)op_ici_destroy(*req);
    if (cs()) {
        stat_write(cs()->snd_seq, static_cast<double>(f.seq));
        stat_write(cs()->snd_ack, static_cast<double>(f.ack));
    }
    if ((f.flags & flag::ack) != 0) {
        (void)op_ev_cancel_if_pending(ack_evh_);
        segs_since_ack_ = 0;
    }
}

std::uint32_t TcpConn::send_data(Seq start, std::uint32_t len, SendKind kind, bool with_fin) {
    const bool new_data = kind == SendKind::new_data;
    SegFields f;
    f.seq = start;
    f.flags = flag::ack;
    f.data_len = len;
    if (new_data && unsent_bytes() == len) f.flags |= flag::psh;
    if (with_fin) {
        // `Send FIN with Data`: the FIN rides on the last data segment instead of going out
        // separately.
        f.flags |= flag::fin;
        ++f.data_len;
        fin_sent_ = true;
    }
    if (seq_gt(snd_up_, start)) {
        f.flags |= flag::urg;
        f.urgent_pointer = seq_len(seq_min(snd_up_, start + len), start);
    }
    std::vector<DataPiece> data;
    collect_data(start, len, data);
    // The timed byte is the first byte of this segment (the reference starts the measurement
    // before it advances the send sequence variables).
    rtt_start_if_idle(start);
    if (new_data) {
        // Idle restart (RFC 2581 section 4.1).
        if (snd_nxt_ == snd_una_ && last_snd_time_.ps() != 0 &&
            (now() - last_snd_time_).seconds() > current_rto_) {
            ssthresh_ = std::max(cwnd_, ssthresh_);
            cwnd_ = initial_window_;
            write_cwnd();
        }
        const std::uint32_t consumed = len + (with_fin ? 1u : 0u);
        snd_max_ = seq_max(snd_max_, start + consumed);
        snd_nxt_ = start + consumed;
        if (sack_active_ && in_sack_recovery()) pipe_ += len;
    } else {
        snd_nxt_ = seq_max(snd_nxt_, start + len);
    }
    last_snd_time_ = now();
    send_segment(f, std::move(data), !new_data);
    write_flight();
    return len;
}

void TcpConn::send_fin_segment() {
    SegFields f;
    f.seq = snd_fin_seq_;
    f.flags = flag::ack | flag::fin;
    f.data_len = 1;
    fin_sent_ = true;
    snd_max_ = seq_max(snd_max_, snd_fin_seq_ + 1);
    snd_nxt_ = seq_max(snd_nxt_, snd_fin_seq_ + 1);
    last_snd_time_ = now();
    rtt_start_if_idle(f.seq);
    send_segment(f, {}, false);
    arm_retrans_timer();
}

void TcpConn::send_pure_ack() {
    SegFields f;
    f.seq = snd_nxt_;
    f.flags = flag::ack;
    f.data_len = 0;
    if (snd_una_ == iss_ && !syn_acked_) {
        // The SYN is still unacknowledged: resend it with the ACK.
        send_syn(true);
        return;
    }
    ack_needed_ = false;
    send_segment(f, {}, true);
}

void TcpConn::send_syn(bool with_ack) {
    if (!tcb_) return;
    if (p_.mss == TCPC_MSS_AUTO_ASSIGNED && snd_mss_ == 0) mss_auto_assign();
    // A connection opened passively has no send sequence space yet: `init_enter` only chooses an
    // ISS for an active open. The arcs LISTEN -> SYN_SENT (SEND / OPEN_ACTIVE) get here first,
    // so choose it now instead of sending a SYN at sequence number 0.
    if (!with_ack && !snd_seq_valid_) {
        if (p_.mss == TCPC_MSS_AUTO_ASSIGNED) mss_auto_assign();
        reset_snd_seq_state(choose_iss());
    }
    SegFields f;
    f.seq = iss_;
    f.flags = flag::syn | (with_ack ? flag::ack : 0u);
    f.data_len = 1;
    f.set_option(opt::mss);
    f.mss = snd_mss_;
    const bool first_syn_of_active = !with_ack && !passive_;
    const bool scale_offer = p_.window_scaling == OptStatus::enabled ||
                             (p_.window_scaling == OptStatus::passive && !first_syn_of_active);
    if (scale_offer) {
        std::uint32_t s = 0;
        while (s < kMaxWindowScale && (static_cast<std::uint64_t>(kMaxWindowUnscaled) << s) < rcv_buff_) ++s;
        requested_rcv_scale_ = s;
        f.set_option(opt::window_scale);
        f.window_scale = s;
        scale_sent_ = true;
        if (!with_ack) rcv_scale_ = 0;  // becomes effective once the peer's option is seen
    }
    const bool sack_offer = p_.sack == OptStatus::enabled || (p_.sack == OptStatus::passive && !first_syn_of_active);
    if (sack_offer) {
        f.set_option(opt::sack_permitted);
        sack_permit_sent_ = true;
    }
    const bool ts_offer = p_.timestamp == OptStatus::enabled ||
                          (p_.timestamp == OptStatus::passive && !first_syn_of_active);
    if (ts_offer) {
        f.set_option(opt::timestamps);
        f.ts_value = static_cast<std::uint32_t>(conn_start_.seconds());
        f.ts_echo = ts_active_ ? ts_recent_ : 0;
        ts_sent_ = true;
    }
    if (p_.ecn == OptStatus::enabled && !with_ack) {
        f.flags |= flag::ece | flag::cwr;
        tcb_->ecn_status |= ecn::supported;
    } else if (with_ack && (tcb_->ecn_status & ecn::supported) != 0) {
        f.flags |= flag::ece;
    }
    if (rcv_wnd_ == 0) rcv_wnd_ = rcv_buff_;
    // The SYN's window field is never scaled.
    const std::uint32_t saved_scale = rcv_scale_;
    rcv_scale_ = 0;
    // A SYN is not timed for the round-trip estimate (only data segments are).
    last_snd_time_ = now();
    send_segment(f, {}, false);
    rcv_scale_ = saved_scale;
    arm_retrans_timer();
}

void TcpConn::send_rst(Seq seq) {
    SegFields f;
    f.seq = seq;
    f.flags = flag::rst;
    f.data_len = 0;
    send_segment(f, {}, true);
}

void TcpConn::ack_schedule() {
    if (!ack_needed_) return;
    ack_needed_ = false;
    if (p_.delayed_ack == DelayedAckMode::segment_and_clock) {
        ++segs_since_ack_;
        if (segs_since_ack_ >= static_cast<int>(p_.max_ack_segments)) {
            segs_since_ack_ = 0;
            (void)op_ev_cancel_if_pending(ack_evh_);
            ack_needed_ = true;
            send_pure_ack();
            return;
        }
    }
    if (op_ev_pending(ack_evh_).value_or(false)) return;
    if (max_ack_delay_ == SimTime{}) {
        ack_needed_ = true;
        send_pure_ack();
        return;
    }
    auto g = gate_;
    auto h = op_intrpt_schedule_call(fast_fire(max_ack_delay_), kTimerAck,
                                    [g](void*) {
                                        if (g->self) g->self->on_ack_timeout();
                                    },
                                    nullptr);
    if (h) ack_evh_ = *h;
}

void TcpConn::process_send_buffers() {
    if (!tcb_) return;
    if (fast_retrans_this_event_) {
        send_delay_stats(unsent_bytes() > 0);
        return;
    }
    const std::uint32_t before = unsent_bytes();
    bool sent = false;
    if (sack_active_ && in_sack_recovery()) {
        sack_retransmit_loop();
        sent = true;
    } else if (seq_lt(snd_nxt_, snd_max_)) {
        // Go-back-N after a timeout: retransmit from the already-sent data.
        while (seq_lt(snd_nxt_, snd_max_)) {
            const std::uint32_t win = std::min<std::uint32_t>(snd_wnd_, cwnd_);
            const Seq limit = snd_una_ + win;
            if (!seq_gt(limit, snd_nxt_)) break;
            std::uint32_t len = std::min<std::uint32_t>(seq_len(limit, snd_nxt_), snd_mss_);
            len = std::min<std::uint32_t>(len, seq_len(snd_max_, snd_nxt_));
            if (len == 0) break;
            send_data(snd_nxt_, len, SendKind::resend);
            sent = true;
        }
    }
    if (!fin_sent_ && seq_geq(snd_nxt_, snd_max_)) {
        std::uint32_t size = 0;
        while ((size = next_seg_size()) > 0) {
            const bool piggyback_fin = p_.send_fin_with_data && snd_fin_valid_ && !fin_sent_ &&
                                       snd_max_ + size == snd_fin_seq_;
            send_data(snd_max_, size, SendKind::new_data, piggyback_fin);
            sent = true;
            if (piggyback_fin) break;
        }
        if (snd_fin_valid_ && !fin_sent_ && snd_nxt_ == snd_fin_seq_ && unsent_bytes() == 0) {
            send_fin_segment();
            sent = true;
        }
    }
    if (sent && !op_ev_pending(retrans_evh_).value_or(false) &&
        !op_ev_pending(max_retrans_evh_).value_or(false) && seq_lt(snd_una_, snd_max_))
        arm_retrans_timer();
    unsent_shrank_ = unsent_bytes() < before;
    send_delay_stats(unsent_bytes() > 0);
}

void TcpConn::send_delay_stats(bool data_left) {
    ConnStats* s = cs();
    if (!s) return;
    const SimTime t = now();
    if (unsent_shrank_) {
        if (cwnd_watch_ != SimTime::max()) {
            stat_write(s->delay_cwnd, (t - cwnd_watch_).seconds());
            cwnd_watch_ = SimTime::max();
        }
        if (rcvwnd_watch_ != SimTime::max()) {
            stat_write(s->delay_rcvwnd, (t - rcvwnd_watch_).seconds());
            rcvwnd_watch_ = SimTime::max();
        }
        if (nagle_watch_ != SimTime::max()) {
            stat_write(s->delay_nagle, (t - nagle_watch_).seconds());
            nagle_watch_ = SimTime::max();
        }
    }
    if (!data_left) return;
    const bool nagle_block = p_.nagle != NagleMode::disabled && unsent_bytes() < snd_mss_ && seq_gt(snd_max_, snd_una_);
    if (nagle_block) {
        if (nagle_watch_ == SimTime::max()) nagle_watch_ = t;
        return;
    }
    if (cwnd_ < snd_wnd_) {
        if (cwnd_watch_ == SimTime::max()) cwnd_watch_ = t;
    } else if (cwnd_ > snd_wnd_) {
        if (rcvwnd_watch_ == SimTime::max()) rcvwnd_watch_ = t;
    } else {
        if (cwnd_watch_ == SimTime::max()) cwnd_watch_ = t;
        if (rcvwnd_watch_ == SimTime::max()) rcvwnd_watch_ = t;
    }
}

// ---- timers --------------------------------------------------------------------------------------

SimTime TcpConn::slow_fire(SimTime timeout) const {
    const SimTime g = p_.granularity();
    const SimTime t = now();
    if (g == SimTime{}) return t + timeout;
    const std::int64_t gp = g.ps();
    const std::int64_t tick_start = ceil_div(t.ps(), gp) * gp;
    const std::int64_t expiry = tick_start + timeout.ps();
    return SimTime::from_ps(ceil_div(expiry, gp) * gp);
}

SimTime TcpConn::fast_fire(SimTime period) const {
    const SimTime t = now();
    if (period == SimTime{}) return t;
    const std::int64_t d = period.ps();
    std::int64_t next = ceil_div(t.ps(), d) * d;
    if (next - t.ps() < 1'000'000'000) next = t.ps() + d;  // within 1 ms of now
    return SimTime::from_ps(next);
}

int TcpConn::slow_ticks(SimTime base, SimTime t) const {
    const SimTime g = p_.granularity();
    if (g == SimTime{}) return -1;
    const std::int64_t gp = g.ps();
    const std::int64_t next_after_base = ceil_div(base.ps(), gp);
    const std::int64_t prev_before_now = floor_div(t.ps(), gp);
    if (next_after_base - prev_before_now > 0) return 0;
    if (prev_before_now == next_after_base) return 1;
    return static_cast<int>(prev_before_now - next_after_base) + 1;
}

void TcpConn::arm_retrans_timer() {
    if (op_ev_pending(max_retrans_evh_).value_or(false)) return;
    (void)op_ev_cancel_if_pending(retrans_evh_);
    const SimTime fire = slow_fire(SimTime::from_seconds(current_rto_));
    const std::int64_t max_attempts = use_data_limits_ ? p_.retrans.data_attempts : p_.retrans.connect_attempts;
    const double max_interval = use_data_limits_ ? p_.retrans.data_interval : p_.retrans.connect_interval;
    auto g = gate_;
    const bool limit_by_attempts = p_.retrans.mode == RetransLimitMode::attempts_based && max_attempts >= 0 &&
                                   attempts_ + 1 > max_attempts;
    bool limit_by_interval = false;
    SimTime interval_fire = fire;
    if (p_.retrans.mode == RetransLimitMode::time_based && max_interval >= 0 && trans_start_ != SimTime::max()) {
        interval_fire = trans_start_ + SimTime::from_seconds(max_interval);
        limit_by_interval = fire > interval_fire;
    }
    if (limit_by_attempts || limit_by_interval) {
        const SimTime at = limit_by_interval ? interval_fire : fire;
        auto h = op_intrpt_schedule_call(at, kTimerMaxRetrans,
                                         [g](void*) {
                                             if (g->self) g->self->on_max_retrans_timeout();
                                         },
                                         nullptr);
        if (h) max_retrans_evh_ = *h;
        return;
    }
    auto h = op_intrpt_schedule_call(fire, kTimerRetrans,
                                     [g](void*) {
                                         if (g->self) g->self->on_retrans_timeout();
                                     },
                                     nullptr);
    if (h) retrans_evh_ = *h;
}

void TcpConn::cancel_retrans_timer() { (void)op_ev_cancel_if_pending(retrans_evh_); }

void TcpConn::reset_retrans_on_ack() {
    const bool had = op_ev_pending(retrans_evh_).value_or(false) || op_ev_pending(max_retrans_evh_).value_or(false);
    if (had) {
        backoff_ = 1;
        attempts_ = 0;
        trans_start_ = SimTime::max();
        (void)op_ev_cancel_if_pending(retrans_evh_);
        (void)op_ev_cancel_if_pending(max_retrans_evh_);
    }
    if (seq_lt(snd_una_, snd_max_) && !op_ev_pending(retrans_evh_).value_or(false) &&
        !op_ev_pending(max_retrans_evh_).value_or(false))
        arm_retrans_timer();
}

void TcpConn::start_persist_timer() {
    auto g = gate_;
    auto h = op_intrpt_schedule_call(slow_fire(SimTime::from_seconds(p_.persistence_timeout)), kTimerPersist,
                                     [g](void*) {
                                         if (g->self) g->self->on_persist_timeout();
                                     },
                                     nullptr);
    if (h) persist_evh_ = *h;
}

void TcpConn::cancel_timers() {
    (void)op_ev_cancel_if_pending(retrans_evh_);
    (void)op_ev_cancel_if_pending(max_retrans_evh_);
    (void)op_ev_cancel_if_pending(ack_evh_);
    (void)op_ev_cancel_if_pending(persist_evh_);
    (void)op_ev_cancel_if_pending(time_wait_evh_);
}

void TcpConn::on_ack_timeout() {
    if (shared_ && shared_->node_failed) return;
    segs_since_ack_ = 0;
    ack_needed_ = true;
    send_pure_ack();
}

void TcpConn::on_persist_timeout() {
    if (shared_ && shared_->node_failed) return;
    if (unsent_bytes() > 0) {
        send_data(snd_max_, 1, SendKind::new_data);
        arm_retrans_timer();
    } else if (!fin_sent_ && snd_wnd_ == 0) {
        start_persist_timer();
    }
}

void TcpConn::on_max_retrans_timeout() {
    if (shared_ && shared_->node_failed) return;
    log("maximum retransmission limit reached: aborting");
    if (shared_) stat_write(shared_->stats.aborts_rst_sent, 1);
    send_rst(snd_max_);
    conn_abort(false);
}

void TcpConn::on_retrans_timeout() {
    if (shared_ && shared_->node_failed) return;
    last_snd_time_ = now();
    dup_ack_cnt_ = 0;
    if (sack_active_) {
        scoreboard_clear();
        pipe_ = 0;
    }
    if (shared_) {
        stat_write(shared_->stats.retrans, 1);
        stat_write(shared_->stats.g_retrans, 1);
    }
    if (cs()) stat_write(cs()->retrans, 1);
    ++attempts_;
    if (attempts_ == 1) trans_start_ = now() - SimTime::from_seconds(current_rto_);
    if (flavour_ != Flavour::new_reno) snd_recover_ = snd_max_;
    ssthresh_ = std::max<std::uint32_t>(unack_bytes() / 2, 2 * snd_mss_);
    cwnd_ = snd_mss_;
    write_cwnd();

    // One segment from the head of the unacknowledged data; a SYN or FIN if there is none.
    const std::uint32_t pending = unack_bytes();
    std::uint32_t len = 0;
    bool syn = false, fin = false;
    if (!syn_acked_ && snd_una_ == iss_) {
        syn = true;
    } else if (pending > 0) {
        const std::uint32_t data_pending = fin_sent_ ? seq_len(snd_fin_seq_, snd_una_) : pending;
        len = std::min<std::uint32_t>(data_pending, snd_mss_);
        if (len == 0 && fin_sent_) fin = true;
    }
    if (syn) {
        backoff_ *= 2;
        current_rto_ = std::min(2 * current_rto_, p_.rto_max);
        if (cs()) stat_write(cs()->rto, current_rto_);
        send_syn(syn_rcvd_flag_ && passive_);
        return;
    }
    // Stop timing a segment inside the resent range; with Karn's algorithm stop timing always.
    if ((rtt_active_ && seq_geq(rtt_seq_, snd_una_)) || p_.karn) rtt_active_ = false;
    SegFields f;
    f.seq = snd_una_;
    f.flags = flag::ack;
    if (fin) {
        f.flags |= flag::fin;
        f.data_len = 1;
        fin_sent_ = true;
    } else {
        f.data_len = len;
        if (len < snd_mss_ || unsent_bytes() == 0) f.flags |= flag::psh;
        if (seq_gt(snd_up_, snd_una_)) {
            f.flags |= flag::urg;
            f.urgent_pointer = seq_len(seq_min(snd_up_, snd_una_ + len), snd_una_);
        }
    }
    std::vector<DataPiece> data;
    if (!fin) collect_data(snd_una_, len, data);
    snd_nxt_ = snd_una_ + (fin ? 1u : len);
    max_retrans_seq_ = snd_nxt_ - 1;
    send_segment(f, std::move(data), true);
    write_flight();
    backoff_ *= 2;
    current_rto_ = std::min(2 * current_rto_, p_.rto_max);
    if (cs()) stat_write(cs()->rto, current_rto_);
    arm_retrans_timer();
    send_delay_stats(unsent_bytes() > 0);
}

// ---- RTT and congestion control -------------------------------------------------------------------

void TcpConn::rtt_start_if_idle(Seq seq) {
    if (rtt_active_) return;
    rtt_active_ = true;
    rtt_seq_ = seq;
    rtt_base_ = now();
}

// A timestamp of an acceptable segment becomes the value we echo (RFC 1323 with the Stevens
// vol. 2 fix: it must not be older than the one we hold and must not be ahead of what we have
// already acknowledged).
void TcpConn::ts_process(const SegFields& f) {
    if (!ts_active_ || !f.option(opt::timestamps)) return;
    if (seq_geq(f.ts_value, ts_recent_) && seq_leq(f.seq, last_ack_sent_)) ts_recent_ = f.ts_value;
}

void TcpConn::rtt_update(const SegFields& f) {
    if (!rtt_active_ || !seq_lt(rtt_seq_, f.ack)) return;
    const bool timestamped = ts_active_ && f.option(opt::timestamps);
    // Both measurement sources differ only in *when* the measurement started: the time the
    // segment was sent, or the clock value the peer echoed back. The elapsed time itself is
    // always taken with the slow-timer granularity, so a timestamped sample is a multiple of the
    // granularity too.
    SimTime start = rtt_base_;
    if (timestamped) {
        // Timestamps: every acknowledgement of new data is measured (the measurement is never
        // switched off) and Karn does not apply.
        const double tick = p_.timestamp_clock_tick_ms / 1000.0;
        const double start_s = static_cast<double>(f.ts_echo) * tick + conn_start_.seconds();
        start = SimTime::from_seconds(start_s);
    }
    const int ticks = slow_ticks(start, now());
    double rtt = ticks < 0 ? (now() - start).seconds() : static_cast<double>(ticks) * p_.timer_granularity;
    if (rtt < 0) rtt = 0;
    if (!timestamped) rtt_active_ = false;
    const double err = rtt - srtt_;
    srtt_ += p_.rtt_gain * err;
    rttvar_ += p_.deviation_gain * (std::abs(err) - rttvar_);
    double rto = srtt_ + p_.deviation_coefficient * rttvar_;
    rto = std::clamp(rto, p_.rto_min, p_.rto_max);
    const bool karn_skip = p_.karn && !ts_active_ && seq_leq(rtt_seq_, max_retrans_seq_);
    if (!karn_skip && rto != current_rto_) {
        current_rto_ = rto;
        if (cs()) stat_write(cs()->rto, current_rto_);
    }
    if (cs()) {
        stat_write(cs()->srtt, srtt_);
        stat_write(cs()->rttdev, rttvar_);
    }
}

void TcpConn::cwnd_update(std::uint32_t acked, bool ece, Seq ack) {
    // Only the New Reno partial-window deflation ends the update; every other adjustment below
    // falls through to the slow-start / congestion-avoidance increment of this same ACK.
    if (flavour_ == Flavour::new_reno && seq_lt(snd_una_, snd_recover_)) {
        cwnd_ = cwnd_ > acked ? cwnd_ - acked + snd_mss_ : snd_mss_;
        write_cwnd();
        return;
    }
    // Leaving New Reno recovery: the ACK that crossed `snd_recover` (and only that one).
    if (flavour_ == Flavour::new_reno && seq_geq(snd_una_, snd_recover_) &&
        seq_lt(snd_una_ - acked, snd_recover_))
        cwnd_ = std::min(ssthresh_, unack_bytes() + snd_mss_);
    // Reno: the first new ACK after a fast retransmit ends fast recovery.
    if (flavour_ == Flavour::reno && dup_ack_cnt_ >= static_cast<std::uint32_t>(p_.dup_ack_threshold))
        cwnd_ = ssthresh_;
    if (!ece) {
        if (cwnd_ < ssthresh_) {
            cwnd_ = std::min(cwnd_ + snd_mss_, ssthresh_);
        } else if (!(sack_active_ && seq_gt(recovery_end_, ack))) {
            const std::uint32_t inc = (snd_mss_ * snd_mss_) / (cwnd_ > 0 ? cwnd_ : 1);
            cwnd_ += inc > 0 ? inc : 1;
        }
    }
    write_cwnd();
}

void TcpConn::ecn_ack_process(const SegFields& f) {
    if (!tcb_) return;
    if ((tcb_->ecn_status & ecn::supported) == 0) return;
    if (f.has(flag::ece)) {
        tcb_->ecn_status |= ecn::ece_rcvd;
        if (seq_gt(snd_una_, snd_recover_)) {
            snd_recover_ = snd_max_;
            cwnd_ = std::max<std::uint32_t>(cwnd_ / 2, snd_mss_);
            ssthresh_ = std::max<std::uint32_t>(unack_bytes() / 2, 2 * snd_mss_);
            tcb_->ecn_status |= ecn::send_cwr;
            write_cwnd();
        }
    }
    // The reference model *toggles* Send_ECE here rather than clearing it, so a CWR that arrives
    // while the flag is already clear turns ECE back on. Kept verbatim (spec section 5.9).
    if (f.has(flag::cwr)) tcb_->ecn_status ^= ecn::send_ece;
}

void TcpConn::fast_retransmit() {
    fast_retrans_this_event_ = true;
    if (flavour_ == Flavour::new_reno) snd_recover_ = snd_max_;
    if (shared_) {
        stat_write(shared_->stats.retrans, 1);
        stat_write(shared_->stats.g_retrans, 1);
    }
    if (cs()) stat_write(cs()->retrans, 1);
    // Stop timing a segment in the resent range; Karn's algorithm stops timing always.
    if ((rtt_active_ && seq_geq(rtt_seq_, snd_una_)) || p_.karn) rtt_active_ = false;
    std::uint32_t ssthresh = std::max<std::uint32_t>(unack_bytes() / 2, 2 * snd_mss_);
    if (p_.segment_send_threshold == SendThreshold::mss_boundary && snd_mss_ > 0)
        ssthresh = std::max<std::uint32_t>((ssthresh / snd_mss_) * snd_mss_, 2 * snd_mss_);
    ssthresh_ = ssthresh;
    if (sack_active_ && in_sack_recovery()) {
        const std::int64_t flight = static_cast<std::int64_t>(seq_len(snd_nxt_, snd_una_));
        std::int64_t pipe = 0;
        if (p_.segment_send_threshold == SendThreshold::mss_boundary) {
            // With `MSS Boundary` the duplicate ACKs themselves count the segments that left the
            // pipe, one MSS each, plus the segment presumed lost.
            pipe = flight - static_cast<std::int64_t>(snd_mss_) * static_cast<std::int64_t>(dup_ack_cnt_) -
                   static_cast<std::int64_t>(snd_mss_);
        } else {
            // With `Byte Boundary` the SACKed bytes count them, and the presumed-lost segment is
            // one MSS, or the gap in front of the first SACK block when that is smaller.
            std::int64_t lost = snd_mss_;
            if (!board_.empty()) {
                const std::uint32_t gap = seq_len(board_.front().start, snd_una_);
                if (gap < snd_mss_) lost = gap;
            }
            pipe = flight - static_cast<std::int64_t>(sacked_bytes()) - lost;
        }
        pipe_ = std::max<std::int64_t>(pipe, 0);
    }
    const Seq saved_nxt = snd_nxt_;
    snd_nxt_ = snd_una_;
    cwnd_ = snd_mss_;
    // The sequence number of the last byte sent so far, cached for the ECN reaction's
    // once-per-window rule; every flavour needs it, New Reno has already set it above.
    snd_recover_ = snd_max_;
    const std::uint32_t pending = fin_sent_ ? seq_len(snd_fin_seq_, snd_una_) : unack_bytes();
    const std::uint32_t len = std::min<std::uint32_t>(pending, snd_mss_);
    if (len > 0) {
        SegFields f;
        f.seq = snd_una_;
        f.flags = flag::ack;
        f.data_len = len;
        if (len < snd_mss_ || unsent_bytes() == 0) f.flags |= flag::psh;
        std::vector<DataPiece> data;
        collect_data(snd_una_, len, data);
        snd_nxt_ = snd_una_ + len;
        max_retrans_seq_ = snd_nxt_ - 1;
        send_segment(f, std::move(data), true);
        if (sack_active_ && in_sack_recovery()) {
            pipe_ += len;
            last_retran_end_ = snd_una_ + len;
            sack_mark_retransmitted(snd_una_, len);
        }
    }
    if (flavour_ == Flavour::tahoe) {
        cwnd_ = snd_mss_;
    } else {
        snd_nxt_ = seq_max(snd_nxt_, saved_nxt);
        cwnd_ = ssthresh_;
        if (!(sack_active_ && in_sack_recovery())) cwnd_ += dup_ack_cnt_ * snd_mss_;
    }
    write_cwnd();
    (void)op_ev_cancel_if_pending(retrans_evh_);
    arm_retrans_timer();
    write_flight();
    send_delay_stats(unsent_bytes() > 0);
}

void TcpConn::newreno_partial_ack() {
    const std::uint32_t pending = fin_sent_ ? seq_len(snd_fin_seq_, snd_una_) : unack_bytes();
    const std::uint32_t len = std::min<std::uint32_t>(pending, snd_mss_);
    if (len == 0) return;
    const Seq saved_nxt = snd_nxt_;
    const std::uint32_t saved_cwnd = cwnd_;
    snd_nxt_ = snd_una_;
    cwnd_ = snd_mss_;
    SegFields f;
    f.seq = snd_una_;
    f.flags = flag::ack;
    f.data_len = len;
    std::vector<DataPiece> data;
    collect_data(snd_una_, len, data);
    send_segment(f, std::move(data), true);
    if (shared_) {
        stat_write(shared_->stats.retrans, 1);
        stat_write(shared_->stats.g_retrans, 1);
    }
    if (cs()) stat_write(cs()->retrans, 1);
    max_retrans_seq_ = snd_una_ + len - 1;
    snd_nxt_ = seq_max(saved_nxt, snd_una_ + len);
    cwnd_ = saved_cwnd;
    dup_ack_cnt_ = 0;
    rtt_active_ = false;
    fast_retrans_this_event_ = true;
}

// ---- SACK ----------------------------------------------------------------------------------------

bool TcpConn::in_sack_recovery() const { return sack_active_ && seq_lt(snd_una_, recovery_end_); }

std::uint32_t TcpConn::sacked_bytes() const {
    std::uint32_t n = 0;
    for (const ScoreEntry& e : board_) n += seq_len(e.end, e.start);
    return n;
}

void TcpConn::write_sacked_stat() {
    if (cs()) stat_write(cs()->sacked, static_cast<double>(sacked_bytes()));
}

// Everything the scoreboard holds, plus the two recovery marks, goes back to SND.UNA.
void TcpConn::scoreboard_clear() {
    board_.clear();
    recovery_end_ = snd_una_;
    last_retran_end_ = snd_una_;
    more_retran_ = false;
    write_sacked_stat();
}

void TcpConn::sack_option_process(const SegFields& f, std::uint32_t acked, Seq old_una) {
    (void)acked;
    (void)old_una;
    if (!sack_active_) return;
    // Keep `recovery_end_` from falling arbitrarily far behind SND.UNA while no recovery is in
    // progress: after the sequence space wraps, `snd_una < recovery_end` would otherwise read as
    // true and start SACK recovery with an empty scoreboard. This runs whether or not the
    // segment carries a SACK option.
    if (seq_lt(recovery_end_, f.ack)) recovery_end_ = f.ack;
    if (!f.option(opt::sack)) return;
    for (const SackBlock& b : f.sack) {
        if (!seq_lt(b.left, b.right)) continue;
        if (seq_leq(b.right, snd_una_)) continue;
        Seq start = seq_lt(b.left, snd_una_) ? snd_una_ : b.left;
        Seq end = b.right;
        std::uint32_t fresh = seq_len(end, start);
        // `retran_end` is how far the hole *before* this block has been retransmitted; a new
        // entry starts at the current left edge of the send window.
        Seq retran_end = snd_una_;
        // Merge with the existing entries, counting only the newly SACKed bytes.
        for (auto it = board_.begin(); it != board_.end();) {
            if (seq_lt(it->end, start) || seq_lt(end, it->start)) {
                ++it;
                continue;
            }
            const Seq merged_start = seq_min(it->start, start);
            const Seq merged_end = seq_max(it->end, end);
            const std::uint32_t old_len = seq_len(it->end, it->start);
            if (seq_gt(it->retran_end, retran_end)) retran_end = it->retran_end;
            start = merged_start;
            end = merged_end;
            fresh = seq_len(end, start) > old_len ? seq_len(end, start) - old_len : 0;
            it = board_.erase(it);
        }
        ScoreEntry e;
        e.start = start;
        e.end = end;
        e.retran_end = seq_lt(retran_end, start) ? retran_end : start;
        board_.push_back(e);
        std::stable_sort(board_.begin(), board_.end(),
                         [](const ScoreEntry& a, const ScoreEntry& b2) { return seq_lt(a.start, b2.start); });
        if (in_sack_recovery()) pipe_ -= fresh;
        more_retran_ = true;
    }
    if (pipe_ < 0) pipe_ = 0;
    write_sacked_stat();
}

void TcpConn::sack_cumulative_ack(Seq ack, std::uint32_t acked, Seq old_una) {
    if (!sack_active_) return;
    // Everything outstanding when the retransmission happened is acknowledged: recovery is over.
    if (dup_ack_cnt_ > static_cast<std::uint32_t>(p_.dup_ack_threshold) && seq_geq(ack, recovery_end_)) {
        scoreboard_clear();
        pipe_ = 0;
        return;
    }
    // A partial ACK. The pipe loses the acknowledged bytes, and a second time the bytes that
    // were retransmitted as well (both copies left the network - Fall & Floyd). The SACKed bytes
    // inside the acknowledged range were already taken out of the pipe when they were SACKed, so
    // they are credited back below when their scoreboard entry is removed; without that credit
    // the pipe estimate sinks below the real flight size and the sender over-injects.
    if (seq_leq(ack, last_retran_end_))
        pipe_ -= 2 * static_cast<std::int64_t>(acked);
    else
        pipe_ -= static_cast<std::int64_t>(acked) +
                 static_cast<std::int64_t>(seq_lt(old_una, last_retran_end_) ? seq_len(last_retran_end_, old_una)
                                                                            : 0);
    bool removed_to_retran_end = false;
    for (auto it = board_.begin(); it != board_.end();) {
        if (!seq_geq(ack, it->start)) {
            // The first block the ACK does not reach: it tells us how much of the hole in front
            // of it has been delivered after all.
            if (seq_gt(ack, it->retran_end)) it->retran_end = ack;
            break;
        }
        if (seq_lt(ack, it->end)) {
            // The receiver reneged on a block it had reported.
            scoreboard_clear();
            pipe_ = std::max<std::int64_t>(pipe_, 0);
            return;
        }
        const std::int64_t size = static_cast<std::int64_t>(seq_len(it->end, it->start));
        pipe_ += size;                                            // it was taken out when SACKed
        if (seq_geq(last_retran_end_, it->end)) pipe_ += size;     // and once more if resent
        if (seq_geq(ack, last_retran_end_)) {
            last_retran_end_ = ack;
            removed_to_retran_end = true;
        }
        it = board_.erase(it);
    }
    if (!board_.empty() && removed_to_retran_end) more_retran_ = true;
    if (pipe_ < 0) pipe_ = 0;
    write_sacked_stat();
}

void TcpConn::sack_retransmit_loop() {
    if (!sack_active_) return;
    int guard = 64;
    while (more_retran_ && guard-- > 0) {
        // The first hole below recovery_end_ that has not been retransmitted yet.
        Seq hole_start = snd_una_;
        bool found = false;
        for (ScoreEntry& e : board_) {
            if (seq_lt(hole_start, e.start)) {
                const Seq from = seq_lt(e.retran_end, e.start) ? seq_max(hole_start, e.retran_end) : e.start;
                if (seq_lt(from, e.start)) {
                    const std::uint32_t len = std::min<std::uint32_t>(seq_len(e.start, from), snd_mss_);
                    if (cwnd_ <= static_cast<std::uint32_t>(std::max<std::int64_t>(pipe_, 0))) return;
                    SegFields f;
                    f.seq = from;
                    f.flags = flag::ack;
                    f.data_len = len;
                    std::vector<DataPiece> data;
                    collect_data(from, len, data);
                    send_segment(f, std::move(data), true);
                    if (shared_) {
                        stat_write(shared_->stats.retrans, 1);
                        stat_write(shared_->stats.g_retrans, 1);
                    }
                    if (cs()) stat_write(cs()->retrans, 1);
                    e.retran_end = from + len;
                    last_retran_end_ = from + len;
                    pipe_ += len;
                    found = true;
                    break;
                }
            }
            hole_start = seq_max(hole_start, e.end);
        }
        if (!found) {
            more_retran_ = false;
            return;
        }
    }
}

// Records that [from, from+len) of a hole has been retransmitted, so the scoreboard does not
// offer it again.
void TcpConn::sack_mark_retransmitted(Seq from, std::uint32_t len) {
    Seq hole_start = snd_una_;
    for (ScoreEntry& e : board_) {
        if (seq_lt(hole_start, e.start) && seq_geq(from, hole_start) && seq_lt(from, e.start)) {
            const Seq reached = seq_min(from + len, e.start);
            if (seq_gt(reached, e.retran_end)) e.retran_end = reached;
            return;
        }
        hole_start = seq_max(hole_start, e.end);
    }
}

void TcpConn::sack_list_add(Seq start, Seq end) {
    std::vector<SackBlock> merged;
    Seq s = start, e = end;
    for (const SackBlock& b : sack_list_) {
        if (seq_leq(b.left, e) && seq_leq(s, b.right)) {
            s = seq_min(s, b.left);
            e = seq_max(e, b.right);
        } else {
            merged.push_back(b);
        }
    }
    sack_list_.clear();
    sack_list_.push_back(SackBlock{s, e});
    for (const SackBlock& b : merged) sack_list_.push_back(b);
}

void TcpConn::sack_list_trim() {
    std::erase_if(sack_list_, [this](const SackBlock& b) { return seq_leq(b.left, rcv_nxt_); });
}

// ---- notifications and teardown --------------------------------------------------------------------

// Status indications are *scheduled* remote interrupts at the current time (not forced): the
// application and the manager see them as their own events, which is what the model does.
void TcpConn::app_notify(int status) {
    if (!tcb_ || tcb_->app_objid == kInvalidObjId) return;
    auto ici = op_ici_create(kStatusIci);
    if (!ici) return;
    (void)ici->set_int("conn_id", tcb_->conn_id);
    (void)ici->set_int("status", status);
    (void)ici->set_int("urgent", 0);
    (void)ici->set_int("ICI type", 2);
    (void)ici->set_int("packet count", 0);
    (void)op_ici_install(*ici);
    (void)op_intrpt_schedule_remote(now(), 0, tcb_->app_objid);
    (void)op_ici_install(std::nullopt);
    (void)op_ici_destroy(*ici);
}

void TcpConn::mgr_notify(int status) {
    if (!tcb_ || !shared_ || shared_->manager == kInvalidObjId) return;
    auto ici = op_ici_create(kStatusIci);
    if (!ici) return;
    (void)ici->set_int("conn_id", tcb_->conn_id);
    (void)ici->set_int("status", status);
    (void)ici->set_int("ICI type", 2);
    (void)op_ici_install(*ici);
    (void)op_intrpt_schedule_remote(now(), TCPC_COMMAND_STATUS_IND, shared_->manager);
    (void)op_ici_install(std::nullopt);
    (void)op_ici_destroy(*ici);
}

void TcpConn::conn_abort(bool with_rst) {
    if (with_rst) send_rst(snd_nxt_);
    conn_terminate(TCPC_IND_ABORTED);
}

void TcpConn::conn_terminate(int app_status) {
    cancel_timers();
    if (!app_closed_notified_) {
        app_notify(app_status);
        app_closed_notified_ = true;
    }
    mgr_notify(app_status);
    record_state("CLOSED");
    (void)op_pro_destroy(self());
}

void TcpConn::passive_reset() {
    if (!tcb_ || !shared_) return;
    if (tcb_->counted) {
        stat_write(shared_->stats.active_conns, -1);
        tcb_->counted = false;
    }
    tcb_->rem_addr = tcb_->spec_rem_addr;
    tcb_->rem_port = tcb_->spec_rem_port;
    tcb_->strm_index = -1;
    tcb_->ecn_status = 0;
    snd_msgs_.clear();
    rcv_msgs_.clear();
    ooo_.clear();
    board_.clear();
    sack_list_.clear();
    cancel_timers();
    // The whole sequence space goes back to its uninitialised value; the next SYN re-seeds it
    // through reset_snd_seq_state / reset_rcv_seq_state, so nothing from the previous
    // incarnation (a stale recovery epoch, a retransmitted range, an urgent pointer) survives.
    reset_snd_seq_state(0);
    snd_seq_valid_ = false;  // the next SYN chooses a fresh ISS
    reset_rcv_seq_state(static_cast<Seq>(0xFFFFFFFFu));
    snd_wl1_ = 0;
    snd_fin_seq_ = rcv_fin_seq_ = 0;
    pipe_ = 0;
    more_retran_ = false;
    rtt_active_ = false;
    segs_since_ack_ = 0;
    ts_recent_ = 0;
    fast_retrans_this_event_ = false;
    syn_rcvd_flag_ = false;
    ack_needed_ = false;
    last_snd_time_ = SimTime{};
    nagle_watch_ = cwnd_watch_ = rcvwnd_watch_ = SimTime::max();
    scale_sent_ = scale_rcvd_ = false;
    sack_permit_sent_ = sack_permit_rcvd_ = false;
    ts_sent_ = ts_rcvd_ = false;
    requested_rcv_scale_ = 0;
    fin_sent_ = fin_acked_ = snd_fin_valid_ = rcv_fin_valid_ = false;
    estab_notified_ = app_closed_notified_ = fin_received_notified_ = false;
    conn_estab_ = false;
    syn_acked_ = false;
    num_pks_req_ = 0;
    dup_ack_cnt_ = 0;
    snd_mss_ = p_.mss == TCPC_MSS_AUTO_ASSIGNED ? kDefaultMss : static_cast<std::uint32_t>(p_.mss);
    recompute_buffers();
    cwnd_ = initial_window_;
    ssthresh_ = kMaxWindowUnscaled;
    srtt_ = p_.initial_rto / 2.0;
    rttvar_ = 0;
    current_rto_ = p_.initial_rto;
    backoff_ = 1;
    attempts_ = 0;
    trans_start_ = SimTime::max();
    flavour_ = p_.flavour(false);
    sack_active_ = ts_active_ = scale_active_ = false;
    snd_scale_ = rcv_scale_ = 0;
    rcv_wnd_ = rcv_buff_;
}

}  // namespace netlab::tcp
