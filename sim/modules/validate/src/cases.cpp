#include <cstdint>
#include <string>
#include <vector>

#include "netlab/validate/case.hpp"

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

// ---- 4. pending: IP forwarding chain ----------------------------------------------------------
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

// ---- 5. pending: TCP transfer ------------------------------------------------------------------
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
    (void)cat.add(ip_forward_chain());
    (void)cat.add(tcp_transfer());
    return cat;
}

}  // namespace netlab::validate
