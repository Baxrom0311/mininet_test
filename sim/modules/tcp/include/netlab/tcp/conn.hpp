#pragma once
// `tcp_conn_v3`: the per-connection process - the RFC 793 state machine plus the whole
// data-transfer machinery (send/receive buffers, windows, options, RTO, retransmission,
// congestion control, SACK, ECN, close). sim/docs/spec-tcp.md sections 4 and 5.
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "netlab/packet/packet.hpp"
#include "netlab/process/process.hpp"
#include "netlab/tcp/formats.hpp"
#include "netlab/tcp/tcb.hpp"

namespace netlab::tcp {

class TcpConn final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;
    ~TcpConn() override;

    // Timer codes (procedure interrupts); the TIME_WAIT timer is self interrupt ev::TIMEOUT_TIME_WAIT.
    static constexpr int kTimerRetrans = 1;
    static constexpr int kTimerAck = 2;
    static constexpr int kTimerPersist = 3;
    static constexpr int kTimerMaxRetrans = 4;

private:
    // One application packet in the send store; bytes [start, start+len) of the sequence space.
    struct SndMsg {
        Seq start = 0;
        std::uint32_t len = 0;
        packet::Packet pk;
    };
    // One application packet in the reassembly buffer, complete once rcv_nxt_ reaches end_seq.
    struct RcvMsg {
        Seq end_seq = 0;
        std::uint32_t len = 0;
        packet::Packet pk;
    };
    struct OooRec {  // out-of-order segment payload
        Seq seq = 0;
        std::uint32_t len = 0;
        std::vector<DataPiece> data;
    };
    struct ScoreEntry {  // SACK scoreboard entry
        Seq start = 0;
        Seq end = 0;
        Seq retran_end = 0;
    };
    // Keeps a pending procedure-interrupt callback from touching a destroyed process.
    struct Gate {
        TcpConn* self = nullptr;
    };
    // What a `send_data` call does to the sequence space and to the ECN request: new data moves
    // SND.MAX and may request ECT, a resend of already-sent bytes (go-back-N after a timeout)
    // moves only SND.NXT and must request non-ECT (RFC 3168 section 6.1.5).
    enum class SendKind { new_data, resend };

    // ---- states
    void init_enter();
    void listen_enter();
    void syn_rcvd_enter();
    void syn_sent_enter();
    void estab_enter();
    void finwait1_enter();
    void finwait2_enter();
    void time_wait_enter();
    void closing_enter();
    void close_wait_enter();
    void last_ack_enter();
    void closed_enter();
    void state_exit();  // event analysis plus all per-event processing

    // ---- arc executives
    void arc_send_syn();
    void arc_send_syn_ack();
    void arc_rsnd_syn_ack();
    void arc_send_ack();
    void arc_send_fin();
    void arc_rsnd_syn_fin();

    // ---- transition conditions
    bool c_open_active() const { return ev_.event == ev::OPEN_ACTIVE; }
    bool c_open_passive() const { return ev_.event == ev::OPEN_PASSIVE; }
    bool c_send() const { return ev_.event == ev::SEND; }
    bool c_close() const { return ev_.event == ev::CLOSE; }
    bool c_rcv_syn() const { return ev_.event == ev::RCV_SYN; }
    bool c_rcv_syn_ack() const { return ev_.event == ev::RCV_SYN_ACK; }
    bool c_rcv_ack_of_syn() const { return ev_.event == ev::RCV_ACK_OF_SYN; }
    bool c_rcv_fin() const { return ev_.event == ev::RCV_FIN; }
    bool c_rcv_ack_of_fin() const { return ev_.event == ev::RCV_ACK_OF_FIN; }
    bool c_rcv_fin_ack_of_fin() const { return ev_.event == ev::RCV_FIN_ACK_OF_FIN; }
    bool c_rcv_fin_ack_of_syn() const { return ev_.event == ev::RCV_FIN_ACK_OF_SYN; }
    bool c_passive_reset() const { return ev_.event == ev::PASSIVE_RESET; }
    bool c_timeout() const { return ev_.event == ev::TIMEOUT_TIME_WAIT; }

    // ---- segment classification (section 5.1)
    bool seq_check(SegFields& f);
    void write_segment_delay(const packet::Packet& pk);
    bool rst_check(const SegFields& f);
    bool syn_check(SegFields& f);
    bool ack_check(SegFields& f);
    void syn_options_process(const SegFields& f, bool listener);
    Seq choose_iss() const;
    void reset_snd_seq_state(Seq iss);
    void reset_rcv_seq_state(Seq irs);
    void mss_auto_assign();
    void recompute_buffers();

    // ---- data path
    void segment_receive(SegFields& f, packet::Packet& pk);
    void reassembly_append(std::vector<DataPiece>& pieces, Seq covered);
    void ooo_insert(Seq seq, std::uint32_t len, std::vector<DataPiece> pieces);
    void deliver_received_data();
    void window_update_after_data();
    void process_send_buffers();
    std::uint32_t next_seg_size() const;
    std::uint32_t option_bytes_data() const;
    std::uint32_t send_data(Seq start, std::uint32_t len, SendKind kind, bool with_fin = false);
    void send_fin_segment();
    void send_pure_ack();
    void send_syn(bool with_ack);
    void send_rst(Seq seq);
    void send_segment(SegFields& f, std::vector<DataPiece> data, bool is_retransmission);
    void ack_schedule();
    void collect_data(Seq start, std::uint32_t len, std::vector<DataPiece>& out) const;

    // ---- timers
    void arm_retrans_timer();
    void cancel_retrans_timer();
    void reset_retrans_on_ack();
    void start_persist_timer();
    void cancel_timers();
    void on_retrans_timeout();
    void on_ack_timeout();
    void on_persist_timeout();
    void on_max_retrans_timeout();
    SimTime slow_fire(SimTime timeout) const;
    SimTime fast_fire(SimTime period) const;
    int slow_ticks(SimTime base, SimTime now) const;

    // ---- RTT / congestion control
    void rtt_update(const SegFields& f);
    void ts_process(const SegFields& f);
    void rtt_start_if_idle(Seq seq);
    void cwnd_update(std::uint32_t acked, bool ece, Seq ack);
    void fast_retransmit();
    void newreno_partial_ack();
    void ecn_ack_process(const SegFields& f);

    // ---- SACK
    bool in_sack_recovery() const;
    void sack_option_process(const SegFields& f, std::uint32_t acked, Seq old_una);
    void sack_cumulative_ack(Seq ack, std::uint32_t acked, Seq old_una);
    void sack_retransmit_loop();
    void sack_mark_retransmitted(Seq from, std::uint32_t len);
    void sack_list_add(Seq start, Seq end);
    void sack_list_trim();
    void scoreboard_clear();
    std::uint32_t sacked_bytes() const;
    void write_sacked_stat();

    // ---- notifications and teardown
    void app_notify(int status);
    void mgr_notify(int status);
    void conn_abort(bool with_rst);
    void conn_terminate(int app_status);
    void passive_reset();
    void log(const std::string& text) const;
    void record_state(const char* name);

    // ---- buffers
    std::uint32_t unsent_bytes() const;
    std::uint32_t unack_bytes() const;
    std::uint32_t reassembly_bytes() const;
    void drop_acknowledged();

    // ---- helpers
    void write_flight();
    void write_cwnd();
    void send_delay_stats(bool data_left);
    ConnStats* cs() const { return tcb_ ? tcb_->stats.get() : nullptr; }
    SimTime now() const;

    // ---- state
    std::shared_ptr<TcpTcb> tcb_;
    TcpShared* shared_ = nullptr;
    TcpParams p_{};
    TcpEvent ev_{};
    std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();

    bool passive_ = false;
    // Whether the send sequence space has been seeded from an ISS. A passively opened connection
    // has no ISS until it either receives a SYN or is turned into an active open by a SEND.
    bool snd_seq_valid_ = false;
    bool syn_rcvd_flag_ = false;
    bool syn_acked_ = false;
    bool conn_estab_ = false;
    bool estab_notified_ = false;
    bool app_closed_notified_ = false;
    bool fin_received_notified_ = false;
    bool fin_sent_ = false;
    bool fin_acked_ = false;
    bool snd_fin_valid_ = false;
    bool rcv_fin_valid_ = false;
    bool use_data_limits_ = false;
    bool fast_retrans_this_event_ = false;

    Seq iss_ = 0, irs_ = 0;
    Seq snd_una_ = 0, snd_nxt_ = 0, snd_max_ = 0, snd_end_ = 0;
    Seq snd_fin_seq_ = 0, rcv_fin_seq_ = 0;
    Seq snd_wl1_ = 0, snd_wl2_ = 0, snd_up_ = 0;
    Seq rcv_nxt_ = 0, rcv_buf_seq_ = 0, rcv_up_ = 0;
    Seq last_ack_sent_ = 0;
    Seq snd_recover_ = 0, max_retrans_seq_ = 0;
    std::uint32_t snd_wnd_ = 0, rcv_wnd_ = 0;
    std::uint32_t snd_mss_ = 0, rcv_buff_ = 0, initial_window_ = 0;
    std::uint32_t cwnd_ = 0, ssthresh_ = 0;
    std::uint32_t dup_ack_cnt_ = 0;
    std::uint32_t snd_scale_ = 0, rcv_scale_ = 0;
    // The receive scale offered in our SYN/SYN-ACK. It is computed once, when that segment is
    // built, and becomes `rcv_scale_` when the peer's option confirms scaling, so the advertised
    // shift and the shift the window field is encoded with can never disagree.
    std::uint32_t requested_rcv_scale_ = 0;
    bool scale_sent_ = false, scale_rcvd_ = false, scale_active_ = false;
    bool sack_permit_sent_ = false, sack_permit_rcvd_ = false, sack_active_ = false;
    bool ts_sent_ = false, ts_rcvd_ = false, ts_active_ = false;
    std::uint32_t ts_recent_ = 0;
    Flavour flavour_ = Flavour::basic;
    int num_pks_req_ = 0;
    int segs_since_ack_ = 0;
    SimTime max_ack_delay_{};
    SimTime conn_start_{};
    SimTime last_snd_time_{};

    // RTT / RTO
    bool rtt_active_ = false;
    Seq rtt_seq_ = 0;
    SimTime rtt_base_{};
    double srtt_ = 0, rttvar_ = 0, current_rto_ = 0;
    // The reference model keeps a backoff counter beside `current_rto_` and resets it on a new
    // ACK, but never reads it: the doubled RTO stays in use until the next round-trip sample
    // replaces it (RFC 6298 section 5.7). Kept for parity of the connection dump.
    int backoff_ = 1;
    int attempts_ = 0;
    SimTime trans_start_ = SimTime::max();

    // SACK
    std::vector<ScoreEntry> board_;
    std::vector<SackBlock> sack_list_;
    Seq recovery_end_ = 0, last_retran_end_ = 0;
    bool more_retran_ = false;
    std::int64_t pipe_ = 0;

    // send-delay stopwatches
    SimTime nagle_watch_ = SimTime::max();
    SimTime cwnd_watch_ = SimTime::max();
    SimTime rcvwnd_watch_ = SimTime::max();

    // buffers
    std::deque<SndMsg> snd_msgs_;
    std::deque<RcvMsg> rcv_msgs_;
    std::vector<OooRec> ooo_;

    // timers
    process::Evhandle retrans_evh_{}, max_retrans_evh_{}, ack_evh_{}, persist_evh_{}, time_wait_evh_{};
    bool ack_needed_ = false;
    // The segment being processed, for the statistics the classification tests write.
    const packet::Packet* seq_pk_ = nullptr;
    bool unsent_shrank_ = false;
};

}  // namespace netlab::tcp
