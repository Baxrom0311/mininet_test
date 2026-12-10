#include "case_eth_switched_lan.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "netlab/ethernet/builder.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/ethernet/shared.hpp"
#include "netlab/process/module.hpp"

namespace netlab::validate {
namespace {

// ---- the case --------------------------------------------------------------------------------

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

}  // namespace

ValidationCase eth_switched_lan() {
    ValidationCase c;
    c.id = "eth-switched-lan";
    c.title = "Switched Ethernet LAN: end-to-end delay through the switch, load per port, forwarded traffic";
    c.description =
        "Four stations on four full-duplex 10 Mbit/s links into the four ports of one learning "
        "bridge, built through EthBuilder out of the ethernet module's own process models: the "
        "station MAC in full-duplex mode, the point-to-point transceivers, and the three bridge "
        "processes (dispatch, MAC relay entity, spanning-tree entity) that the studied "
        "`ethernet<N>_switch_adv` node models are assembled from. The stations talk in pairs "
        "(s0<->s1, s2<->s3), so every frame crosses the switch between two different ports and "
        "no frame is ever destined for the LAN it arrived from. Each station offers one 1000-bit "
        "payload every 10 ms with the start times staggered by interval/stations, which puts "
        "2.5 ms between consecutive frames anywhere in the switch against 120.8 us of frame and "
        "2 us of relay service time - so the relay is never busy when a frame arrives, no output "
        "port ever queues and the end-to-end delay is exact rather than statistical. "
        "What that makes checkable: the end-to-end delay is 2 x 1208/1e7 + 2 x 5e-7 + 1/500000 = "
        "244.6 us, which is the only combination of two store-and-forward transmissions, two "
        "propagation delays and one relay service time that produces that number, so the case "
        "pins all three terms at once - including that the delay statistic is NOT restarted at "
        "the bridge port (a bridge port does not decapsulate a data frame, so the frame carries "
        "its original submit instant across the switch). It also pins what Load counts on each "
        "side of the bridge: the station MAC is handed a 1000-bit payload and the switch's egress "
        "port MAC is handed the whole 1208-bit frame, so the two Load statistics differ by "
        "exactly the 208-bit MAC header. The bridge's own forwarded-traffic rate is the test of "
        "the filtering database: one forwarded copy per frame means every destination was learned "
        "and nothing was flooded (flooding would treble it), and nothing was lost. "
        "The transient this operating point deliberately steps over is the spanning tree: with "
        "`Switch Sim Efficiency` enabled - the default on both sides - the forward delay is 2 s "
        "and a non-edge port reaches Forwarding after two of them, so the generators start at 5 s "
        "and the measurement window starts at 10.0005 s.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "eth-switched-lan";
    // Every parameter and why it has this value (the full argument is in
    // sim/validation/cases/eth-switched-lan.md):
    //  stations 4        - the four-port switch node model is the smallest one that gives two
    //                      INDEPENDENT station pairs, so a port's load is not the whole LAN's and
    //                      the forwarded count is a sum over flows rather than one flow's count.
    //  data_rate_bps 1e7 - 10BaseT. At 10 Mbit/s the 1208-bit frame takes 120.8 us, so the two
    //                      transmission terms dominate the delay and a one-bit frame-geometry
    //                      error is 1e-7 s - 3.3e6 times the 3e-14 band.
    //  link_delay_s 5e-7 - propagation on one link: 500 ns is about 100 m of copper at 2e8 m/s,
    //                      which is the 10BaseT segment limit. Non-zero on purpose, and the delay
    //                      contains exactly TWO of them, which is what distinguishes an
    //                      end-to-end delay from a one-hop one.
    //  payload_bits 1000 - above the 512-bit minimum frame, so no padding: the frame on the wire
    //                      is exactly payload + 208 bits, preamble included.
    //  interval_s 0.01   - 100 frames/s per station, 400 frames/s through the switch: 4.8 % of
    //                      one port. interval/stations = 2.5 ms per slot against 120.8 us of
    //                      frame and 2 us of relay service, so the switch is never congested and
    //                      the case measures the store-and-forward delay and not a queue.
    //  start_s 5.0       - after the spanning tree has converged (two 2 s forward delays under
    //                      the simulation-efficiency default), so no frame in the window is
    //                      filtered by a Listening or Learning port, and station i starts one
    //                      slot later than station i-1.
    //  service_rate_pps 500000 - the switch's `Packet Service Rate`, left at the default on both
    //                      sides; it is a parameter of the case because the delay depends on it.
    c.model.params = {{"stations", 4.0},
                      {"data_rate_bps", 1e7},
                      {"link_delay_s", 5e-7},
                      {"payload_bits", 1000.0},
                      {"interval_s", 0.01},
                      {"start_s", 5.0},
                      {"service_rate_pps", 500000.0}};
    // Ten widely separated seeds, the same list as the coax case and the same list on the
    // reference side, so the two sets of runs are paired. They are NOT ten replications, and that
    // is measured: the ten reference exports are byte-identical below their provenance header and
    // all ten of our runs produce 950166 events and an identical statistic listing, so the seed
    // reaches nothing either side samples and each side carries ONE distinct observation
    // reproduced ten times. The ten runs therefore buy reproducibility of both pipelines end to
    // end, not a confidence interval - this case claims none, and its verdict is one comparison of
    // two deterministic numbers against an arithmetic band. See sim/docs/validation.md section 6,
    // the `meta seed-sensitivity` line of opnet.ref, and the test in tests/test_cases.cpp that
    // keeps the ten samples bit-identical so a recapture with real spread cannot inherit this
    // claim.
    c.seeds = {1, 9001, 17001, 25001, 33001, 41001, 49001, 57001, 65001, 73001};
    // The lattice gate of `validate()` (sim/docs/validation.md section 12.1): an arithmetic seed
    // list makes the reference simulator's first draw a rank-1 lattice, so a case that estimates
    // anything from the spread of such a list may not use one. This case may, and the reason is
    // measured rather than argued:
    c.seeds_arithmetic_ok =
        "every statistic this case compares has ZERO spread on both sides - all ten samples of all "
        "six statistics in opnet.ref are bit-identical, and our own side is deterministic by "
        "construction. The seed list therefore PROVES reproducibility instead of estimating a "
        "distribution, so the lattice of first draws an arithmetic list produces on the reference "
        "side has no mean, no spread and no p-value of this case to bias. A case that compares one "
        "random quantity cannot reuse this argument.";
    // The window is deliberately offset off the source write instants, which is the rule
    // sim/docs/validation.md section 8 step 4 took out of the coax capture: a window edge that
    // coincides with a write instant lets a few picoseconds of the reference simulator's own
    // clock drift decide a whole sample. Station i writes at 5.0 + 0.0025 i + 0.01 k, so the
    // nearest write instant to either edge is 500 us away - and the window length stays a whole
    // number of intervals (90 s = 9000 of them per station), which is what keeps the sums exact.
    c.warmup_s = 10.0005;
    c.duration_s = 100.0005;
    // The switch's modules share the bridge's state and must stay in one partition, but a
    // full-duplex point-to-point link may cross one, so the runner places station i on partition
    // i % partitions and the switch on partition 0. The case itself asks for one partition: the
    // lookahead between two partitions here is the 500 ns link delay, so a conservative cut would
    // pay 180 million barriers over the 90 s window for no new coverage. `netlab-validate
    // determinism` is what exercises the cut, on the reduced variant in the test suite.
    c.partitions = 1;
    c.threads = 1;
    c.stats = {
        // 1. The end-to-end frame delay. MEASURED on the reference side (one 15 s run, then the
        // ten-seed capture): the installed ethernet MAC registers `Ethernet.Delay (sec)` once
        // locally and once GLOBALLY, and the global one appears in an export under the bare
        // hierarchical name with no node path - exactly like the coax MAC's. The number is
        // 0.00024460000000026 s with variance 0 on every station, which is the closed form
        // 2*(1000+208)/1e7 + 2*5e-7 + 1/500000 and nothing else.
        // BAND, sized from the arithmetic before any result was looked at: both simulators form
        // the delay as the difference of two absolute simulation times held as DOUBLES (ours puts
        // the submit instant in the frame as a double in seconds), so each sample lands on the
        // double grid at its own instant and carries up to ulp(t); a window mean is an average of
        // such samples and carries the same; the difference of the two sides' means is bounded by
        // 2 * ulp(duration_s) = 2.84e-14 s for a 100 s run. Declared 3e-14 and pinned to
        // 2 * ulp(duration_s) by tests/test_cases.cpp, exactly as for eth-coax-bus-csmacd. No
        // relative term: the noise is ulp(TIME) and has nothing to do with the size of the delay.
        stat("(global)", "Ethernet.Delay (sec)", Reduction::Mean, "end-to-end frame delay", "sec",
             EquivalenceBand{.absolute = 3e-14}, "Ethernet.Delay (sec)",
             "exact: 2 x (payload + 208)/rate + 2 x link delay + 1/service rate = 2 x 120.8 us + 2 x 0.5 us + 2 us "
             "= 244.6 us. The frame is transmitted twice (store and forward), propagates twice, and waits once for "
             "the bridge's relay. It is the SAME statistic as the coax case's one-hop delay, which is what makes "
             "the comparison sharp: the statistic spans the sending MAC's encapsulation to the receiving MAC's "
             "decapsulation, and a bridge port does not decapsulate a data frame, so the submit instant survives "
             "the switch instead of being restarted there."),
        // 2. and 3. The carried load on the station side of the bridge, offered at s0 and
        // arriving at s1. Local statistics on the reference side, so the probe route.
        stat("s0.mac", "Ethernet.Load (bits/sec)", Reduction::SumPerTime, "offered load, station port", "bits/sec",
             EquivalenceBand{.absolute = 1e-9, .relative = 1e-12}, "...s0.mac.Ethernet.Load (bits/sec)",
             "exact: payload/interval = 100 kbit/s. What the station MAC was handed by its LLC, which is a PAYLOAD "
             "and not a frame - the switch port's Load below is the same traffic counted as frames. MEASURED and "
             "NOT a difference: this statistic is an impulse on both sides (the reference writes the 1000 and the 0 "
             "at the same timestamp), unlike the coax MAC's `Ethcoax.Load`, whose falling edge the reference holds "
             "for the frame transmission time - ethernet issue E-V5 applies to the coax MAC only, and this case is "
             "what settles that for the non-coax one."),
        stat("s1.mac", "Ethernet.Traffic Received (bits/sec)", Reduction::SumPerTime, "carried load, station port",
             "bits/sec", EquivalenceBand{.absolute = 1e-9, .relative = 1e-12},
             "...s1.mac.Ethernet.Traffic Received (bits/sec)",
             "exact: payload/interval = 100 kbit/s. s1 is addressed by s0 alone and the statistic counts the "
             "decapsulated payload, so this and s0's offered load together say that the switch loses nothing and "
             "duplicates nothing - and that s1 accepts only what is addressed to it, because a flooded frame would "
             "add s2's and s3's traffic to it."),
        // 4. The carried load the bridge puts on the egress port, counted as FRAMES.
        stat("sw.mac_1", "Ethernet.Load (bits/sec)", Reduction::SumPerTime, "carried load, switch port 1",
             "bits/sec", EquivalenceBand{.absolute = 1e-9, .relative = 1e-12},
             "...sw.mac_1.Ethernet.Load (bits/sec)",
             "exact: (payload + 208)/interval = 120.8 kbit/s. The same traffic as s0's offered load, 20.8 % larger, "
             "because what the relay hands a port MAC is the whole frame and not a payload: the port MAC does not "
             "re-encapsulate it, so its Load counts 1208 bits where the station's counts 1000. That ratio is the "
             "comparison - it says the two simulators agree about which object owns the MAC header."),
        // 5. and 6. The bridge's own forwarded traffic: the filtering database working.
        stat("sw.eth_switch", "Bridge.Traffic Forwarded (packets/sec)", Reduction::SumPerTime,
             "forwarded frame rate", "packets/sec", EquivalenceBand{.absolute = 1e-9, .relative = 1e-12},
             "...sw.eth_switch.Bridge.Traffic Forwarded (packets/sec)",
             "exact: stations/interval = 400 frames/s. ONE forwarded copy per frame, which is the test of the "
             "filtering database rather than an assumption about it: a destination the bridge had not learned would "
             "be flooded to the other three ports and this number would read 1200. MEASURED: the reference "
             "registers these statistics on the `eth_switch` module (the relay is a child process of the dispatch, "
             "so they carry the dispatch's module name) under the group `Bridge`."),
        stat("sw.eth_switch", "Bridge.Traffic Forwarded (bits/sec)", Reduction::SumPerTime, "forwarded bit rate",
             "bits/sec", EquivalenceBand{.absolute = 1e-9, .relative = 1e-12},
             "...sw.eth_switch.Bridge.Traffic Forwarded (bits/sec)",
             "exact: stations x (payload + 208)/interval = 483.2 kbit/s. The bit-counting twin of the frame rate "
             "above; it counts the whole frame, so with the packet rate it also says that no frame changed size "
             "crossing the bridge (a bridge that tagged or re-padded would show here and not in the packet rate)."),
    };
    c.opnet_scenario = "NLSW-lan4";
    // The probe route, not -record_gstats TRUE: five of the six numbers are statistics the
    // reference registers LOCALLY, which -record_gstats TRUE never reaches, and every probe is
    // set to capture mode "normal" so each vector is the raw sample series.
    c.opnet_probe = "NLSW-lan4";
    c.opnet_record_gstats = false;
    c.opnet_note =
        "The reference scenario is built by an EMA program, not in the GUI: `NLSWgen.em.c` under "
        "~/netlab-oracles/opnet/ema/ writes NLSW-lan4.nt.m and NLSW-lan4.pb.m straight into the "
        "simulator's model directory, together with the two repaired copies it needs. What it "
        "builds: a fixed subnet 'lan' holding four `NLSWsta` nodes s0..s3 and one "
        "`ethernet4_switch_adv` node 'sw', joined by four `10BaseT` duplex links whose `data "
        "rate` is 1e7 and whose `delay` is set NUMERICALLY to 5e-7 s (left alone it is the symbol "
        "\"Distance Based\" and the propagation delay would come from the nodes' geographic "
        "positions). Link i binds sw.hub_tx_<i>/sw.hub_rx_<i> to s<i>.hub_tx0/s<i>.hub_rx0. Each "
        "station carries three promoted attribute values: Lowest = Highest Destination Address = "
        "the pair partner's index (0<->1, 2<->3), and the compound Traffic Generation Parameters "
        "set to Start Time constant(5.0 + 0.0025 i), ON State Time constant(1e+06), OFF State "
        "Time constant(0), Interarrival Time constant(0.01) and Packet Size constant(125). "
        "MEASURED, and the trap of the coax case too: Packet Size is in BYTES, so 125 is this "
        "case's 1000-bit payload - the program takes the payload in bits and divides. The "
        "switch's Bridge Parameters and Switch Port Configuration are left at the node model's "
        "own defaults (Packet Service Rate 500000 packets/s, aging time 300 s, port row P0 at the "
        "process model's default Fast Start Mode and P1..P3 explicitly Disabled), which is what "
        "EthBuilder reproduces. `NLSWsta` is `ethernet_station_adv` with its sink module pointed "
        "at `NLSWsink`, a repaired copy of the installed `sink` process model: the installed one "
        "has a second unconditional transition out of DISCARD, so every node containing it aborts "
        "the run on the first packet the sink receives (sim/docs/ethernet.md issue E-V4). The "
        "repair removes that one transition and nothing else, and the sink writes no statistic "
        "this case compares. The station MAC addresses are AUTO assigned and the destination is "
        "given as an integer, so the stations are created before the switch in the model; that "
        "the assignment really is 0..3 for s0..s3 is not assumed but measured - a wrong "
        "destination is unlearnable, every frame would be flooded, the forwarded frame rate would "
        "read 1200 instead of 400 and every station's Traffic Received would be empty.";
    return c;
}

// ---- the builder -----------------------------------------------------------------------------
//
// A switched LAN at a deliberately uncongested operating point. The station pairs and the
// staggered start times are what make every compared number exact: the switch's relay serves one
// frame at a time, so a frame that arrived while the relay was busy would wait and the delay
// would stop being a constant. The builder refuses the case outright if the schedule stops
// guaranteeing that, so the operating point cannot drift into queueing through a parameter edit
// while the analytic reference quietly stays the same.
Result<RunOutcome> run_eth_switched_lan(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    const double stations_d = param_or(c.model.params, "stations", 4);
    if (!(stations_d >= 2 && stations_d <= 64) || stations_d != static_cast<double>(static_cast<int>(stations_d)))
        return fail(Errc::InvalidArgument, "parameter 'stations' must be a whole number in [2, 64]");
    const auto stations = static_cast<int>(stations_d);
    if (stations % 2 != 0)
        return fail(Errc::InvalidArgument,
                    "the stations of this case talk in pairs, so 'stations' must be even");
    const double rate = param_or(c.model.params, "data_rate_bps", ethernet::kRate10M);
    const double link_delay = param_or(c.model.params, "link_delay_s", 5e-7);
    const double payload = param_or(c.model.params, "payload_bits", 1000);
    const double interval = param_or(c.model.params, "interval_s", 0.01);
    const double start = param_or(c.model.params, "start_s", 5.0);
    const double service_rate = param_or(c.model.params, "service_rate_pps", 500000);
    if (!(rate > 0 && link_delay >= 0 && payload > 0 && interval > 0 && service_rate > 0))
        return fail(Errc::InvalidArgument,
                    "the switched-LAN case needs positive data_rate_bps, payload_bits, interval_s and "
                    "service_rate_pps and a non-negative link_delay_s");

    // The uncongested claim, as an arithmetic condition rather than a hope: one frame occupies the
    // switch for two transmissions, two propagations, one relay service and one interframe gap,
    // and the stagger between two consecutive frames anywhere in the LAN is interval/stations.
    const double frame_s = (payload + static_cast<double>(ethernet::kMacHeaderSize)) / rate;
    const double ifs_s = static_cast<double>(ethernet::kIfsSize) / rate;
    const double service_s = 1.0 / service_rate;
    const double residence_s = 2 * frame_s + 2 * link_delay + service_s + ifs_s;
    const double slot_s = interval / static_cast<double>(stations);
    if (!(slot_s > residence_s))
        return fail(Errc::InvalidArgument,
                    "this operating point is not congestion-free by construction: interval/stations must exceed "
                    "two frame times plus two link delays plus one relay service time plus one interframe gap");
    // The spanning tree has to be out of the way before the first frame, or the window would
    // contain frames a Listening or Learning port filtered. Two forward delays of 2 s each is
    // what `Switch Sim Efficiency` leaves (the default on both sides).
    if (!(start > 4.0))
        return fail(Errc::InvalidArgument,
                    "start_s must be past the spanning tree's two 2 s forward delays, or the first frames are "
                    "filtered by a port that is not forwarding yet");
    // And the warm-up has to clear the FLOODING transient, which is the one that is easy to miss:
    // the first frame of each pair is flooded, because the bridge has not learned its destination
    // yet, and a flooded frame costs one forwarded copy per other port instead of one. Measured:
    // a window that starts between the first and the second flood reads 400.2 forwarded frames/s
    // instead of 400 and 120920.8 bits/s on the egress port instead of 120800. The last first
    // frame leaves at start + slot * (stations - 1) and is forwarded one residence time later.
    const double last_flood_s = start + slot_s * static_cast<double>(stations - 1) + residence_s;
    if (!(c.warmup_s > last_flood_s))
        return fail(Errc::InvalidArgument,
                    "warmup_s must be past the flooding transient: the first frame of each pair is flooded until "
                    "the bridge has learned its destination, and a flooded frame is forwarded once per other port");

    const std::uint32_t want_partitions = rq.partitions == 0 ? 1u : rq.partitions;
    process::Network net({.seed = rq.seed, .partitions = want_partitions, .threads = rq.threads});
    ethernet::EthShared shared;
    ethernet::EthBuilder b(net, shared);

    // The switch's modules share the bridge's state cells, so the whole switch node lives on one
    // partition; a full-duplex point-to-point link may cross one, so the stations are spread.
    auto sw = b.add_switch("sw", stations, 0);
    std::vector<ethernet::StationNode> st;
    st.reserve(static_cast<std::size_t>(stations));
    for (int i = 0; i < stations; ++i) {
        ethernet::StationOptions opt;
        opt.full_duplex = true;
        opt.address = 10 + i;  // explicit, so a destination can be named instead of guessed
        opt.with_traffic_stack = true;
        char buf[64];
        std::snprintf(buf, sizeof buf, "constant (%.17g)", interval);
        opt.interarrival = buf;
        std::snprintf(buf, sizeof buf, "constant (%.17g)", payload);
        opt.packet_size = buf;
        // Station i starts one slot after station i-1, which is what keeps the frames of the four
        // flows from ever meeting in the relay.
        opt.start_time = start + slot_s * static_cast<double>(i);
        const auto part = static_cast<kernel::PartitionId>(static_cast<std::uint32_t>(i) % want_partitions);
        st.push_back(b.add_station("s" + std::to_string(i), opt, part));
        b.connect(st.back().port, sw.ports[static_cast<std::size_t>(i)],
                  {.rate = rate, .delay = SimTime::from_seconds(link_delay)});
    }
    // Pair i with i+1 both ways: every frame crosses the switch between two different ports, and
    // no frame is ever destined for the LAN it arrived from (which the bridge would drop without
    // counting it as filtered - on either side).
    for (int i = 0; i < stations; ++i) {
        const std::int64_t dest = 10 + (i % 2 == 0 ? i + 1 : i - 1);
        net.set_attr(st[static_cast<std::size_t>(i)].mac_if, "low dest address", process::AttrValue{dest});
        net.set_attr(st[static_cast<std::size_t>(i)].mac_if, "high dest address", process::AttrValue{dest});
    }
    // The relay's service rate is a parameter of the case because the end-to-end delay contains
    // one service time; it is the default on both sides and is set explicitly so that an edit to
    // the parameter reaches the model instead of being silently ignored.
    net.set_attr(sw.dispatch, "Bridge Configuration.Packet Service Rate", process::AttrValue{service_rate});

    if (auto r = net.run_until(SimTime::from_seconds(c.duration_s)); !r)
        return fail(Errc::Run, "the switched-LAN run was refused by the engine");
    const auto errors = net.errors();
    if (!errors.empty()) return fail(Errc::Run, "the switched-LAN run reported an error: " + errors.front().message);

    auto w = make_run_writer(rq);
    if (!w) return std::unexpected(w.error());
    if (auto r = net.write_results(*w); !r) return fail(Errc::Io, "writing results failed: " + r.error().message);
    if (auto r = w->close(); !r) return fail(Errc::Io, "closing the run directory failed: " + r.error().message);
    RunOutcome out;
    out.seed = rq.seed;
    out.dir = rq.out_dir;
    out.events = net.sim().events_executed();
    // What the model really occupies: the switch is on partition 0 and station i on i % wanted, so
    // the stations cover min(stations, wanted) of them and the switch adds none of its own.
    out.partitions = std::min<std::uint32_t>(want_partitions, static_cast<std::uint32_t>(stations));
    out.threads = rq.threads == 0 ? 1u : rq.threads;
    return out;
}

}  // namespace netlab::validate
