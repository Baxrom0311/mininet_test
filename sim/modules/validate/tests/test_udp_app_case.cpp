// Case `udp-app-throughput`: the parameters recomputed by hand, the analytic reference file
// checked against them, and the UDP transport bridge the scenario needs tested on its own.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <string>

#include "netlab/validate/case.hpp"
#include "netlab/validate/reference.hpp"
#include "netlab/validate/runner.hpp"
#include "../src/case_udp_app_throughput.hpp"
#include "../src/udp_app_bridge.hpp"

using namespace netlab;
using namespace netlab::validate;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

const ValidationCase& the_case() {
    static const ValidationCase c = udp_app_throughput();
    return c;
}

double param(const char* k) { return param_or(the_case().model.params, k, 0.0); }

}  // namespace

TEST_CASE("udp-app-throughput: the case definition is structurally sound", "[udpapp]") {
    const ValidationCase& c = the_case();
    REQUIRE(c.validate());
    CHECK(c.id == "udp-app-throughput");
    CHECK(c.state == CaseState::Ready);
    CHECK(c.model.builder == "udp-app-throughput");
    CHECK(c.stats.size() == 9);
    CHECK(c.seeds.size() == 10);
    // Every statistic declares a band and a reference-side pattern: without the pattern the
    // capture step has nothing to match and the number can never move past `no-reference`.
    for (const StatTarget& t : c.stats) {
        INFO(t.key.to_string());
        CHECK_FALSE(t.derived);
        CHECK_FALSE(t.opnet_unreachable);
        CHECK_FALSE(t.opnet_pattern.empty());
        CHECK_FALSE(t.comment.empty());
        CHECK((t.band.absolute > 0 || t.band.relative > 0));
    }
    // A probe route is declared, because the eight local statistics are unreachable without one.
    CHECK_FALSE(c.opnet_scenario.empty());
    CHECK_FALSE(c.opnet_probe.empty());
    CHECK_FALSE(c.opnet_record_gstats);
    // MEASURED (sim/docs/validation.md section 12): `-probe` takes a result-set NAME.
    CHECK(c.opnet_probe.find('\\') == std::string::npos);
    CHECK(c.opnet_probe.find('/') == std::string::npos);
    CHECK(c.opnet_probe.find(".pb.m") == std::string::npos);
}

TEST_CASE("udp-app-throughput: the window is off the source's write instants", "[udpapp]") {
    const ValidationCase& c = the_case();
    const double interval = param("frame_interval_s");
    const double start = param("start_s");
    // The rule of sim/docs/validation.md section 8 step 4: a window edge must not coincide with
    // a write instant, and the window length must stay a whole number of intervals so that
    // every sum is exact.
    const double length = c.duration_s - c.warmup_s;
    CHECK_THAT(length, WithinAbs(90.0, 1e-12));
    // A whole number of intervals: tested on the quotient, not with fmod, which answers
    // 0.09999999999999501 for (90, 0.1) and would make the check meaningless either way.
    const double frames = length / interval;
    CHECK_THAT(frames, WithinAbs(900.0, 1e-6));
    CHECK_THAT(frames - std::round(frames), WithinAbs(0.0, 1e-6));
    // Distance from each edge to the nearest write instant, which are at start + k * interval.
    const auto edge_margin = [&](double edge) {
        const double k = (edge - start) / interval;
        const double phase = (k - std::floor(k)) * interval;
        return std::min(phase, interval - phase);
    };
    CHECK(edge_margin(c.warmup_s) > 1e-3);
    CHECK(edge_margin(c.duration_s) > 1e-3);
}

TEST_CASE("udp-app-throughput: every expected number recomputed from the parameters", "[udpapp]") {
    const UdpAppExpect e = udp_app_expectations(the_case().model.params);
    // The frame the application produces, and the three rate statistics it drives.
    CHECK_THAT(e.frame_bytes, WithinAbs(1000.0, 0.0));
    CHECK_THAT(e.frame_interval_s, WithinAbs(0.1, 0.0));
    CHECK_THAT(e.app_bytes_per_s, WithinAbs(10000.0, 1e-9));
    CHECK_THAT(e.app_packets_per_s, WithinAbs(10.0, 1e-12));
    // UDP counts its own 8-byte header: 1008 bytes per datagram.
    CHECK_THAT(e.udp_bytes_per_s, WithinAbs(10080.0, 1e-9));
    CHECK_THAT(e.udp_packets_per_s, WithinAbs(10.0, 1e-12));
    // The frame on the reference's wire: 1000 payload + 8 UDP + 20 IP bytes, then the 208-bit
    // MAC overhead the coax case pinned (the 64-bit preamble included).
    CHECK_THAT(e.wire_bits, WithinAbs(8432.0, 0.0));
    CHECK_THAT(e.wire_bits, WithinAbs((1000.0 + 8 + 20) * 8 + 208, 0.0));
    // One hop: transmission at 100 Mbit/s plus the link's own 100 us.
    CHECK_THAT(e.hop_latency_s, WithinAbs(8432.0 / 1e8 + 1e-4, 1e-18));
    CHECK_THAT(e.hop_latency_s, WithinAbs(1.8432e-4, 1e-18));
    // End to end: two hops plus one forwarding time at the 50000 packets/s router.
    CHECK_THAT(e.e2e_delay_s, WithinAbs(2 * 1.8432e-4 + 2e-5, 1e-18));
    CHECK_THAT(e.e2e_delay_s, WithinAbs(3.8864e-4, 1e-18));
    // The operating point the exactness rests on: one TPAL segment and one IP datagram per frame,
    // and a hop that clears long before the next frame.
    CHECK(e.frame_bytes * 8 <= 64000);
    CHECK(e.frame_bytes + 28 <= 1500);
    CHECK(e.hop_latency_s * 10 < e.frame_interval_s);
}

TEST_CASE("udp-app-throughput: the application definition is the reference scenario's", "[udpapp]") {
    // The review of this case found the one attribute that genuinely did not correspond: our
    // reverse (incoming) frame size was the zero constant while the reference generator writes the
    // same frame_bytes as the forward stream. Nothing in the nine numbers moved, so only a test on
    // the scenario itself can hold this - and it has to hold the MEASURED rule as well: on the
    // reference side a frame size written as the exact text of a zero constant, in EITHER
    // direction, leaves the whole video application undefined, so a scenario with one runs with no
    // traffic and no error (issue A-V1 in sim/docs/apps.md: our own parser has no such rule, which
    // is why ours ran anyway).
    const UdpAppExpect e = udp_app_expectations(the_case().model.params);
    const apps::AppDefinition def = udp_app_video_definition(e);
    CHECK(def.kind == apps::AppKind::Video);
    CHECK_FALSE(def.symbolic_server.empty());
    // Both frame sizes are the same frame_bytes, which is what the reference generator writes.
    CHECK(def.video.outgoing_frame_size == "constant (1000)");
    CHECK(def.video.incoming_frame_size == def.video.outgoing_frame_size);
    // Neither of them may be the zero constant, in any spelling our writer can produce.
    for (const std::string& size : {def.video.incoming_frame_size, def.video.outgoing_frame_size}) {
        INFO(size);
        CHECK(size != "constant (0)");
        CHECK(std::stod(size.substr(size.find('(') + 1)) == e.frame_bytes);
    }
    // The reverse stream is switched off by its INTERARRIVAL and by nothing else: longer than any
    // run this case can be given, so the called party sends one frame at session establishment.
    CHECK(def.video.outgoing_interarrival == "constant (0.10000000000000001)");
    const double reverse =
        std::stod(def.video.incoming_interarrival.substr(def.video.incoming_interarrival.find('(') + 1));
    CHECK(reverse == kUdpAppLongerThanAnyRunS);
    CHECK(reverse > the_case().duration_s * 100);
}

TEST_CASE("udp-app-throughput: the reference-side recipe matches the scenario it describes", "[udpapp]") {
    // `netlab-validate show udp-app-throughput` prints `opnet_note` verbatim, and it is the only
    // description of the reference scenario inside this repository. It went stale once (it still
    // described the zero frame size, an `End of Simulation` duration and a transport both sides
    // set), and following a stale recipe reproduces a run that records nothing. The parts a reader
    // would copy are pinned here against the code that builds our own side.
    const ValidationCase& c = the_case();
    const UdpAppExpect e = udp_app_expectations(c.model.params);
    const apps::AppDefinition def = udp_app_video_definition(e);
    const std::string& note = c.opnet_note;
    REQUIRE_FALSE(note.empty());
    const std::string sizes = "Frame Size Information {Incoming " + def.video.incoming_frame_size +
                              ", Outgoing " + def.video.outgoing_frame_size + "}";
    INFO(note);
    CHECK(note.find(sizes) != std::string::npos);
    // The interarrivals are quoted in the generator's own spelling (`constant (1e+06)` where our
    // writer prints `constant (1000000)`): the same number, written by two different printers, so
    // the note is checked against the text and the value against the value (test above).
    CHECK(note.find("Frame Interarrival Time Information {Incoming constant (1e+06), "
                    "Outgoing constant (0.1)}") != std::string::npos);
    // Both Duration fields are a number longer than any run on both sides, not the symbol.
    CHECK(note.find("Duration fields constant (1e+06)") != std::string::npos);
    CHECK(note.find("Duration End of Simulation") == std::string::npos);
    // The two parameters without which the capture is respectively empty and contaminated.
    CHECK(note.find("Server Address") != std::string::npos);
    CHECK(note.find("IP Dynamic Routing Protocol") != std::string::npos);
    // And the scenario name the note is about is the one the case declares.
    CHECK(c.opnet_scenario == "NLUDP-vconf");
}

TEST_CASE("udp-app-throughput: the delay band is 2 * ulp(duration) and nothing tighter", "[udpapp]") {
    const ValidationCase& c = the_case();
    // Both sides difference two absolute simulation times held as doubles, so a sample carries
    // up to ulp(t) and a window mean up to ulp(duration); see sim/docs/validation.md section 6.
    const double ulp = std::nextafter(c.duration_s, 1e30) - c.duration_s;
    const double bound = 2 * ulp;
    for (const StatTarget& t : c.stats) {
        if (t.unit != "sec") continue;
        INFO(t.key.to_string());
        CHECK(t.band.absolute >= bound);
        // and not a band so wide that it would accept a modelling difference: our own time grid
        // is 1 ps, so anything at or above that must still be refused.
        CHECK(t.band.absolute < 1e-12);
        CHECK(t.band.relative == 0.0);
    }
}

TEST_CASE("udp-app-throughput: the statistic names are the reference's, byte for byte", "[udpapp]") {
    const ValidationCase& c = the_case();
    // The two layers spell their rate statistics differently and the difference is real: the UDP
    // process registers `Packets/Sec` and `Bytes/Sec` with capitals, the application layer
    // `packets/sec` and `bytes/sec` (sim/docs/spec-udp-apps.md section 16). A case that spelled
    // either of them the other way would match nothing in a real export.
    bool saw_udp = false, saw_app = false, saw_session = false;
    for (const StatTarget& t : c.stats) {
        const std::string& n = t.key.name;
        if (n.rfind("UDP.Traffic", 0) == 0) {
            saw_udp = true;
            CHECK((n.find("(Bytes/Sec)") != std::string::npos || n.find("(Packets/Sec)") != std::string::npos));
        }
        if (n.rfind("UDP.Session", 0) == 0) saw_session = true;
        if (n.rfind("Video Conferencing.", 0) == 0) {
            saw_app = true;
            CHECK(n.find("(Bytes/Sec)") == std::string::npos);
            CHECK(n.find("(Packets/Sec)") == std::string::npos);
        }
        // A local pattern must name the module, which is what MEASURED on 2026-12-10 puts in the
        // hierarchical name; the one global statistic carries no node path at all.
        if (t.key.owner == "(global)") {
            CHECK(t.opnet_pattern == t.key.name);
        } else {
            CHECK(t.opnet_pattern.rfind("...", 0) == 0);
            const std::string module = t.key.owner.substr(t.key.owner.find('.') + 1);
            CHECK(t.opnet_pattern.find("." + module + ".") != std::string::npos);
        }
    }
    CHECK(saw_udp);
    CHECK(saw_app);
    CHECK(saw_session);
}

TEST_CASE("udp-app-throughput: the analytic reference matches the recomputed numbers", "[udpapp]") {
    const std::filesystem::path root = NETLAB_VALIDATE_REFERENCE_DIR;
    const std::filesystem::path file = root / "udp-app-throughput" / "analytic.ref";
    if (!std::filesystem::exists(file)) {
        WARN("no analytic.ref for udp-app-throughput yet");
        return;
    }
    auto ref = load_reference(file);
    REQUIRE(ref);
    CHECK(ref->kind == ReferenceKind::Analytic);
    CHECK(ref->case_id == "udp-app-throughput");
    CHECK_FALSE(ref->meta.empty());
    const UdpAppExpect e = udp_app_expectations(the_case().model.params);
    const auto expected = [&](const StatTarget& t) -> double {
        const std::string& n = t.key.name;
        if (n.find("End-to-End Delay") != std::string::npos) return e.e2e_delay_s;
        if (n.find("Session Delay") != std::string::npos) return e.e2e_delay_s;
        if (n.rfind("UDP.Traffic", 0) == 0) return e.udp_bytes_per_s;
        if (n.find("(packets/sec)") != std::string::npos) return e.app_packets_per_s;
        return e.app_bytes_per_s;
    };
    for (const StatTarget& t : the_case().stats) {
        const std::string key = t.key.to_string();
        INFO(key);
        const auto* entry = ref->find(key);
        REQUIRE(entry != nullptr);
        REQUIRE(entry->value.has_value());
        CHECK_THAT(*entry->value, WithinRel(expected(t), 1e-12));
    }
}

TEST_CASE("udp-app-throughput: the captured reference agrees with the closed form", "[udpapp]") {
    // The measured file and the theory are independent of each other: one came out of the
    // reference simulator over ten seeds, the other out of the arithmetic above. Checking them
    // against each other HERE, inside each statistic's own declared band, makes the central claim
    // of this case a build-time fact rather than a line in a report - and it fails loudly if the
    // file is ever re-captured from a scenario that no longer corresponds.
    const std::filesystem::path dir = NETLAB_VALIDATE_REFERENCE_DIR;
    const std::filesystem::path file = dir / "udp-app-throughput" / "opnet.ref";
    REQUIRE(std::filesystem::exists(file));
    auto ref = load_reference(file);
    REQUIRE(ref);
    CHECK(ref->kind == ReferenceKind::Opnet);
    CHECK(ref->case_id == "udp-app-throughput");
    const UdpAppExpect e = udp_app_expectations(the_case().model.params);
    const auto expected = [&](const StatTarget& t) -> double {
        const std::string& n = t.key.name;
        if (n.find("End-to-End Delay") != std::string::npos) return e.e2e_delay_s;
        if (n.find("Session Delay") != std::string::npos) return e.e2e_delay_s;
        if (n.rfind("UDP.Traffic", 0) == 0) return e.udp_bytes_per_s;
        if (n.find("(packets/sec)") != std::string::npos) return e.app_packets_per_s;
        return e.app_bytes_per_s;
    };
    std::size_t exact = 0;
    for (const StatTarget& t : the_case().stats) {
        const std::string key = t.key.to_string();
        INFO(key);
        const auto* entry = ref->find(key);
        REQUIRE(entry != nullptr);
        REQUIRE(entry->value.has_value());
        const double theory = expected(t);
        const double measured = *entry->value;
        // Inside the band the case declares for that statistic, which is the band the comparison
        // uses and which was argued before any of this was captured.
        CHECK(std::fabs(measured - theory) <= t.band.half_width(theory));
        if (measured == theory) ++exact;
        // Deterministic on their side too: one sample per seed, and all of them equal.
        CHECK(entry->samples.size() == the_case().seeds.size());
        for (const auto& [seed, value] : entry->samples) {
            (void)seed;
            CHECK(value == measured);
        }
    }
    // The seven rates are exactly equal as doubles; only the two delays differ at all, and they
    // differ by the double-grid artefact the band was sized for (5.2825e-15 s against 3e-14 s).
    CHECK(exact == 7);

    // And the analytic reference's own provenance sentence has to carry that same count. It said
    // "six" for two commits after the count became seven, and a wrong number in the file that IS
    // the provenance of these numbers is the least recoverable place to put one - so the sentence
    // is checked against the count instead of being trusted.
    const std::filesystem::path afile = dir / "udp-app-throughput" / "analytic.ref";
    REQUIRE(std::filesystem::exists(afile));
    auto analytic = load_reference(afile);
    REQUIRE(analytic);
    static constexpr const char* kWords[] = {"zero",  "one",   "two",   "three", "four", "five",
                                             "six",   "seven", "eight", "nine",  "ten"};
    REQUIRE(exact < std::size(kWords));
    std::size_t claims = 0;
    for (const auto& [key, text] : analytic->meta) {
        const auto at = text.find(" of them exactly as doubles");
        if (at == std::string::npos) continue;
        ++claims;
        INFO(key << ": " << text);
        REQUIRE(at >= std::strlen(kWords[exact]));
        // The word immediately before the phrase is the count, spelled out.
        CHECK(text.compare(at - std::strlen(kWords[exact]), std::strlen(kWords[exact]), kWords[exact]) == 0);
    }
    // Exactly one meta line makes that claim: zero would mean the check silently passes on a file
    // that no longer states the count at all.
    CHECK(claims == 1);
}

// ---- the UDP transport bridge ------------------------------------------------------------------

TEST_CASE("the TPAL address book maps both ways and refuses what it does not hold", "[udpapp]") {
    TpalAddressBook b;
    b.bind("client", "10.0.1.2");
    b.bind("server", "10.0.2.2");
    REQUIRE(b.ip_of("client") != nullptr);
    CHECK(*b.ip_of("client") == "10.0.1.2");
    REQUIRE(b.name_of("10.0.2.2") != nullptr);
    CHECK(*b.name_of("10.0.2.2") == "server");
    CHECK(b.ip_of("router") == nullptr);
    CHECK(b.name_of("10.0.3.1") == nullptr);
    // Rebinding a name moves it; the reverse direction follows.
    b.bind("client", "10.0.9.9");
    CHECK(*b.ip_of("client") == "10.0.9.9");
    REQUIRE(b.name_of("10.0.9.9") != nullptr);
    CHECK(*b.name_of("10.0.9.9") == "client");
}

TEST_CASE("the udp transport names itself udp and claims only its own module", "[udpapp]") {
    auto book = std::make_shared<TpalAddressBook>();
    book->bind("client", "10.0.1.2");
    UdpDelivery t(/*udp_module=*/42, book);
    CHECK(t.protocol() == "udp");
    CHECK(t.owns_input(42));
    CHECK_FALSE(t.owns_input(41));
    CHECK_FALSE(t.owns_input(process::kInvalidObjId));
    // Nothing has happened yet, so every counter is zero: a test that asserted on them after a
    // run would otherwise not be able to tell "never used" from "used and silent".
    CHECK(t.sends() == 0);
    CHECK(t.ports_bound() == 0);
    CHECK(t.unknown_peers() == 0);
}
