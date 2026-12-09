#include "netlab/apps/media.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>

#include "netlab/apps/clsvr.hpp"
#include "netlab/apps/tpal.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::apps {
namespace kp = netlab::process::kp;
using process::FsmDef;
using process::IntrptType;
using process::StateDef;
using process::TransitionDef;

// ---- the attribute block carried in every packet ---------------------------------------------

namespace {
void append(std::string& s, std::string_view key, std::string_view value) {
    if (!s.empty()) s += '|';
    s += key;
    s += '=';
    s += value;
}
void append_num(std::string& s, std::string_view key, double v) {
    char buf[40];
    const auto r = std::to_chars(buf, buf + sizeof buf, v);
    append(s, key, std::string_view(buf, static_cast<std::size_t>(r.ptr - buf)));
}
}  // namespace

std::string MediaAttrs::encode() const {
    std::string s;
    append(s, "sil", silence);
    append(s, "talk", talk);
    append(s, "enc", encoder);
    append(s, "env", environment);
    append(s, "ia", interarrival);
    append(s, "fs", frame_size);
    append(s, "app", app);
    append(s, "prof", profile);
    append(s, "caller", caller);
    append_num(s, "fr", static_cast<double>(frames));
    append_num(s, "dur", duration);
    append_num(s, "sc", scaling);
    append_num(s, "cmp", compression);
    append_num(s, "dcmp", decompression);
    append_num(s, "bg", background);
    append_num(s, "tos", static_cast<double>(tos));
    return s;
}

MediaAttrs MediaAttrs::decode(std::string_view s) {
    MediaAttrs a;
    while (!s.empty()) {
        const auto bar = s.find('|');
        std::string_view item = bar == std::string_view::npos ? s : s.substr(0, bar);
        const auto eq = item.find('=');
        if (eq != std::string_view::npos) {
            const std::string_view k = item.substr(0, eq);
            const std::string_view v = item.substr(eq + 1);
            auto num = [v](double def) {
                double out = def;
                if (!v.empty()) (void)std::from_chars(v.data(), v.data() + v.size(), out);
                return out;
            };
            if (k == "sil") a.silence = v;
            else if (k == "talk") a.talk = v;
            else if (k == "enc") a.encoder = v;
            else if (k == "env") a.environment = v;
            else if (k == "ia") a.interarrival = v;
            else if (k == "fs") a.frame_size = v;
            else if (k == "app") a.app = v;
            else if (k == "prof") a.profile = v;
            else if (k == "caller") a.caller = v;
            else if (k == "fr") a.frames = static_cast<int>(num(1));
            else if (k == "dur") a.duration = num(-1);
            else if (k == "sc") a.scaling = num(1);
            else if (k == "cmp") a.compression = num(0.02);
            else if (k == "dcmp") a.decompression = num(0.02);
            else if (k == "bg") a.background = num(0);
            else if (k == "tos") a.tos = static_cast<std::int32_t>(num(0));
        }
        if (bar == std::string_view::npos) break;
        s.remove_prefix(bar + 1);
    }
    return a;
}

// ---- MOS --------------------------------------------------------------------------------------

double MosSession::packet_delay(std::string_view encoder_name, bool with_fixed) {
    // PKTDLY_G711 0.004; G.729 variable 0.010 + fixed 0.005; G.723 variable 0.030 + fixed 0.0075
    if (encoder_name.starts_with("G.729")) return with_fixed ? 0.010 + 0.005 : 0.010;
    if (encoder_name.starts_with("G.723")) return with_fixed ? 0.030 + 0.0075 : 0.030;
    return 0.004;  // G.711 and every other codec
}

void MosSession::init(const MosEnvironment* env, double advantage, std::string_view encoder_name,
                      int frames_per_packet, double compression, double decompression) {
    frames_ = frames_per_packet > 0 ? frames_per_packet : 1;
    compression_ = compression;
    decompression_ = decompression;
    const bool g711 = !encoder_name.starts_with("G.729") && !encoder_name.starts_with("G.723");
    if (env) {
        r0_ = env->r0;
        is_ = env->is;
        d1_ = env->d1;
        d2_ = env->d2;
        d3_ = env->d3;
        g1_ = g711 ? env->g711_g1 : env->other_g1;
        g2_ = g711 ? env->g711_g2 : env->other_g2;
        g3_ = g711 ? env->g711_g3 : env->other_g3;
    } else if (!g711) {
        g1_ = 11;
        g2_ = 40;
        g3_ = 10;
    }
    advantage_ = advantage;
    pkt_delay_var_ = packet_delay(encoder_name, false);
    pkt_delay_fix_ = packet_delay(encoder_name, true);
    // The mean interarrival the dejitter buffer is sized against is the variable packetisation
    // delay times the frames per packet, not a measured interarrival (spec 10.3, verified in
    // the installation's mos_support.ex.c).
    inter_mean_ = pkt_delay_var_ * frames_;
    const MosPlayout playout = env ? env->playout : MosPlayout{};
    dejitter_size_ = std::ceil(playout.nominal / (pkt_delay_var_ * frames_ * 1000.0));
}

double MosSession::r_to_mos(double r) {
    if (r <= 0) return 1.0;
    if (r >= 100) return 4.5;
    return 1.0 + 0.035 * r + 7e-6 * r * (r - 60.0) * (100.0 - r);
}

double MosSession::dejitter_loss_rate() const {
    return total_packets_ > 0 ? dejitter_lost_ / total_packets_ : 0.0;
}
double MosSession::network_loss_rate() const { return total_packets_ > 0 ? lost_ / total_packets_ : 0.0; }

double MosSession::on_packet(double delay, double arrival_time, std::int64_t seq) {
    // Loss accounting (spec 10.3): a sequence gap of k counts k - 1 lost and k total; a late
    // packet beyond the dejitter buffer, and an in-order packet whose interarrival exceeds the
    // dejitter delay, count as dejitter losses.
    if (expected_seq_ < 0) {
        total_packets_ += 1;
    } else if (seq >= expected_seq_) {
        const double k = static_cast<double>(seq - expected_seq_ + 1);
        total_packets_ += k;
        lost_ += k - 1;
    } else {
        total_packets_ += 1;
        dejitter_lost_ += 1;
    }
    if (seq >= expected_seq_) expected_seq_ = seq + 1;
    const double dejitter = dejitter_delay();
    if (last_arrival_time_ >= 0) {
        // an interarrival longer than the dejitter delay means the packet missed its playout
        if (arrival_time - last_arrival_time_ > dejitter) dejitter_lost_ += 1;
    }
    last_arrival_time_ = arrival_time;

    double loss = network_loss_rate() + dejitter_loss_rate();
    if (loss < 0) loss = 0;
    double d = delay + pkt_delay_fix_ * frames_ + dejitter + compression_ + decompression_;
    d *= 1000.0;
    double id = d1_ * d;
    if (d >= d3_) id += (d - d3_) * d2_;
    const double ie = g1_ + g2_ * std::log(1 + g3_ * loss);
    const double r = r0_ - is_ - id - ie + advantage_;
    return r_to_mos(r);
}

// ---- common helpers ---------------------------------------------------------------------------

namespace {

FsmDef media_table(const char* model, bool called) {
    FsmDef d;
    d.model = model;
    d.initial = "open";
    d.states = {StateDef{"open", true, "open", "", called ? "open the passive session" : "open the session"},
                StateDef{"idle", false, "", "dispatch", ""},
                StateDef{"send", true, "send", "", "send one packet"},
                StateDef{"receive", true, "receive", "", "a packet arrived"},
                StateDef{"close", true, "close", "", "close the session"},
                StateDef{"end", false, "end", "", "the party is done"}};
    d.transitions = {TransitionDef{"open", "idle", "default", "", "tr_open"},
                     TransitionDef{"idle", "send", "SEND", "", "tr_send"},
                     TransitionDef{"idle", "receive", "RECEIVE", "", "tr_recv"},
                     TransitionDef{"idle", "close", "CLOSE", "", "tr_close"},
                     TransitionDef{"idle", "end", "END", "", "tr_end"},
                     TransitionDef{"idle", "idle", "default", "", "tr_idle"},
                     TransitionDef{"send", "idle", "default", "", "tr_send_out"},
                     TransitionDef{"receive", "idle", "default", "", "tr_recv_out"},
                     TransitionDef{"close", "idle", "default", "", "tr_close_out"}};
    return d;
}

// running population variance of the end-to-end delay samples (spec 10.1)
double population_variance(double sum, double sum_sq, double n) {
    if (n <= 0) return 0;
    const double mean = sum / n;
    const double v = sum_sq / n - mean * mean;
    return v > 0 ? v : 0;
}

}  // namespace

// ---- voice ------------------------------------------------------------------------------------

const FsmDef& voice_calling_table() {
    static const FsmDef d = media_table("gna_voice_calling_mgr", false);
    return d;
}
const FsmDef& voice_called_table() {
    static const FsmDef d = media_table("gna_voice_called_mgr", true);
    return d;
}

void VoiceMgr::bind(process::Binder& b) {
    b.exec("open", &VoiceMgr::open_enter);
    b.exec("dispatch", &VoiceMgr::dispatch);
    b.exec("send", &VoiceMgr::send_enter);
    b.exec("receive", &VoiceMgr::receive_enter);
    b.exec("close", &VoiceMgr::close_enter);
    b.exec("end", &VoiceMgr::end_enter);
    b.cond("SEND", &VoiceMgr::is_send);
    b.cond("RECEIVE", &VoiceMgr::is_receive);
    b.cond("CLOSE", &VoiceMgr::is_close);
    b.cond("END", &VoiceMgr::is_end);
}

void VoiceMgr::register_stats() {
    const NamAppl& a = *appl_;
    const char* group = called_ ? "Voice Called Party" : "Voice Calling Party";
    traffic_ = register_traffic_stats(group, "Voice", a.stat_dim, a.annotation());
    e2e_ = register_stat_pair(group, "Voice", "Packet End-to-End Delay (sec)", a.stat_dim, a.annotation());
    pdv_ = register_stat_pair(group, "Voice", "Packet Delay Variation", a.stat_dim, a.annotation());
    jitter_ = register_stat_pair(group, "Voice", "Jitter (sec)", a.stat_dim, a.annotation());
    node_traffic_ = register_traffic_stats("Voice Application", "", kNoDim, "");
    node_e2e_ = register_stat_pair("Voice Application", "", "Packet End-to-End Delay (sec)", kNoDim, "");
    node_pdv_ = register_stat_pair("Voice Application", "", "Packet Delay Variation", kNoDim, "");
    node_jitter_ = register_stat_pair("Voice Application", "", "Jitter (sec)", kNoDim, "");
    mos_value_ = register_stat_pair("Voice Application", "Voice", "MOS Value", kNoDim, "");
    mos_delay_ = register_stat_pair("Voice Application", "", "MOS Dejitter Delay", kNoDim, "");
    mos_dejitter_loss_ = register_stat_pair("Voice Application", "", "MOS Dejitter Loss Rate", kNoDim, "");
    mos_net_loss_ = register_stat_pair("Voice Application", "", "MOS Network Loss Rate", kNoDim, "");
}

void VoiceMgr::configure(const MediaAttrs* incoming) {
    const NamAppl& a = *appl_;
    const VoiceDef& v = a.def->voice;
    const double scaling = incoming ? incoming->scaling : a.scaling_factor;
    // The called party's outgoing parameters are the caller's incoming ones (spec 10.1).
    encoder_ = incoming ? incoming->encoder : v.outgoing_encoder;
    environment_ = incoming ? incoming->environment : v.outgoing_environment;
    frames_ = incoming ? incoming->frames : v.frames_per_packet;
    compression_ = incoming ? incoming->compression : v.compression_delay;
    decompression_ = incoming ? incoming->decompression : v.decompression_delay;
    background_ = incoming ? incoming->background : v.background_mix_percent;
    talk_ = DistAttr::load(incoming ? incoming->talk : v.outgoing_talk);
    silence_ = DistAttr::load(incoming ? incoming->silence : v.outgoing_silence);

    auto enc = a.node->env->encoder(encoder_);
    double frame = 0.004, lookahead = 0, dsp_ratio = 1, rate = 64000;
    if (enc) {
        frame = enc->frame_size;
        lookahead = enc->lookahead;
        dsp_ratio = enc->dsp_ratio;
        rate = enc->coding_rate;
        silence_suppression_ = enc->silence_suppression;
    } else {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "voice: unknown encoder scheme", encoder_);
        silence_suppression_ = false;
    }
    const double dsp_time = dsp_ratio * frame;
    if (lookahead > dsp_time || dsp_time < frame) {
        (void)kp::op_sim_error(process::SimErrorKind::Abort, "voice: inconsistent encoder parameters", encoder_);
        return;
    }
    const double sc = scaling > 0 ? scaling : 1.0;
    interarrival_ = dsp_time * frames_ / sc;
    speech_bytes_ = frame * rate * frames_ / 8.0;
    first_delay_ = dsp_time + lookahead + frame;

    auto env = a.node->env->environment(environment_);
    const double advantage = env ? a.node->env->advantage_factor(env->communication_system) : 0.0;
    mos_.init(env ? env.get() : nullptr, advantage, encoder_, frames_, compression_, decompression_);

    // what we tell the peer
    outgoing_.silence = incoming ? incoming->silence : v.incoming_silence;
    outgoing_.talk = incoming ? incoming->talk : v.incoming_talk;
    outgoing_.encoder = incoming ? incoming->encoder : v.incoming_encoder;
    outgoing_.environment = incoming ? incoming->environment : v.incoming_environment;
    outgoing_.frames = frames_;
    outgoing_.compression = compression_;
    outgoing_.decompression = decompression_;
    outgoing_.background = background_;
    outgoing_.scaling = sc;
    outgoing_.app = a.app_name;
    outgoing_.profile = a.profile_name;
    outgoing_.caller = a.node->node_name;
    outgoing_.duration = a.application_duration;
    outgoing_.tos = a.def->tos;
}

void VoiceMgr::open_enter() {
    appl_ = static_cast<NamAppl*>(parmem());
    if (!appl_ || !appl_->def || !appl_->node) return;
    const NamAppl& a = *appl_;
    register_stats();
    app_id_ = a.node->root->attach_client(self());
    tpal::OpenRequest req;
    req.active = !called_;
    req.service = a.app_name;
    req.protocol = a.protocol;
    req.application_id = app_id_;
    req.application_type = static_cast<std::int32_t>(AppType::Voice);
    req.tos = a.def->tos;
    if (called_) {
        req.local_port = kPortVoice;
        req.remote_port = tpal::kPortUnspec;
    } else {
        req.remote_port = kPortVoice;
        req.remote_address = a.servers.empty() ? std::string{} : tpal::server_name_select(a.servers).value_or("");
        configure(nullptr);
    }
    auto open = tpal::session_open(a.node->tpal_module, req);
    if (!open || !open->ok()) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "voice: session open failed", a.app_name);
        a.node->root->detach_client(app_id_);
        a.node->release(appl_);
        appl_ = nullptr;
        (void)kp::op_pro_destroy(self());
        return;
    }
    session_ = open->session_id;
    ici_ = open->req_ici;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    end_ = a.application_duration >= 0 ? now + SimTime::from_seconds(a.application_duration) : SimTime::max();
    if (!called_ && end_ != SimTime::max()) (void)kp::op_intrpt_schedule_self(end_, kCodeClose);
}

void VoiceMgr::dispatch() {
    ev_ = Ev::None;
    if (!appl_) return;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    const int code = kp::op_intrpt_code().value_or(0);
    if (type == IntrptType::Self) {
        if (code == kCodeSend)
            ev_ = Ev::Send;
        else if (code == kCodeClose)
            ev_ = Ev::Close;
        return;
    }
    if (type == IntrptType::Remote) {
        if ((code == tpal::kEvConfOpen) && !called_ && !connected_) {
            // the RTP session is established: the first packet follows the encoding delay
            connected_ = true;
            const SimTime now = kp::op_sim_time().value_or(SimTime{});
            const SimTime at = now + SimTime::from_seconds(first_delay_);
            if (at < end_)
                (void)kp::op_intrpt_schedule_self(at, kCodeSend);
            else
                (void)kp::op_intrpt_schedule_self(now, kCodeClose);
        } else if (code == tpal::kEvIndClose || code == tpal::kEvConfClose || code == tpal::kEvIndAbort) {
            ev_ = Ev::End;
        }
        return;
    }
    if (type == IntrptType::Stream) ev_ = Ev::Receive;
}

void VoiceMgr::send_enter() {
    const NamAppl& a = *appl_;
    // The peer's CLOSE may have arrived before this packet's own send interrupt: a party that
    // has closed its session sends nothing more (spec 10.1).
    if (closing_) return;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    GnaRequest r;
    r.type = AppType::Voice;
    r.app_name = a.app_name;
    r.bytes = speech_bytes_;
    r.response_count = 0;
    r.attributes = outgoing_.encode();
    auto pk = gna_pk_create(r);
    if (!pk) return;
    (void)kp::op_pk_nfd_set_int32(*pk, "rtp sequence", static_cast<std::int32_t>(tx_seq_++));
    (void)kp::op_pk_nfd_set_dbl(*pk, "rtp timestamp", now.seconds());
    const std::uint64_t bits = kp::op_pk_total_size_get(*pk).value_or(0);
    traffic_.on_sent(bits);
    node_traffic_.on_sent(bits);
    (void)tpal::session_send(std::move(*pk), a.node->tpal_out_stream, *ici_);

    // talk spurt / silence model (spec 10.1)
    double next = interarrival_;
    if (!speech_state_) {
        speech_state_ = true;
        const double spurt = talk_.present() ? talk_.positive().value_or(0) : 0;
        end_of_speech_ = now + SimTime::from_seconds(spurt);
    } else if (now > end_of_speech_ && silence_suppression_) {
        speech_state_ = false;
        next = silence_.present() ? silence_.positive().value_or(interarrival_) : interarrival_;
    }
    if (background_ > 0) {
        if (background_ >= 100) return;  // all background: no discrete packets
        next /= (1.0 - background_ / 100.0);
    }
    const SimTime at = now + SimTime::from_seconds(next);
    if (at < end_)
        (void)kp::op_intrpt_schedule_self(at, kCodeSend);
    else if (end_ != SimTime::max())
        (void)kp::op_intrpt_schedule_self(end_, kCodeClose);
}

void VoiceMgr::receive_enter() {
    const NamAppl& a = *appl_;
    auto pk = kp::op_pk_get(kp::op_intrpt_strm().value_or(0));
    if (!pk) return;
    auto head = gna_header(*pk);
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    if (head && head->command == kCmdClose) {
        (void)kp::op_pk_destroy(*pk);
        ev_ = Ev::None;
        if (!closing_) {
            closing_ = true;
            (void)tpal::session_close(a.node->tpal_module, *ici_);
        }
        return;
    }
    // The called party adopts the caller's parameters from the first packet and answers.
    if (called_ && !connected_) {
        connected_ = true;
        const MediaAttrs incoming = MediaAttrs::decode(head ? head->attributes : std::string{});
        configure(&incoming);
        end_ = incoming.duration >= 0 ? now + SimTime::from_seconds(incoming.duration) : SimTime::max();
        const SimTime at = now + SimTime::from_seconds(first_delay_);
        if (at < end_) (void)kp::op_intrpt_schedule_self(at, kCodeSend);
        if (end_ != SimTime::max()) (void)kp::op_intrpt_schedule_self(end_, kCodeClose);
        // a fresh standing passive client takes our place
        a.node->root->spawn_passive_media(AppKind::Voice, a.app_name);
    }
    const std::uint64_t bits = kp::op_pk_total_size_get(*pk).value_or(0);
    traffic_.on_received(bits);
    node_traffic_.on_received(bits);
    const SimTime stamp = kp::op_pk_stamp_time_get(*pk).value_or(now);
    // end-to-end delay: the network delay plus two packet intervals (encoding and decoding)
    // plus the compression and decompression delays (spec 10.1)
    const double e2e = (now - stamp).seconds() + 2 * interarrival_ + compression_ + decompression_;
    e2e_sum_ += e2e;
    e2e_sq_ += e2e * e2e;
    e2e_count_ += 1;
    e2e_.write(e2e);
    node_e2e_.write(e2e);
    const double variance = population_variance(e2e_sum_, e2e_sq_, e2e_count_);
    pdv_.write(variance);
    node_pdv_.write(variance);
    const double ts = kp::op_pk_nfd_get_dbl(*pk, "rtp timestamp").value_or(stamp.seconds());
    const std::int64_t seq = kp::op_pk_nfd_get_int32(*pk, "rtp sequence").value_or(0);
    if (prev_arrival_ >= 0) {
        const double jitter = (now.seconds() - prev_arrival_) - (ts - prev_timestamp_);
        jitter_.write(jitter);
        node_jitter_.write(jitter);
    }
    prev_arrival_ = now.seconds();
    prev_timestamp_ = ts;
    const double mos = mos_.on_packet(e2e, now.seconds(), seq);
    mos_value_.write(mos);
    mos_delay_.write(mos_.dejitter_delay());
    mos_dejitter_loss_.write(mos_.dejitter_loss_rate());
    mos_net_loss_.write(mos_.network_loss_rate());
    (void)kp::op_pk_destroy(*pk);
}

void VoiceMgr::close_enter() {
    const NamAppl& a = *appl_;
    if (closing_) return;
    closing_ = true;
    GnaRequest r;
    r.type = AppType::Voice;
    r.app_name = a.app_name;
    r.bytes = static_cast<double>(kCloseBytes);
    r.response_count = 0;
    r.command = kCmdClose;
    // The CLOSE packet must reach the peer (spec 10.1), so it is handed to TPAL with a forced
    // send: `session_close` below runs TPAL's CLOSE request synchronously, and a scheduled
    // stream interrupt would only be processed afterwards, when the session is already closed
    // and TPAL destroys the packet.
    if (auto pk = gna_pk_create(r))
        (void)tpal::session_send(std::move(*pk), a.node->tpal_out_stream, *ici_, /*forced=*/true);
    (void)tpal::session_close(a.node->tpal_module, *ici_);
}

void VoiceMgr::end_enter() {
    if (!appl_) return;
    appl_->node->root->detach_client(app_id_);
    appl_->node->release(appl_);
    appl_ = nullptr;
    (void)kp::op_pro_destroy(self());
}

// ---- video ------------------------------------------------------------------------------------

const FsmDef& video_calling_table() {
    static const FsmDef d = media_table("gna_video_calling_mgr", false);
    return d;
}
const FsmDef& video_called_table() {
    static const FsmDef d = media_table("gna_video_called_mgr", true);
    return d;
}

void VideoMgr::bind(process::Binder& b) {
    b.exec("open", &VideoMgr::open_enter);
    b.exec("dispatch", &VideoMgr::dispatch);
    b.exec("send", &VideoMgr::send_enter);
    b.exec("receive", &VideoMgr::receive_enter);
    b.exec("close", &VideoMgr::close_enter);
    b.exec("end", &VideoMgr::end_enter);
    b.cond("SEND", &VideoMgr::is_send);
    b.cond("RECEIVE", &VideoMgr::is_receive);
    b.cond("CLOSE", &VideoMgr::is_close);
    b.cond("END", &VideoMgr::is_end);
}

void VideoMgr::register_stats() {
    const NamAppl& a = *appl_;
    const char* group = called_ ? "Video Called Party" : "Video Calling Party";
    traffic_ = register_traffic_stats(group, "Video Conferencing", a.stat_dim, a.annotation());
    e2e_ = register_stat_pair(group, "Video Conferencing", "Packet End-to-End Delay (sec)", a.stat_dim,
                              a.annotation());
    pdv_ = register_stat_pair(group, "Video Conferencing", "Packet Delay Variation", a.stat_dim, a.annotation());
    node_traffic_ = register_traffic_stats("Video Conferencing", "", kNoDim, "");
    node_e2e_ = register_stat_pair("Video Conferencing", "", "Packet End-to-End Delay (sec)", kNoDim, "");
    node_pdv_ = register_stat_pair("Video Conferencing", "", "Packet Delay Variation", kNoDim, "");
}

void VideoMgr::configure(const MediaAttrs* incoming) {
    const NamAppl& a = *appl_;
    const VideoDef& v = a.def->video;
    const double scaling = incoming ? incoming->scaling : a.scaling_factor;
    const double inv = scaling > 0 ? 1.0 / scaling : 1.0;
    interarrival_ = DistAttr::load(incoming ? incoming->interarrival : v.outgoing_interarrival, inv);
    frame_size_ = DistAttr::load(incoming ? incoming->frame_size : v.outgoing_frame_size);
    background_ = incoming ? incoming->background : v.background_mix_percent;
    outgoing_.interarrival = incoming ? incoming->interarrival : v.incoming_interarrival;
    outgoing_.frame_size = incoming ? incoming->frame_size : v.incoming_frame_size;
    outgoing_.background = background_;
    outgoing_.scaling = scaling;
    outgoing_.app = a.app_name;
    outgoing_.profile = a.profile_name;
    outgoing_.caller = a.node->node_name;
    outgoing_.duration = a.application_duration;
    outgoing_.tos = a.def->tos;
}

void VideoMgr::open_enter() {
    appl_ = static_cast<NamAppl*>(parmem());
    if (!appl_ || !appl_->def || !appl_->node) return;
    const NamAppl& a = *appl_;
    register_stats();
    app_id_ = a.node->root->attach_client(self());
    tpal::OpenRequest req;
    req.active = !called_;
    req.service = a.app_name;
    req.protocol = a.protocol;
    req.application_id = app_id_;
    req.application_type = static_cast<std::int32_t>(AppType::Video);
    req.tos = a.def->tos;
    if (called_) {
        req.local_port = kPortVideo;
        req.remote_port = tpal::kPortUnspec;
    } else {
        req.remote_port = kPortVideo;
        req.remote_address = a.servers.empty() ? std::string{} : tpal::server_name_select(a.servers).value_or("");
        configure(nullptr);
    }
    auto open = tpal::session_open(a.node->tpal_module, req);
    if (!open || !open->ok()) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "video: session open failed", a.app_name);
        a.node->root->detach_client(app_id_);
        a.node->release(appl_);
        appl_ = nullptr;
        (void)kp::op_pro_destroy(self());
        return;
    }
    session_ = open->session_id;
    ici_ = open->req_ici;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    end_ = a.application_duration >= 0 ? now + SimTime::from_seconds(a.application_duration) : SimTime::max();
    if (!called_ && end_ != SimTime::max()) (void)kp::op_intrpt_schedule_self(end_, kCodeClose);
}

void VideoMgr::dispatch() {
    ev_ = Ev::None;
    if (!appl_) return;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    const int code = kp::op_intrpt_code().value_or(0);
    if (type == IntrptType::Self) {
        if (code == kCodeSend)
            ev_ = Ev::Send;
        else if (code == kCodeClose)
            ev_ = Ev::Close;
        return;
    }
    if (type == IntrptType::Remote) {
        if (code == tpal::kEvConfOpen && !called_) {
            // on establishment the calling party sends the SETUP packet: 64 bits (8 bytes),
            // command 201, response count 0 (spec 10.2)
            const NamAppl& a = *appl_;
            auto pk = kp::op_pk_create_fmt(kFmtGna);
            if (pk) {
                (void)kp::op_pk_total_size_set(*pk, kVideoSetupBits);
                (void)kp::op_pk_nfd_set_int32(*pk, "service type", static_cast<std::int32_t>(AppType::Video));
                (void)kp::op_pk_nfd_set_int32(*pk, "command", kCmdSetup);
                (void)kp::op_pk_nfd_set_int32(*pk, "response count", 0);
                (void)kp::op_pk_nfd_set_dbl(*pk, "response size", static_cast<double>(kVideoSetupBits));
                (void)kp::op_pk_nfd_set(*pk, media_attr_field(AppType::Video),
                                        packet::Value{outgoing_.encode()});
                (void)kp::op_pk_nfd_set(*pk, "app name", packet::Value{a.app_name});
                (void)kp::op_pk_stamp(*pk);
                traffic_.on_sent(kVideoSetupBits);
                node_traffic_.on_sent(kVideoSetupBits);
                (void)tpal::session_send(std::move(*pk), a.node->tpal_out_stream, *ici_);
            }
        } else if (code == tpal::kEvIndClose || code == tpal::kEvConfClose || code == tpal::kEvIndAbort) {
            ev_ = Ev::End;
        }
        return;
    }
    if (type == IntrptType::Stream) ev_ = Ev::Receive;
}

void VideoMgr::send_enter() {
    const NamAppl& a = *appl_;
    if (closing_) return;  // see VoiceMgr::send_enter
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const double bytes = std::ceil(frame_size_.present() ? frame_size_.nonnegative().value_or(0) : 0);
    GnaRequest r;
    r.type = AppType::Video;
    r.app_name = a.app_name;
    r.bytes = bytes;
    r.response_count = 0;
    r.attributes = outgoing_.encode();
    auto pk = gna_pk_create(r);
    if (!pk) return;
    const std::uint64_t bits = kp::op_pk_total_size_get(*pk).value_or(0);
    // one sample per frame, before segmentation (spec 10.2)
    traffic_.on_sent(bits);
    node_traffic_.on_sent(bits);
    auto segments = SegmentBuffer::split(*pk, a.node->segment_bits);
    (void)kp::op_pk_destroy(*pk);
    if (segments)
        for (auto& seg : *segments) (void)tpal::session_send(std::move(seg.pk), a.node->tpal_out_stream, *ici_);
    double next = interarrival_.present() ? interarrival_.positive().value_or(-1) : -1;
    if (next <= 0) return;
    if (background_ > 0) {
        if (background_ >= 100) return;
        next /= (1.0 - background_ / 100.0);
    }
    const SimTime at = now + SimTime::from_seconds(next);
    if (at < end_)
        (void)kp::op_intrpt_schedule_self(at, kCodeSend);
    else if (end_ != SimTime::max())
        (void)kp::op_intrpt_schedule_self(end_, kCodeClose);
}

void VideoMgr::receive_enter() {
    const NamAppl& a = *appl_;
    auto pk = kp::op_pk_get(kp::op_intrpt_strm().value_or(0));
    if (!pk) return;
    auto head = gna_header(*pk);
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const std::uint64_t bits = kp::op_pk_total_size_get(*pk).value_or(0);
    if (head && head->command == kCmdCloseConfirm) {
        (void)kp::op_pk_destroy(*pk);
        return;
    }
    if (head && head->command == kCmdClose) {
        (void)kp::op_pk_destroy(*pk);
        if (!closing_) {
            closing_ = true;
            (void)tpal::session_close(a.node->tpal_module, *ici_);
        }
        return;
    }
    if (called_ && head && head->command == kCmdSetup) {
        // adopt the caller's stream parameters, answer with CONNECT (64 bytes, command 202) and
        // start our own stream (spec 10.2)
        const MediaAttrs incoming = MediaAttrs::decode(head->attributes);
        configure(&incoming);
        end_ = incoming.duration >= 0 ? now + SimTime::from_seconds(incoming.duration) : SimTime::max();
        traffic_.on_received(bits);
        node_traffic_.on_received(bits);
        (void)kp::op_pk_destroy(*pk);
        GnaRequest r;
        r.type = AppType::Video;
        r.app_name = a.app_name;
        r.bytes = kConnectBytes;
        r.response_count = 0;
        r.command = kCmdConnect;
        r.attributes = outgoing_.encode();
        if (auto reply = gna_pk_create(r)) {
            traffic_.on_sent(kp::op_pk_total_size_get(*reply).value_or(0));
            node_traffic_.on_sent(kp::op_pk_total_size_get(*reply).value_or(0));
            (void)tpal::session_send(std::move(*reply), a.node->tpal_out_stream, *ici_);
        }
        connected_ = true;
        (void)kp::op_intrpt_schedule_self(now, kCodeSend);
        a.node->root->spawn_passive_media(AppKind::Video, a.app_name);
        return;
    }
    if (!called_ && head && head->command == kCmdConnect) {
        traffic_.on_received(bits);
        node_traffic_.on_received(bits);
        (void)kp::op_pk_destroy(*pk);
        if (!connected_) {
            connected_ = true;
            (void)kp::op_intrpt_schedule_self(now, kCodeSend);
        }
        return;
    }
    auto complete = reassembly_.insert(session_, std::move(*pk), a.node->segment_bits);
    if (!complete) return;
    traffic_.on_received(kp::op_pk_total_size_get(*complete).value_or(0));
    node_traffic_.on_received(kp::op_pk_total_size_get(*complete).value_or(0));
    const SimTime stamp = kp::op_pk_stamp_time_get(*complete).value_or(now);
    (void)kp::op_pk_destroy(*complete);
    const double e2e = (now - stamp).seconds();
    e2e_sum_ += e2e;
    e2e_sq_ += e2e * e2e;
    e2e_count_ += 1;
    e2e_.write(e2e);
    node_e2e_.write(e2e);
    const double variance = population_variance(e2e_sum_, e2e_sq_, e2e_count_);
    pdv_.write(variance);
    node_pdv_.write(variance);
}

void VideoMgr::close_enter() {
    const NamAppl& a = *appl_;
    if (closing_) return;
    GnaRequest r;
    r.type = AppType::Video;
    r.app_name = a.app_name;
    r.bytes = static_cast<double>(kCloseBytes);
    r.response_count = 0;
    r.command = kCmdClose;
    // forced, for the reason given in VoiceMgr::close_enter (spec 10.2)
    if (auto pk = gna_pk_create(r))
        (void)tpal::session_send(std::move(*pk), a.node->tpal_out_stream, *ici_, /*forced=*/true);
    closing_ = true;
    (void)tpal::session_close(a.node->tpal_module, *ici_);
}

void VideoMgr::end_enter() {
    if (!appl_) return;
    appl_->node->root->detach_client(app_id_);
    appl_->node->release(appl_);
    appl_ = nullptr;
    (void)kp::op_pro_destroy(self());
}

}  // namespace netlab::apps
