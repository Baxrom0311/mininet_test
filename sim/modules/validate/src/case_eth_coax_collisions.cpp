#include "case_eth_coax_collisions.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "netlab/ethernet/builder.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/ethernet/shared.hpp"
#include "netlab/kernel/simulation.hpp"
#include "netlab/process/module.hpp"
#include "netlab/results/writer.hpp"

namespace netlab::validate {
namespace {

namespace fs = std::filesystem;

// Two segments, named after the two operating points they carry. "a" is the lightly loaded one.
constexpr int kSegments = 2;
constexpr const char* kSegmentPrefix[kSegments] = {"a", "b"};
// There is no segment-separation constant here, and there cannot be: a netlab bus is a list of tap
// offsets with no geometry at all, so two media are independent by construction. The reference
// scenario has to place them, and puts them 500 m apart in its metre grid; that number lives in
// the generator and in the case notes, not here.

std::string dist_spec(const char* name, double value) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s (%.17g)", name, value);
    return buf;
}

// A stable 64-bit digest of the run configuration, so the run directory's meta.bin identifies
// what produced it. FNV-1a over a canonical string: std::hash would be implementation defined
// and this value is written to a file.
std::uint64_t config_digest(const ValidationCase& c, const RunRequest& rq) {
    std::string s = c.id + "|" + std::to_string(c.duration_s) + "|" + std::to_string(c.warmup_s) + "|" +
                    std::to_string(rq.seed) + "|" + std::to_string(rq.partitions) + "|" + std::to_string(rq.threads);
    for (const auto& [k, v] : c.model.params) {
        char buf[48];
        std::snprintf(buf, sizeof buf, "%.17g", v);
        s += "|" + k + "=" + buf;
    }
    std::uint64_t h = 1469598103934665603ull;
    for (char ch : s) {
        h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
        h *= 1099511628211ull;
    }
    return h;
}

StatTarget stat(std::string owner, std::string name, Reduction red, std::string title, std::string unit,
                EquivalenceBand band, std::string opnet_pattern, std::string comment) {
    StatTarget t;
    t.key = StatKey{std::move(owner), std::move(name), red};
    t.title = std::move(title);
    t.unit = std::move(unit);
    t.band = band;
    t.opnet_pattern = std::move(opnet_pattern);
    t.comment = std::move(comment);
    return t;
}

// The five statistics of one segment. `label` is what the report prints beside them ("30%"), and
// `relative_band` is this segment's own band per statistic, sized in
// sim/validation/cases/eth-coax-collisions.md from the measured spread of the two samples.
//
// EVERY reduction here is `Sum` or `Mean`, and that is a property of the capture route rather than
// a preference: these numbers are captured from a SUMMARY export of the reference simulator
// (one row per statistic, clipped to the measurement window), whose columns are a count, a sample
// mean and the extremes. `sum-per-time` and `count-per-time` are refused from a summary export by
// `header_value()` - its columns describe a file and not a window - so a rate is compared as the
// window's `Sum` instead, which is the same claim divided by a window length both sides share.
std::vector<StatTarget> segment_stats(int segment, const char* label, double band_load, double band_carried,
                                      double band_collisions, double band_attempts, double band_delay) {
    const std::string owner = coax_station_name(segment, 2) + ".mac";
    const std::string node = coax_station_name(segment, 2);
    const auto pattern = [&](const char* name) { return "..." + node + ".mac.Ethcoax." + name; };
    const std::string at = std::string(" (") + label + ")";
    return {
        stat(owner, "Ethcoax.Load (bits/sec)", Reduction::Sum, "offered payload" + at, "bits in the window",
             EquivalenceBand{.relative = band_load}, pattern("Load (bits/sec)"),
             "THE CONTROL of this case, and the only statistic in it with a closed form: the MAC was handed one "
             "payload per generator firing, so the window's sum is payload x (frames offered), whose expectation is "
             "payload x window / interval. It says that the two simulators' generators really do offer the same "
             "Poisson traffic - if they did not, every other number would differ for a reason that has nothing to do "
             "with CSMA/CD. It is a COUNT of a Poisson process, so its own relative spread is 1/sqrt(n) and the band "
             "is sized from that, not from a hope of exactness."),
        stat(owner, "Ethcoax.Traffic Received (bits/sec)", Reduction::Sum, "carried payload" + at,
             "bits in the window", EquivalenceBand{.relative = band_carried}, pattern("Traffic Received (bits/sec)"),
             "the carried load: the payload the probed station's MAC decapsulated and passed up, which is what its "
             "left-hand neighbour successfully delivered. NO analytic reference. It would equal the offered load if "
             "nothing were ever discarded, but the attempts statistic shows samples at the 16-attempt limit at the "
             "loaded point, so 'offered = carried' is a bound and not a closed form, and this harness does not "
             "present a bound as a reference."),
        stat(owner, "Ethcoax.Collision Count", Reduction::Sum, "collisions" + at, "collisions in the window",
             EquivalenceBand{.relative = band_collisions}, pattern("Collision Count"),
             "the MAC's own collision counter. MEASURED on both sides: one sample of value 1.0 per collision the "
             "station takes part in (variance 0, min 1, max 1 in the reference's summary export), so the window's sum "
             "IS the number of collisions. NO analytic reference: 1-persistent CSMA/CD with a Poisson offered process "
             "has no closed form for it. This is the statistic the case exists for - it is identically 0 in the "
             "collision-free sibling case."),
        stat(owner, "Ethcoax.Transmission Attempts", Reduction::Mean, "attempts per frame" + at, "attempts",
             EquivalenceBand{.relative = band_attempts}, pattern("Transmission Attempts"),
             "one sample per frame whose transmission finished, carrying the number of attempts it cost. Above 1 "
             "here, which is the whole difference from the sibling case, where it is exactly 1 on both sides. NO "
             "analytic reference. Note the one ambiguity, identical on both sides: a sample of 16 is either a frame "
             "that succeeded on its sixteenth attempt or one the MAC gave up on, and neither the statistic nor the "
             "summary export can tell them apart."),
        stat(owner, "Ethcoax.Delay (sec)", Reduction::Mean, "mean frame delay" + at, "sec",
             EquivalenceBand{.relative = band_delay}, pattern("Delay (sec)"),
             "the LOCAL frame delay of the probed station, from the instant the frame is built at the sending MAC to "
             "the instant it is decapsulated at the receiving one - so it contains the queueing, the deference, every "
             "backoff and every failed attempt, the transmission time and one tap-to-tap propagation. The local "
             "statistic and not the global one: the global Ethcoax.Delay (sec) mixes the two segments, which would "
             "make it a weighted average of two operating points and therefore meaningless. NO analytic reference; "
             "its floor, frame time + one tap spacing, is checked as an invariant in tests/test_cases.cpp instead."),
    };
}

}  // namespace

std::string coax_station_name(int segment, int index) {
    return std::string(kSegmentPrefix[segment == 0 ? 0 : 1]) + std::to_string(index);
}

Result<CoaxLoadPoint> coax_load_point(const Params& p, int segment) {
    if (segment != 0 && segment != 1) return fail(Errc::InvalidArgument, "segment must be 0 or 1");
    auto stations = param(p, "stations");
    auto rate = param(p, "data_rate_bps");
    auto payload = param(p, "payload_bits");
    auto tap = param(p, "tap_delay_s");
    auto interval = param(p, segment == 0 ? "interval_a_s" : "interval_b_s");
    if (!stations) return std::unexpected(stations.error());
    if (!rate) return std::unexpected(rate.error());
    if (!payload) return std::unexpected(payload.error());
    if (!tap) return std::unexpected(tap.error());
    if (!interval) return std::unexpected(interval.error());
    if (!(*stations >= 2) || !(*rate > 0) || !(*payload > 0) || !(*tap >= 0) || !(*interval > 0))
        return fail(Errc::InvalidArgument,
                    "the collision case needs stations >= 2, a positive rate, payload and interarrival and a "
                    "non-negative tap delay");
    CoaxLoadPoint lp;
    lp.interval_s = *interval;
    lp.frame_bits = *payload + static_cast<double>(ethernet::kMacHeaderSize);
    lp.frame_time_s = lp.frame_bits / *rate;
    lp.ifs_s = static_cast<double>(ethernet::kIfsSize) / *rate;
    lp.offered_frame_util = *stations * lp.frame_time_s / lp.interval_s;
    lp.offered_channel_util = *stations * (lp.frame_time_s + lp.ifs_s) / lp.interval_s;
    lp.offered_payload_bps = *payload / lp.interval_s;
    lp.min_delay_s = lp.frame_time_s + *tap;
    return lp;
}

// ---- the runner --------------------------------------------------------------------------------
//
// Two INDEPENDENT 10Base2 coaxial segments in one model, each with `stations` stations built from
// the ethernet module's own process models through `EthBuilder` - the same module graph as the
// collision-free `eth-coax-bus-csmacd` case. The only differences are the ones that make
// contention happen, and each is deliberate:
//
//   * the interarrival distribution is EXPONENTIAL. The offered process is Poisson, so the
//     segment's load is a well-defined number and the contention is not a property of a periodic
//     phase relationship that the two simulators might break differently.
//   * every station starts at the same instant. The sibling case staggers the starts by
//     interval/N precisely to make collisions impossible; here they are the subject.
//   * the two segments carry DIFFERENT offered loads, so one run measures two operating points
//     with the same seed. That is what lets the case say something about a curve rather than
//     about one dot, and it costs one run instead of two on each side.
//
// Station i of a segment sends to station i+1, the last one back to its left-hand neighbour, so
// every frame travels exactly one tap spacing and the propagation term of the delay statistic is
// the same for every frame - exactly as in the sibling case.
Result<RunOutcome> run_eth_coax_collisions(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    const Params& p = c.model.params;
    const double stations_d = param_or(p, "stations", 6);
    if (!(stations_d >= 2 && stations_d <= 64))
        return fail(Errc::InvalidArgument, "parameter 'stations' must be in [2, 64]");
    const auto stations = static_cast<int>(stations_d);
    const double rate = param_or(p, "data_rate_bps", ethernet::kRate10M);
    const double tap_delay = param_or(p, "tap_delay_s", 1.5e-7);
    const double payload = param_or(p, "payload_bits", 8000);
    const double start = param_or(p, "start_s", 0.1);
    const double probe_d = param_or(p, "probe_station", 2);
    if (!(probe_d >= 0 && probe_d < stations_d))
        return fail(Errc::InvalidArgument, "parameter 'probe_station' must name one of the stations");

    // Both operating points have to be IN the contention regime, and the runner refuses the case
    // if either is not. This is the mirror image of the sibling case's guard: that one refuses an
    // operating point where collisions are possible, because its reference numbers are exact only
    // while they are not; this one refuses an operating point where they are impossible or where
    // the segment is over capacity, because then the numbers it compares measure nothing (no
    // collisions at all) or nothing stationary (an unbounded queue, whose delay is a function of
    // the run length and not of the model).
    //
    // The lower bound is NOT the sibling case's collision-free condition read backwards: that
    // condition is about a *staggered periodic* schedule, and this case's offered process is
    // Poisson, so collisions occur at any positive load (every arrival that finds the medium busy
    // defers, and two deferred stations start together when it goes free). What the lower bound has
    // to rule out is an operating point so light that the collision counter is too sparse for a
    // comparison to say anything. A fraction u of the channel busy means roughly a fraction u of
    // the arrivals defer, so at u = 0.1 a station collides on the order of once per ten frames,
    // which over this case's window is thousands of samples. The upper bound is the 1-persistent
    // CSMA/CD channel's own efficiency bound 1/(1 + 5a) with a = span/frame time, kept at 90 % of
    // it: above that the offered load exceeds what the medium can carry, the queue is not
    // stationary, and the delay statistic would measure the run length instead of the model.
    constexpr double kMinChannelUtil = 0.1;
    for (int s = 0; s < kSegments; ++s) {
        auto lp = coax_load_point(p, s);
        if (!lp) return std::unexpected(lp.error());
        const double span_s = tap_delay * static_cast<double>(stations - 1);
        const double a = span_s / lp->frame_time_s;
        const double capacity = 1.0 / (1.0 + 5.0 * a);
        if (!(lp->offered_channel_util > kMinChannelUtil))
            return fail(Errc::InvalidArgument,
                        std::string("segment ") + kSegmentPrefix[s] +
                            " offers less than 10% of the channel, which is too light for the collision counter to "
                            "carry a comparison: this case exists for the contention regime");
        if (!(lp->offered_channel_util < 0.9 * capacity))
            return fail(Errc::InvalidArgument,
                        std::string("segment ") + kSegmentPrefix[s] +
                            " offers more than 90% of the CSMA/CD channel's own efficiency bound 1/(1 + 5a): the "
                            "queue would not be stationary and the delay statistic would measure the run length");
    }

    // The medium and every tap of ONE segment must share a partition (the lookahead between two
    // taps is the tap distance), but the two segments exchange no events at all, so the model can
    // be cut in two - which is one partition more than any other bus case in the catalogue can
    // offer. Beyond two there is nothing left to cut.
    const std::uint32_t requested = rq.partitions == 0 ? 1u : rq.partitions;
    const std::uint32_t eff_partitions = requested >= 2 ? 2u : 1u;
    process::Network net({.seed = rq.seed, .partitions = eff_partitions, .threads = rq.threads});
    ethernet::EthShared shared;
    ethernet::EthBuilder b(net, shared);

    std::vector<std::vector<ethernet::CoaxStation>> st(kSegments);
    for (int s = 0; s < kSegments; ++s) {
        auto lp = coax_load_point(p, s);
        if (!lp) return std::unexpected(lp.error());
        const auto part = static_cast<kernel::PartitionId>(static_cast<std::uint32_t>(s) % eff_partitions);
        auto bus = b.add_bus(std::string("coax") + kSegmentPrefix[s], stations, rate, part);
        st[static_cast<std::size_t>(s)].reserve(static_cast<std::size_t>(stations));
        for (int i = 0; i < stations; ++i) {
            b.set_tap_offset(bus, i, SimTime::from_seconds(tap_delay * static_cast<double>(i)));
            ethernet::StationOptions opt;
            // The address is the station's index over the WHOLE model, which is what the reference
            // side's network-wide auto-assignment produces for the same creation order (measured:
            // the probed station of each segment really does receive its neighbour's traffic). The
            // numbers themselves are arbitrary - only who sends to whom is compared - but keeping
            // them equal makes the two scenarios readable side by side.
            opt.address = s * stations + i;
            opt.with_traffic_stack = true;
            opt.interarrival = dist_spec("exponential", lp->interval_s);
            opt.packet_size = dist_spec("constant", payload);
            opt.start_time = start;
            st[static_cast<std::size_t>(s)].push_back(
                b.add_coax_station(coax_station_name(s, i), bus, i, opt, part));
        }
    }
    for (int s = 0; s < kSegments; ++s) {
        for (int i = 0; i < stations; ++i) {
            const std::int64_t dest = s * stations + (i + 1 < stations ? i + 1 : i - 1);
            const ethernet::CoaxStation& station = st[static_cast<std::size_t>(s)][static_cast<std::size_t>(i)];
            net.set_attr(station.mac_if, "low dest address", process::AttrValue{dest});
            net.set_attr(station.mac_if, "high dest address", process::AttrValue{dest});
        }
    }

    if (auto r = net.run_until(SimTime::from_seconds(c.duration_s)); !r)
        return fail(Errc::Run, "the loaded coax run was refused by the engine");
    const auto errors = net.errors();
    if (!errors.empty()) return fail(Errc::Run, "the loaded coax run reported an error: " + errors.front().message);

    std::error_code ec;
    fs::create_directories(rq.out_dir, ec);
    if (ec) return fail(Errc::Io, "cannot create " + rq.out_dir.string() + ": " + ec.message());
    results::RunMeta meta;
    meta.run_id = rq.seed;
    meta.seed = rq.seed;
    meta.config_hash = config_digest(c, rq);
    auto w = results::RunWriter::create(rq.out_dir, meta);
    if (!w) return fail(Errc::Io, "cannot create run directory " + rq.out_dir.string() + ": " + w.error().message);
    if (auto r = net.write_results(*w); !r) return fail(Errc::Io, "writing results failed: " + r.error().message);
    if (auto r = w->close(); !r) return fail(Errc::Io, "closing the run directory failed: " + r.error().message);

    RunOutcome out;
    out.seed = rq.seed;
    out.dir = rq.out_dir;
    out.events = net.sim().events_executed();
    out.partitions = eff_partitions;
    out.threads = rq.threads == 0 ? 1u : rq.threads;
    return out;
}

// ---- the case ----------------------------------------------------------------------------------

ValidationCase eth_coax_collisions_case() {
    ValidationCase c;
    c.id = "eth-coax-collisions";
    c.title = "Loaded coaxial Ethernet: collisions, attempts per frame, carried load and frame delay";
    c.description =
        "Two independent 10Base2 coaxial segments in one model, six stations each, built from the "
        "ethernet module's own process models through EthBuilder - the same module graph as "
        "eth-coax-bus-csmacd. Each station offers a POISSON stream of 1000-byte payloads to its "
        "neighbour and they all start at the same instant, so the stations contend: deference, "
        "collisions, the truncated binary exponential backoff, the 32-bit jam and the 16-attempt "
        "retransmission limit all fire. The two segments carry different offered loads - about 30% "
        "and about 69% of the channel including the interframe gap - so one run measures two "
        "operating points with the same seed and the comparison is about a curve rather than about "
        "one dot. NOTHING HERE IS EXACT and nothing here can be: the backoff draws random numbers "
        "from our own streams, so no per-seed number can agree with the reference simulator's and "
        "only the aggregate over the seed list can. The bands are therefore sized from the measured "
        "spread of the two samples, and the four quantities the case exists for - the collision "
        "count, the carried load, the mean frame delay and the mean number of transmission "
        "attempts per frame, which is well above 1 here - have no closed form at all. Only the "
        "offered load has one, and it is in the case as the control that says the two generators "
        "really do offer the same traffic.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "eth-coax-collisions";
    c.model.params = {{"stations", 6.0},
                      {"data_rate_bps", 1e7},
                      {"tap_delay_s", 1.5e-7},
                      {"payload_bits", 8000.0},
                      {"interval_a_s", 0.0168},
                      {"interval_b_s", 0.0072},
                      {"start_s", 0.1},
                      {"probe_station", 2.0}};
    c.seeds = {1,     4001,  8001,  12001, 16001, 20001, 24001, 28001, 32001, 36001,
               40001, 44001, 48001, 52001, 56001, 60001, 64001, 68001, 72001, 76001};
    // The lattice gate of `validate()` (sim/docs/validation.md section 12.1) binds this case and
    // this is the ONE shipped case whose argument is not "nothing here has a spread". Everything
    // it compares has one, so the honest answer is a bound and an open item rather than a
    // dismissal:
    c.seeds_arithmetic_ok =
        "NOT because nothing here is random - everything this case compares is. The bound instead. "
        "What section 12.1 measured is a lattice in the FIRST draw of each run: with seeds on a "
        "ladder the reference's first draw walks an arithmetic progression modulo its support, "
        "which decided rip-convergence because the statistic compared there IS essentially that "
        "one draw per router. Here every compared number is a sum or a mean over the 1488 (segment "
        "a) or 3472 (segment b) frames one run offers, each costing its own draw, so the single "
        "draw the lattice is measured to control contributes O(1/n) of it. The capture also "
        "behaves like a sample and not like a lattice where that can be checked: the 20 offered "
        "loads have a relative sd of 2.56 % on segment a against the 2.59 % that 1488 independent "
        "Poisson arrivals would give, and 2.07 % on segment b against 1.70 % for 3472. And the "
        "disagreements this case reports are 6.5x effects, two orders above the 8 %-of-support "
        "bias section 12.1 measured. What is NOT excluded is a correlation between runs in the "
        "later draws, which nothing has measured either way, so the right fix stands as an open "
        "item: re-capture these 20 runs over a sampled seed list and check that the verdict is "
        "the same 4 pass / 5 fail / 1 inconclusive. Until then the four passes and the one "
        "inconclusive verdict are the parts to distrust; the five failures are not close calls.";
    c.duration_s = 30.0;
    c.warmup_s = 5.0;
    c.partitions = 2;
    c.threads = 2;
    // THE BANDS, every one of them sized from the MEASURED spread of the two 20-seed samples and
    // fixed before the difference of their means was looked at. The rule, applied mechanically to
    // all ten:
    //
    //     band = 3 * se(difference) / |reference mean|,
    //     se(difference) = sqrt(sd_ours^2 + sd_reference^2) / sqrt(20)
    //
    // Three standard errors: a band narrower than that would call the two samples' own noise a
    // disagreement, and a band wider would stop discriminating. The sds that produced these
    // numbers, and the arithmetic, are in sim/validation/cases/eth-coax-collisions.md section 6;
    // tests/test_case_eth_coax_collisions.cpp re-derives a lower bound for each one from the
    // captured sample itself, so a band cannot later be widened without the test saying so.
    //
    // Note how different they are from one another - 0.95 % on the attempts per frame of the light
    // segment, 10.7 % on the frame delay of the loaded one. That is not a judgement about which
    // quantity matters; it is what the measurement says about how noisy each one is over 20
    // replications, and inventing one band for all ten would have been either useless or false.
    //                                   load      carried   collisions attempts  delay
    c.stats = segment_stats(0, "30%", 0.02696, 0.02981, 0.07631, 0.009452, 0.01278);
    for (auto& t : segment_stats(1, "69%", 0.01717, 0.01855, 0.03249, 0.01299, 0.1069))
        c.stats.push_back(std::move(t));
    c.opnet_scenario = "NLCOL-load2";
    c.opnet_probe = "NLCOL-load2";
    c.opnet_record_gstats = false;
    c.opnet_note =
        "The reference scenario is built by an EMA program, not in the GUI: `NLCOLgen.em.c` under "
        "~/netlab-oracles/opnet/ema/ writes NLCOL-load2.nt.m and NLCOL-load2.pb.m straight into "
        "the model directory, from the invocation `NLCOLgen.dev32.i0.em.x NLCOL-load2 5e-9 30 6 "
        "0.0168 0.0072 8000 0.1 2` (base name, bus delay s/m, tap spacing m, stations, "
        "interarrival A s, interarrival B s, PAYLOAD BITS, start s, probed station index). Every "
        "file it writes starts with NLCOL, because the VM is shared. What it builds: a fixed "
        "subnet 'seg' whose grid unit is METRES holding TWO 'eth_coax' bus links at 10 Mbit/s with "
        "per-metre delay 5e-9 s/m - 'coaxa' along y = 0 and 'coaxb' along y = 500 m - with six "
        "`nl_ethcoax_station` nodes 30 m apart on each (a0..a5, b0..b5) and one 'eth_tap' per node "
        "binding <node>.bus_tx0/<node>.bus_rx0 to its own bus at the node's x. Two adjacent taps "
        "are therefore 150 ns apart and a segment spans 150 m, inside 10Base2's 185 m. Each node "
        "carries three promoted attribute values: Lowest = Highest Destination Address = the "
        "neighbour's ADDRESS, and the compound Traffic Generation Parameters set to Start Time "
        "constant(0.1) - the same instant for every station, unlike the staggered sibling case - "
        "ON State Time constant(1e6), OFF State Time constant(0), Packet Size constant(1000) and "
        "Interarrival Time EXPONENTIAL(0.0168) on segment a, exponential(0.0072) on segment b. "
        "MEASURED and inherited from the sibling case: Packet Size is in BYTES, so 1000 is this "
        "case's 8000-bit payload. ADDRESSING, which is this scenario's own risk: the station model "
        "auto-assigns its MAC address through a NETWORK-WIDE rendezvous, so with twelve MACs the "
        "second segment does not get the addresses 0..5; the generator assumes the k-th MAC "
        "created gets address k and gives segment s the block [6s, 6s+6). That is checked by "
        "measurement rather than trusted - a wrong block makes the probed station's Traffic "
        "Received a statistic the run never writes, which build_reference refuses by name - and "
        "the first run showed the probed station of each segment receiving its neighbour's full "
        "offered load. `nl_ethcoax_station` is `ethcoax_station_adv` pointed at the repaired "
        "`nl_sink` copy (issue E-V4 in sim/docs/ethernet.md), exactly as in the sibling case. The "
        "probe list of the same base name carries five node probes on the mac module of a2 and of "
        "b2 and nothing else, all with capture mode \"normal\". CAPTURE: not through "
        "`netlab-validate capture-reference`, which hardcodes the series export - at this "
        "operating point that is tens of megabytes per seed - but through "
        "~/netlab-oracles/opnet/ema/capture-eth-coax-collisions.sh, which builds the same commands "
        "fetch_reference.sh builds in `vector_header` mode clipped to the window, writes the same "
        "staging header, and submits the whole seed list as ONE batch because the VM's poller runs "
        "one batch at a time and is shared. `netlab-validate parse-export --case "
        "eth-coax-collisions` then turns the twenty staging files into opnet.ref offline. Full "
        "notes: sim/validation/cases/eth-coax-collisions.md.";
    return c;
}

}  // namespace netlab::validate
