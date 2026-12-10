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
    if (c.id != "tcp-transfer") return {};
    return {
        {"client.app|Harness.Transfer Response Time (sec)|mean",
         "the time a TCP transfer takes is the outcome of slow start, the delayed-ACK grid and a "
         "growing bottleneck queue; analytic.ref carries a two-sided bound instead"},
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
    CHECK(ids == std::vector<std::string>{"aloha-bus-collisions", "eth-coax-bus-csmacd", "ip-forward-chain",
                                          "mm1-queue", "ptp-link-throughput-delay", "tcp-transfer"});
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
    CHECK(ready == 5);
    CHECK(pending == 1);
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
    CHECK(runners.names() == std::vector<std::string>{"aloha-bus", "eth-coax-bus", "mm1-queue", "nlm",
                                                      "ptp-link", "tcp-transfer"});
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
    CHECK(checked == 15);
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
    // One SYN-ACK, the data segments, one FIN (separate, because Send FIN with Data is Disabled)
    // and one pure ACK of the client's FIN. The request's acknowledgement rides on the first data
    // segment, so it costs no segment of its own.
    CHECK(1.0 + data_segments + 1.0 + 1.0 == 404.0);
    // The application packets the client's TCP delivers: 73 of the file plus the marker.
    CHECK(file / seg + 1.0 == 74.0);

    // ---- the window ----
    // Both edges must sit in silence: nothing is written before the transfer starts, and the
    // transfer is over long before the run ends. A window edge on a write instant is the one place
    // where a few picoseconds of the reference simulator's clock drift decide a whole sample
    // (sim/docs/validation.md section 6, "The window edge").
    CHECK(c->warmup_s < p.at("start_s"));
    CHECK(c->duration_s > c->warmup_s);

    // ---- the serialisation bound, which is also why the link rate is 1 Mbit/s ----
    const double wire_bytes = total + data_segments * (p.at("ip_header_bytes") + 20.0);
    CHECK(wire_bytes == 600048.0);
    const double serialisation = wire_bytes * 8.0 / p.at("link_rate_bps");
    CHECK_THAT(serialisation, WithinRel(4.800384, 1e-12));
    // Lower bound on the transfer time: the serialisation plus one propagation round trip.
    const double lower = serialisation + 2.0 * p.at("prop_delay_s");
    CHECK_THAT(lower, WithinRel(4.850384, 1e-12));
    // Upper bound: at most five window doublings from 2*MSS past the receive buffer, each costing
    // at most one propagation round trip plus a full window of serialisation, plus one more round
    // trip for the close.
    const double doublings = std::ceil(std::log2(p.at("recv_buffer_bytes") / (2.0 * mss)));
    CHECK(doublings == 5.0);
    const double round_trip = 2.0 * p.at("prop_delay_s") + p.at("recv_buffer_bytes") * 8.0 / p.at("link_rate_bps");
    const double upper = lower + doublings * round_trip + 2.0 * p.at("prop_delay_s");
    CHECK(upper > 7.0);
    CHECK(upper < 8.0);
    // At 1 Mbit/s every frame of this case is a whole number of picoseconds, which is why the rate
    // is not the shipped scenario's DS1: 1 bit = 1e6 ps, so a 1500-byte datagram is exactly 12 ms.
    CHECK(1e12 / p.at("link_rate_bps") == 1000000.0);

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
    {
        const StatTarget* resp = c->find_stat("client.app|Harness.Transfer Response Time (sec)|mean");
        REQUIRE(resp != nullptr);
        // The band is the two sides' TIME arithmetic, not a spread: ours is integer picoseconds
        // (half a picosecond per frame over about 1200 frames, so under a nanosecond of drift),
        // theirs is a double clock (ulp(t) near t = 6 s is 1.8e-15 s). A few nanoseconds covers
        // it; the declared band is that rounded up by three orders of magnitude and must still be
        // far smaller than one segment time on this link, which is the finest modelling difference
        // this case could produce.
        const double one_segment_s = (mss + 40.0) * 8.0 / p.at("link_rate_bps");
        CHECK(one_segment_s == 0.012);
        CHECK(resp->band.absolute > 1e-8);                  // comfortably above the arithmetic
        CHECK(resp->band.absolute < one_segment_s / 10.0);  // comfortably below a modelling difference
        CHECK(resp->band.relative == 0.0);
    }

    // ---- the reference side is named, and named as a name and not a path ----
    CHECK(c->opnet_scenario == "NLTCP-xfer");
    CHECK(c->opnet_probe == "NLTCP-xfer");
    CHECK_FALSE(c->opnet_record_gstats);  // the probe route: the local statistics need it
    CHECK(c->opnet_probe.find('\\') == std::string::npos);
    CHECK(c->opnet_probe.find('/') == std::string::npos);
    CHECK(c->opnet_probe.find(".pb.m") == std::string::npos);
    // Every pattern is a local statistic's, so every one has to carry the module: MEASURED, a
    // probe-collected local statistic is <subnet>.<node>.<module>.<group>.<statistic> when the
    // probe names a module, and a pattern written without it matches nothing.
    for (const auto& t : c->stats) {
        INFO(t.key.to_string());
        REQUIRE(t.opnet_pattern.rfind("...", 0) == 0);
        // leading "..." only: a pattern with both a leading and a trailing "..." exports nothing
        // at all and says nothing about it (sim/docs/validation.md section 13).
        CHECK(t.opnet_pattern.substr(3).find("...") == std::string::npos);
        const std::string node = t.key.owner.substr(0, t.key.owner.find('.'));
        const std::string module = t.key.owner.substr(t.key.owner.find('.') + 1);
        CHECK(t.opnet_pattern.find("..." + node + ".") == 0);
        if (module == "tcp") CHECK(t.opnet_pattern.find("." + module + ".") != std::string::npos);
    }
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
    };
    const auto is_attested = [&](const std::string& name) {
        return std::find(attested.begin(), attested.end(), name) != attested.end();
    };
    const auto guarded = [](const std::string& name) {
        return name.starts_with("Traffic Sink.") || name.starts_with("Generator.");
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
            for (const char* prefix : {"Traffic Sink.", "Generator."}) {
                const std::size_t at = t.opnet_pattern.find(prefix);
                if (at == std::string::npos) continue;
                const std::string tail = t.opnet_pattern.substr(at);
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
