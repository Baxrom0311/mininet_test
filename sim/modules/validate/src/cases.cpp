#include <cstdint>
#include <string>
#include <vector>

#include "netlab/validate/case.hpp"

#include "case_rip_convergence.hpp"

namespace netlab::validate {
namespace {

std::vector<std::uint64_t> seed_range(std::uint64_t first, std::size_t n) {
    std::vector<std::uint64_t> out;
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) out.push_back(first + i);
    return out;
}

StatTarget stat(std::string owner, std::string name, Reduction red, std::string title, std::string unit,
                EquivalenceBand band, std::string opnet_pattern = {}, std::string comment = {}) {
    StatTarget t;
    t.key = StatKey{std::move(owner), std::move(name), red};
    t.title = std::move(title);
    t.unit = std::move(unit);
    t.band = band;
    t.opnet_pattern = std::move(opnet_pattern);
    t.comment = std::move(comment);
    return t;
}

StatTarget derived_stat(std::string owner, std::string name, Reduction red, std::string title, std::string unit,
                        EquivalenceBand band, std::string comment) {
    StatTarget t = stat(std::move(owner), std::move(name), red, std::move(title), std::move(unit), band, {},
                        std::move(comment));
    t.derived = true;
    return t;
}

// `StatTarget::opnet_unreachable` stays in the case API - a statistic the reference simulator does
// not register at all is a real possibility, and a case has to be able to say so - but no shipped
// case needs it any more: the three coax-MAC statistics that used to carry it were marked
// unreachable only because `-probe` was thought to crash, and it does not (see case 4). So there is
// deliberately no helper for it: setting the flag should be a conscious act with a measured reason.

// ---- 1. point-to-point link -------------------------------------------------------------------
ValidationCase ptp_link() {
    ValidationCase c;
    c.id = "ptp-link-throughput-delay";
    c.title = "Point-to-point link: throughput and end-to-end delay";
    c.description =
        "One host sends 1000-bit packets every 10 ms over a 1 Mbit/s point-to-point link with 2 ms "
        "propagation delay; the peer sinks them. The model is built as an .nlm, written, read back "
        "and instantiated, so the case covers the model path as well as the link pipeline. Nothing "
        "in it is random, which makes both numbers exact and makes the case a regression test for "
        "the transmission-delay and propagation-delay stages.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "ptp-link";
    c.model.params = {{"link_rate_bps", 1e6}, {"prop_delay_s", 2e-3}, {"packet_bits", 1000}, {"interval_s", 0.01}, {"pairs", 1}};
    c.seeds = seed_range(1, 3);  // deterministic: different seeds must give identical numbers
    c.duration_s = 100.0;
    c.warmup_s = 10.0;
    // Two partitions and two threads, so the suite that gates CI runs the parallel engine and not
    // only the serial one. The numbers must be bit-identical to the single-threaded ones (that is
    // the contract, and `netlab-validate determinism` checks it over seven configurations), so
    // this costs nothing in confidence and buys the one thing the gate was missing.
    c.partitions = 2;
    c.threads = 2;
    c.stats = {
        stat("l1", "point-to-point.throughput (bits/sec) -->", Reduction::SumPerTime, "link throughput", "bits/sec",
             EquivalenceBand{.absolute = 1e-6, .relative = 1e-9}, "...l1.point-to-point.throughput (bits/sec)->",
             "exact: 9000 packets of 1000 bits in the 90 s window. The reference-side pattern is "
             "UNVERIFIED: the direction suffix is spelled '->' (appended, no space) everywhere it is registered in "
             "the installed standard models, while ' --> ' appears only in the human-readable annotation beside it; "
             "the first real export settles which one the export carries, and re-parsing the staged file is cheap."),
        stat("r1.sink", "Traffic Sink.End-to-End Delay (seconds)", Reduction::Mean, "end-to-end delay", "sec",
             EquivalenceBand{.absolute = 1e-9}, "...r1.sink.Traffic Sink.End-to-End Delay (seconds)",
             "exact: 1 ms transmission + 2 ms propagation"),
    };
    c.opnet_scenario = "";
    c.opnet_note =
        "Equivalent reference scenario: two generic nodes, one ppp link at 1 Mbit/s with a 2 ms "
        "delay, a packet generator at a constant 10 ms interarrival with a constant 1000-bit "
        "packet size, a sink at the far end. Not captured yet.";
    return c;
}

// ---- 2. M/M/1 ---------------------------------------------------------------------------------
ValidationCase mm1_queue() {
    ValidationCase c;
    c.id = "mm1-queue";
    c.title = "M/M/1 queue: delay and throughput";
    c.description =
        "The textbook example: a source with exponential interarrival times feeds an "
        "autonomous-service FIFO queue whose service time is packet size / service rate, and a "
        "sink behind it. With exponential packet sizes the queue is M/M/1. Built from the standard "
        "process models on the FSM/KP engine, so the case exercises the process layer, the "
        "subqueue and the random-number streams. Closed form: W = 1/(mu-lambda), throughput = "
        "lambda.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "mm1-queue";
    c.model.params = {{"lambda", 7.03125},
                      {"service_rate_bps", 9600.0},
                      {"mean_size_bits", 1024.0},
                      {"stream_delay_s", 1e-3}};
    c.seeds = seed_range(1001, 20);
    c.duration_s = 2000.0;
    c.warmup_s = 200.0;
    // See the note on the point-to-point case: the gate runs the parallel engine. Here the
    // generator and its queue land on different partitions, so the 1 ms stream delay is the
    // lookahead and events really do cross a partition boundary.
    c.partitions = 2;
    c.threads = 2;
    c.stats = {
        stat("srv.sink", "Traffic Sink.End-to-End Delay (seconds)", Reduction::Mean, "sojourn time", "sec",
             EquivalenceBand{.relative = 0.05}, "...sink.Traffic Sink.End-to-End Delay (seconds)",
             "W = 1/(mu - lambda) plus the 1 ms source->queue stream delay. Band sized as three standard errors "
             "(3 x 1.31% at n = 20) plus the residual transient bias (1.02%); see the 'bands' meta line of the "
             "reference file. It establishes equivalence up to an error of 2.7% and refuses one above 5%."),
        stat("srv.sink", "Traffic Sink.Traffic Received (bits/sec)", Reduction::SumPerTime, "throughput", "bits/sec",
             EquivalenceBand{.relative = 0.03}, "...sink.Traffic Sink.Traffic Received (bits/sec)",
             "lambda * mean packet size"),
        stat("srv.sink", "Traffic Sink.Traffic Received (packets/sec)", Reduction::SumPerTime, "packet rate",
             "packets/sec", EquivalenceBand{.relative = 0.03}, "...sink.Traffic Sink.Traffic Received (packets/sec)",
             "lambda"),
        derived_stat("mm1", "Harness.Mean number in system (packets)", Reduction::TimeAverage,
                     "mean number in system", "packets", EquivalenceBand{.relative = 0.05},
                     "L = rho/(1-rho), plus lambda * 1 ms in transit on the stream. The runner computes it as the "
                     "time average of (packets sent by the generator) - (packets received by the sink) over the "
                     "measurement window, from those two statistics' own sample series; no single module publishes "
                     "it, so it is a derived number and has no one-to-one counterpart on the reference side. Band "
                     "sized as three standard errors (3 x 1.32% at n = 20) plus the residual transient bias "
                     "(0.81%); it establishes equivalence up to an error of 2.7%."),
    };
    c.opnet_note =
        "Equivalent reference scenario: the standard simple_source -> acb_fifo -> sink example "
        "network with the same attributes (exponential interarrival 0.1422 s, exponential packet "
        "size 1024 bits, service rate 9600 bit/s). Not captured yet.";
    return c;
}

// ---- 3. shared bus ----------------------------------------------------------------------------
ValidationCase aloha_bus() {
    ValidationCase c;
    c.id = "aloha-bus-collisions";
    c.title = "Shared bus: collision loss and useful throughput";
    c.description =
        "120 transmit-only stations offer Poisson traffic of fixed-length packets to one shared "
        "bus; a single receive-only monitor taps the same bus. Every tap sits at the same place, so "
        "a reception is destroyed exactly when another transmission overlaps it: the vulnerability "
        "period is two packet times and the medium behaves as unslotted ALOHA. Closed form with "
        "offered load G (in packets per packet time): useful throughput S = G exp(-2G) and loss "
        "ratio 1 - exp(-2G). This is the collision-detection case we can run before a CSMA/CD MAC "
        "exists; a CSMA/CD case belongs here once the ethernet module lands.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "aloha-bus";
    c.model.params = {
        {"stations", 120.0}, {"data_rate_bps", 1e6}, {"packet_bits", 1024.0}, {"offered_load_g", 0.4}};
    c.seeds = seed_range(2001, 12);
    c.duration_s = 70.0;
    c.warmup_s = 10.0;
    c.stats = {
        stat("mon.rx.channel [0]", "bus receiver.throughput (packets/sec)", Reduction::SumPerTime,
             "useful throughput", "packets/sec", EquivalenceBand{.relative = 0.03},
             "...mon.rx.channel [0].throughput (packets/sec)",
             "G exp(-2G) / packet time. The reference-side pattern is UNVERIFIED: the owner "
             "'channel [0]' and the statistic 'throughput (packets/sec)' are both attested in the installed standard "
             "models, but the composition is not - a promoted channel statistic is named "
             "'<module>.channel [0].<statistic>' there with the model group ('point-to-point receiver', 'bus "
             "receiver') kept as a separate field, so the alternative candidate is "
             "'...mon.rx.channel [0].bus receiver.throughput (packets/sec)'."),
        stat("mon.rx.channel [0]", "bus receiver.packet loss ratio", Reduction::Mean, "loss ratio", "fraction",
             EquivalenceBand{.relative = 0.02}, "...mon.rx.channel [0].packet loss ratio",
             "1 - exp(-2G). The reference-side pattern is UNVERIFIED for the same reason as the throughput above; "
             "the alternative candidate is '...mon.rx.channel [0].bus receiver.packet loss ratio'."),
    };
    c.opnet_note =
        "Equivalent reference scenario: a bus link with N transmit-only stations and one "
        "receive-only monitor, all at the same bus position, each station generating exponential "
        "interarrivals of constant-size packets. Not captured yet.";
    return c;
}

// ---- 4. shared coaxial Ethernet (CSMA/CD) ------------------------------------------------------
ValidationCase eth_coax_bus() {
    ValidationCase c;
    c.id = "eth-coax-bus-csmacd";
    c.title = "Shared coaxial Ethernet: frame delay, carried load and attempts per frame";
    c.description =
        "Four stations tapped onto one 10Base2 coaxial segment, built from the ethernet module's "
        "own process models through EthBuilder - the MAC on a bus, the deference process, the bus "
        "transceivers and the bus medium - which is the module graph a reference `ethcoax_station` "
        "node is assembled from. Each station offers a periodic stream of 1000-bit payloads to its "
        "neighbour; the streams are staggered by interval/stations, which is 2.5 ms against a frame "
        "time of 120.8 us, so no two transmissions ever overlap. That is deliberate: at this "
        "operating point all four numbers are exact rather than statistical, so a disagreement "
        "with the reference simulator is a modelling difference and not noise. It checks the frame "
        "geometry (payload + 208 bits on the wire, preamble included), the bus propagation between "
        "two taps, that the MAC delay is measured from the instant the frame is built at the "
        "sending MAC to the instant it is decapsulated at the receiving one, that nothing is lost "
        "or duplicated, and that a collision-free medium costs exactly one transmission attempt "
        "per frame. The *loaded* operating point of the same scenario - where the backoff, the "
        "collision and the jam mechanisms do work - has no closed form and is what the reference "
        "simulator is needed for; raise `interval_s` towards one frame time per station to reach "
        "it, and see sim/docs/ethernet.md for what blocks capturing it today.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "eth-coax-bus";
    // Every parameter and why it has this value:
    //  stations 4       - enough for a station that receives from two sides (s2) and one that
    //                     receives from none (s0), which is what catches a reception filter that
    //                     accepts everything; still small enough to run in a second.
    //  data_rate_bps 1e7- 10Base2 is a 10 Mbit/s medium; the coax MAC has no other rate.
    //  tap_delay_s 2.5e-7 - propagation between two adjacent taps. 250 ns is about 58 m of coax at
    //                     0.77c, so the four taps span ~173 m, just inside the 185 m a 10Base2
    //                     segment allows. Non-zero on purpose: with zero the delay would not show
    //                     whether propagation is in the statistic at all.
    //  payload_bits 1000- above the 512-bit minimum frame, so no padding is involved and the
    //                     frame size on the wire is exactly payload + 208.
    //  interval_s 0.01  - 100 packets/s per station, 400 frames/s on the segment: 4.8 % of the
    //                     medium, and interval/stations = 2.5 ms per slot against 120.8 us of
    //                     frame plus 0.75 us of span plus 9.6 us of interframe gap. Collision-free
    //                     by construction, not by luck.
    //  start_s 0.1      - the first frame leaves after the model has settled; station i starts one
    //                     slot later, which is what staggers the streams.
    c.model.params = {{"stations", 4.0},
                      {"data_rate_bps", 1e7},
                      {"tap_delay_s", 2.5e-7},
                      {"payload_bits", 1000.0},
                      {"interval_s", 0.01},
                      {"start_s", 0.1}};
    // Deterministic at this operating point on both sides, and the suite checks that our ten runs
    // agree bit for bit. Ten seeds 8000 apart, and the reference side is captured over exactly
    // this list, so the two samples are paired.
    //
    // CORRECTED 2026-12-10: this list used to be justified as "widely separated, which is the
    // form the 2026-12-09 seed-stream check settled on". That recommendation is withdrawn -
    // evenly separated seeds are exactly what makes the reference's first draws a lattice
    // (sim/docs/validation.md section 12.1), and a new case must not copy this list. It stays
    // HERE because at this operating point it cannot matter, which is what the next field says;
    // changing it would mean re-capturing a reference whose every number is a constant.
    c.seeds = {1, 9001, 17001, 25001, 33001, 41001, 49001, 57001, 65001, 73001};
    c.seeds_arithmetic_ok =
        "every statistic this case compares is deterministic on both sides - zero variance over "
        "the ten runs on each side, asserted by tests/test_cases.cpp and by the captured "
        "opnet.ref, where all ten samples of all four statistics are bit-identical. The ten seeds "
        "therefore PROVE reproducibility rather than estimate a distribution, and the lattice of "
        "first draws that an arithmetic list produces on the reference side (validation.md 12.1) "
        "has nothing to bias: no mean, no spread and no p-value of this case is computed from a "
        "sample with any spread at all. A case that compares one random quantity cannot use this "
        "argument.";
    c.duration_s = 100.0;
    // KNOWN WEAKNESS, measured and deliberately not changed here: a warm-up that is an exact
    // multiple of `interval_s` puts a statistic write exactly on the window edge for every
    // station, and the reference converter's printed times carry its own clock drift there -
    // measured over this run's 9990 write instants: -4.164 ps to +14.248 ps.
    // SimTime::from_seconds is llround(s * 1e12), so a printed instant is included whenever it is
    // no more than 0.5 ps BELOW the edge; the instant at 10 s is printed 0.169 ps early, so it is
    // in with a factor-three margin (and 0.17 ps the OTHER way would have been in as well - the
    // first write-up of this had the direction backwards). What the rounding does NOT do is make
    // the arrangement safe: 2558 of those 9990 instants (25.6 %) are printed more than 0.5 ps
    // early, and a warm-up of 50, 60 or 70 s would each have dropped its edge sample and made the
    // offered load read ~99980 against 100000.
    // Not changed: re-windowing would mean re-running the reference side. Two things guard it
    // instead - build_reference reduces a reference series with kReferenceEdgeTolerance (1 ns,
    // 70x the measured envelope), and the rule is now a step in "adding a case": offset the
    // warm-up off the write instants AND offset the duration by the same amount so the window
    // length stays a whole number of intervals (10.005 / 100.005 here). See
    // sim/docs/validation.md section 6, "The window edge".
    c.warmup_s = 10.0;
    // The medium and every tap must share a partition - the lookahead between two taps is the tap
    // distance - so this case is single-partition by construction, like the other bus case.
    c.partitions = 1;
    c.threads = 1;
    c.stats = {
        // The only GLOBAL statistic of the four. MEASURED: the ethcoax MAC of the installed library
        // registers exactly one global statistic, `Ethcoax.Delay (sec)`, and a real export carries
        // it under the bare hierarchical name "Ethcoax.Delay (sec)" with no node path - on the
        // probe route as well as under `-record_gstats TRUE`. That pattern is attested, not guessed.
        // CAPTURED 2026-12-10: the reference simulator's mean over ten runs is
        // 0.00012105000000066155 s against our 0.00012104999999996998 s - a difference of 6.9e-16 s,
        // 5.7 parts in 10^12. Both sides are deterministic here, so the verdict is the exact check
        // and not a t-test, and the two means bracket the closed form.
        // BAND, sized from the arithmetic and not from the margin (see sim/docs/validation.md
        // section 6, "Where the 6.9e-16 s comes from"): both sides compute the delay as the
        // difference of two absolute simulation times held as DOUBLES, so a sample lands on the
        // double grid at its own instant and carries up to ulp(t) of error - which is 1.42e-14 s
        // for t near 100 s, twenty times the 1e-15 this case declared at first. The bound on the
        // difference of the two window means is therefore 2 * ulp(duration_s) = 2.84e-14 s,
        // rounded up to 3e-14. It is a function of the duration, so test_cases.cpp pins it to
        // 2 * ulp(duration_s); a longer run needs a wider band. No relative term: the noise is
        // ulp(TIME), which has nothing to do with the size of the delay. It still refuses
        // everything this case exists to catch - 1 ps, the finest difference our own time grid can
        // represent, is 33x the band, and one bit of frame size is 1e-7 s.
        stat("(global)", "Ethcoax.Delay (sec)", Reduction::Mean, "frame delay", "sec",
             EquivalenceBand{.absolute = 3e-14}, "Ethcoax.Delay (sec)",
             "exact: (payload + 208)/rate + one tap spacing = 120.8 us + 0.25 us. The 208 bits are the MAC header "
             "including the 64-bit preamble; the delay is measured from the instant the frame is built at the "
             "sending MAC to the instant it is decapsulated at the receiving one, so it contains the whole "
             "transmission time and exactly one tap-to-tap propagation."),
        // These three are CAPTURED on the reference side, not merely capturable. The first version
        // of this case marked them `opnet_unreachable` because `-probe` was believed to abort the
        // run; it does not - it takes a result-set NAME, and a probe-collected container holds the
        // local statistics. MEASURED on our own scenario: a local name is
        // <subnet>.<node>.<module>.<group>.<statistic> when the probe names a module (annotation
        // "<module> of <subnet>.<node>"), which is where the patterns below come from and why they
        // carry `.mac.` - the 2026-12-10 reading without the module came from a probe file that
        // names none. The bucket-grid caveat this block used to carry is withdrawn: `capture mode`
        // is an attribute of each probe and "normal" records every sample, so these reductions are
        // the same arithmetic on both sides.
        stat("s1.mac", "Ethcoax.Traffic Received (bits/sec)", Reduction::SumPerTime, "carried load", "bits/sec",
             EquivalenceBand{.absolute = 1e-9, .relative = 1e-12}, "...s1.mac.Ethcoax.Traffic Received (bits/sec)",
             "exact: payload/interval = 100 kbit/s. s1 receives from s0 alone, and the statistic counts the "
             "decapsulated payload, so this is the offered load arriving unchanged - nothing lost, nothing "
             "duplicated. On the reference side this is a per-module (local) statistic of the ethcoax MAC, so it is "
             "captured through the probe route (-probe <name>) with capture mode \"normal\". Measured: 100000 on "
             "both sides, bit-identical over ten seeds."),
        stat("s0.mac", "Ethcoax.Load (bits/sec)", Reduction::SumPerTime, "offered load", "bits/sec",
             EquivalenceBand{.absolute = 1e-9, .relative = 1e-12}, "...s0.mac.Ethcoax.Load (bits/sec)",
             "exact: payload/interval = 100 kbit/s. The offered load the MAC was handed, which must equal the load "
             "that arrives at s1 above. Local on the reference side, so the same probe route. Measured: 100000 on "
             "both sides, bit-identical over ten seeds. The reduction is sum-per-time deliberately and must stay "
             "so until ethernet issue E-V5 is fixed: the reference writes this statistic's falling edge at the end "
             "of the frame's transmission and we write it at the accept instant, so sum, count, mean and "
             "sum-per-time agree exactly while a time-average does not (12.08 bits/s against 0). Adding a "
             "time-average of this statistic belongs with the fix, not with a wider band."),
        stat("s0.mac", "Ethcoax.Transmission Attempts", Reduction::Mean, "attempts per frame", "attempts",
             EquivalenceBand{.absolute = 1e-12}, "...s0.mac.Ethcoax.Transmission Attempts",
             "exact: 1. This is what makes the operating point's claim checkable rather than assumed - if the "
             "schedule ever let two transmissions overlap, a frame would cost more than one attempt and this number "
             "would rise. Local on the reference side, so the same probe route. Measured: exactly 1 on both sides, "
             "which is the reference simulator agreeing that the operating point really is collision-free."),
    };
    // The scenario now EXISTS on the reference side: it was built by a program, not by hand
    // (see sim/docs/validation.md section 13). Both model files live in the simulator's only
    // model directory.
    c.opnet_scenario = "NETLAB-ethcoax4";
    // The probe route, not -record_gstats TRUE: a probe file whose probes are set to capture mode
    // "normal" collects every sample of a LOCAL statistic, which is what the three local
    // statistics below need and what -record_gstats TRUE cannot reach. The same probe file also
    // carries one global statistic probe for the frame delay, so one run per seed supplies all
    // four numbers.
    c.opnet_probe = "NETLAB-ethcoax4";
    c.opnet_record_gstats = false;
    c.opnet_note =
        "The reference scenario is built by an EMA program (External Model Access), not in the "
        "GUI: `nlcoax.em.c` under ~/netlab-oracles/opnet/ema/ writes NETLAB-ethcoax4.nt.m and "
        "NETLAB-ethcoax4.pb.m straight into the model directory. What it builds: a fixed subnet "
        "'seg' whose grid unit is METRES, four `nl_ethcoax_station` nodes on the x axis 50 m "
        "apart, one 'eth_coax' bus link at 10 Mbit/s along y = 0 with per-metre delay 5e-9 s/m "
        "(so two adjacent taps are 250 ns apart), and one 'eth_tap' per node binding "
        "s<i>.bus_tx0/s<i>.bus_rx0 to the bus at the node's own position. Each node carries three "
        "promoted attribute values: Lowest = Highest Destination Address = the neighbour's index, "
        "and the compound Traffic Generation Parameters set to Start Time constant(0.1 + 0.0025 i), "
        "ON State Time constant(1e6), OFF State Time constant(0), Interarrival Time "
        "constant(0.01) and Packet Size constant(125). MEASURED: the generator's Packet Size is in "
        "BYTES, so 125 is this case's 1000-bit payload - a Packet Size of 1000 produces a 8208-bit "
        "frame. `nl_ethcoax_station` is `ethcoax_station_adv` with its sink module pointed at a "
        "repaired copy of the `sink` process model: the installed `sink.pr.m` carries two stray "
        "states and a second unconditional transition out of DISCARD, so the FSM is ambiguous and "
        "every node containing it aborts the run on the first packet the sink receives, reporting "
        "more than one true transition out of that state (sim/docs/ethernet.md, issue E-V4; the "
        "reference's own message text is quoted only outside this repository). The repair removes "
        "that one "
        "transition and nothing else; the sink only discards packets and writes no statistic this "
        "case compares. The reference statistic names are MEASURED from this scenario: the global "
        "one is the bare 'Ethcoax.Delay (sec)' and a local one is "
        "<subnet>.<node>.<module>.<group>.<statistic>, e.g. 'seg.s1.mac.Ethcoax.Traffic Received "
        "(bits/sec)' - the module name IS in it when the probe names a module, which corrects the "
        "2026-12-10 reading of <network>.<node>.<group>.<statistic> taken from a probe file that "
        "named none.";
    return c;
}

// ---- 5. pending: IP forwarding chain ----------------------------------------------------------
ValidationCase ip_forward_chain() {
    ValidationCase c;
    c.id = "ip-forward-chain";
    c.title = "IP forwarding chain (pending)";
    c.description =
        "A four-hop chain h1 - r1 - r2 - r3 - h2 of point-to-point links, one UDP-ish constant-bit-rate "
        "flow from h1 to h2, static routes. Checks per-hop delay accumulation, the number of hops and "
        "that no packet is lost in an uncongested chain; the analytic ground truth is the sum of the "
        "transmission and propagation delays of the four links plus the forwarding delay of the three "
        "routers, and the packet rate equals the offered rate. Enable by registering an 'ip-forward-chain' "
        "runner that builds the chain from the ip module's process models and by confirming the statistic "
        "owners and names below against that module.";
    c.state = CaseState::Pending;
    c.blocked_by = "the ip module (IP forwarding process model and its statistics) is not available yet";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "ip-forward-chain";
    c.model.params = {{"hops", 4.0}, {"link_rate_bps", 1e6}, {"prop_delay_s", 1e-3}, {"packet_bits", 8000.0},
                      {"interval_s", 0.02}};
    c.seeds = seed_range(3001, 10);
    c.duration_s = 100.0;
    // Pending, and the window still has to be placed before it is enabled: 10 s is an exact
    // multiple of `interval_s`, which is the one arrangement that lets a few picoseconds of the
    // reference simulator's clock drift decide a whole sample (step 4 of "adding a case" in
    // sim/docs/validation.md, and section 6, "The window edge"). Offset both ends by the same
    // amount - 10.01 / 100.01 for a 20 ms source - when the runner lands, while the reference
    // numbers are still unwritten and nothing has to be re-captured.
    c.warmup_s = 10.0;
    c.stats = {
        stat("h2.ip", "IP.End-to-end Delay (sec)", Reduction::Mean, "end-to-end delay", "sec",
             EquivalenceBand{.relative = 0.05}, "...h2.ip.IP.End-to-end Delay (sec)",
             "sum of the four links' transmission + propagation delays"),
        stat("h2.ip", "IP.Traffic Received (packets/sec)", Reduction::Mean, "received packet rate", "packets/sec",
             EquivalenceBand{.relative = 0.02}, "...h2.ip.IP.Traffic Received (packets/sec)",
             "equals the offered rate: an uncongested chain loses nothing"),
    };
    c.opnet_note = "Reference scenario to build: four ppp links, three routers with static routes, one CBR flow.";
    return c;
}

// ---- 6. pending: TCP transfer ------------------------------------------------------------------
ValidationCase tcp_transfer() {
    ValidationCase c;
    c.id = "tcp-transfer";
    c.title = "TCP bulk transfer over a bottleneck (pending)";
    c.description =
        "One TCP connection transfers a fixed amount of data over a 1 Mbit/s bottleneck with a 50 ms "
        "round-trip time and a small loss probability. Compared quantities are the achieved throughput "
        "and the transfer delay. There is no exact closed form for TCP, so this case is only meaningful "
        "against the reference simulator; the analytic branch can at best bound the throughput by the "
        "bottleneck rate and by the square-root-p formula, which the report must state as a bound and "
        "not as a reference. Enable by registering a 'tcp-transfer' runner on the tcp module's process "
        "models and by confirming the statistic owners and names below.";
    c.state = CaseState::Pending;
    c.blocked_by = "the tcp module (TCP process model and its statistics) is not available yet";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "tcp-transfer";
    c.model.params = {{"bottleneck_bps", 1e6}, {"rtt_s", 0.05}, {"loss_probability", 1e-4}, {"transfer_bytes", 1e6}};
    c.seeds = seed_range(4001, 20);
    c.duration_s = 200.0;
    c.warmup_s = 20.0;
    c.stats = {
        stat("h2.tcp", "TCP.Traffic Received (bytes/sec)", Reduction::Mean, "throughput", "bytes/sec",
             EquivalenceBand{.relative = 0.10}, "...h2.tcp.TCP.Traffic Received (bytes/sec)",
             "no closed form; bounded above by the bottleneck rate"),
        stat("h1.tcp", "tcp.Delay (sec)", Reduction::Mean, "segment delay", "sec", EquivalenceBand{.relative = 0.15},
             "...h1.tcp.tcp.Delay (sec)", "no closed form"),
    };
    c.opnet_note = "Reference scenario to build: two workstations, one ppp bottleneck, one FTP/custom TCP application.";
    return c;
}

}  // namespace

CaseCatalogue builtin_cases() {
    CaseCatalogue cat;
    // add() validates; a malformed built-in case is a programming error, so it is simply dropped
    // here and caught by the catalogue test, which asserts the expected set of ids.
    (void)cat.add(ptp_link());
    (void)cat.add(mm1_queue());
    (void)cat.add(aloha_bus());
    (void)cat.add(eth_coax_bus());
    (void)cat.add(ip_forward_chain());
    (void)cat.add(tcp_transfer());
    (void)cat.add(rip_convergence_case());
    return cat;
}

}  // namespace netlab::validate
