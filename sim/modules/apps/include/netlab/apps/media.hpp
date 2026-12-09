#pragma once
// Voice and Video Conferencing (spec 10): the calling and called parties, the talk-spurt /
// silence source driven by the voice encoder table, the end-to-end delay, jitter and delay
// variation statistics, and the E-model MOS computation of spec 10.3.
//
// Deviation from the real model, to be reconciled when the RTP module exists: the real voice
// parties send through the RTP service (`rtp_api`), which adds a 96-bit RTP header and carries
// the sequence number and timestamp. We send the `gna` speech packets straight over TPAL to
// remote port 104 and carry the sequence number and the sender's timestamp in two `gna` fields.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/apps/common.hpp"
#include "netlab/apps/config.hpp"
#include "netlab/apps/dist.hpp"
#include "netlab/apps/instance.hpp"
#include "netlab/process/process.hpp"

namespace netlab::apps {

// The parameters a calling party sends to the called party in the `attributes` field of every
// packet (`voice attributes` / `video attributes`, spec 10.1, 10.2). Encoded as "k=v|k=v".
struct MediaAttrs {
    std::string silence, talk;            // incoming distributions (become the called party's)
    std::string encoder, environment;     // incoming encoder scheme and MOS environment
    std::string interarrival, frame_size;  // video: incoming stream parameters
    std::string app, profile, caller;
    int frames = 1;
    double duration = -1;
    double scaling = 1;
    double compression = 0.02, decompression = 0.02;
    double background = 0;
    std::int32_t tos = 0;

    std::string encode() const;
    static MediaAttrs decode(std::string_view s);
};

// ---- the E-model MOS session (spec 10.3) ------------------------------------------------------

class MosSession {
public:
    // `encoder_name` picks the codec family by prefix (G.711 / G.729 / G.723, anything else is
    // treated as G.711). A null environment uses the documented defaults.
    void init(const MosEnvironment* env, double advantage, std::string_view encoder_name, int frames_per_packet,
              double compression, double decompression);
    // One received packet with end-to-end delay `delay` (seconds) and RTP sequence number
    // `seq`, that arrived at `arrival_time` (seconds). Returns the MOS value. The dejitter
    // test needs the real arrival instant: a difference of end-to-end *delays* is the measured
    // interarrival minus the sender's packet interval, and its sign can even flip under jitter.
    double on_packet(double delay, double arrival_time, std::int64_t seq);

    double dejitter_delay() const { return static_cast<double>(dejitter_size_) * inter_mean_; }
    double dejitter_loss_rate() const;
    double network_loss_rate() const;
    double packets() const { return total_packets_; }

    // The E-model mapping R -> MOS, exposed for the tests.
    static double r_to_mos(double r);
    // The packetisation delay of a codec family, with (fix = true) or without the fixed part.
    static double packet_delay(std::string_view encoder_name, bool with_fixed);

private:
    double r0_ = 94.77, is_ = 1.43, advantage_ = 0;
    double d1_ = 0.024, d2_ = 0.11, d3_ = 177.3;
    double g1_ = 0, g2_ = 30, g3_ = 15;
    double compression_ = 0.02, decompression_ = 0.02;
    double pkt_delay_var_ = 0.004, pkt_delay_fix_ = 0.004;
    int frames_ = 1;
    double inter_mean_ = 0.004;
    double dejitter_size_ = 50;
    double total_packets_ = 0, lost_ = 0, dejitter_lost_ = 0;
    std::int64_t expected_seq_ = -1;
    double last_arrival_time_ = -1;
};

// ---- voice ------------------------------------------------------------------------------------

const process::FsmDef& voice_calling_table();
const process::FsmDef& voice_called_table();

class VoiceMgr final : public process::Process {
public:
    VoiceMgr(bool called, const process::FsmDef& table) : called_(called), table_(&table) {}
    const process::FsmDef& fsm() const override { return *table_; }
    void bind(process::Binder& b) override;

    static constexpr int kCodeSend = -100;
    static constexpr int kCodeClose = -101;

private:
    void open_enter();
    void dispatch();
    void send_enter();
    void receive_enter();
    void close_enter();
    void end_enter();
    bool is_send() const { return ev_ == Ev::Send; }
    bool is_receive() const { return ev_ == Ev::Receive; }
    bool is_close() const { return ev_ == Ev::Close; }
    bool is_end() const { return ev_ == Ev::End; }

    void configure(const MediaAttrs* incoming);
    void register_stats();

    enum class Ev : std::uint8_t { None, Send, Receive, Close, End };

    bool called_;
    const process::FsmDef* table_;
    NamAppl* appl_ = nullptr;
    Ev ev_ = Ev::None;
    std::int64_t app_id_ = 0;
    std::int64_t session_ = tpal::kSessionNil;
    std::optional<packet::Ici> ici_;
    SimTime end_{};
    bool connected_ = false;
    bool closing_ = false;
    // encoder derived parameters
    double interarrival_ = 0.01, speech_bytes_ = 80, first_delay_ = 0.02;
    bool silence_suppression_ = false;
    double compression_ = 0.02, decompression_ = 0.02, background_ = 0;
    int frames_ = 1;
    std::string encoder_, environment_;
    DistAttr talk_, silence_;
    MediaAttrs outgoing_;
    // talk spurt state
    bool speech_state_ = false;
    SimTime end_of_speech_{};
    std::int64_t tx_seq_ = 0;
    // receive statistics
    double e2e_sum_ = 0, e2e_sq_ = 0;
    double e2e_count_ = 0;
    double prev_arrival_ = -1, prev_timestamp_ = -1;
    MosSession mos_;
    TrafficStats traffic_, node_traffic_;
    StatPair e2e_, pdv_, jitter_;
    StatPair node_e2e_, node_pdv_, node_jitter_, mos_value_, mos_delay_, mos_dejitter_loss_, mos_net_loss_;
};

// ---- video conferencing -----------------------------------------------------------------------

const process::FsmDef& video_calling_table();
const process::FsmDef& video_called_table();

class VideoMgr final : public process::Process {
public:
    VideoMgr(bool called, const process::FsmDef& table) : called_(called), table_(&table) {}
    const process::FsmDef& fsm() const override { return *table_; }
    void bind(process::Binder& b) override;

    static constexpr int kCodeSend = -100;
    static constexpr int kCodeClose = -101;

private:
    void open_enter();
    void dispatch();
    void send_enter();
    void receive_enter();
    void close_enter();
    void end_enter();
    bool is_send() const { return ev_ == Ev::Send; }
    bool is_receive() const { return ev_ == Ev::Receive; }
    bool is_close() const { return ev_ == Ev::Close; }
    bool is_end() const { return ev_ == Ev::End; }

    void configure(const MediaAttrs* incoming);
    void register_stats();

    enum class Ev : std::uint8_t { None, Send, Receive, Close, End };

    bool called_;
    const process::FsmDef* table_;
    NamAppl* appl_ = nullptr;
    Ev ev_ = Ev::None;
    std::int64_t app_id_ = 0;
    std::int64_t session_ = tpal::kSessionNil;
    std::optional<packet::Ici> ici_;
    SimTime end_{};
    bool connected_ = false;
    bool closing_ = false;
    double background_ = 0;
    DistAttr interarrival_, frame_size_;
    MediaAttrs outgoing_;
    double e2e_sum_ = 0, e2e_sq_ = 0, e2e_count_ = 0;
    SegmentBuffer reassembly_;
    TrafficStats traffic_, node_traffic_;
    StatPair e2e_, pdv_, node_e2e_, node_pdv_;
};

}  // namespace netlab::apps
