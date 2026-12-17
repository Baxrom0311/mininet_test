#include "case_udp_app_throughput.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "netlab/apps/clsvr.hpp"
#include "netlab/apps/config.hpp"
#include "netlab/apps/register.hpp"
#include "netlab/apps/tpal.hpp"
#include "netlab/ip/config.hpp"
#include "netlab/ip/processes.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/udp/constants.hpp"
#include "netlab/udp/formats.hpp"
#include "netlab/udp/udp.hpp"
#include "udp_app_bridge.hpp"

namespace netlab::validate {

using process::kInvalidObjId;
using process::ObjId;

// ---- the arithmetic ----------------------------------------------------------------------------

UdpAppExpect udp_app_expectations(const Params& p) {
    UdpAppExpect e;
    e.frame_bytes = param_or(p, "frame_bytes", 1000);
    e.frame_interval_s = param_or(p, "frame_interval_s", 0.1);
    const double udp_hdr = param_or(p, "udp_header_bytes", 8);
    const double ip_hdr = param_or(p, "ip_header_bytes", 20);
    const double mac_bits = param_or(p, "mac_overhead_bits", 208);
    const double rate = param_or(p, "link_rate_bps", 1e8);
    const double prop = param_or(p, "link_delay_s", 1e-4);
    const double fwd_pps = param_or(p, "router_forward_pps", 50000);

    e.app_bytes_per_s = e.frame_bytes / e.frame_interval_s;
    e.app_packets_per_s = 1.0 / e.frame_interval_s;
    e.udp_bytes_per_s = (e.frame_bytes + udp_hdr) / e.frame_interval_s;
    e.udp_packets_per_s = e.app_packets_per_s;
    e.wire_bits = (e.frame_bytes + udp_hdr + ip_hdr) * 8.0 + mac_bits;
    e.hop_latency_s = e.wire_bits / rate + prop;
    e.e2e_delay_s = 2.0 * e.hop_latency_s + 1.0 / fwd_pps;
    return e;
}

namespace {

// The same shape as cases.cpp's own `stat` helper, kept local so that this translation unit
// needs nothing from that file (several branches edit it at once).
StatTarget stat_of(std::string owner, std::string name, Reduction red, std::string title, std::string unit,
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

std::string dist_constant(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "constant (%.17g)", v);
    return std::string(buf);
}

}  // namespace

// ---- the one application definition --------------------------------------------------------
//
// One direction only, and it is switched off by an INTERARRIVAL longer than any run, never by a
// zero frame size: MEASURED in the installed video application's own configuration parser, a frame
// size written as the exact text of a zero constant - either direction's - makes the parser leave
// the whole application undefined, and the reference scenario would then run with no traffic and
// no error (sim/validation/cases/udp-app-throughput.md, "How it is switched off matters"). Both
// frame sizes therefore carry the same frame_bytes on both sides, which is also what the reference
// generator writes. The called party then sends exactly one reverse frame of that size when the
// session is established, 9.5 s before the measurement window opens, and never again.
apps::AppDefinition udp_app_video_definition(const UdpAppExpect& e) {
    apps::AppDefinition video;
    video.name = "nludp_video";
    video.kind = apps::AppKind::Video;
    video.symbolic_server = apps::default_symbolic_server(apps::AppKind::Video);
    video.video.outgoing_interarrival = dist_constant(e.frame_interval_s);
    video.video.outgoing_frame_size = dist_constant(e.frame_bytes);
    video.video.incoming_interarrival = dist_constant(kUdpAppReverseInterarrivalS);
    video.video.incoming_frame_size = dist_constant(e.frame_bytes);
    return video;
}

// ---- the case ----------------------------------------------------------------------------------

ValidationCase udp_app_throughput() {
    ValidationCase c;
    c.id = "udp-app-throughput";
    c.title = "An application over UDP over IP across a router: throughput and end-to-end delay";
    c.description =
        "A video-conferencing application on one host sends a constant 1000-byte frame every "
        "100 ms to a peer application on another host, through TPAL, UDP, IP and a router, and "
        "back up the same five layers on the far side. It is the first case in which the whole "
        "stack above the link is in the path: the application layer (`gna_video_calling_mgr` / "
        "`gna_video_called_mgr` on `gna_clsvr_mgr`), the transport adaptation layer (`tpal_v3`), "
        "UDP (`rip_udp_v3`), the protocol multiplexer (`ip_encap_v4`) and IP forwarding "
        "(`ip_dispatch` with the Central Processing CPU on the router). The source is constant in "
        "both interarrival and size and the reverse stream is switched off, so every rate is "
        "exact and the end-to-end delay is a single value rather than a distribution - a "
        "disagreement with the reference simulator is then a modelling difference and not noise. "
        "The three layers of rate statistics (application bytes, UDP bytes, TPAL session bytes) "
        "pin the two header sizes the delay arithmetic depends on: UDP's 8 bytes and IP's 20.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "udp-app-throughput";
    // Every parameter and why it has this value - the long form is in
    // sim/validation/cases/udp-app-throughput.md.
    //  frame_bytes 1000        - one TPAL segment (the default Segment Size is 64000 bits =
    //                            8000 bytes), one UDP datagram and one IP datagram (1028 bytes,
    //                            under the 1500-byte MTU), so no segmentation and no
    //                            fragmentation is in the path. Both sides' attribute is in BYTES.
    //  frame_interval_s 0.1    - the reference's `10 frames/sec` symbol, i.e. constant (0.1).
    //                            10 frames/s of 8432 wire bits is 0.084 % of a 100 Mbit/s link,
    //                            so nothing ever queues and the delay has no random part.
    //  link_rate_bps 1e8       - a 100BaseT link, the rate its shipped link model declares.
    //  link_delay_s 1e-4       - the link's `delay` attribute, set explicitly rather than left
    //                            at "Distance Based": 100 us per hop is 2.4x the transmission
    //                            time, so a scenario in which the attribute was ignored would
    //                            read 188.64 us instead of 388.64 us - a factor of two, not a
    //                            rounding difference.
    //  router_forward_pps 5e4  - MEASURED: `Datagram Forwarding Rate` of the reference's
    //                            `ethernet2_gtwy_adv` is 50000 packets/s with Processing Scheme
    //                            = Central Processing, while both host models declare `Infinity`
    //                            (Efficiency Mode, no CPU delay). Our three nodes are configured
    //                            with exactly those two values, so the 20 us the router adds is
    //                            a modelled quantity on both sides and not a fitted constant.
    //  udp_header_bytes 8      - the UDP header. It is a compared quantity, not an assumption:
    //  ip_header_bytes 20        the UDP and the application rate statistics differ by exactly
    //  mac_overhead_bits 208     this many bytes per frame, and the MAC overhead (preamble
    //                            included) is the number `eth-coax-bus-csmacd` already pinned.
    //  start_s 0.5             - the profile's `Start Time`. The first frame leaves one video
    //                            SETUP/CONNECT round trip later, which is about 0.8 ms; the
    //                            measurement window starts 9.5 s after that, and the window
    //                            edges sit 4.2 ms from the nearest write instant either way (4.5296
    //                            ms as later MEASURED on the reference side), so
    //                            the exact value of that round trip cannot move a number.
    c.model.params = {{"frame_bytes", 1000.0},
                      {"frame_interval_s", 0.1},
                      {"link_rate_bps", 1e8},
                      {"link_delay_s", 1e-4},
                      {"router_forward_pps", 50000.0},
                      {"udp_header_bytes", 8.0},
                      {"ip_header_bytes", 20.0},
                      {"mac_overhead_bits", 208.0},
                      {"start_s", 0.5}};
    // Deterministic on both sides at this operating point: ten widely separated seeds, the same
    // list the coax case uses (and the same list the reference side is captured over, so the two
    // samples are paired). They are there to PROVE the determinism, not to average anything.
    c.seeds = {1, 9001, 17001, 25001, 33001, 41001, 49001, 57001, 65001, 73001};
    // The lattice gate of `validate()` (sim/docs/validation.md section 12.1): an arithmetic seed
    // list makes the reference simulator's first draw a rank-1 lattice, so a case that estimates
    // anything from the spread of such a list may not use one. This case may, and the reason is
    // measured rather than argued:
    c.seeds_arithmetic_ok =
        "every statistic this case compares has ZERO spread on both sides - all ten samples of all "
        "nine statistics in opnet.ref are bit-identical, and our own side is deterministic by "
        "construction. The seed list therefore PROVES reproducibility instead of estimating a "
        "distribution, so the lattice of first draws an arithmetic list produces on the reference "
        "side has no mean, no spread and no p-value of this case to bias. A case that compares one "
        "random quantity cannot reuse this argument.";
    // The window is offset off the source's write instants, which is the rule
    // `eth-coax-bus-csmacd` had to learn the hard way (sim/docs/validation.md section 6, "The
    // window edge"): writes happen at start + k * 0.1 s, the edges at .005 s past a tenth of a
    // second, so the nearest write is 4.2 ms away (4.5296 ms measured) - eight orders of
    // magnitude outside the
    // reference converter's own clock drift. Both ends are offset by the same 5 ms, so the
    // window length stays a whole number of frame intervals (900) and every sum is exact.
    c.duration_s = 100.005;
    c.warmup_s = 10.005;
    // Three nodes, so two partitions really are occupied and both links cross the boundary; the
    // 184.32 us hop latency is the lookahead. Every number must be bit-identical to the
    // single-threaded one, which `netlab-validate determinism` checks.
    c.partitions = 2;
    c.threads = 2;

    // The expectations are what the analytic reference and tests/test_udp_app_case.cpp recompute;
    // the case itself only needs them to argue the bands, which the comments below do.
    // An exact rate: 900 writes of a constant value over a 90 s window. The band is numerical
    // noise only (the value is a sum of identical doubles divided by the window length).
    const EquivalenceBand exact_rate{.absolute = 1e-6, .relative = 1e-12};
    // The delay is the difference of two absolute simulation times held as doubles on BOTH
    // sides, so a sample carries up to ulp(t) and a window mean up to ulp(duration); the band is
    // 2 * ulp(duration_s) = 2 * 2^-46 s, the bound `eth-coax-bus-csmacd` argued and
    // tests/test_cases.cpp checks against the declared duration.
    const EquivalenceBand delay_band{.absolute = 3e-14};

    c.stats = {
        // 1. The number the case exists for: how long a frame takes from the sending
        // application to the receiving one. Registered OPC_STAT_GLOBAL as well as locally by
        // both video managers, under the same name, so it needs no node path in an export.
        stat_of("(global)", "Video Conferencing.Packet End-to-End Delay (sec)", Reduction::Mean,
                "end-to-end delay", "sec", delay_band, "Video Conferencing.Packet End-to-End Delay (sec)",
                "2 * (8432 bits / 1e8 + 1e-4) + 1/50000 = 388.64 us: two link hops of transmission plus "
                "propagation and one Central-Processing forwarding time at the router. Our link is a pure "
                "delay stream and theirs an Ethernet MAC on a 100BaseT link - the one parameter of this "
                "case that cannot be made to correspond object for object. For a CONSTANT frame size the "
                "two are the same number, and the number our side uses is derived from the frame geometry "
                "(payload + UDP 8 + IP 20 bytes + MAC 208 bits) rather than measured from theirs. What it "
                "costs is written up in sim/validation/cases/udp-app-throughput.md: this case cannot catch "
                "a link-model error, which is what eth-coax-bus-csmacd is for."),
        // 2-3. What the receiving application got, in the reference's own units (bytes, not bits).
        stat_of("server.application", "Video Conferencing.Traffic Received (bytes/sec)", Reduction::SumPerTime,
                "received at the application", "bytes/sec", exact_rate,
                "...server.application.Video Conferencing.Traffic Received (bytes/sec)",
                "frame_bytes / interval = 10000. The statistic counts the complete application frame, so "
                "it is the payload alone: comparing it with the UDP number below is what pins the header."),
        stat_of("server.application", "Video Conferencing.Traffic Received (packets/sec)", Reduction::SumPerTime,
                "received at the application", "packets/sec", exact_rate,
                "...server.application.Video Conferencing.Traffic Received (packets/sec)",
                "1 / interval = 10. One sample per reassembled frame, not per segment - with one segment "
                "per frame here the two would be indistinguishable, which is why the UDP packet rate is "
                "compared as well."),
        // 4-5. What the sending application offered.
        stat_of("client.application", "Video Conferencing.Traffic Sent (bytes/sec)", Reduction::SumPerTime,
                "sent by the application", "bytes/sec", exact_rate,
                "...client.application.Video Conferencing.Traffic Sent (bytes/sec)",
                "frame_bytes / interval = 10000. Paired with the received number above, the two say that "
                "nothing is lost and nothing is duplicated across the router."),
        stat_of("client.application", "Video Conferencing.Traffic Sent (packets/sec)", Reduction::SumPerTime,
                "sent by the application", "packets/sec", exact_rate,
                "...client.application.Video Conferencing.Traffic Sent (packets/sec)", "1 / interval = 10"),
        // 6-7. UDP's own view, on both sides. These are the numbers that pin the datagram size.
        stat_of("client.udp", "UDP.Traffic Sent (Bytes/Sec)", Reduction::SumPerTime, "UDP sent", "bytes/sec",
                exact_rate, "...client.udp.UDP.Traffic Sent (Bytes/Sec)",
                "(frame_bytes + 8) / interval = 10080. UDP counts the datagram including its own 8-byte "
                "header, so this number minus the application's is the header size times the frame rate. "
                "Note the capitals: the reference spells the UDP statistics 'Packets/Sec' and 'Bytes/Sec' "
                "and the application ones 'packets/sec' and 'bytes/sec'."),
        stat_of("server.udp", "UDP.Traffic Received (Bytes/Sec)", Reduction::SumPerTime, "UDP received",
                "bytes/sec", exact_rate, "...server.udp.UDP.Traffic Received (Bytes/Sec)",
                "(frame_bytes + 8) / interval = 10080, measured on the far side of the router."),
        // 8. TPAL's session view on the sending side.
        stat_of("client.tpal", "UDP.Session Send Rate (bytes/sec)", Reduction::SumPerTime, "TPAL session sent",
                "bytes/sec", exact_rate, "...client.tpal.UDP.Session Send Rate (bytes/sec)",
                "frame_bytes / interval = 10000: one sample per application packet handed to UDP, counting "
                "the application packet and not the datagram. Equal to the application's own rate exactly "
                "when the frame is not segmented, which is the operating point this case chose."),
        // 9. TPAL's session delay on the receiving side: the same latency measured one layer
        // down, which is what makes the end-to-end number attributable.
        stat_of("server.tpal", "UDP.Session Delay (sec)", Reduction::Mean, "TPAL session delay", "sec",
                delay_band, "...server.tpal.UDP.Session Delay (sec)",
                "the same 388.64 us as the end-to-end delay: TPAL stamps the wrapper packet in the same "
                "event in which the application stamps the frame, and reads it in the same event in which "
                "it delivers the frame up, so a difference between the two would mean the application "
                "layer itself held the frame."),
    };

    c.opnet_scenario = "NLUDP-vconf";
    c.opnet_probe = "NLUDP-vconf";
    // The recipe for the reference side, printed verbatim by `netlab-validate show`. It is the
    // only in-repo description of that scenario, so it must say what the generator OUTSIDE the
    // repo actually writes - re-read against `nludp.em.c` and the capture script on 2026-12-10
    // after a review found four statements stale. Two of the parameters here are the ones without
    // which the capture is respectively empty and contaminated: `Server Address` and the run-time
    // `-"IP Dynamic Routing Protocol" None`.
    c.opnet_note =
        "Reference scenario, built by `nludp.em.c` in ~/netlab-oracles/opnet/ema/ (never in this "
        "repository; the recipe is sim/docs/validation.md section 13): a subnet `net` with an "
        "`ethernet_wkstn_adv` node `client`, an `ethernet_server_adv` node `server`, an "
        "`ethernet2_gtwy_adv` node `router`, and two `100BaseT` duplex links (client<->router port 0, "
        "server<->router port 1) whose `data rate` is 1e8 and whose `delay` is set to 1e-4 s instead of "
        "'Distance Based'. An `Application Config` node defines one application `nludp_video` of type "
        "Video Conferencing with Frame Interarrival Time Information {Incoming constant (1e+06), "
        "Outgoing constant (0.1)} and Frame Size Information {Incoming constant (1000), Outgoing "
        "constant (1000)} BYTES: the reverse stream is switched off by its INTERARRIVAL being longer "
        "than any run, never by a zero frame size - a frame size of `constant (0)` in either "
        "direction is MEASURED to leave the whole application undefined there, and the scenario then "
        "runs with no traffic and no error. Symbolic Destination Name `Video Destination`, Type of "
        "Service 0, Traffic Mix 0, RSVP disabled. A `Profile Config` node defines a profile "
        "`nludp_profile` with that one application, Operation Mode 2 (Simultaneous), Start Time "
        "constant (0.5), application Start Time Offset constant (0), BOTH Duration fields "
        "constant (1e+06) - longer than any run, so neither side depends on how the "
        "`End of Simulation` symbol resolves - and Repeatability {Number of Repetitions "
        "constant (0), Repetition Pattern 0 (Serial), Inter-repetition Time constant (0)}. The client "
        "carries `Application: Supported Profiles` = {nludp_profile, Traffic Type 100} and "
        "`Application: Destination Preferences` mapping the symbolic name `Video Destination` for "
        "application `nludp_video` to the Actual Name `server` with Selection Weight 1 (an INTEGER "
        "there, a double in Supported Services); the server carries `Server Address` = `server` - "
        "without it the client's OPEN matches no service and the whole run is silently empty - and "
        "`Application: Supported Services` = {nludp_video, Service Status Enabled, Processing Speed "
        "1e6, Overhead 1e-6, Selection Weight 10, Type of Service As Requested by Client}. No "
        "transport attribute is set on that side: it takes the default, which is MEASURED to be `udp` "
        "for Video Conferencing (spec-udp-apps.md 7.3), while our side writes `udp` explicitly. The "
        "IP addresses are left auto-assigned. Every run of the capture passes "
        "-\"IP Dynamic Routing Protocol\" None, because the router would otherwise run one by default "
        "and its updates are counted by the host's UDP before being discarded (MEASURED cost: "
        "`server.udp UDP.Traffic Received` 10080.577777777778 instead of 10080). Captured through the "
        "probe route (`-probe NLUDP-vconf`) with every probe at `capture mode \"normal\"`; the eight "
        "local probes name the module (`application`, `udp`, `tpal`), which is what puts the module in "
        "the hierarchical name.";
    return c;
}

// ---- the runner --------------------------------------------------------------------------------

namespace {

constexpr const char* kClientIp = "10.0.1.2";
constexpr const char* kRouterIp0 = "10.0.1.1";
constexpr const char* kRouterIp1 = "10.0.2.1";
constexpr const char* kServerIp = "10.0.2.2";
constexpr const char* kMask24 = "255.255.255.0";

ip::IfaceConfig iface(const char* name, const char* address) {
    ip::IfaceConfig f;
    f.name = name;
    f.address = address;
    f.subnet_mask = kMask24;
    f.mtu = 1500;
    f.routing_protocols = 0;  // no routing protocol: the hosts have a default route, the router
    return f;                 // has both subnets connected
}

struct StackNode {
    ObjId node = kInvalidObjId;
    ObjId app = kInvalidObjId, tpal = kInvalidObjId, udp = kInvalidObjId;
    ObjId encap = kInvalidObjId, ip = kInvalidObjId;
};

void join(process::Network& net, ObjId a, ObjId b, int a_out, int b_in, int b_out, int a_in) {
    (void)net.add_stream(a, b, process::StreamAttrs{a_out, b_in, SimTime{}, process::IntrptMethod::Scheduled});
    (void)net.add_stream(b, a, process::StreamAttrs{b_out, a_in, SimTime{}, process::IntrptMethod::Scheduled});
}

ObjId module_of(process::Network& net, ObjId node, const char* name, const std::string& model) {
    process::ModuleAttrs a;
    a.process_model = model;
    return net.add_module(node, name, process::ModuleKind::Processor, a).value_or(kInvalidObjId);
}

// A host: application -> tpal -> udp -> ip_encap -> ip.
//
// CREATION ORDER IS PART OF THE NODE MODEL and it is not the order of the layers. A module's
// events at one simulation instant are ordered by its objid, and three t = 0 self interrupts
// have to happen in a fixed order:
//   * `udp` before `ip_encap`, so that UDP's process-registry entry exists when ip_encap walks
//     its neighbours (the rule sim/modules/rip/tests/ripnet.hpp states);
//   * `udp` before `application`, so that UDP has left its `init` state by the time the
//     application manager's own t = 0 self interrupt opens the server's passive session and
//     forces a CREATE_PORT at it. With `application` created first this case bound no port on
//     the server, UDP reported "no transition for this interrupt" and the whole scenario ran
//     41 events - the failure mode that costs the most time to recognise, because every layer
//     reports success.
// The layer order lives in the streams below, not in the creation order.
StackNode add_host(process::Network& net, const std::string& name, kernel::PartitionId part) {
    StackNode n;
    n.node = net.add_node(name, part).value_or(kInvalidObjId);
    n.udp = module_of(net, n.node, "udp", std::string(udp::kUdpModel));
    n.encap = module_of(net, n.node, "ip_encap", std::string(ip::kModelEncap));
    n.ip = module_of(net, n.node, "ip", std::string(ip::kModelDispatch));
    n.tpal = module_of(net, n.node, "tpal", "tpal_v3");
    n.app = module_of(net, n.node, "application", "gna_clsvr_mgr");
    // application <-> tpal on index 0 of both (TPAL's stream 0 is the application);
    // tpal <-> udp on tpal's index 1 and udp's index 0;
    // udp <-> ip_encap on udp's index 1 and encap's index 0;
    // ip_encap <-> ip on encap's index 1 and ip's index 0.
    join(net, n.app, n.tpal, 0, 0, 0, 0);
    join(net, n.tpal, n.udp, 1, 0, 0, 1);
    join(net, n.udp, n.encap, 1, 0, 0, 1);
    join(net, n.encap, n.ip, 1, 0, 0, 1);
    return n;
}

StackNode add_router(process::Network& net, const std::string& name, kernel::PartitionId part) {
    StackNode n;
    n.node = net.add_node(name, part).value_or(kInvalidObjId);
    n.encap = module_of(net, n.node, "ip_encap", std::string(ip::kModelEncap));
    n.ip = module_of(net, n.node, "ip", std::string(ip::kModelDispatch));
    join(net, n.encap, n.ip, 1, 0, 0, 1);
    return n;
}

// Joins interface `a_if` of `a` to interface `b_if` of `b`, the way the ip module's own harness
// does: the stream index on an `ip` module is the interface index plus one (index 0 is
// `ip_encap`), and the stream's `ip addr index` attributes name the interface rows at both ends.
void connect(process::Network& net, const StackNode& a, std::int32_t a_if, const StackNode& b, std::int32_t b_if,
             SimTime delay) {
    auto s1 = net.add_stream(a.ip, b.ip,
                             process::StreamAttrs{a_if + 1, b_if + 1, delay, process::IntrptMethod::Scheduled});
    auto s2 = net.add_stream(b.ip, a.ip,
                             process::StreamAttrs{b_if + 1, a_if + 1, delay, process::IntrptMethod::Scheduled});
    if (s1) {
        net.set_attr(*s1, "ip addr index", process::AttrValue{static_cast<std::int64_t>(a_if)});
        net.set_attr(*s1, "ip addr index dest", process::AttrValue{static_cast<std::int64_t>(b_if)});
    }
    if (s2) {
        net.set_attr(*s2, "ip addr index", process::AttrValue{static_cast<std::int64_t>(b_if)});
        net.set_attr(*s2, "ip addr index dest", process::AttrValue{static_cast<std::int64_t>(a_if)});
    }
}

apps::tpal::TpalRoot* tpal_root(process::Network& net, ObjId tpal_module) {
    process::ProcessorModule* m = net.module(tpal_module);
    return m == nullptr ? nullptr : dynamic_cast<apps::tpal::TpalRoot*>(m->process(m->root()));
}

}  // namespace

Result<RunOutcome> run_udp_app_throughput(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    const UdpAppExpect e = udp_app_expectations(c.model.params);
    const double start_s = param_or(c.model.params, "start_s", 0.5);
    const double fwd_pps = param_or(c.model.params, "router_forward_pps", 50000);
    if (!(e.frame_bytes > 0 && e.frame_interval_s > 0))
        return fail(Errc::InvalidArgument, "frame_bytes and frame_interval_s must be positive");
    // The operating point this case's exactness rests on: one segment per frame, one IP datagram
    // per segment and a link that never queues. A parameter edit that breaks any of the three
    // must fail here rather than quietly invalidate the analytic reference.
    if (e.frame_bytes * 8.0 > static_cast<double>(apps::kSegmentSizeDefault))
        return fail(Errc::InvalidArgument, "frame_bytes exceeds the TPAL segment size: the frame would be segmented");
    if (e.frame_bytes + param_or(c.model.params, "udp_header_bytes", 8) +
            param_or(c.model.params, "ip_header_bytes", 20) >
        1500)
        return fail(Errc::InvalidArgument, "the datagram exceeds the 1500-byte MTU: IP would fragment it");
    if (e.hop_latency_s >= e.frame_interval_s)
        return fail(Errc::InvalidArgument, "a frame does not clear a hop within one frame interval");

    auto env = std::make_shared<apps::AppsEnv>();
    process::Network net(
        process::NetworkConfig{.seed = rq.seed, .partitions = rq.partitions, .threads = rq.threads});
    apps::register_models(net, env);
    ip::register_models(net);
    // Only the UDP process and its formats: `udp::register_udp` would also register that
    // module's OWN `tpal_v3`, which is the name the apps module's TPAL already holds (the
    // reconciliation item udp_app_bridge.hpp describes), and the clash would silently run a
    // foreign model on every node.
    (void)net.models().add<udp::UdpProcess>(std::string(udp::kUdpModel));
    if (auto r = udp::formats::register_all(net.formats()); !r) {
        (void)process::kp::op_sim_error(process::kp::OPC_SIM_ERROR_ABORT,
                                        "case_udp_app_throughput: a udp ICI format cannot be shared",
                                        r.error().message);
    }
    net.set_sim_attr("duration", process::AttrValue{c.duration_s});
    net.set_sim_attr("Traffic Scaling Factor", process::AttrValue{1.0});
    env->set_sim_duration(c.duration_s);

    // ---- the configuration objects ----
    const ObjId appcfg = apps::add_application_config(net);
    const ObjId profcfg = apps::add_profile_config(net);
    // One direction only; the four distribution strings and the reason the reverse frame size is
    // NOT zero are in udp_app_video_definition() above.
    const apps::AppDefinition video = udp_app_video_definition(e);
    apps::write_application_definitions(net, appcfg, {video});
    apps::write_voice_tables(net, appcfg, apps::all_encoder_schemes(), apps::all_conversation_environments(),
                             apps::default_advantage_factors());
    apps::ProfileDef profile;
    profile.name = "nludp_profile";
    profile.mode = apps::OperationMode::Simultaneous;
    profile.start_time = dist_constant(start_s);
    profile.repetitions = "constant (0)";  // Once at Start Time
    // Both `Duration` fields are set to a number longer than any run instead of being left at
    // their "End of Simulation" / "End of Profile" defaults, which is what the reference
    // generator writes too: neither side then depends on how that symbol resolves, and on our
    // side it also takes the profile's death event off the window's own upper edge.
    profile.duration = dist_constant(kUdpAppLongerThanAnyRunS);
    apps::ProfileAppRow row;
    row.name = video.name;
    row.start_offset = "constant (0)";
    row.duration = dist_constant(kUdpAppLongerThanAnyRunS);
    row.repetitions = "constant (0)";
    profile.apps.push_back(row);
    apps::write_profiles(net, profcfg, {profile});

    // ---- the three nodes ----
    const std::uint32_t parts = rq.partitions == 0 ? 1u : rq.partitions;
    // client and server on partition 0, the router on 1 (modulo the count), so both links cross
    // a partition boundary whenever there is more than one partition.
    const auto p_host = static_cast<kernel::PartitionId>(0);
    const auto p_router = static_cast<kernel::PartitionId>(1 % parts);
    const StackNode client = add_host(net, "client", p_host);
    const StackNode server = add_host(net, "server", p_host);
    const StackNode router = add_router(net, "router", p_router);
    for (const StackNode* n : {&client, &server, &router})
        if (n->node == kInvalidObjId || n->ip == kInvalidObjId || n->encap == kInvalidObjId)
            return fail(Errc::Run, "cannot build the udp-app-throughput nodes");

    const SimTime hop = SimTime::from_seconds(e.hop_latency_s);
    connect(net, client, 0, router, 0, hop);
    connect(net, server, 0, router, 1, hop);

    // ---- IP ----
    // Hosts: Efficiency Mode, which is what both reference host models declare (`Infinity`).
    ip::NodeIpConfig host_cfg;
    host_cfg.gateway = false;
    host_cfg.loopbacks.push_back(ip::default_loopback());
    host_cfg.processing.forwarding_rate = -1;
    // A host reaches anything off its own subnet through `Default Route` and nothing else: the
    // forwarding core of a non-gateway node never consults the route table (spec-ip-icmp.md
    // section 9, host rules), so a static default route here would be installed and ignored and
    // every datagram would be dropped as "no route to destination host".
    ip::NodeIpConfig client_cfg = host_cfg;
    client_cfg.interfaces.push_back(iface("IF0", kClientIp));
    client_cfg.default_route = kRouterIp0;
    ip::NodeIpConfig server_cfg = host_cfg;
    server_cfg.interfaces.push_back(iface("IF0", kServerIp));
    server_cfg.default_route = kRouterIp1;
    // The router: Central Processing at the measured 50000 packets/s.
    ip::NodeIpConfig router_cfg;
    router_cfg.gateway = true;
    router_cfg.interfaces.push_back(iface("IF0", kRouterIp0));
    router_cfg.interfaces.push_back(iface("IF1", kRouterIp1));
    router_cfg.loopbacks.push_back(ip::default_loopback());
    router_cfg.processing.forwarding_rate = fwd_pps;
    ip::apply_config(net, client.ip, client_cfg);
    ip::apply_config(net, server.ip, server_cfg);
    ip::apply_config(net, router.ip, router_cfg);

    // ---- the application layer ----
    apps::write_supported_profiles(net, client.app, {profile.name});
    apps::write_supported_services(net, server.app, {apps::ServiceRow{video.name}});
    apps::write_destination_preference(net, client.app, video.symbolic_server, video.name, {{"server", 1.0}});
    for (ObjId app : {client.app, server.app}) {
        apps::write_transport_protocol(net, app, apps::AppKind::Video, "udp");
        net.set_attr(app, "Segment Size", process::AttrValue{static_cast<double>(apps::kSegmentSizeDefault)});
    }

    // ---- the udp transport under TPAL ----
    auto book = std::make_shared<TpalAddressBook>();
    book->bind("client", kClientIp);
    book->bind("server", kServerIp);
    for (const StackNode* n : {&client, &server}) {
        apps::tpal::TpalRoot* root = tpal_root(net, n->tpal);
        if (root == nullptr) return fail(Errc::Run, "the tpal module has no tpal_v3 process");
        root->attach_transport(std::make_unique<UdpDelivery>(n->udp, book));
    }

    apps::load_configuration(net, *env);
    if (auto r = net.run_until(SimTime::from_seconds(c.duration_s)); !r)
        return fail(Errc::Run, "the udp-app-throughput run was refused by the engine");
    const auto errors = net.errors();
    if (!errors.empty())
        return fail(Errc::Run, "the udp-app-throughput run reported an error: " + errors.front().message);

    auto w = make_run_writer(rq);
    if (!w) return std::unexpected(w.error());
    if (auto r = net.write_results(*w); !r) return fail(Errc::Io, "writing results failed: " + r.error().message);
    if (auto r = w->close(); !r) return fail(Errc::Io, "closing the run directory failed: " + r.error().message);

    RunOutcome out;
    out.seed = rq.seed;
    out.dir = rq.out_dir;
    out.events = net.sim().events_executed();
    // The three nodes occupy two partitions at most, whatever was requested.
    out.partitions = parts >= 2 ? 2u : 1u;
    out.threads = rq.threads == 0 ? 1u : rq.threads;
    return out;
}

}  // namespace netlab::validate
