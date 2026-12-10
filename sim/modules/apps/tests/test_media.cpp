// Voice and video conferencing: the encoder-driven packet source, the talk-spurt / silence
// model, the end-to-end delay and jitter statistics and the E-model MOS - acceptance tests 26
// to 29d of spec 19.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>

#include "appnet.hpp"
#include "netlab/apps/media.hpp"

using namespace netlab;
using namespace netlab::apps;
using namespace netlab::apps::testing;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

AppDefinition voice_app(std::string name, std::string encoder, int frames = 1,
                        std::string talk = "constant (0.352)", std::string silence = "constant (0.65)") {
    AppDefinition d;
    d.name = std::move(name);
    d.kind = AppKind::Voice;
    d.symbolic_server = default_symbolic_server(AppKind::Voice);
    d.tos = 6;
    d.voice.incoming_encoder = encoder;
    d.voice.outgoing_encoder = encoder;
    d.voice.frames_per_packet = frames;
    d.voice.incoming_talk = talk;
    d.voice.outgoing_talk = talk;
    d.voice.incoming_silence = silence;
    d.voice.outgoing_silence = silence;
    return d;
}

AppDefinition video_app(std::string name, std::string interarrival, std::string frame_size) {
    AppDefinition d;
    d.name = std::move(name);
    d.kind = AppKind::Video;
    d.symbolic_server = default_symbolic_server(AppKind::Video);
    d.video.incoming_interarrival = interarrival;
    d.video.outgoing_interarrival = interarrival;
    d.video.incoming_frame_size = frame_size;
    d.video.outgoing_frame_size = frame_size;
    return d;
}

Options media_options(AppDefinition app, double duration) {
    Options o;
    o.apps = {app};
    ProfileDef p = one_app_profile("P", app.name, "constant (100)", "constant (0)");
    p.apps[0].duration = "constant (" + std::to_string(duration) + ")";
    o.profiles = {p};
    o.client_profiles = {"P"};
    o.services = {ServiceRow{"All Services", true, 1000000, 0.0}};
    return o;
}

}  // namespace

TEST_CASE("G.711 without silence suppression sends 80 bytes every 10 ms", "[media][voice]") {
    // acceptance test 26
    AppScenario sc(media_options(voice_app("voip", "G.711"), 1.0));
    sc.run(200);
    CHECK(sc.net().errors().empty());
    const auto sent = sc.stat(sc.client.app, "Voice Calling Party.Traffic Sent (bytes/sec)", 0);
    std::vector<double> times;
    for (const auto& s : sent)
        if (s.value > 0) {
            CHECK(s.value == 80);  // frame 10 ms x 64000 bps / 8
            times.push_back(s.time.seconds());
        }
    REQUIRE(times.size() > 90);
    // the first packet leaves dsp (10 ms) + lookahead (0) + frame (10 ms) after the connect
    CHECK_THAT(times[0], WithinAbs(100.02, 1e-9));
    for (std::size_t i = 1; i < times.size(); ++i) CHECK_THAT(times[i] - times[i - 1], WithinAbs(0.01, 1e-9));
    // the called party answers with its own stream of the same shape
    const auto called = sc.stat(sc.server.app, "Voice Called Party.Traffic Sent (bytes/sec)", 0);
    int packets = 0;
    for (const auto& s : called)
        if (s.value > 0) {
            CHECK(s.value == 80);
            ++packets;
        }
    CHECK(packets > 90);
}

TEST_CASE("G.711 (silence) alternates talk spurts and silence", "[media][voice]") {
    // acceptance test 27
    AppScenario sc(media_options(voice_app("voip", "G.711 (silence)", 1, "constant (0.352)", "constant (0.65)"), 3.0));
    sc.run(200);
    CHECK(sc.net().errors().empty());
    std::vector<double> times;
    for (const auto& s : sc.stat(sc.client.app, "Voice Calling Party.Traffic Sent (bytes/sec)", 0))
        if (s.value > 0) times.push_back(s.time.seconds());
    REQUIRE(times.size() > 50);
    // gaps are either the 10 ms packet interval or the 0.65 s silence period
    int silences = 0;
    for (std::size_t i = 1; i < times.size(); ++i) {
        const double gap = times[i] - times[i - 1];
        if (gap > 0.1) {
            ++silences;
            CHECK_THAT(gap, WithinAbs(0.65, 1e-9));
        } else {
            CHECK_THAT(gap, WithinAbs(0.01, 1e-9));
        }
    }
    CHECK(silences >= 2);
    // each talk spurt lasts at least the configured 0.352 s (the check happens after the send)
    double spurt_start = times[0];
    for (std::size_t i = 1; i < times.size(); ++i) {
        if (times[i] - times[i - 1] > 0.1) {
            CHECK(times[i - 1] - spurt_start >= 0.352 - 1e-9);
            spurt_start = times[i];
        }
    }
}

TEST_CASE("G.729 A with two frames per packet: 20 bytes every 20 ms, first after 25 ms",
          "[media][voice]") {
    // acceptance test 29d
    AppScenario sc(media_options(voice_app("voip", "G.729 A", 2), 1.0));
    sc.run(200);
    CHECK(sc.net().errors().empty());
    std::vector<double> times;
    for (const auto& s : sc.stat(sc.client.app, "Voice Calling Party.Traffic Sent (bytes/sec)", 0))
        if (s.value > 0) {
            CHECK(s.value == 20);  // 0.010 s x 8000 bps x 2 frames / 8
            times.push_back(s.time.seconds());
        }
    REQUIRE(times.size() > 40);
    CHECK_THAT(times[0], WithinAbs(100.025, 1e-9));  // dsp 10 + lookahead 5 + frame 10 ms
    for (std::size_t i = 1; i < times.size(); ++i) CHECK_THAT(times[i] - times[i - 1], WithinAbs(0.02, 1e-9));
}

TEST_CASE("voice end-to-end delay, jitter and MOS", "[media][voice]") {
    // acceptance test 28
    Options o = media_options(voice_app("voip", "G.711"), 1.0);
    o.link_delay = SimTime::from_ms(1);
    AppScenario sc(o);
    sc.run(200);
    const auto e2e = sc.values(sc.server.app, "Voice Called Party.Packet End-to-End Delay (sec)", 0);
    REQUIRE(!e2e.empty());
    // 1 ms of network delay + two 10 ms packet intervals + 0.02 compression + 0.02 decompression
    for (double v : e2e) CHECK_THAT(v, WithinAbs(0.061, 1e-9));
    // constant network delay: no jitter
    const auto jitter = sc.values(sc.server.app, "Voice Called Party.Jitter (sec)", 0);
    REQUIRE(!jitter.empty());
    for (double v : jitter) CHECK_THAT(v, WithinAbs(0.0, 1e-9));
    // and no delay variation
    const auto pdv = sc.values(sc.server.app, "Voice Called Party.Packet Delay Variation", 0);
    REQUIRE(!pdv.empty());
    for (double v : pdv) CHECK_THAT(v, WithinAbs(0.0, 1e-12));

    // the MOS value matches the E-model with the Quiet room constants
    const auto mos = sc.values(sc.server.app, "Voice Application.MOS Value");
    REQUIRE(!mos.empty());
    const double delay = 0.061 + 0.004 /* packetisation */ + 0.2 /* dejitter */ + 0.04 /* comp + decomp */;
    const double d = delay * 1000;
    const double id = 0.024 * d + (d >= 177.3 ? (d - 177.3) * 0.11 : 0.0);
    // Ie row 0 of every shipped environment (the row `mos_init` reads for the G.711 family)
    // carries G1 = 11, G2 = 40, G3 = 10; at zero loss Ie = G1 = 11.
    const double r = 94.77 - 1.43 - id - 11.0;
    const double expected = MosSession::r_to_mos(r);
    CHECK_THAT(mos.back(), WithinAbs(expected, 1e-9));
    const auto dejitter = sc.values(sc.server.app, "Voice Application.MOS Dejitter Delay");
    REQUIRE(!dejitter.empty());
    CHECK_THAT(dejitter.back(), WithinAbs(0.2, 1e-12));
    const auto loss = sc.values(sc.server.app, "Voice Application.MOS Network Loss Rate");
    REQUIRE(!loss.empty());
    CHECK_THAT(loss.back(), WithinAbs(0.0, 1e-12));
}

TEST_CASE("the MOS advantage factor of the conversation environment", "[media][voice]") {
    // acceptance test 29b
    const double r = 60.0;
    CHECK(MosSession::r_to_mos(r) > MosSession::r_to_mos(r - 5));
    CHECK(MosSession::r_to_mos(0) == 1.0);
    CHECK(MosSession::r_to_mos(100) == 4.5);
    CHECK_THAT(MosSession::r_to_mos(80), WithinAbs(1 + 0.035 * 80 + 7e-6 * 80 * 20 * 20, 1e-12));

    auto mos_for = [](const char* environment, double advantage) {
        MosSession s;
        MosEnvironment env;
        env.name = environment;
        s.init(&env, advantage, "G.711", 1, 0.02, 0.02);
        return s.on_packet(0.061, 0.061, 0);
    };
    const double quiet = mos_for("Land phone - Quiet room", 0);
    const double building = mos_for("Cell phone in building", 5);
    const double vehicle = mos_for("Cell phone in SUV or sedan", 10);
    const double hard = mos_for("Hard-to-reach locations", 20);
    CHECK(building > quiet);
    CHECK(vehicle > building);
    CHECK(hard > vehicle);

    // the packetisation delays of the codec families
    CHECK(MosSession::packet_delay("G.711", false) == 0.004);
    CHECK(MosSession::packet_delay("G.729 A", false) == 0.010);
    CHECK(MosSession::packet_delay("G.729 A", true) == 0.015);
    CHECK(MosSession::packet_delay("G.723.1 5.3K", false) == 0.030);
    CHECK(MosSession::packet_delay("G.723.1 5.3K", true) == 0.0375);
    CHECK(MosSession::packet_delay("GSM FR", false) == 0.004);  // treated as G.711
}

TEST_CASE("video conferencing: frame rate, frame size and segmentation", "[media][video]") {
    // acceptance test 29
    AppScenario sc(media_options(video_app("vconf", "constant (0.1)", "constant (17280)"), 1.0));
    sc.run(200);
    CHECK(sc.net().errors().empty());
    // 17280 bytes = 138240 bits, segmented at 64000 bits into 64000 + 64000 + 10240
    const auto bytes = sc.values(sc.client.app, "Video Calling Party.Traffic Sent (bytes/sec)", 0);
    int frames = 0;
    for (double v : bytes)
        if (v == 17280) ++frames;
    CHECK(frames >= 9);
    // one application-level sample per frame (plus the SETUP packet), and three TPAL packets
    // per frame one layer down
    const auto pkts = sc.stat(sc.client.app, "Video Calling Party.Traffic Sent (packets/sec)", 0);
    int app_packets = 0;
    for (const auto& s : pkts)
        if (s.value == 1) ++app_packets;
    CHECK(app_packets == frames + 1);
    int segments = 0;
    for (double v : sc.values(sc.client.tpal, "DDP.Session Send Rate (packets)"))
        if (v == 1) ++segments;
    // plus the SETUP packet and the explicit CLOSE packet at the end of the call
    CHECK(segments == 3 * frames + 2);
    // the called party mirrors the stream
    const auto called = sc.values(sc.server.app, "Video Called Party.Traffic Sent (bytes/sec)", 0);
    int called_frames = 0;
    for (double v : called)
        if (v == 17280) ++called_frames;
    CHECK(called_frames >= 8);
    const auto e2e = sc.values(sc.server.app, "Video Called Party.Packet End-to-End Delay (sec)", 0);
    REQUIRE(!e2e.empty());
    for (double v : e2e) CHECK(v >= 0.001);
}

TEST_CASE("video conferencing: the called party's frames are the INCOMING size", "[media][video]") {
    // The two directions of a video conference are configured by two different fields, and which
    // one drives the called party matters outside this module: the `udp-app-throughput` validation
    // case switches its reverse stream off through the incoming parameters, and issue A-V1 in
    // sim/docs/apps.md is about a value written there. A symmetric configuration (which every
    // other test here uses) cannot tell the two fields apart, so this one is asymmetric.
    AppDefinition app = video_app("vconf", "constant (0.1)", "constant (1000)");
    app.video.incoming_frame_size = "constant (500)";
    AppScenario sc(media_options(app, 1.0));
    sc.run(200);
    CHECK(sc.net().errors().empty());
    int calling_1000 = 0, calling_500 = 0, called_500 = 0, called_1000 = 0;
    for (double v : sc.values(sc.client.app, "Video Calling Party.Traffic Sent (bytes/sec)", 0)) {
        if (v == 1000) ++calling_1000;
        if (v == 500) ++calling_500;
    }
    for (double v : sc.values(sc.server.app, "Video Called Party.Traffic Sent (bytes/sec)", 0)) {
        if (v == 500) ++called_500;
        if (v == 1000) ++called_1000;
    }
    CHECK(calling_1000 >= 9);
    CHECK(called_500 >= 8);
    CHECK(calling_500 == 0);
    CHECK(called_1000 == 0);
}

TEST_CASE("video signalling: the SETUP is 64 bits and the CONNECT 512 bits", "[media][video]") {
    // acceptance test 29c
    AppScenario sc(media_options(video_app("vconf", "constant (0.1)", "constant (1000)"), 0.5));
    sc.run(200);
    const auto sent = sc.values(sc.client.app, "Video Calling Party.Traffic Sent (bytes/sec)", 0);
    REQUIRE(!sent.empty());
    CHECK(sent[0] == 8);  // the SETUP packet: 64 bits
    const auto recv = sc.values(sc.client.app, "Video Calling Party.Traffic Received (bytes/sec)", 0);
    REQUIRE(!recv.empty());
    CHECK(recv[0] == 64);  // the CONNECT reply: 512 bits
}

TEST_CASE("VCR quality video is segmented into 32 packets per frame", "[media][video]") {
    // acceptance test 29: 253440 bytes = 2027520 bits = 31 x 64000 + 43520
    AppScenario sc(media_options(video_app("vconf", "constant (0.0333)", "constant (253440)"), 0.2));
    sc.run(200);
    const auto bytes = sc.values(sc.client.app, "Video Calling Party.Traffic Sent (bytes/sec)", 0);
    int frames = 0;
    for (double v : bytes)
        if (v == 253440) ++frames;
    REQUIRE(frames >= 1);
    int segments = 0;
    for (double v : sc.values(sc.client.tpal, "DDP.Session Send Rate (packets)"))
        if (v == 1) ++segments;
    // 31 x 64000 + 43520 bits per frame, plus the SETUP and the CLOSE packet
    CHECK(segments == 32 * frames + 2);
}

TEST_CASE("the offered load of a silence-suppressed G.711 call is the duty cycle times 64 kbps",
          "[media][voice][statistics]") {
    // Closed form: with constant talk 0.352 s and silence 0.65 s a spurt sends packets at 10 ms
    // spacing and ends with the first packet sent after the spurt expired, so it carries 37
    // packets over 0.36 s; the cycle is 0.36 + 0.65 = 1.01 s. The packet rate is therefore
    // 37 / 1.01 = 36.63 packets/s and the payload rate 37 x 80 x 8 / 1.01 = 23445 bits/s.
    AppScenario sc(media_options(voice_app("voip", "G.711 (silence)", 1, "constant (0.352)", "constant (0.65)"),
                                 101.0));
    sc.run(300);
    CHECK(sc.net().errors().empty());
    std::vector<double> times;
    for (const auto& s : sc.stat(sc.client.app, "Voice Calling Party.Traffic Sent (bytes/sec)", 0))
        if (s.value > 0) times.push_back(s.time.seconds());
    REQUIRE(times.size() > 3000);
    const double span = times.back() - times.front();
    const double rate = static_cast<double>(times.size() - 1) / span;
    INFO("packet rate " << rate << " over " << span << " s");
    CHECK_THAT(rate, WithinRel(37.0 / 1.01, 0.01));
    CHECK_THAT(rate * 80 * 8, WithinRel(37.0 * 640.0 / 1.01, 0.01));
}
