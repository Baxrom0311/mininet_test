// The case catalogue: structural rules, the runners it needs, and - most importantly - that the
// checked-in analytic reference numbers really are the closed forms their derivations claim, as
// computed from each case's own parameters.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "netlab/ethernet/constants.hpp"
#include "netlab/ip/types.hpp"
#include "netlab/validate/case.hpp"
#include "netlab/validate/opnet_export.hpp"
#include "netlab/validate/reference.hpp"
#include "netlab/validate/runner.hpp"

using namespace netlab;
using namespace netlab::validate;
using Catch::Matchers::WithinRel;

namespace {

std::filesystem::path reference_root() { return std::filesystem::path(NETLAB_VALIDATE_REFERENCE_DIR); }

// The closed forms, written out here a second time and independently of the data files, so a
// hand-edited reference number cannot silently drift away from its derivation.
std::map<std::string, double> closed_forms(const ValidationCase& c) {
    const Params& p = c.model.params;
    std::map<std::string, double> out;
    if (c.id == "ptp-link-throughput-delay") {
        const double bits = p.at("packet_bits");
        out["l1|point-to-point.throughput (bits/sec) -->|sum-per-time"] = bits / p.at("interval_s");
        out["r1.sink|Traffic Sink.End-to-End Delay (seconds)|mean"] = bits / p.at("link_rate_bps") + p.at("prop_delay_s");
    } else if (c.id == "mm1-queue") {
        const double lambda = p.at("lambda");
        const double size = p.at("mean_size_bits");
        const double mu = p.at("service_rate_bps") / size;
        out["srv.sink|Traffic Sink.End-to-End Delay (seconds)|mean"] = 1.0 / (mu - lambda) + p.at("stream_delay_s");
        out["srv.sink|Traffic Sink.Traffic Received (bits/sec)|sum-per-time"] = lambda * size;
        out["srv.sink|Traffic Sink.Traffic Received (packets/sec)|sum-per-time"] = lambda;
        // Little's law: the mean number in the system is lambda times the mean time spent in it,
        // and the time in the system here includes the 1 ms stream, exactly as the delay reference
        // does. For M/M/1 that is rho/(1-rho) plus lambda * the stream delay.
        out["mm1|Harness.Mean number in system (packets)|time-average"] =
            lambda * (1.0 / (mu - lambda) + p.at("stream_delay_s"));
    } else if (c.id == "eth-coax-bus-csmacd") {
        // Every number recomputed from the case's own parameters, independently of the file.
        const double payload = p.at("payload_bits");
        const double rate = p.at("data_rate_bps");
        const double frame = payload + static_cast<double>(ethernet::kMacHeaderSize);
        out["(global)|Ethcoax.Delay (sec)|mean"] = frame / rate + p.at("tap_delay_s");
        out["s0.mac|Ethcoax.Load (bits/sec)|sum-per-time"] = payload / p.at("interval_s");
        out["s1.mac|Ethcoax.Traffic Received (bits/sec)|sum-per-time"] = payload / p.at("interval_s");
        out["s0.mac|Ethcoax.Transmission Attempts|mean"] = 1.0;
    } else if (c.id == "tcp-transfer") {
        // Only the exact arithmetic. The transfer TIME and the congestion-window trajectory have
        // no closed form, and `no_closed_form()` below says so by name rather than by omission.
        const double total = p.at("file_bytes") + p.at("close_confirm_bytes");
        out["client.tcp|TCP.Traffic Received (bytes)|sum"] = total;
        out["client.tcp|TCP.Traffic Received (bytes/sec)|sum-per-time"] = total / (c.duration_s - c.warmup_s);
        out["server.tcp|TCP.Load (bytes)|sum"] = total;
        // The segment count IS a closed form, and the standalone acknowledgement in it is a
        // consequence of the server's service time rather than a free choice: 0.584 s outlasts
        // the 0.200 s delayed-ACK clock tick, so the request's ACK cannot ride on data.
        const double data_segments = std::ceil(total / p.at("mss_bytes"));
        const double ack_of_request =
            p.at("server_service_s_per_byte") * p.at("file_bytes") > 0.200 ? 1.0 : 0.0;
        out["server.tcp|TCP Connection.Sent Segment Sequence Number [1]|count"] =
            1.0 + ack_of_request + data_segments + 1.0 + 1.0;
    } else if (c.id == "eth-coax-collisions") {
        // ONLY the two offered-load controls have a closed form. The MAC is handed one payload per
        // generator firing and the generator is Poisson with mean `interval`, so the window's sum
        // of `Ethcoax.Load (bits/sec)` has expectation payload x window / interval. The four
        // contention quantities of each segment - the collision count, the carried load, the
        // attempts per frame and the frame delay - have NO closed form for 1-persistent CSMA/CD
        // with a Poisson offered process, and a textbook approximation must not be promoted to a
        // reference here (see sim/validation/cases/eth-coax-collisions.md).
        const double payload = p.at("payload_bits");
        const double window = c.duration_s - c.warmup_s;
        out["a2.mac|Ethcoax.Load (bits/sec)|sum"] = payload * window / p.at("interval_a_s");
        out["b2.mac|Ethcoax.Load (bits/sec)|sum"] = payload * window / p.at("interval_b_s");
    } else if (c.id == "eth-switched-lan") {
        // Every number recomputed from the case's own parameters, independently of the file.
        // Four stations in two pairs on a learning bridge; nothing here is statistical.
        const double payload = p.at("payload_bits");
        const double rate = p.at("data_rate_bps");
        const double interval = p.at("interval_s");
        const double stations = p.at("stations");
        const double frame = payload + static_cast<double>(ethernet::kMacHeaderSize);
        // Store and forward: the frame is transmitted twice, propagates twice, and waits once for
        // the bridge's MAC relay entity.
        out["(global)|Ethernet.Delay (sec)|mean"] =
            2 * frame / rate + 2 * p.at("link_delay_s") + 1.0 / p.at("service_rate_pps");
        // The station MAC is handed a payload; the switch's egress port MAC is handed the frame.
        out["s0.mac|Ethernet.Load (bits/sec)|sum-per-time"] = payload / interval;
        out["s1.mac|Ethernet.Traffic Received (bits/sec)|sum-per-time"] = payload / interval;
        out["sw.mac_1|Ethernet.Load (bits/sec)|sum-per-time"] = frame / interval;
        // One forwarded copy per frame, one flow per station: nothing flooded, nothing lost.
        out["sw.eth_switch|Bridge.Traffic Forwarded (packets/sec)|sum-per-time"] = stations / interval;
        out["sw.eth_switch|Bridge.Traffic Forwarded (bits/sec)|sum-per-time"] = stations * frame / interval;
    } else if (c.id == "ip-forward-chain") {
        // Written out here from the parameters alone, deliberately NOT through
        // ip_forward_chain_closed_form(): if both the file and the test went through the same
        // helper, a mistake in the helper would check out against itself.
        const double routers = p.at("routers");
        const double links = routers + 1.0;
        const double dgram = 8.0 * p.at("payload_bytes") + static_cast<double>(ip::kIpv4HeaderBits);
        // What a PPP interface puts on the wire is the datagram plus one 56-bit PPP header, on
        // both sides: MEASURED as 4 * 56 bits = 224 us of the reference's end-to-end delay.
        const double frame = dgram + static_cast<double>(ip::kPppHeaderBits);
        const double hop = p.at("prop_delay_s") + frame / p.at("link_rate_bps");
        const double service = 1.0 / p.at("forwarding_rate_pps");
        const double interval = p.at("interval_s");
        out["(global)|IP.Number of Hops|mean"] = routers + 1.0;
        out["h2.traf_gen|IP Traffic Generator.Delay (secs)|mean"] = links * hop + routers * service;
        out["h2.traf_gen|IP Traffic Generator.Traffic Received (bits/sec)|sum-per-time"] =
            8.0 * p.at("payload_bytes") / interval;
        out["h2.traf_gen|IP Traffic Generator.Traffic Received (packets/sec)|sum-per-time"] = 1.0 / interval;
        out["r2.ip|IP.Processing Delay (sec)|mean"] = service;
        out["r2.ip|IP.Traffic Received (packets/sec)|sum-per-time"] = 1.0 / interval;
        out["r2.ip|IP.Traffic Sent (packets/sec)|sum-per-time"] = 1.0 / interval;
    } else if (c.id == "udp-app-throughput") {
        // One application frame becomes one UDP datagram, one IP datagram and one wire frame, so
        // every number here is a function of the frame geometry and the interval alone.
        const double bytes = p.at("frame_bytes");
        const double interval = p.at("frame_interval_s");
        const double wire_bits = (bytes + p.at("udp_header_bytes") + p.at("ip_header_bytes")) * 8.0 +
                                 p.at("mac_overhead_bits");
        const double hop = wire_bits / p.at("link_rate_bps") + p.at("link_delay_s");
        const double e2e = 2.0 * hop + 1.0 / p.at("router_forward_pps");
        out["(global)|Video Conferencing.Packet End-to-End Delay (sec)|mean"] = e2e;
        out["server.tpal|UDP.Session Delay (sec)|mean"] = e2e;
        out["server.application|Video Conferencing.Traffic Received (bytes/sec)|sum-per-time"] = bytes / interval;
        out["server.application|Video Conferencing.Traffic Received (packets/sec)|sum-per-time"] = 1.0 / interval;
        out["client.application|Video Conferencing.Traffic Sent (bytes/sec)|sum-per-time"] = bytes / interval;
        out["client.application|Video Conferencing.Traffic Sent (packets/sec)|sum-per-time"] = 1.0 / interval;
        out["client.udp|UDP.Traffic Sent (Bytes/Sec)|sum-per-time"] = (bytes + p.at("udp_header_bytes")) / interval;
        out["server.udp|UDP.Traffic Received (Bytes/Sec)|sum-per-time"] = (bytes + p.at("udp_header_bytes")) / interval;
        out["client.tpal|UDP.Session Send Rate (bytes/sec)|sum-per-time"] = bytes / interval;
    } else if (c.id == "aloha-bus-collisions") {
        const double g = p.at("offered_load_g");
        const double tx = p.at("packet_bits") / p.at("data_rate_bps");
        out["mon.rx.channel [0]|bus receiver.throughput (packets/sec)|sum-per-time"] = g * std::exp(-2.0 * g) / tx;
        out["mon.rx.channel [0]|bus receiver.packet loss ratio|mean"] = 1.0 - std::exp(-2.0 * g);
    }
    return out;
}

// The statistics of a case that deliberately have NO closed form, with the reason. A case may
// not simply omit one: the test below checks that the analytic file covers every statistic
// except exactly these, so a statistic that quietly lost its reference number is a failure.
std::map<std::string, std::string> no_closed_form(const ValidationCase& c) {
    if (c.id == "eth-coax-collisions") {
        // Eight of its ten: the two offered loads are the only closed forms in the case, and the
        // four contention quantities of each segment have none for 1-persistent CSMA/CD with a
        // Poisson offered process. The textbook channel efficiencies 1/(1 + 5a) and 1/(1 + 2ae)
        // are approximations to the SATURATION throughput, which is a different quantity, so none
        // of these may be given a value - they rest on the reference simulator alone, and their
        // invariants (a delay floor of frame_time + one tap spacing, attempts >= 1, every one of
        // the three larger on the loaded segment) are checked arithmetically instead.
        std::map<std::string, std::string> out;
        for (const char* seg : {"a2.mac", "b2.mac"}) {
            const std::string s(seg);
            out[s + "|Ethcoax.Traffic Received (bits/sec)|sum"] =
                "the carried load would equal the offered load only if nothing were ever "
                "discarded, and the captured attempts statistic reaches the 16-attempt limit at "
                "the loaded point, so that equality is a bound and not a closed form";
            out[s + "|Ethcoax.Collision Count|sum"] =
                "the number of collisions a station takes part in under 1-persistent CSMA/CD with "
                "a Poisson offered process; this is the quantity the case exists to compare, and "
                "no closed form produces it";
            out[s + "|Ethcoax.Transmission Attempts|mean"] =
                "the attempts a frame costs follow from the backoff draws of every station on the "
                "segment; above 1 here, exactly 1 in the collision-free sibling case";
            out[s + "|Ethcoax.Delay (sec)|mean"] =
                "the local frame delay contains the queueing, the deference and every backoff, so "
                "only its floor (frame time + one tap spacing) is derivable";
        }
        return out;
    }
    if (c.id != "tcp-transfer") return {};
    return {
        {"client.app|Harness.Transfer Response Time (sec)|mean",
         "the time a TCP transfer takes is the outcome of slow start, the delayed-ACK grid and a "
         "growing bottleneck queue; analytic.ref carries a two-sided bound instead"},
        {"(global)|TCP.Delay (sec)|max",
         "the TCP-level duration of the transfer, for the same reason; analytic.ref carries a "
         "two-sided bound derived from the serialisation floor and the slow-start ramp"},
        {"server.tcp|TCP Connection.Congestion Window Size (bytes) [1]|max",
         "the peak congestion window depends on exactly when every acknowledgement arrived, so no "
         "closed form produces it; it is compared against the reference simulator alone"},
        {"server.tcp|TCP Connection.Sent Segment Sequence Number [1]|max",
         "the highest sequence number the server sent is its initial sequence number plus the "
         "584008 bytes plus the SYN; the sum is exact but the initial sequence number is the "
         "model's 250 kHz sequence clock sampled at the instant the connection is created, which "
         "this case's parameters do not fix - the exact part, max - min = 584009, is checked "
         "below against the capture"},
    };
}

ValidationCase minimal() {
    ValidationCase c;
    c.id = "demo";
    c.title = "demo";
    c.model.builder = "ptp-link";
    c.seeds = {1, 2};
    c.duration_s = 10;
    c.warmup_s = 1;
    StatTarget t;
    t.key = StatKey{"o", "n", Reduction::Mean};
    t.band = EquivalenceBand{.relative = 0.01};
    c.stats = {t};
    return c;
}

}  // namespace

TEST_CASE("the catalogue holds the expected cases and every one of them is well formed", "[validate][cases]") {
    const CaseCatalogue cat = builtin_cases();
    std::vector<std::string> ids;
    for (const auto& c : cat.all()) ids.push_back(c.id);
    CHECK(ids == std::vector<std::string>{"aloha-bus-collisions", "eth-coax-bus-csmacd", "eth-coax-collisions",
                                          "eth-switched-lan", "ip-forward-chain", "mm1-queue",
                                          "ptp-link-throughput-delay", "tcp-transfer", "udp-app-throughput"});
    std::size_t ready = 0, pending = 0;
    for (const auto& c : cat.all()) {
        INFO(c.id);
        REQUIRE(c.validate().has_value());
        CHECK_FALSE(c.title.empty());
        CHECK_FALSE(c.description.empty());
        CHECK_FALSE(c.stats.empty());
        for (const auto& t : c.stats) {
            INFO(t.key.to_string());
            CHECK_FALSE(t.title.empty());
            CHECK_FALSE(t.unit.empty());
            CHECK(t.band.declared());
            // Every statistic must name its counterpart on the reference side, otherwise the
            // OPNET capture cannot be reproduced later - unless it is a number the harness derives
            // from several statistics, which has no single counterpart and must say so.
            // Every statistic must either name its counterpart on the reference side or say why it
            // has none: it is a number the harness derives from several statistics, or the
            // reference simulator does not register it at all.
            if (t.derived || t.opnet_unreachable) {
                CHECK_FALSE(t.comment.empty());
                CHECK(t.opnet_pattern.empty());
            } else {
                CHECK_FALSE(t.opnet_pattern.empty());
            }
        }
        if (c.state == CaseState::Pending) {
            ++pending;
            CHECK_FALSE(c.blocked_by.empty());
            // A pending case exists precisely so that the work it needs is written down.
            CHECK(c.description.find("Enable by") != std::string::npos);
        } else {
            ++ready;
            CHECK(c.seeds.size() >= 3);
            CHECK(c.duration_s > c.warmup_s);
            CHECK_FALSE(c.opnet_note.empty());
        }
    }
    CHECK(ready == 9);
    // Every shipped case is ready as of this integration: the last pending one
    // (`ip-forward-chain`) acquired its runner and its reference numbers. The pending branch above
    // is kept, because the next case to be written starts there.
    CHECK(pending == 0);
    CHECK(cat.find("no-such-case") == nullptr);
}

TEST_CASE("every ready case has a runner, every pending case names the module it waits for",
          "[validate][cases]") {
    const CaseCatalogue cat = builtin_cases();
    const RunnerRegistry runners = builtin_runners();
    for (const auto& c : cat.all()) {
        INFO(c.id);
        if (c.state == CaseState::Ready) {
            REQUIRE(c.model.kind == ModelKind::Builtin);
            CHECK(runners.find(c.model.builder) != nullptr);
        } else {
            // A pending case deliberately names a runner that does not exist yet.
            CHECK(runners.find(c.model.builder) == nullptr);
            CHECK(c.blocked_by.find("module") != std::string::npos);
        }
    }
    CHECK(runners.names() ==
          std::vector<std::string>{"aloha-bus", "eth-coax-bus", "eth-coax-collisions", "eth-switched-lan",
                                   "ip-forward-chain", "mm1-queue", "nlm", "ptp-link", "tcp-transfer",
                                   "udp-app-throughput"});
}

TEST_CASE("the checked-in analytic numbers are the closed forms of the case parameters",
          "[validate][cases]") {
    const CaseCatalogue cat = builtin_cases();
    std::size_t checked = 0;
    for (const auto& c : cat.all()) {
        const auto expected = closed_forms(c);
        if (expected.empty()) {
            CHECK(c.state == CaseState::Pending);
            continue;
        }
        auto bundle = load_reference_bundle(reference_root(), c.id);
        REQUIRE(bundle.has_value());
        REQUIRE(bundle->analytic.has_value());
        const auto unprovable = no_closed_form(c);
        CHECK(expected.size() + unprovable.size() == c.stats.size());
        // The file has to declare the same set, in its `meta no-closed-form` line: this test and
        // the file are written independently on purpose, so if they disagree one of them is wrong.
        const std::string declared = bundle->analytic->meta_value("no-closed-form");
        CHECK(std::count(declared.begin(), declared.end(), '"') ==
              2 * static_cast<long>(unprovable.size()));
        for (const auto& [key, why] : unprovable) {
            INFO(c.id << " / " << key << ": " << why);
            CHECK(declared.find('"' + key + '"') != std::string::npos);
            // Declared as a statistic of the case, and deliberately without an analytic value:
            // an invented number here would be a closed form that is not one.
            CHECK(c.find_stat(key) != nullptr);
            const ReferenceEntry* e = bundle->analytic->find(key);
            CHECK((e == nullptr || !e->value.has_value()));
        }
        for (const auto& [key, value] : expected) {
            INFO(c.id << " / " << key);
            const ReferenceEntry* e = bundle->analytic->find(key);
            REQUIRE(e != nullptr);
            REQUIRE(e->value.has_value());
            CHECK_THAT(*e->value, WithinRel(value, 1e-14));
            ++checked;
        }
    }
    CHECK(checked == 40);  // 12 + tcp-transfer 4 + eth-coax-collisions 2 + eth-switched-lan 6
                           // + ip-forward-chain 7 + udp-app-throughput 9
}

TEST_CASE("the coax case's captured reference is paired with our seeds and exact",
          "[validate][cases][opnet]") {
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase* c = cat.find("eth-coax-bus-csmacd");
    REQUIRE(c != nullptr);

    // This is the first case whose reference numbers come from the reference simulator instead of
    // from a closed form, and the capture route is part of the claim rather than an implementation
    // detail: one run per seed of the case's OWN seed list, recorded through a probe file - the
    // only route that reaches a statistic the reference registers locally.
    CHECK(c->opnet_scenario == "NETLAB-ethcoax4");
    CHECK(c->opnet_probe == "NETLAB-ethcoax4");
    CHECK_FALSE(c->opnet_record_gstats);
    for (const auto& t : c->stats) {
        INFO(t.key.to_string());
        // MEASURED: a local statistic is named <subnet>.<node>.<module>.<group>.<statistic> when
        // the probe names a module, so a pattern for a local statistic has to carry the module.
        // Dropping it is the one mistake that makes a pattern match nothing, and a pattern that
        // matches nothing is where a silent zero would come from.
        if (t.opnet_pattern.rfind("...", 0) == 0)
            CHECK(t.opnet_pattern.find(".mac.Ethcoax.") != std::string::npos);
        else
            CHECK(t.opnet_pattern == "Ethcoax.Delay (sec)");
    }

    // The delay band is sized from the ARITHMETIC and not from the margin the capture happened to
    // leave: both sides form the frame delay as the difference of two absolute simulation times
    // held as doubles, so one sample carries up to ulp(t) of rounding error and the difference of
    // the two window means at most 2 * ulp(duration_s). Pinned here because the bound grows with
    // the run: a case that is later lengthened must not keep a band derived for a shorter one.
    // See sim/docs/validation.md section 6, "Where the 6.9e-16 s comes from".
    {
        const StatTarget* delay = c->find_stat("(global)|Ethcoax.Delay (sec)|mean");
        REQUIRE(delay != nullptr);
        const double ulp_t =
            std::nextafter(c->duration_s, std::numeric_limits<double>::infinity()) - c->duration_s;
        CHECK(ulp_t > 0);
        CHECK(delay->band.absolute >= 2 * ulp_t);
        // No relative term: the noise is ulp(TIME) and has nothing to do with the size of the
        // delay, so a relative band would be the wrong shape even where it is numerically inert.
        CHECK(delay->band.relative == 0.0);
        // ... and it still refuses a difference our own picosecond time grid could represent.
        CHECK(delay->band.absolute < 1e-12);
    }

    auto bundle = load_reference_bundle(reference_root(), c->id);
    REQUIRE(bundle.has_value());
    // The captured file is the evidence this case now rests on: if it is renamed, deleted or
    // emptied the case silently falls back to its analytic reference, which is exactly the
    // regression this check exists for.
    REQUIRE(bundle->opnet.has_value());
    CHECK(bundle->opnet->kind == ReferenceKind::Opnet);

    const auto forms = closed_forms(*c);
    REQUIRE(forms.size() == c->stats.size());
    for (const auto& t : c->stats) {
        const std::string key = t.key.to_string();
        INFO(key);
        const ReferenceEntry* e = bundle->opnet->find(key);
        REQUIRE(e != nullptr);
        // Paired replications: one reference run per seed of ours, the same seeds in the same
        // order. Unpaired samples would still compare, but the claim would be weaker than it
        // reads.
        std::vector<std::uint64_t> seeds;
        for (const auto& [seed, v] : e->samples) seeds.push_back(seed);
        CHECK(seeds == c->seeds);
        // Every captured replication is inside the case's own equivalence band of the number the
        // case derives from its parameters. This is the 1:1 claim for this operating point, and
        // it is checked per seed rather than on the mean so that a single disagreeing run cannot
        // be averaged away.
        const double expect = forms.at(key);
        const double tol = t.band.half_width(expect);
        REQUIRE(tol > 0);
        for (const auto& [seed, v] : e->samples) {
            INFO("seed " << seed << ": reference " << v << " vs closed form " << expect);
            CHECK(std::abs(v - expect) <= tol);
        }
    }
}

TEST_CASE("the tcp-transfer case's arithmetic and its bands come from its own parameters",
          "[validate][cases][tcp]") {
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase* c = cat.find("tcp-transfer");
    REQUIRE(c != nullptr);
    const Params& p = c->model.params;

    // ---- the divisibility invariants the two scenario builders both enforce ----
    // The file has to be a whole number of maximum-sized segments AND of application packets, or
    // the segment count and the application-packet count below stop being exact. The runner
    // refuses a parameter set that breaks either, and so does the reference-side EMA program; this
    // pins the parameters themselves, which is where such an edit would start.
    const double file = p.at("file_bytes");
    const double mss = p.at("mss_bytes");
    const double seg = p.at("app_segment_bytes");
    CHECK(std::fmod(file, mss) == 0.0);
    CHECK(std::fmod(file, seg) == 0.0);
    CHECK(file / seg == 73.0);
    CHECK(file / mss == 400.0);

    // ---- the byte stream ----
    // 584000 bytes of file plus the 8-byte end marker their server sends after the response
    // (spec-udp-apps.md section 7: a 64-bit CLOSE_CONFIRM packet). That marker is the reason the
    // compared total is 584008 and the reason the server sends 401 data segments, not 400.
    const double total = file + p.at("close_confirm_bytes");
    CHECK(total == 584008.0);
    const double data_segments = std::ceil(total / mss);
    CHECK(data_segments == 401.0);
    // One SYN-ACK, one STANDALONE acknowledgement of the request, the data segments, one FIN
    // (separate, because Send FIN with Data is Disabled) and one pure ACK of the client's FIN.
    // The standalone acknowledgement is not a free choice: the server's service time outlasts the
    // 0.200 s delayed-ACK clock tick, so the ACK is forced out before the first data segment
    // exists. MEASURED at t = 1.2 s exactly, on the absolute 0.2 s grid, on both sides.
    const double service_s = p.at("server_service_s_per_byte") * file;
    CHECK(service_s == 0.584);
    CHECK(service_s > 0.200);
    // Every parameter the runner turns into a SimTime has to be non-negative, and the runner
    // refuses the run if one is not; this pins the declared values so an edit cannot sneak a
    // negative service time or propagation delay past it.
    CHECK(p.at("server_service_s_per_byte") >= 0.0);
    CHECK(p.at("prop_delay_s") >= 0.0);
    CHECK(1.0 + 1.0 + data_segments + 1.0 + 1.0 == 405.0);
    // The application packets the client's TCP delivers: 73 of the file plus the marker.
    CHECK(file / seg + 1.0 == 74.0);

    // ---- the window ----
    // Both edges must sit in silence: nothing is written before the transfer starts, and the
    // transfer is over long before the run ends. A window edge on a write instant is the one place
    // where a few picoseconds of the reference simulator's clock drift decide a whole sample
    // (sim/docs/validation.md section 6, "The window edge").
    CHECK(c->warmup_s < p.at("start_s"));
    CHECK(c->duration_s > c->warmup_s);

    // ---- the wire geometry ----
    // Every segment on the wire is payload + 47 bytes: 20 of TCP header, 20 of IP header and 7 of
    // PPP framing. The 7 are MEASURED on the reference side (a SYN's one-way delay of 25.408 ms on
    // this link is a 51-byte frame; a full data segment's 37.056 ms is a 1507-byte one) and
    // confirmed by the installation's own IPC_PPP_HEADER_SIZE_BITS = 56.
    const double overhead = 20.0 + p.at("ip_header_bytes") + p.at("link_header_bytes");
    CHECK(overhead == 47.0);
    const double wire_bytes = total + data_segments * overhead;
    CHECK(wire_bytes == 602855.0);
    const double serialisation = wire_bytes * 8.0 / p.at("link_rate_bps");
    CHECK_THAT(serialisation, WithinRel(4.82284, 1e-12));
    // At 1 Mbit/s every frame of this case is a whole number of picoseconds, which is why the rate
    // is not the shipped scenario's DS1: 1 bit = 1e6 ps, so a 1507-byte frame is exactly 12.056 ms.
    CHECK(1e12 / p.at("link_rate_bps") == 1000000.0);
    CHECK(std::fmod((mss + overhead) * 8.0 * (1e12 / p.at("link_rate_bps")), 1.0) == 0.0);

    // ---- the bound on the TCP-LEVEL duration of the transfer ----
    // Lower: the serialisation floor plus one propagation, because the last bit still has to fly.
    const double tcp_lower = serialisation + p.at("prop_delay_s");
    CHECK_THAT(tcp_lower, WithinRel(4.84784, 1e-12));
    // Upper: the idle wire slow start leaves. The sender starts at 2*MSS and gains one MSS per
    // acknowledgement, and it is acknowledgement-limited only while the window is below the pipe.
    const double rtt_min =
        2.0 * p.at("prop_delay_s") + (mss + overhead) * 8.0 / p.at("link_rate_bps") + overhead * 8.0 / p.at("link_rate_bps");
    CHECK_THAT(rtt_min, WithinRel(0.062432, 1e-12));
    const double pipe_bytes = p.at("link_rate_bps") * rtt_min / 8.0;
    CHECK_THAT(pipe_bytes, WithinRel(7804.0, 1e-12));
    const double ramp_acks = std::ceil((pipe_bytes - 2.0 * mss) / mss);
    CHECK(ramp_acks == 4.0);
    const double tcp_upper = tcp_lower + ramp_acks * rtt_min;
    CHECK_THAT(tcp_upper, WithinRel(5.097568, 1e-12));

    // ---- the bound on the RESPONSE time, three exact terms around the same bound ----
    // Before the transfer: the handshake, the request, and the server's service time.
    const double syn_bytes = 24.0 + p.at("ip_header_bytes") + p.at("link_header_bytes");
    const double bit_s = 8.0 / p.at("link_rate_bps");
    const double pre = syn_bytes * bit_s + p.at("prop_delay_s")          // SYN
                       + syn_bytes * bit_s + p.at("prop_delay_s")        // SYN-ACK
                       + overhead * bit_s                                 // the client's ACK
                       + (p.at("request_bytes") + overhead) * bit_s + p.at("prop_delay_s")
                       + service_s;
    CHECK_THAT(pre, WithinRel(0.664664, 1e-12));
    // After it: the server's FIN, the client's FIN and the server's ACK of it.
    const double close_exact = 3.0 * overhead * bit_s + 2.0 * p.at("prop_delay_s");
    CHECK_THAT(close_exact, WithinRel(0.051128, 1e-12));
    // The bound gives the close 0.05 s at least and four round trips at most, so that it does not
    // assume the close sequence it is meant to test.
    const double resp_lower = pre + tcp_lower + 0.05;
    const double resp_upper = pre + tcp_upper + 4.0 * 2.0 * p.at("prop_delay_s");
    CHECK_THAT(resp_lower, WithinRel(5.562504, 1e-12));
    CHECK_THAT(resp_upper, WithinRel(5.962232, 1e-12));

    // ---- and the CAPTURED numbers have to lie inside both bounds ----
    // This is the whole point of a bound where there is no closed form: it is a check the
    // reference numbers themselves have to pass, so a capture of the wrong scenario is caught
    // here rather than believed.
    auto bundle = load_reference_bundle(reference_root(), c->id);
    REQUIRE(bundle.has_value());
    if (bundle->opnet) {
        const ReferenceEntry* d = bundle->opnet->find("(global)|TCP.Delay (sec)|max");
        REQUIRE(d != nullptr);
        REQUIRE(d->value.has_value());
        CHECK(*d->value > tcp_lower);
        CHECK(*d->value < tcp_upper);
        const ReferenceEntry* r = bundle->opnet->find("client.app|Harness.Transfer Response Time (sec)|mean");
        REQUIRE(r != nullptr);
        REQUIRE(r->value.has_value());
        CHECK(*r->value > resp_lower);
        CHECK(*r->value < resp_upper);
        // The highest sequence number the server put on the wire. Its absolute value is not a
        // closed form (the initial sequence number is the 250 kHz sequence clock at the instant
        // the connection is created), but its distance from the lowest sample IS: the 584008
        // bytes of the stream plus one for the SYN, and NOT one more for the FIN - the segment
        // that acknowledges the client's FIN repeats the FIN's own sequence number instead of
        // advancing past it (issue 16 of sim/docs/tcp.md). 256351 is the MEASURED initial
        // sequence number, identical on both sides; this check is what would catch a capture of
        // a scenario whose stream is not 584008 bytes long.
        const ReferenceEntry* hi =
            bundle->opnet->find("server.tcp|TCP Connection.Sent Segment Sequence Number [1]|max");
        REQUIRE(hi != nullptr);
        REQUIRE(hi->value.has_value());
        CHECK(*hi->value == 840360.0);
        CHECK(*hi->value - 256351.0 == total + 1.0);
        // The response time is the TCP-level duration with the two exact terms around it, which
        // is a stronger statement than either bound: it says the difference between the two
        // compared times is the handshake, the service time and the close, and nothing else.
        CHECK_THAT(*r->value - *d->value, WithinRel(pre + close_exact, 1e-3));
    }

    // ---- the bands ----
    for (const auto& t : c->stats) {
        INFO(t.key.to_string());
        CHECK(t.band.declared());
        if (t.key.name.find("(bytes)") != std::string::npos && t.key.reduction == Reduction::Sum) {
            // A whole-byte count on both sides: half a byte refuses a one-byte difference and
            // accepts nothing else. A relative term here would be the wrong shape.
            CHECK(t.band.absolute == 0.5);
            CHECK(t.band.relative == 0.0);
        }
    }
    // A count of segments and a window measured in bytes are whole numbers on both sides, so
    // half of one is the only sensible band for either. A TIME is not, and is checked below.
    for (const auto& t : c->stats) {
        INFO(t.key.to_string());
        if (t.key.reduction == Reduction::Count || (t.key.reduction == Reduction::Max && t.unit == "bytes")) {
            CHECK(t.band.absolute == 0.5);
            CHECK(t.band.relative == 0.0);
        }
    }
    const double one_segment_s = (mss + overhead) * 8.0 / p.at("link_rate_bps");
    CHECK_THAT(one_segment_s, WithinRel(0.012056, 1e-12));
    {
        // The TCP-level duration's band is the two sides' TIME arithmetic and nothing else: ours
        // are exact integer picoseconds, theirs are doubles on a double clock whose absolute
        // times accumulate at most `events * ulp(duration)` of drift over the run. It must sit
        // above our own clock's resolution and far below a modelling difference.
        const StatTarget* dur = c->find_stat("(global)|TCP.Delay (sec)|max");
        REQUIRE(dur != nullptr);
        const double ulp_of_duration = std::nextafter(c->duration_s, 1e9) - c->duration_s;
        const double drift = 8546.0 * ulp_of_duration;  // their own run's event count
        CHECK(dur->band.absolute > drift);
        CHECK(dur->band.absolute > 1e-12);                 // above our picosecond grid
        CHECK(dur->band.absolute < one_segment_s / 1e6);   // six orders below a modelling difference
        CHECK(dur->band.relative == 0.0);
    }
    {
        const StatTarget* resp = c->find_stat("client.app|Harness.Transfer Response Time (sec)|mean");
        REQUIRE(resp != nullptr);
        // This band is NOT the arithmetic: it is sized from the one measured non-correspondence
        // the case cannot remove - their generic server's ~1.0887e-6 s service overhead, which is
        // a draw of their generator and which our side deliberately does not reproduce. The band
        // has to cover it with room and still be far below a modelling difference, and it has to
        // be far LOOSER than the band on the quantity that is free of it.
        // MEASURED over the ten captured runs as their response time minus ours, see analytic.ref
        // `meta server-service`: mean 9.998711e-7 s, largest draw 1.174502e-6 s (seed 41001).
        // An earlier version of this check used 1.0887e-6 s, which is seed 1's draw.
        const double service_overhead_s = 9.998711e-7;
        const double largest_overhead_s = 1.174502e-6;
        CHECK(resp->band.absolute > 10.0 * service_overhead_s);
        CHECK(resp->band.absolute > 8.0 * largest_overhead_s);
        CHECK(resp->band.absolute > 5.0 * service_overhead_s);
        CHECK(resp->band.absolute < one_segment_s / 10.0);
        CHECK(resp->band.relative == 0.0);
        const StatTarget* dur = c->find_stat("(global)|TCP.Delay (sec)|max");
        REQUIRE(dur != nullptr);
        CHECK(resp->band.absolute > 1000.0 * dur->band.absolute);
    }

    // ---- the reference side is named, and named as a name and not a path ----
    CHECK(c->opnet_scenario == "NLTCP-xfer");
    CHECK(c->opnet_probe == "NLTCP-xfer");
    CHECK_FALSE(c->opnet_record_gstats);  // the probe route: the local statistics need it
    CHECK(c->opnet_probe.find('\\') == std::string::npos);
    CHECK(c->opnet_probe.find('/') == std::string::npos);
    CHECK(c->opnet_probe.find(".pb.m") == std::string::npos);
    // The pattern rules for THIS case, every one of them measured on 2026-12-10 against the
    // captured container, and two of them the opposite of what the coax case established:
    //
    //  * these TCP statistics' hierarchical names have FOUR parts,
    //    <subnet>.<node>.<group>.<statistic>, with NO module component, even though every probe
    //    in the list names a module. A pattern that names the module matches nothing. (The coax
    //    MAC statistics DO carry it - so "does a probe-collected local statistic carry its
    //    module?" is a property of the statistic, not of the probe, and a pattern is worth one
    //    conversion to settle rather than an argument.)
    //  * a trailing "*" exports nothing, exactly like the comma-separated and doubly-elided
    //    forms, so a name that carries an annotation suffix has to carry it IN the pattern.
    //  * a global statistic keeps its bare <group>.<statistic> with no elision at all.
    for (const auto& t : c->stats) {
        INFO(t.key.to_string());
        CHECK(t.opnet_pattern.find('*') == std::string::npos);
        if (t.key.owner == "(global)") {
            // No node path and no leading "...": the name is already whole.
            CHECK(t.opnet_pattern == t.key.name);
            continue;
        }
        REQUIRE(t.opnet_pattern.rfind("...", 0) == 0);
        // leading "..." only: a pattern with both a leading and a trailing "..." exports nothing
        // at all and says nothing about it (sim/docs/validation.md section 13).
        CHECK(t.opnet_pattern.substr(3).find("...") == std::string::npos);
        const std::string node = t.key.owner.substr(0, t.key.owner.find('.'));
        const std::string module = t.key.owner.substr(t.key.owner.find('.') + 1);
        CHECK(t.opnet_pattern.find("..." + node + ".") == 0);
        // and NOT the module, which is the mistake that costs a whole empty capture.
        CHECK(t.opnet_pattern.find("." + module + ".") == std::string::npos);
    }
}

TEST_CASE("the switched-LAN case's captured reference is paired with our seeds and exact",
          "[validate][cases][opnet]") {
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase* c = cat.find("eth-switched-lan");
    REQUIRE(c != nullptr);

    // The capture route is part of the claim: one run per seed of the case's OWN seed list,
    // recorded through a probe list of the same base name as the scenario, because five of the
    // six compared statistics are ones the reference registers LOCALLY and `-record_gstats TRUE`
    // never reaches those.
    CHECK(c->opnet_scenario == "NLSW-lan4");
    CHECK(c->opnet_probe == "NLSW-lan4");
    CHECK_FALSE(c->opnet_record_gstats);
    for (const auto& t : c->stats) {
        INFO(t.key.to_string());
        // MEASURED: a local statistic is named <subnet>.<node>.<module>.<group>.<statistic> when
        // the probe names a module, so a pattern for a local statistic has to carry the module -
        // the station MAC (`mac`), a switch port MAC (`mac_<i>`) or the bridge's dispatch module
        // (`eth_switch`, which owns the relay's statistics because the relay is a child process
        // of it). Dropping the module is the one mistake that makes a pattern match nothing.
        if (t.opnet_pattern.rfind("...", 0) == 0)
            CHECK((t.opnet_pattern.find(".mac.Ethernet.") != std::string::npos ||
                   t.opnet_pattern.find(".mac_1.Ethernet.") != std::string::npos ||
                   t.opnet_pattern.find(".eth_switch.Bridge.") != std::string::npos));
        else
            CHECK(t.opnet_pattern == "Ethernet.Delay (sec)");
    }

    // The delay band is sized from the ARITHMETIC of the two sides and not from the margin this
    // capture happened to leave: both form the frame delay as the difference of two absolute
    // simulation times held as doubles, so one sample carries up to ulp(t) and the difference of
    // the two window means at most 2 * ulp(duration_s). Pinned here because the bound grows with
    // the run length. See sim/docs/validation.md section 6.
    {
        const StatTarget* delay = c->find_stat("(global)|Ethernet.Delay (sec)|mean");
        REQUIRE(delay != nullptr);
        const double ulp_t =
            std::nextafter(c->duration_s, std::numeric_limits<double>::infinity()) - c->duration_s;
        CHECK(ulp_t > 0);
        CHECK(delay->band.absolute >= 2 * ulp_t);
        CHECK(delay->band.relative == 0.0);
        CHECK(delay->band.absolute < 1e-12);  // still refuses a difference our picosecond grid can hold
    }

    auto bundle = load_reference_bundle(reference_root(), c->id);
    REQUIRE(bundle.has_value());
    // The captured file is the evidence this case rests on: renamed, deleted or emptied, the case
    // silently falls back to its analytic reference, which is exactly the regression this guards.
    REQUIRE(bundle->opnet.has_value());
    CHECK(bundle->opnet->kind == ReferenceKind::Opnet);

    const auto forms = closed_forms(*c);
    REQUIRE(forms.size() == c->stats.size());
    for (const auto& t : c->stats) {
        const std::string key = t.key.to_string();
        INFO(key);
        const ReferenceEntry* e = bundle->opnet->find(key);
        REQUIRE(e != nullptr);
        // Paired replications: one reference run per seed of ours, the same seeds in the same
        // order.
        std::vector<std::uint64_t> seeds;
        for (const auto& [seed, v] : e->samples) seeds.push_back(seed);
        CHECK(seeds == c->seeds);
        // Every captured replication is inside the case's own band of the number the case derives
        // from its parameters - per seed rather than on the mean, so one disagreeing run cannot be
        // averaged away.
        const double expect = forms.at(key);
        const double tol = t.band.half_width(expect);
        REQUIRE(tol > 0);
        for (const auto& [seed, v] : e->samples) {
            INFO("seed " << seed << ": reference " << v << " vs closed form " << expect);
            CHECK(std::abs(v - expect) <= tol);
        }
    }

    // The seed is INERT in this scenario, and that is a measurement rather than a hope: the ten
    // staging exports are byte-identical below their provenance header, so the file carries one
    // distinct observation reproduced ten times and not ten independent replications. What that
    // looks like here is zero spread on every statistic. Pinned, in both directions:
    //
    //   * every statistic's ten samples must be bit-identical - if a recapture ever produced real
    //     spread, the case's claim (an exact comparison against an arithmetic band, no t-test, no
    //     confidence interval) would no longer be the right one and this test says so;
    //   * the reference file must carry the `seed-sensitivity` meta line that states it, so the
    //     numbers cannot be read as ten replications by someone who only has the file.
    for (const auto& t : c->stats) {
        const std::string key = t.key.to_string();
        INFO(key);
        const ReferenceEntry* e = bundle->opnet->find(key);
        REQUIRE(e != nullptr);
        REQUIRE(e->samples.size() == c->seeds.size());
        for (const auto& [seed, v] : e->samples) {
            INFO("seed " << seed);
            CHECK(v == e->samples.front().second);
        }
    }
    const std::string seed_note = bundle->opnet->meta_value("seed-sensitivity");
    INFO(seed_note);
    CHECK(seed_note.find("MEASURED") != std::string::npos);
    CHECK(seed_note.find("not ten independent replications") != std::string::npos);

    // The two structural statements of the case, asserted on the REFERENCE's own numbers rather
    // than on ours: the frame carries the 208-bit MAC header across the bridge and not into the
    // station's Load, and the bridge forwards one unchanged copy of each frame.
    const ReferenceEntry* st_load = bundle->opnet->find("s0.mac|Ethernet.Load (bits/sec)|sum-per-time");
    const ReferenceEntry* sw_load = bundle->opnet->find("sw.mac_1|Ethernet.Load (bits/sec)|sum-per-time");
    const ReferenceEntry* fwd_pk =
        bundle->opnet->find("sw.eth_switch|Bridge.Traffic Forwarded (packets/sec)|sum-per-time");
    const ReferenceEntry* fwd_bits =
        bundle->opnet->find("sw.eth_switch|Bridge.Traffic Forwarded (bits/sec)|sum-per-time");
    REQUIRE(st_load != nullptr);
    REQUIRE(sw_load != nullptr);
    REQUIRE(fwd_pk != nullptr);
    REQUIRE(fwd_bits != nullptr);
    REQUIRE(st_load->value.has_value());
    REQUIRE(sw_load->value.has_value());
    REQUIRE(fwd_pk->value.has_value());
    REQUIRE(fwd_bits->value.has_value());
    const double frame_bits = 1000.0 + static_cast<double>(ethernet::kMacHeaderSize);
    CHECK_THAT(*sw_load->value / *st_load->value, WithinRel(frame_bits / 1000.0, 1e-12));
    CHECK_THAT(*fwd_bits->value / *fwd_pk->value, WithinRel(frame_bits, 1e-12));
    // One copy per frame: four flows at 100 frames/s each. Flooding would treble this.
    CHECK_THAT(*fwd_pk->value, WithinRel(4.0 * *st_load->value / 1000.0, 1e-12));
}

TEST_CASE("a case definition that cannot be compared is refused", "[validate][cases]") {
    CHECK(minimal().validate().has_value());

    const auto bad = [](auto mutate) {
        ValidationCase c = minimal();
        mutate(c);
        auto r = c.validate();
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::InvalidArgument);
        return r.error().message;
    };

    CHECK(bad([](ValidationCase& c) { c.id = "Not Lowercase"; }).find("[a-z0-9-]") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.id.clear(); }).find("no id") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.title.clear(); }).find("title") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats.clear(); }).find("compares no statistic") != std::string::npos);
    // A single run of a stochastic model proves nothing, so one seed is a definition error.
    CHECK(bad([](ValidationCase& c) { c.seeds = {1}; }).find("at least two seeds") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.seeds = {1, 1}; }).find("repeats a seed") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.warmup_s = c.duration_s; }).find("duration") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.level = 1.0; }).find("confidence level") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.partitions = 0; }).find("partitions") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.model.builder.clear(); }).find("builder") != std::string::npos);
    CHECK(bad([](ValidationCase& c) {
              c.model.kind = ModelKind::Nlm;
          }).find(".nlm") != std::string::npos);
    // No band means no equivalence test, which means the case can never reach a positive verdict.
    CHECK(bad([](ValidationCase& c) { c.stats[0].band = EquivalenceBand{}; }).find("equivalence band") !=
          std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats[0].band = EquivalenceBand{.absolute = -1, .relative = 0.01}; }).find("negative") !=
          std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats.push_back(c.stats[0]); }).find("twice") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats[0].key.owner = "has|pipe"; }).find("'|'") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats[0].key.name = "has\"quote"; }).find("'\"'") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats[0].key.name = "has\nnewline"; }).find("one line") != std::string::npos);
    CHECK(bad([](ValidationCase& c) { c.stats[0].key.name.clear(); }).find("empty owner or name") !=
          std::string::npos);
    CHECK(bad([](ValidationCase& c) {
              c.state = CaseState::Pending;
              c.blocked_by.clear();
          }).find("what blocks it") != std::string::npos);

    SECTION("a pending case may skip the run-related rules") {
        ValidationCase c = minimal();
        c.state = CaseState::Pending;
        c.blocked_by = "the fictional module";
        c.seeds.clear();
        c.duration_s = 0;
        CHECK(c.validate().has_value());
    }
    SECTION("the catalogue refuses duplicates and keeps itself sorted") {
        CaseCatalogue cat;
        REQUIRE(cat.add(minimal()).has_value());
        CHECK_FALSE(cat.add(minimal()).has_value());
        ValidationCase other = minimal();
        other.id = "aaa";
        REQUIRE(cat.add(other).has_value());
        CHECK(cat.all()[0].id == "aaa");
        CHECK(cat.all()[1].id == "demo");
        CHECK(cat.find("demo") != nullptr);
    }
    SECTION("window and lookup helpers") {
        const ValidationCase c = minimal();
        CHECK(c.window().start == SimTime::from_seconds(1));
        CHECK(c.window().end == SimTime::from_seconds(10));
        CHECK_THAT(c.window().length_s(), WithinRel(9.0, 1e-12));
        CHECK(c.find_stat("o|n|mean") != nullptr);
        CHECK(c.find_stat("o|n|sum") == nullptr);
    }
    SECTION("parameter lookup") {
        const Params p{{"a", 1.5}};
        CHECK(param_or(p, "a", 9.0) == 1.5);
        CHECK(param_or(p, "b", 9.0) == 9.0);
        CHECK(param(p, "a").has_value());
        auto missing = param(p, "b");
        REQUIRE_FALSE(missing.has_value());
        CHECK(missing.error().message.find("'b'") != std::string::npos);
    }
}

TEST_CASE("the statistic names we compare are the attested spellings", "[validate][cases]") {
    // The whole point of using the reference simulator's own spellings is that a captured export
    // lines up with our owners and names without a translation table. A near miss - "(sec)" where
    // the standard sink registers "(seconds)" - would make the pattern match nothing in a real
    // export and the first capture abort with NotFound, and it would publish one statistic of ours
    // under two names. These are the spellings read off the installed standard models (read-only,
    // ~/opnet_std/std: base/sink.pr.c registers the five sink statistics local and global,
    // traf_gen/simple_source.pr.m the two generator ones), so a new case cannot reintroduce one.
    const std::vector<std::string> attested{
        "Traffic Sink.Traffic Received (bits)",
        "Traffic Sink.Traffic Received (bits/sec)",
        "Traffic Sink.Traffic Received (packets)",
        "Traffic Sink.Traffic Received (packets/sec)",
        "Traffic Sink.End-to-End Delay (seconds)",
        "Generator.Traffic Sent (bits)",
        "Generator.Traffic Sent (bits/sec)",
        "Generator.Traffic Sent (packets)",
        "Generator.Traffic Sent (packets/sec)",
        // ip/ip_traf_gen.pr.m registers exactly these five, all OPC_STAT_LOCAL, and spells the
        // delay "(secs)" - the group's own spelling, and the one near miss that would make the
        // ip-forward-chain patterns match nothing in a real export.
        "IP Traffic Generator.Delay (secs)",
        "IP Traffic Generator.Traffic Sent (bits/sec)",
        "IP Traffic Generator.Traffic Sent (packets/sec)",
        "IP Traffic Generator.Traffic Received (bits/sec)",
        "IP Traffic Generator.Traffic Received (packets/sec)",
    };
    const auto is_attested = [&](const std::string& name) {
        return std::find(attested.begin(), attested.end(), name) != attested.end();
    };
    const auto guarded = [](const std::string& name) {
        return name.starts_with("Traffic Sink.") || name.starts_with("Generator.") ||
               name.starts_with("IP Traffic Generator.");
    };

    std::size_t checked = 0;
    for (const auto& c : builtin_cases().all())
        for (const auto& t : c.stats) {
            if (guarded(t.key.name)) {
                INFO(c.id << " / " << t.key.to_string());
                CHECK(is_attested(t.key.name));
                ++checked;
            }
            // The same for the reference-side pattern: its last items are owner-qualified, so
            // check the tail that starts at the guarded prefix.
            // The longest prefix first, so that "IP Traffic Generator." is never read as the
            // standard generator's "Generator." - the substring is inside it, and taking the tail
            // from there would check "Generator.Delay (secs)", which is attested nowhere and is
            // not what the pattern says.
            for (const char* prefix : {"Traffic Sink.", "IP Traffic Generator.", "Generator."}) {
                const std::size_t at = t.opnet_pattern.find(prefix);
                if (at == std::string::npos) continue;
                const std::string tail = t.opnet_pattern.substr(at);
                // A group name is preceded by the module name and a '.', never by a space: that is
                // what tells "...traf_gen.IP Traffic Generator.X" apart from a bare "Generator.X".
                if (at > 0 && t.opnet_pattern[at - 1] != '.') continue;
                INFO(c.id << " / pattern " << t.opnet_pattern);
                CHECK(is_attested(tail));
                ++checked;
            }
        }
    CHECK(checked >= 6);  // the ready cases alone contribute this many
}

TEST_CASE("a reference-side pattern that selects everything is refused", "[validate][cases]") {
    // `op_cvov -vector_data` aborts when asked for every vector, so a case may not declare a
    // pattern that selects everything - the capture script refuses the same patterns, and catching
    // it in the case definition means it can never be written that way.
    CHECK(pattern_selects_everything("*"));
    CHECK(pattern_selects_everything("..."));
    CHECK(pattern_selects_everything("...*..."));
    CHECK(pattern_selects_everything("...*.*..."));
    CHECK(pattern_selects_everything("*.*"));
    CHECK_FALSE(pattern_selects_everything("Ethcoax.Delay (sec)"));
    CHECK_FALSE(pattern_selects_everything("...sink.Traffic Sink.End-to-End Delay (seconds)"));
    CHECK_FALSE(pattern_selects_everything("top.*.sink"));

    ValidationCase c = minimal();
    c.stats[0].opnet_pattern = "...";
    auto r = c.validate();
    REQUIRE_FALSE(r.has_value());
    INFO(r.error().message);
    CHECK(r.error().message.find("selects every statistic") != std::string::npos);
    c.stats[0].opnet_pattern = "a.b.c";
    CHECK(c.validate().has_value());
}

TEST_CASE("a statistic with no reachable reference counterpart must say so", "[validate][cases]") {
    // A statistic the reference simulator does not register at all cannot be captured. A case may
    // still compare it against theory, but it has to declare that rather than leave the pattern
    // empty silently. (Being an OPC_STAT_LOCAL statistic is not such a case: the probe route
    // reaches those. No shipped case uses this flag any more; the rule is still enforced.)
    ValidationCase c = minimal();
    c.stats[0].opnet_pattern.clear();
    c.stats[0].opnet_unreachable = true;
    auto no_reason = c.validate();
    REQUIRE_FALSE(no_reason.has_value());
    INFO(no_reason.error().message);
    CHECK(no_reason.error().message.find("without saying") != std::string::npos);

    c.stats[0].comment = "the reference model does not register this statistic at all";
    CHECK(c.validate().has_value());

    c.stats[0].opnet_pattern = "a.b";
    auto both = c.validate();
    REQUIRE_FALSE(both.has_value());
    INFO(both.error().message);
    CHECK(both.error().message.find("still") != std::string::npos);

    c.stats[0].opnet_pattern.clear();
    c.stats[0].derived = true;
    auto derived_too = c.validate();
    REQUIRE_FALSE(derived_too.has_value());
    CHECK(derived_too.error().message.find("cannot be both") != std::string::npos);
}
