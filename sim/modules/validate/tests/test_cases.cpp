// The case catalogue: structural rules, the runners it needs, and - most importantly - that the
// checked-in analytic reference numbers really are the closed forms their derivations claim, as
// computed from each case's own parameters.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "case_ospf_convergence.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/ip/types.hpp"
#include "netlab/rng/generator.hpp"
#include "netlab/validate/case.hpp"
#include "netlab/validate/opnet_export.hpp"
#include "netlab/validate/reference.hpp"
#include "netlab/validate/runner.hpp"

#include "case_rip_convergence.hpp"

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
        const double interval = p.at("interval_s");
        const double tx = bits / p.at("link_rate_bps");
        out["l1|point-to-point.throughput (bits/sec) -->|sum-per-time"] = bits / interval;
        out["l1|point-to-point.throughput (packets/sec) -->|sum-per-time"] = 1.0 / interval;
        // Percent, on both sides: the fraction of each interval the transmitter is busy.
        out["l1|point-to-point.utilization -->|time-average"] = 100.0 * tx / interval;
        // `queuing delay` is the wait plus the transmitted packet's OWN transmission time (issue
        // N-V2 in sim/docs/netmodel.md), and the wait is zero at this operating point because the
        // source is slower than the link. So it is the service time exactly - and it is the ONE
        // compared number here that does not carry the propagation delay, which is what separates
        // it from the end-to-end delay below.
        out["l1|point-to-point.queuing delay (sec) -->|mean"] = tx;
        out["l1|point-to-point.queuing delay (sec) -->|max"] = tx;
        out["r1.sink|Traffic Sink.End-to-End Delay (seconds)|mean"] = tx + p.at("prop_delay_s");
        // Every sample of the delay series is the same number, so the worst is the mean.
        out["r1.sink|Traffic Sink.End-to-End Delay (seconds)|max"] = tx + p.at("prop_delay_s");
        out["r1.sink|Traffic Sink.Traffic Received (packets/sec)|sum-per-time"] = 1.0 / interval;
        out["s1.src|Traffic Source.Traffic Sent (packets/sec)|sum-per-time"] = 1.0 / interval;
    } else if (c.id == "mm1-queue") {
        // M/G/1, not M/M/1, and the difference is the one thing this recomputation must get right.
        // Both source models draw the packet size from an exponential distribution and round it UP
        // to a whole number of bits, so the size on the wire is N = ceil(X): geometric on
        // {1, 2, ...} with p = 1 - exp(-1/m). The service time is N / R, so the service
        // distribution is a scaled geometric and the sojourn time is the Pollaczek-Khinchine mean,
        // which is 0.159 % above the M/M/1 idealisation 1/(mu - lambda) at these parameters. The
        // case cannot resolve 0.159 % over sixty replications; the closed form is still the one of
        // the model the two simulators run.
        const double lambda = p.at("lambda");
        const double mean_size = p.at("mean_size_bits");
        const double rate = p.at("service_rate_bps");
        const double q = -std::expm1(-1.0 / mean_size);  // 1 - exp(-1/m), accurately for large m
        const double e_n = 1.0 / q;                      // E[ceil(X)]
        const double e_n2 = (2.0 - q) / (q * q);          // E[ceil(X)^2]
        const double e_s = e_n / rate;
        const double e_s2 = e_n2 / (rate * rate);
        const double rho = lambda * e_s;
        const double w = e_s + lambda * e_s2 / (2.0 * (1.0 - rho));
        out["src.gen|Generator.Packet Interarrival Time (secs)|mean"] = 1.0 / lambda;
        out["src.gen|Generator.Packet Size (bits)|mean"] = e_n;
        out["srv.sink|Traffic Sink.End-to-End Delay (seconds)|mean"] = w + p.at("stream_delay_s");
        out["srv.sink|Traffic Sink.Traffic Received (bits/sec)|sum-per-time"] = lambda * e_n;
        out["srv.sink|Traffic Sink.Traffic Received (packets/sec)|sum-per-time"] = lambda;
        // Little's law: the mean number in the system is lambda times the mean time spent in it,
        // and the time in the system here includes the stream, exactly as the delay reference does.
        out["mm1|Harness.Mean number in system (packets)|time-average"] = lambda * (w + p.at("stream_delay_s"));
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
    } else if (c.id == "rip-convergence") {
        // Recomputed here from the parameters by a route that does not call the case's own
        // helpers: a line of R routers, link k (1-based) joining r(k-1) and r(k), link `broken`
        // failed. Everything below is integer arithmetic.
        const auto routers = static_cast<int>(p.at("routers"));
        const auto broken = static_cast<int>(p.at("break_link"));
        const double window = c.duration_s - c.warmup_s;
        const double rounds = window / p.at("update_interval_s");
        // The hop count router i holds for link k before the break, and after it.
        const auto pre = [&](int i, int k) {
            if (i == k - 1 || i == k) return 0.0;
            return i < k - 1 ? static_cast<double>(k - 1 - i) : static_cast<double>(i - k);
        };
        const auto post = [&](int i, int k) {
            if (k == broken) return kRipAbsentMetric;                   // the failed link itself
            if ((i < broken) != (k < broken)) return kRipAbsentMetric;  // across the partition
            return pre(i, k);
        };
        // The mid-run table: the failed link's own connected route is gone at both of its
        // routers, a prefix on the router's own side of the partition is untouched, and an
        // unreachable prefix is RIP's infinity where the router was TOLD about the break and
        // absent where it detected the failure itself.
        const auto mid = [&](int i, int k) {
            if (k == i || k == i + 1) return k == broken ? kRipAbsentMetric : 0.0;
            if (k != broken && (i < broken) == (k < broken)) return pre(i, k);
            return (i == broken - 1 || i == broken) ? kRipAbsentMetric : kRipPoisonMetric;
        };
        // How many interfaces router i has (1 at the two ends, 2 inside), how many of them still
        // carry traffic, and how many entries its post-break route table holds.
        const auto ifaces = [&](int i) { return (i >= 1 ? 1 : 0) + (i + 1 <= routers - 1 ? 1 : 0); };
        const auto live = [&](int i) {
            int n = 0;
            if (i >= 1 && i != broken) ++n;
            if (i + 1 <= routers - 1 && i + 1 != broken) ++n;
            return n;
        };
        const auto entries = [&](int i) {
            int n = ifaces(i);  // a connected entry always stays, poisoned or not
            for (int k = 1; k <= routers - 1; ++k) {
                if (k == i || k == i + 1) continue;  // already counted as connected
                if (post(i, k) != kRipAbsentMetric) ++n;
            }
            return n;
        };
        const auto bits = [&](int e) { return 32.0 + 160.0 * static_cast<double>(e); };
        double sent = 0, recv = 0;
        for (int i = 0; i < routers; ++i) sent += static_cast<double>(ifaces(i)) * bits(entries(i));
        for (int k = 1; k <= routers - 1; ++k) {
            if (k == broken) continue;
            recv += bits(entries(k - 1)) + bits(entries(k));
        }
        out["(global)|RIP.Traffic Sent (bits/sec)|sum-per-time"] = sent * rounds / window;
        out["(global)|RIP.Traffic Received (bits/sec)|sum-per-time"] = recv * rounds / window;
        for (int i : {0, 1, 3})
            out["r" + std::to_string(i) + ".rip|RIP.Traffic Sent (packets/sec)|sum"] =
                static_cast<double>(ifaces(i)) * rounds;
        for (int i : {0, 4})
            out["r" + std::to_string(i) + ".rip|RIP.Traffic Received (packets/sec)|sum"] =
                static_cast<double>(live(i)) * rounds;
        for (int i = 0; i < routers; ++i)
            for (int k = 1; k <= routers - 1; ++k) {
                // The reference numbers its links from ZERO, so link k carries 192.0.(k-1).0/24.
                // Spelled out here rather than taken from rip_link_prefix(), because this routine
                // exists to recompute the case by a second route.
                const std::string prefix = "192.0." + std::to_string(k - 1) + ".0/24";
                out["r" + std::to_string(i) + ".ip|Harness.FIB metric " + prefix + " (pre-break)|last"] =
                    pre(i, k);
                out["r" + std::to_string(i) + ".ip|Harness.FIB metric " + prefix + " (poisoned)|last"] =
                    mid(i, k);
                out["r" + std::to_string(i) + ".ip|Harness.FIB metric " + prefix + " (post-break)|last"] =
                    post(i, k);
            }
        // The MIDDLE router's convergence time is the only one of the five with a closed form,
        // and it is one the harness can check: r2 is one hop from both neighbours, each
        // neighbour's first update carries that neighbour's connected prefix, and a route is
        // installed the instant the update carrying it arrives (MEASURED on the reference side:
        // 40 one-hop observations, mean lag +0.00012 s, worst 0.00054 s - see analytic.ref's
        // `meta r2-convergence-time`). So the reduction is max of two independent uniform(a, b)
        // start times, whose mean is a + (b - a) * 2/3. Written from the start-time support
        // rather than from the number 8.333 so that a change to the support moves it.
        {
            constexpr double start_lo = 5.0, start_hi = 10.0;  // sim/docs/spec-rip.md, set explicitly
            const int middle = routers / 2;
            // Only true for the middle router of an odd line, which is what this case is; any
            // other router is more than one hop from something it learns.
            REQUIRE(routers % 2 == 1);
            REQUIRE(middle == 2);
            out["r" + std::to_string(middle) + ".ip|Harness.RIP convergence time (pre-break)|last"] =
                start_lo + (start_hi - start_lo) * 2.0 / 3.0;
        }
    } else if (c.id == "ospf-convergence") {
        // Five of this case's eight numbers have a closed form; the three control-traffic ones do
        // not (see the reference file's `meta no-closed-form` line) and closed_form_count() says
        // so. The costs are recomputed from the link rates by the case's own Dijkstra, which
        // tests/test_case_ospf_convergence.cpp in turn checks against a hand-written table.
        const std::size_t failed = kOspfConvFailedLink;
        const std::array<std::size_t, 1> removed = {failed};
        const std::vector<int> costs = ospf_conv_costs(0, p.at("reference_bandwidth_bps"), removed);
        double sum = 0;
        double routes = 0;
        for (int v : costs) {
            if (v < 0) continue;
            sum += static_cast<double>(v);
            ++routes;
        }
        out["harness|OSPF.Network routes after re-convergence|last"] = routes;
        out["harness|OSPF.Router-LSAs in the area 0 database|last"] = static_cast<double>(kOspfConvRouters);
        out["harness|OSPF.Sum of route costs after re-convergence|last"] = sum;
        out["r1.ospf|OSPF.Router Convergence Duration|mean"] = p.at("spf_delay_s");
        out["r2.ospf|OSPF.Router Convergence Duration|mean"] = p.at("spf_delay_s");
    } else if (c.id == "aloha-bus-collisions") {
        // All twelve numbers have a closed form, four per load point. The survival probability
        // carries the self-exclusion factor (N-1)/N: a station's own packets are serialised by its
        // transmitter and cannot overlap each other, so a tagged packet is exposed to the other
        // N-1 stations only. At 120 stations that is a 0.3% to 1.7% correction to the textbook
        // N -> infinity formulas - several standard errors of a 24-run mean, so it is not
        // optional. See validation/reference/aloha-bus-collisions/analytic.ref.
        const double n = p.at("stations");
        const double tx = p.at("packet_bits") / p.at("data_rate_bps");
        const double window = (c.duration_s - c.warmup_s) / tx;  // the window in packet times
        for (const char* pre : {"a", "b", "c"}) {
            const double g = p.at(std::string("offered_load_g_") + pre);
            const double survive = std::exp(-2.0 * g * (n - 1.0) / n);
            const std::string owner = std::string("mon") + pre + ".bus_rx0.channel [0]|bus receiver.";
            out[owner + "packet loss ratio|count"] = g * window;
            out[owner + "packet loss ratio|mean"] = 1.0 - survive;
            out[owner + "throughput (packets/sec)|sum"] = g * survive * window;
            out[owner + "throughput (bits/sec)|sum"] = p.at("packet_bits") * g * survive * window;
        }
    }
    return out;
}

// The statistics of a case that deliberately have NO closed form, with the reason. A case may
// not simply omit one: the test below checks that the analytic file covers every statistic
// except exactly these, so a statistic that quietly lost its reference number is a failure.
std::map<std::string, std::string> no_closed_form(const ValidationCase& c) {
    if (c.id == "ospf-convergence") {
        // Three of its eight. The window holds a number of Hellos that is itself random - a
        // steady-state Hello timer is now + HelloInterval + uniform(0, HelloInterval/10) - so the
        // control traffic in it has no closed form, only an approximation, and an approximation
        // must not be shipped as a reference number (sim/docs/validation.md section 3). These
        // three also carry StatTarget::no_closed_form, which is the same statement made in the
        // case definition.
        return {
            {"r1.ospf|OSPF.Traffic Sent (bits/sec)|sum",
             "the bits r1 sent: the Hello count in the window is random through the Hello timer's "
             "jitter, and the LS Updates of one re-convergence sit on top of it"},
            {"r1.ospf|OSPF.Traffic Sent (bits/sec)|count",
             "how many writes that took, for the same reason"},
            {"r1.ospf|OSPF.Traffic Received (bits/sec)|sum",
             "the bits r1 received, for the same reason, over three interfaces"},
        };
    }
    if (c.id == "rip-convergence") {
        // Four of its five convergence times. Each router's is the sum of a uniform(5, 10) start
        // and one uniform(1, 5) triggered-update delay per hop, placed in a 30 s update cycle, and
        // only the MIDDLE router's reduces to a closed form (the maximum of its two neighbours'
        // start times, because it is one hop from both). The other four are compared against the
        // reference simulator's own install times as distributions over the seed list.
        std::map<std::string, std::string> out;
        for (int i : {0, 1, 3, 4})
            out["r" + std::to_string(i) + ".ip|Harness.RIP convergence time (pre-break)|last"] =
                "the time this router installs its last RIP route is a sum of a uniform start time "
                "and one triggered-update delay per hop, and no closed form produces it at a "
                "distance of more than one hop; r2's does, and is checked";
        return out;
    }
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
                                          "ospf-convergence", "ptp-link-throughput-delay",
                                          "rip-convergence", "tcp-transfer", "udp-app-throughput"});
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
    CHECK(ready == 11);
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
                                   "ip-forward-chain", "mm1-queue", "nlm", "ospf-convergence", "ptp-link",
                                   "rip-convergence", "tcp-transfer", "udp-app-throughput"});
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
    // 132 = ptp-link-throughput-delay 9 + mm1-queue 6 + aloha-bus-collisions 12 (four numbers
    // at each of three offered loads) +
    // eth-coax-bus-csmacd 4 + tcp-transfer 4 + eth-coax-collisions 2 + eth-switched-lan 6 +
    // ip-forward-chain 7 + udp-app-throughput 9 + rip-convergence 68 (67 exact numbers plus r2's
    // convergence-time mean, which 2026-12-10 showed to have a closed form after all) +
    // ospf-convergence 5 of its 8. Raising it is how a closed form that silently stopped being
    // recomputed here gets noticed.
    // ptp-link-throughput-delay went from 7 to 9 on 2026-12-12, when issue N-V2 was settled and
    // the link's `queuing delay (sec) -->` became the same quantity on both sides: its mean and
    // its max are the service time, and both have a closed form.
    CHECK(checked == 132);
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
    // traf_gen/simple_source.pr.m the four generator ones), so a new case cannot reintroduce one.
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
        // The other two the standard source registers, both OPC_STAT_LOCAL, and both compared by
        // mm1-queue since its reference capture: they are what pins the arrival process and the
        // size distribution on the reference side. Note the group's two spellings of the time
        // unit - the sink says "(seconds)" and the source says "(secs)" - which is exactly the
        // kind of near miss this list exists for.
        "Generator.Packet Size (bits)",
        "Generator.Packet Interarrival Time (secs)",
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

TEST_CASE("the poisoned snapshot tells a held metric-16 route apart from an absent one",
          "[validate][cases][rip]") {
    // The state the break propagates INTO, which the final table has already lost. Checked
    // against the shape of a line rather than against the reference file: the point of these
    // assertions is that the closed form says what the capture measured, not the other way round.
    constexpr std::size_t R = 5, B = 2;  // r0..r4, the r1-r2 link fails

    SECTION("the two routers that own an end of the broken link are the detectors") {
        CHECK_FALSE(rip_hears_poison(R, B - 1, B));  // r1
        CHECK_FALSE(rip_hears_poison(R, B, B));      // r2
        CHECK(rip_hears_poison(R, 0, B));
        CHECK(rip_hears_poison(R, 3, B));
        CHECK(rip_hears_poison(R, 4, B));
    }

    SECTION("the whole table, router by router") {
        // One row per router: the metric it holds for links 1..4 at the mid-run snapshot.
        const double expect[R][R - 1] = {
            {0, 16, 16, 16},  // r0: its own link, then everything behind the break, poisoned
            {0, -1, -1, -1},  // r1: a detector - the dead link's own route and the far side go
            {-1, -1, 0, 1},   // r2: the other detector, keeping its own side untouched
            {16, 16, 0, 0},   // r3: told, so it holds infinity for the far side
            {16, 16, 1, 0},   // r4: told as well, two hops out
        };
        for (std::size_t i = 0; i < R; ++i)
            for (std::size_t link = 1; link <= R - 1; ++link) {
                INFO("r" << i << " -> " << rip_link_prefix(link));
                CHECK(rip_metric_poisoned(R, i, link, B) == expect[i][link - 1]);
            }
    }

    SECTION("a poisoned route is held and an absent one is not, and the two never collide") {
        // kRipPoisonMetric must stay outside the ordinary metric range and away from the absent
        // marker, or "unreachable but still in the table" and "not in the table" become the same
        // number and the snapshot stops saying anything.
        CHECK(kRipPoisonMetric != kRipAbsentMetric);
        CHECK(kRipPoisonMetric > static_cast<double>(R - 1));
        CHECK(kRipAbsentMetric < 0.0);
        for (std::size_t i = 0; i < R; ++i)
            for (std::size_t link = 1; link <= R - 1; ++link) {
                const double m = rip_metric_poisoned(R, i, link, B);
                CHECK((m == kRipAbsentMetric || m == kRipPoisonMetric ||
                       (m >= 0.0 && m <= static_cast<double>(R - 1))));
            }
    }

    SECTION("every prefix that survives the break was already right before it") {
        // The mid-run table may differ from the pre-break one only by the break: a prefix the
        // router can still reach keeps the hop count it had, so a stray re-computation here
        // cannot hide behind the partition.
        for (std::size_t i = 0; i < R; ++i)
            for (std::size_t link = 1; link <= R - 1; ++link) {
                const double m = rip_metric_poisoned(R, i, link, B);
                if (m == kRipAbsentMetric || m == kRipPoisonMetric) continue;
                INFO("r" << i << " -> " << rip_link_prefix(link));
                CHECK(m == rip_metric_pre_break(R, i, link));
                CHECK(m == rip_metric_post_break(R, i, link, B));
            }
    }

    SECTION("the snapshot tags are the ones the reference staging files carry") {
        // These strings are a contract with the capture scripts: the tag in a staging file's
        // #@snapshot is matched against the tail of the statistic name.
        CHECK(rip_snapshot_tag(RipSnapshot::PreBreak) == "pre-break");
        CHECK(rip_snapshot_tag(RipSnapshot::Poisoned) == "poisoned");
        CHECK(rip_snapshot_tag(RipSnapshot::PostBreak) == "post-break");
        CHECK(rip_fib_metric_key(3, 2, RipSnapshot::Poisoned) ==
              "r3.ip|Harness.FIB metric 192.0.1.0/24 (poisoned)|last");
        CHECK(rip_poison_time_key(4) == "r4.ip|Harness.RIP convergence time (poisoned)|last");
    }

    SECTION("a line of three, broken in the middle, has no hearer on one side") {
        // The smallest topology this arithmetic has to survive: r0-r1-r2 with link 2 broken
        // leaves r1 and r2 as the detectors and r0 as the only router that is told.
        CHECK(rip_hears_poison(3, 0, 2));
        CHECK(rip_metric_poisoned(3, 0, 1, 2) == 0.0);
        CHECK(rip_metric_poisoned(3, 0, 2, 2) == kRipPoisonMetric);
        CHECK(rip_metric_poisoned(3, 1, 2, 2) == kRipAbsentMetric);
        CHECK(rip_metric_poisoned(3, 2, 1, 2) == kRipAbsentMetric);
        CHECK(rip_metric_poisoned(3, 2, 2, 2) == kRipAbsentMetric);
    }

    SECTION("the snapshot instant sits inside the interval in which the state is held") {
        // The whole comparison depends on reading the table while every router still holds the
        // poisoned entry. MEASURED on the reference side: a route is flushed exactly 60 s after
        // it was poisoned, and the news takes one uniform(1, 5) s delay per hop. So the snapshot
        // must be later than the slowest arrival and earlier than the earliest flush.
        const CaseCatalogue cat = builtin_cases();
        const ValidationCase* c = cat.find("rip-convergence");
        REQUIRE(c != nullptr);
        const double break_time = c->model.params.at("break_time_s");
        const double snap = c->model.params.at("poison_snapshot_s");
        constexpr double kDelayLo = 1.0, kDelayHi = 5.0, kRouteTimeout = 60.0;
        const double hops = 2.0;  // r4 is the furthest router from the broken link
        CHECK(snap > break_time + hops * kDelayHi);
        CHECK(snap < break_time + kDelayLo + kRouteTimeout);
        // And it must not reach into the measurement window, or the snapshot runs would be
        // comparing a different interval from the statistics runs.
        CHECK(snap < c->warmup_s);
        CHECK(snap > c->model.params.at("snapshot_s"));
    }
}

// ================================================================================================
// The seed lattice: the gate, its scope, and the captured reference it was found in
// ================================================================================================

TEST_CASE("an arithmetic seed list is refused for a case with a reference scenario",
          "[validate][cases][lattice]") {
    // The list that caused all this is NOT an arithmetic progression - it steps 9000 once and
    // 8000 eighteen times - so what is detected is a RUN. The first version of this check tested
    // the whole list and let the real list through; that is why the run form is the one here.
    const std::vector<std::uint64_t> the_real_one{1,     9001,  17001,  25001,  33001,  41001,  49001,
                                                  57001, 65001, 73001,  81001,  89001,  97001,  105001,
                                                  113001, 121001, 129001, 137001, 145001, 153001};
    CHECK(longest_arithmetic_run(the_real_one) == 18);
    CHECK(seeds_contain_arithmetic_run(the_real_one));
    CHECK(seeds_contain_arithmetic_run({1001, 1002, 1003, 1004, 1005}));  // consecutive: a step of 1
    CHECK(seeds_contain_arithmetic_run({50, 40, 30, 20, 10}));            // descending counts too
    CHECK_FALSE(seeds_contain_arithmetic_run({1, 2, 3}));                 // three terms, two steps
    CHECK_FALSE(seeds_contain_arithmetic_run({1, 2, 3, 4}));              // four terms, three steps
    CHECK_FALSE(seeds_contain_arithmetic_run({1415, 9265, 3589, 7932, 3846}));
    CHECK_FALSE(seeds_contain_arithmetic_run({1, 2, 3, 5, 8, 13}));

    ValidationCase c = minimal();
    c.seeds = the_real_one;
    // Without a reference scenario the gate does not bind: our own generator shows no lattice on
    // such a list, which the next test measures.
    CHECK(c.validate().has_value());
    c.opnet_scenario = "SOMENET";
    auto refused = c.validate();
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().message.find("arithmetic ladder") != std::string::npos);
    CHECK(refused.error().message.find("19 of its seeds") != std::string::npos);
    // The escape hatch is an argument, not a flag.
    c.seeds_arithmetic_ok = "every compared statistic here is a constant";
    CHECK(c.validate().has_value());
    // ... and a list with no arithmetic structure needs no argument.
    c.seeds_arithmetic_ok.clear();
    c.seeds = {1415, 9265, 3589, 7932, 3846};
    CHECK(c.validate().has_value());

    SECTION("the shipped cases are on the right side of it") {
        const CaseCatalogue cat = builtin_cases();
        const ValidationCase* rip = cat.find("rip-convergence");
        REQUIRE(rip != nullptr);
        // The case this gate was written for. Its list must stay structureless AND must not carry
        // an excuse: it compares five random quantities, so the excuse would be false.
        CHECK_FALSE(seeds_contain_arithmetic_run(rip->seeds));
        CHECK(rip->seeds_arithmetic_ok.empty());
        const ValidationCase* eth = cat.find("eth-coax-bus-csmacd");
        REQUIRE(eth != nullptr);
        CHECK(seeds_contain_arithmetic_run(eth->seeds));
        CHECK_FALSE(eth->seeds_arithmetic_ok.empty());
    }
}

TEST_CASE("our own first draw is not a lattice over the seed list that latticed theirs",
          "[validate][cases][lattice]") {
    // This is what limits the gate above to cases with a reference scenario, and it is a
    // measurement rather than an assumption. Our generator is xoshiro256** seeded through
    // splitmix64, and a case's per-process stream is Rng(seed, (node << 32) | module, counter) -
    // see process::Module. Over the arithmetic list that made the reference's start times an
    // arithmetic progression, our first draw of every stream must show no ladder at all.
    const std::vector<std::uint64_t> arithmetic{1,     9001,  17001,  25001,  33001,  41001,  49001,
                                                57001, 65001, 73001,  81001,  89001,  97001,  105001,
                                                113001, 121001, 129001, 137001, 145001, 153001};
    REQUIRE(seeds_contain_arithmetic_run(arithmetic));
    for (std::uint64_t node = 0; node < 5; ++node) {
        std::vector<double> first;
        for (std::uint64_t seed : arithmetic) {
            rng::Rng r(seed, (node << 32) | 3u, 0);
            first.push_back(r.uniform01());
        }
        INFO("node " << node);
        const LatticeSignature l = lattice_signature(first);
        CHECK(l.applicable);
        CHECK_FALSE(l.detected);
        // And the draws cover their support the way a sample does: the largest gap between
        // adjacent order statistics stays under the 0.30 the seed criterion of
        // sim/docs/validation.md 12.1 asks of the reference side. The reference's own worst
        // router on this list had 0.45.
        std::vector<double> sorted = first;
        std::sort(sorted.begin(), sorted.end());
        double worst = 1.0 - sorted.back() + sorted.front();
        for (std::size_t i = 1; i < sorted.size(); ++i) worst = std::max(worst, sorted[i] - sorted[i - 1]);
        CHECK(worst <= 0.30);
    }
}

TEST_CASE("the rip case's captured reference is paired with its seeds and exact on every one",
          "[validate][cases][opnet][rip]") {
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase* c = cat.find("rip-convergence");
    REQUIRE(c != nullptr);
    auto bundle = load_reference_bundle(reference_root(), c->id);
    REQUIRE(bundle.has_value());
    REQUIRE(bundle->opnet.has_value());

    // The seed list and the capture must be the same runs. This is the check that catches a
    // reference left behind by a seed-list change - which is exactly what the 2026-12-10
    // re-capture had to do, and doing it by hand is how a stale opnet.ref survives.
    std::vector<std::uint64_t> ours = c->seeds;
    std::sort(ours.begin(), ours.end());
    const auto& first = bundle->opnet->entries.begin()->second;
    std::vector<std::uint64_t> theirs;
    for (const auto& [seed, v] : first.samples) theirs.push_back(seed);
    std::sort(theirs.begin(), theirs.end());
    CHECK(theirs == ours);

    const auto forms = closed_forms(*c);
    std::size_t exact = 0, statistical = 0;
    for (const auto& t : c->stats) {
        const std::string key = t.key.to_string();
        INFO(key);
        const ReferenceEntry* e = bundle->opnet->find(key);
        REQUIRE(e != nullptr);
        CHECK(e->samples.size() == c->seeds.size());
        // "Exact" is not a property of the comment, it is a property of the CAPTURE: every seed
        // gave the same number. That is the claim the case makes about 67 of its 72 statistics,
        // and reading it off the data is what makes this check worth running.
        const bool constant = std::all_of(e->samples.begin(), e->samples.end(), [&](const auto& p) {
            return p.second == e->samples.front().second;
        });
        if (!constant) {
            ++statistical;
            // A sample with spread must not be sitting on an arithmetic ladder: that is the seed
            // lattice of sim/docs/validation.md 12.1, which is what the first capture of this
            // case was and what the re-capture replaced.
            std::vector<double> v;
            for (const auto& [seed, x] : e->samples) v.push_back(x);
            CHECK_FALSE(lattice_signature(v).detected);
            continue;
        }
        // Every exact statistic, checked per seed against the closed form rather than on the
        // mean: an exact number that disagreed on one seed must not be averaged away. This is
        // also the check that says the capture really is seed-independent where the case claims
        // it is.
        ++exact;
        const double expect = forms.at(key);
        const double tol = t.band.half_width(expect);
        REQUIRE(tol > 0);
        for (const auto& [seed, v] : e->samples) {
            INFO("seed " << seed << ": reference " << v << " vs closed form " << expect);
            CHECK(std::abs(v - expect) <= tol);
        }
    }
    // 67 exact (two global traffic figures, three message counts sent, two received, 60 table
    // metrics) and five convergence times. These two numbers are what the case CLAIMS; raising
    // either one is a deliberate act.
    CHECK(exact == 67);
    CHECK(statistical == 5);

    // And the one of those five that has a closed form is within the case's own band of it, on
    // BOTH sides. This is the only statistic of the case where the reference, our model and
    // theory meet; sim/docs/validation.md 12.2 derives it.
    const std::string r2 = "r2.ip|Harness.RIP convergence time (pre-break)|last";
    const ReferenceEntry* e2 = bundle->opnet->find(r2);
    REQUIRE(e2 != nullptr);
    std::vector<double> v2;
    for (const auto& [seed, x] : e2->samples) v2.push_back(x);
    auto s2 = summarize(v2);
    REQUIRE(s2.has_value());
    const double theory = forms.at(r2);
    const StatTarget* t2 = c->find_stat(r2);
    REQUIRE(t2 != nullptr);
    INFO("reference mean " << s2->mean << " vs closed form " << theory);
    CHECK(std::abs(s2->mean - theory) <= t2->band.half_width(theory));
    // The closed form is the maximum of two uniform(5, 10) draws, so the reference's own sample
    // has to live inside that support. A capture that strayed outside it would mean the start
    // times are not what the case says they are.
    CHECK(s2->min >= 5.0);
    CHECK(s2->max <= 10.0);
}

TEST_CASE("the rip case's note counts the capture channels it describes", "[validate][cases][rip]") {
    // The opnet_note is what `netlab-validate show rip-convergence` prints as the scenario's
    // description, and it said "six vector statistics" while the case declared seven for six
    // weeks. A count in prose that contradicts the case is worse than no count.
    const CaseCatalogue cat = builtin_cases();
    const ValidationCase* c = cat.find("rip-convergence");
    REQUIRE(c != nullptr);
    std::size_t probe_collected = 0;
    for (const auto& t : c->stats)
        if (!t.opnet_pattern.empty()) ++probe_collected;
    CHECK(probe_collected == 7);
    static const char* const kNumber[] = {"zero", "one",  "two",   "three", "four",
                                          "five", "six",  "seven", "eight", "nine"};
    REQUIRE(probe_collected < 10);
    const std::string claim = std::string(kNumber[probe_collected]) + " vector statistics";
    INFO(c->opnet_note);
    CHECK(c->opnet_note.find(claim) != std::string::npos);
}
