// Case `ip-forward-chain`: multi-hop IP forwarding over a statically routed chain of routers.
//
//      h1 --- r1 --- r2 --- r3 --- h2        four point-to-point hops, three transit routers
//
// One constant-bit-rate flow runs h1 -> h2. Every router forwards it on a static route, decrements
// the TTL and pays one forwarding-CPU service per datagram. The operating point is deliberately
// well below congestion (21 % of a link and 0.05 % of a forwarding CPU), so every compared
// number has a closed form, so every comparison has a third column: the closed form, the
// reference simulator and us. On six of the seven statistics the three are three parties; on the
// end-to-end delay ours and the closed form are not independent, because 99.86 % of that number
// is the per-hop constant this case supplies to the engine (see `hop_delay` below and
// sim/validation/cases/ip-forward-chain.md, "what our side's delay is made of").
//
// What this covers that no other case does: the IP forwarding path itself - the static-route
// lookup, the TTL decrement (through `IP.Number of Hops`, which is 33 - TTL at delivery), the
// per-hop forwarding statistics (`IP.Processing Delay (sec)`, `IP.Traffic Received/Sent
// (packets/sec)`) and the accumulation of per-hop delays into an end-to-end delay.
//
// The whole justification - every parameter against its reference-side counterpart, and the two
// places where the two sides cannot be made to correspond - is in
// `sim/validation/cases/ip-forward-chain.md`. Read that before changing a number here.
#include "case_ip_forward_chain.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "netlab/ip/config.hpp"
#include "netlab/ip/ip.hpp"
#include "netlab/ip/processes.hpp"
#include "netlab/ip/stats.hpp"
#include "netlab/ip/types.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/results/writer.hpp"

namespace netlab::validate {
namespace {

using namespace netlab::process;
namespace kp = netlab::process::kp;
namespace fs = std::filesystem;

// One statistic of the case. `cases.cpp` has the same four-line helper in its own anonymous
// namespace; it is not shared because a case file must be addable without touching that one.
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

// The results run directory a runner must leave behind. `runner.cpp` builds the same thing for its
// own four runners; the ten lines are repeated rather than exported because the right fix is the
// one sim/docs/validation.md section 9 describes - a single `run(model, seed, config) -> run
// directory` entry point in the CLI module that every runner calls - and adding a second shared
// helper now would have to be undone then.
std::uint64_t config_digest(const ValidationCase& c, const RunRequest& rq) {
    std::string s = c.id + "|" + std::to_string(c.duration_s) + "|" + std::to_string(c.warmup_s) + "|" +
                    std::to_string(rq.seed) + "|" + std::to_string(rq.partitions) + "|" +
                    std::to_string(rq.threads);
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

Result<results::RunWriter> make_run_writer(const RunRequest& rq) {
    std::error_code ec;
    fs::create_directories(rq.out_dir, ec);
    if (ec) return fail(Errc::Io, "cannot create " + rq.out_dir.string() + ": " + ec.message());
    results::RunMeta meta;
    meta.run_id = rq.seed;
    meta.seed = rq.seed;
    meta.config_hash = config_digest(*rq.kase, rq);
    auto w = results::RunWriter::create(rq.out_dir, meta);
    if (!w) return fail(Errc::Io, "cannot create run directory " + rq.out_dir.string() + ": " + w.error().message);
    return std::move(*w);
}

// How many partitions the placement really occupies, which is what RunOutcome::partitions must
// report so that the determinism gate cannot claim coverage it did not run.
std::uint32_t distinct_partition_count(const std::vector<kernel::PartitionId>& assignment) {
    const std::set<kernel::PartitionId> ids(assignment.begin(), assignment.end());
    return ids.empty() ? 1u : static_cast<std::uint32_t>(ids.size());
}

// The two node-configuration shapes this case needs. `sim/modules/ip/tests/ipnet.hpp` has
// equivalents, but that is a test header of another module and not part of its public interface.
ip::NodeIpConfig chain_host(ip::IfaceConfig f, const std::string& default_route) {
    ip::NodeIpConfig c;
    c.gateway = false;
    f.name = "IF0";
    c.interfaces = {std::move(f)};
    c.loopbacks.push_back(ip::default_loopback());
    c.default_route = default_route;
    c.processing.forwarding_rate = -1;  // Efficiency Mode: a host adds no forwarding-CPU delay
    return c;
}

ip::NodeIpConfig chain_router(std::vector<ip::IfaceConfig> ifaces, double forwarding_rate) {
    ip::NodeIpConfig c;
    c.gateway = true;
    for (std::size_t k = 0; k < ifaces.size(); ++k) ifaces[k].name = "IF" + std::to_string(k);
    c.interfaces = std::move(ifaces);
    c.loopbacks.push_back(ip::default_loopback());
    c.processing.scheme = ip::ProcessingScheme::Central;
    c.processing.forwarding_rate = forwarding_rate;
    c.processing.rate_in_packets = true;
    c.multipath_threshold = -1;
    return c;
}

// ---- the statistic names of the reference's own raw IP traffic generator ----------------------
// MEASURED on the installed `ip_traf_gen` process model (the module `traf_gen` of
// `ppp_ip_station_adv`), which is the only thing in the installed library that offers raw traffic
// to IP without the application/profile framework. It registers exactly these five, all
// OPC_STAT_LOCAL, under the group `IP Traffic Generator`:
//
//   Delay (secs)                    now - packet creation time, written when the destination's
//                                   generator destroys the packet. Note "secs", not "sec": the
//                                   group's own spelling, and a near miss here would match nothing
//                                   in a real export.
//   Traffic Sent (bits/sec)         the generated packet's size in bits, written as value then 0
//   Traffic Sent (packets/sec)      1 then 0
//   Traffic Received (bits/sec)     the received packet's total size in bits, value then 0
//   Traffic Received (packets/sec)  1 then 0
//
// The impulse pairs are what makes a `sum/time` reduction read bits per second; our own kernel
// takes the same convention (sim/docs/spec-ip-icmp.md 17).
namespace rpg_stat {
constexpr std::string_view delay = "IP Traffic Generator.Delay (secs)";
constexpr std::string_view sent_bits = "IP Traffic Generator.Traffic Sent (bits/sec)";
constexpr std::string_view sent_pkts = "IP Traffic Generator.Traffic Sent (packets/sec)";
constexpr std::string_view rcvd_bits = "IP Traffic Generator.Traffic Received (bits/sec)";
constexpr std::string_view rcvd_pkts = "IP Traffic Generator.Traffic Received (packets/sec)";
}  // namespace rpg_stat

// The process model name of our own generator. Deliberately prefixed: it is OUR instrument, not a
// transliteration of theirs, and the name must not suggest otherwise.
constexpr std::string_view kModelTrafGen = "nl_ip_traf_gen";

// ---- our raw IP traffic generator -------------------------------------------------------------
// A measurement instrument, like `PoissonSource` in `runner.cpp`: it offers datagrams to the IP
// layer at a configured interarrival and counts what comes back up. It is written from the
// behaviour the reference's generator shows, not from its code: read five attributes, schedule a
// self interrupt per flow start, create an unformatted packet of `Packet Size` BYTES times eight,
// hand it to `ip_encap` with an `ip_encap_req_v4` ICI carrying the destination and the ToS, and on
// a stream interrupt measure the packet's age and destroy it.
//
// Two things about it are deliberate and are declared in the case notes:
//  * it registers itself under the protocol name "udp", because our `ip_encap` maps a higher-layer
//    protocol NAME to a fixed protocol number (spec 7.1) and has no equivalent of the reference's
//    auto-assigned id. The number reaches the datagram header and nothing else: no compared
//    statistic depends on it.
//  * `Packet Size` is in BYTES, which is what the reference's generator does
//    (`8 * (int) outcome(packet size)`); the case's own parameter is in bytes for that reason and
//    the runner refuses a value that is not a whole number of bytes rather than rounding it.
class RawIpTrafficGen final : public Process {
public:
    RawIpTrafficGen() {
        def_.model = std::string(kModelTrafGen);
        def_.initial = "init";
        def_.states = {{"init", true, "", "read_attrs", "reads the five flow attributes"},
                       {"wait", false, "", "wake", "generates on a self interrupt, measures on a stream one"}};
        def_.transitions = {{"init", "wait", "default", "", "tr_init"}, {"wait", "wait", "", "", "tr_wait"}};
        // The begin-simulation interrupt is what runs the forced `init` state, exactly as the
        // reference's generator is driven.
        def_.intrpts.begsim = true;
        def_.doc = "Raw IP traffic generator (validation instrument): a CBR/stochastic flow straight into IP.";
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override {
        b.exec("read_attrs", &RawIpTrafficGen::read_attrs);
        b.exec("wake", &RawIpTrafficGen::wake);
    }

private:
    void read_attrs() {
        const ObjId module = kp::op_id_self().value_or(kInvalidObjId);
        const ObjId node = kp::op_id_parent(module).value_or(kInvalidObjId);
        // `ip_encap` discovers a neighbour by the `protocol` attribute of its process record.
        (void)process::oms::oms_pr_process_register(node, module, self(), "udp");
        (void)process::oms::oms_pr_attr_set(self(), "protocol", AttrValue{std::string("udp")});

        delay_ = kp::op_stat_reg(rpg_stat::delay, kStatIndexNone, StatScope::Local).value_or(Stathandle{});
        sent_bits_ = kp::op_stat_reg(rpg_stat::sent_bits, kStatIndexNone, StatScope::Local).value_or(Stathandle{});
        sent_pkts_ = kp::op_stat_reg(rpg_stat::sent_pkts, kStatIndexNone, StatScope::Local).value_or(Stathandle{});
        rcvd_bits_ = kp::op_stat_reg(rpg_stat::rcvd_bits, kStatIndexNone, StatScope::Local).value_or(Stathandle{});
        rcvd_pkts_ = kp::op_stat_reg(rpg_stat::rcvd_pkts, kStatIndexNone, StatScope::Local).value_or(Stathandle{});

        dest_ = kp::op_ima_obj_attr_get_str(module, "Destination IP Address").value_or(std::string{});
        tos_ = kp::op_ima_obj_attr_get_int32(module, "Type of Service").value_or(0);
        const std::string gap = kp::op_ima_obj_attr_get_str(module, "Packet Inter-Arrival Time").value_or("");
        const std::string size = kp::op_ima_obj_attr_get_str(module, "Packet Size").value_or("");
        const double start = kp::op_ima_obj_attr_get_dbl(module, "Start Time").value_or(-1.0);
        // "None" is the reference's own way of saying "no flow configured", and an unset
        // destination is the same thing. Either way the generator stays silent; it never guesses.
        if (dest_.empty() || dest_ == "None" || gap.empty() || size.empty() || start < 0) return;
        auto g = kp::op_dist_load_from_string(gap);
        auto s = kp::op_dist_load_from_string(size);
        if (!g || !s) return;
        gap_ = std::move(*g);
        size_ = std::move(*s);
        armed_ = true;
        (void)kp::op_intrpt_schedule_self(start, 0);
    }

    void wake() {
        const IntrptType t = kp::op_intrpt_type().value_or(IntrptType::Invalid);
        if (t == IntrptType::Self) {
            if (armed_) generate();
            return;
        }
        if (t != IntrptType::Stream) return;
        receive();
    }

    void generate() {
        // The next instant first, exactly as the reference's generator does it: the schedule is
        // `now + outcome(interarrival)` and does not depend on anything the packet does.
        const double gap = kp::op_dist_outcome(*gap_).value_or(0.0);
        const SimTime now = kp::op_sim_time().value_or(SimTime{});
        (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(gap), 0);

        const double bytes = kp::op_dist_outcome(*size_).value_or(0.0);
        const auto bits = static_cast<std::uint64_t>(8.0 * std::floor(bytes));
        auto pk = kp::op_pk_create(bits);
        if (!pk) return;
        (void)kp::op_stat_write(sent_bits_, static_cast<double>(bits));
        (void)kp::op_stat_write(sent_bits_, 0.0);
        (void)kp::op_stat_write(sent_pkts_, 1.0);
        (void)kp::op_stat_write(sent_pkts_, 0.0);

        auto ici = kp::op_ici_create(ip::fmt_name::encap_req_v4);
        if (!ici) {
            (void)kp::op_pk_destroy(*pk);
            return;
        }
        const auto dest = netaddr::Ipv4Address::parse(dest_).value_or(netaddr::Ipv4Address{});
        (void)kp::op_ici_attr_set_int64(*ici, "dest_addr", static_cast<std::int64_t>(dest.value()));
        // -16843010 is the "let IP choose the source" sentinel of the request ICI (spec 7.2).
        (void)kp::op_ici_attr_set_int64(*ici, "src_addr", -16843010);
        (void)kp::op_ici_attr_set_int32(*ici, "Type of Service", tos_);
        (void)kp::op_ici_attr_set_int32(*ici, "TTL", ip::kTtlUnset);
        (void)kp::op_ici_attr_set_int32(*ici, "ECN", 0);
        (void)kp::op_ici_attr_set_int32(*ici, "out_intf_index", ip::kIfaceInvalid);
        (void)kp::op_ici_attr_set_int32(*ici, "multicast_major_port", -1);
        (void)kp::op_ici_attr_set_int32(*ici, "version", 4);
        (void)kp::op_ici_attr_set_int32(*ici, "DF", 0);
        (void)kp::op_ici_install(std::move(*ici));
        (void)kp::op_pk_send(std::move(*pk), 0);
        (void)kp::op_ici_install(std::nullopt);
    }

    void receive() {
        const int strm = kp::op_intrpt_strm().value_or(-1);
        auto pk = kp::op_pk_get(strm);
        if (!pk) return;
        const auto bits = kp::op_pk_total_size_get(*pk).value_or(0);
        const SimTime now = kp::op_sim_time().value_or(SimTime{});
        (void)kp::op_stat_write(rcvd_bits_, static_cast<double>(bits));
        (void)kp::op_stat_write(rcvd_bits_, 0.0);
        (void)kp::op_stat_write(rcvd_pkts_, 1.0);
        (void)kp::op_stat_write(rcvd_pkts_, 0.0);
        (void)kp::op_stat_write(delay_, (now - pk->creation_time()).seconds());
        (void)kp::op_pk_destroy(*pk);
    }

    FsmDef def_;
    Stathandle delay_{}, sent_bits_{}, sent_pkts_{}, rcvd_bits_{}, rcvd_pkts_{};
    std::optional<rng::Distribution> gap_, size_;
    std::string dest_;
    std::int32_t tos_ = 0;
    bool armed_ = false;
};

// ---- the chain --------------------------------------------------------------------------------

struct ChainNode {
    std::string name;
    ObjId node = kInvalidObjId;
    ObjId traf_gen = kInvalidObjId;
    ObjId encap = kInvalidObjId;
    ObjId ip = kInvalidObjId;
};

// Link k (0-based) carries subnet 10.0.(k+1).0/24; the node on its left end is .1, on its right
// end .2. So h1 is 10.0.1.1, r1 is 10.0.1.2 / 10.0.2.1, ... and h2 is 10.0.(links).2.
std::string chain_address(std::size_t link_index, int end) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "10.0.%zu.%d", link_index + 1, end);
    return std::string(buf);
}

constexpr std::string_view kMask = "255.255.255.0";

std::string subnet_of(std::size_t link_index) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "10.0.%zu.0", link_index + 1);
    return std::string(buf);
}

ChainNode add_chain_node(Network& net, const std::string& name, const ip::NodeIpConfig& cfg,
                         kernel::PartitionId partition) {
    ChainNode n;
    n.name = name;
    n.node = net.add_node(name, partition).value_or(kInvalidObjId);
    ModuleAttrs gen_attrs;
    gen_attrs.process_model = std::string(kModelTrafGen);
    n.traf_gen = net.add_module(n.node, "traf_gen", ModuleKind::Processor, gen_attrs).value_or(kInvalidObjId);
    ModuleAttrs encap_attrs;
    encap_attrs.process_model = std::string(ip::kModelEncap);
    n.encap = net.add_module(n.node, "ip_encap", ModuleKind::Processor, encap_attrs).value_or(kInvalidObjId);
    ModuleAttrs ip_attrs;
    ip_attrs.process_model = std::string(ip::kModelDispatch);
    n.ip = net.add_module(n.node, "ip", ModuleKind::Processor, ip_attrs).value_or(kInvalidObjId);
    // traf_gen <-> ip_encap on stream 0 of both; ip_encap <-> ip on index 1 / 0. The interfaces
    // take stream index k + 1 on the ip module, which is the layout `ipnet.hpp` and the ip
    // module's own tests use.
    (void)net.add_stream(n.traf_gen, n.encap, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(n.encap, n.traf_gen, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(n.encap, n.ip, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(n.ip, n.encap, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});
    ip::apply_config(net, n.ip, cfg);
    return n;
}

ip::IfaceConfig chain_iface(const std::string& address, double speed_bps, std::uint32_t mtu) {
    ip::IfaceConfig f;
    f.address = address;
    f.subnet_mask = std::string(kMask);
    f.mtu = mtu;
    f.speed = speed_bps;
    // `QoS Information` = None on every interface: set here, and on the reference side the
    // promoted default of every interface row of both node models (READ BACK from the written
    // model, 2026-12-10 - the generator writes no such field). It is the one configuration in
    // which neither simulator has an IP output queue: MEASURED in the installed `ip_dispatch`, an
    // `ip_output_iface` child is spawned only for an interface that appears in the QoS interface
    // list with a queue-management attribute, and our own dispatch skips an interface whose scheme
    // is None for the same reason. So on both sides the only queue a datagram can wait in is the
    // forwarding CPU's.
    f.qos_scheme = ip::QueueScheme::None;
    f.routing_protocols = 0;  // static routes only: no RIP, no OSPF, no control traffic at all
    // A PPP point-to-point interface, which is what the reference node models of this scenario
    // have (`ppp_ip_station_adv`, `slip2_gtwy_adv` on PPP links): IP adds one 56-bit PPP header
    // per datagram on the way out and strips it on the way in, so the two scenarios describe the
    // same kind of link.
    //
    // It changes no number this case compares, and that has to be said here rather than implied.
    // There is no transmitter module, so the serialisation is a constant stream delay the case
    // computes from `kPppHeaderBits` (see `hop_delay` below), and with `qos_scheme = None` no
    // `ip_output_iface` child is spawned, so nothing here ever serialises a packet. MEASURED: set
    // this line back to `Unspecified` and the whole `run-stats` output of the case is
    // byte-identical. The add/strip path is guarded in the ip module's own tests
    // (`sim/modules/ip/tests/test_ppp_framing.cpp`), as a size on the wire.
    f.lower = ip::LowerLayer::Ppp;
    return f;
}

void connect_chain(Network& net, const ChainNode& a, std::int32_t a_if, const ChainNode& b, std::int32_t b_if,
                   SimTime delay) {
    auto s1 = net.add_stream(a.ip, b.ip, StreamAttrs{a_if + 1, b_if + 1, delay, IntrptMethod::Scheduled});
    auto s2 = net.add_stream(b.ip, a.ip, StreamAttrs{b_if + 1, a_if + 1, delay, IntrptMethod::Scheduled});
    if (s1) {
        net.set_attr(*s1, "ip addr index", AttrValue{static_cast<std::int64_t>(a_if)});
        net.set_attr(*s1, "ip addr index dest", AttrValue{static_cast<std::int64_t>(b_if)});
    }
    if (s2) {
        net.set_attr(*s2, "ip addr index", AttrValue{static_cast<std::int64_t>(b_if)});
        net.set_attr(*s2, "ip addr index dest", AttrValue{static_cast<std::int64_t>(a_if)});
    }
}

}  // namespace

// ---- the closed form --------------------------------------------------------------------------

IpChainClosedForm ip_forward_chain_closed_form(const Params& p) {
    IpChainClosedForm c;
    c.routers = param_or(p, "routers", 3);
    c.links = c.routers + 1;
    const double rate = param_or(p, "link_rate_bps", 1e6);
    const double prop = param_or(p, "prop_delay_s", 1e-3);
    const double payload_bytes = param_or(p, "payload_bytes", 500);
    const double interval = param_or(p, "interval_s", 0.02);
    const double fwd = param_or(p, "forwarding_rate_pps", 100000);
    const double payload_bits = 8.0 * payload_bytes;
    c.dgram_bits = payload_bits + static_cast<double>(ip::kIpv4HeaderBits);
    // Both sides' interfaces are PPP point-to-point interfaces, and an IP layer that puts a
    // datagram on one adds a 56-bit PPP header to it (`ip::kPppHeaderBits`, spec 10.3). So what a
    // link serialises is the datagram PLUS that header - MEASURED on the reference side, where it
    // is 4 * 56 bits = 224 us of this case's end-to-end delay (see the case notes). On OUR side
    // this line is the only place the 56 bits enter a compared number, because the stream delay
    // below is computed from it: the comparison of the delay is therefore the closed form against
    // the reference simulator on this term, not our framing against theirs.
    c.frame_bits = c.dgram_bits + static_cast<double>(ip::kPppHeaderBits);
    c.transmission_s = c.frame_bits / rate;
    c.per_link_s = prop + c.transmission_s;
    c.router_service_s = 1.0 / fwd;
    c.end_to_end_s = c.links * c.per_link_s + c.routers * c.router_service_s;
    c.packet_rate = 1.0 / interval;
    c.sink_bits_per_s = payload_bits / interval;
    c.hops = c.routers + 1;
    // Utilisation is of the WIRE, so it is the framed size that counts.
    c.link_utilisation = c.frame_bits / interval / rate;
    return c;
}

// ---- the runner -------------------------------------------------------------------------------

Result<RunOutcome> run_ip_forward_chain(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    const Params& p = c.model.params;
    const double routers_d = param_or(p, "routers", 3);
    if (!(routers_d >= 1 && routers_d <= 30))
        return fail(Errc::InvalidArgument, "parameter 'routers' must be in [1, 30]");
    const auto routers = static_cast<std::size_t>(routers_d);
    const double rate = param_or(p, "link_rate_bps", 1e6);
    const double prop = param_or(p, "prop_delay_s", 1e-3);
    const double payload_bytes = param_or(p, "payload_bytes", 500);
    const double interval = param_or(p, "interval_s", 0.02);
    const double start = param_or(p, "start_s", 1.0);
    const double fwd = param_or(p, "forwarding_rate_pps", 100000);
    const double mtu_d = param_or(p, "mtu_bytes", 1500);
    const double tos_d = param_or(p, "tos", 0);
    if (!(rate > 0 && prop >= 0 && payload_bytes >= 1 && interval > 0 && fwd > 0 && mtu_d >= 68))
        return fail(Errc::InvalidArgument,
                    "the chain case needs positive link_rate_bps, payload_bytes, interval_s and "
                    "forwarding_rate_pps, a non-negative prop_delay_s and an mtu_bytes of at least 68");
    if (payload_bytes != std::floor(payload_bytes))
        return fail(Errc::InvalidArgument,
                    "parameter 'payload_bytes' must be a whole number of bytes: the reference's generator takes "
                    "its packet size in bytes and truncates, so a fractional value would silently differ");

    const IpChainClosedForm cf = ip_forward_chain_closed_form(p);
    // Below congestion BY CONSTRUCTION, not by luck, and checked here so that a parameter edit
    // cannot quietly move the case into a regime where the closed form stops holding:
    //  * one datagram must leave a link before the next arrives (utilisation < 1), with margin;
    //  * the forwarding CPU must serve a datagram before the next one arrives.
    // The margins are deliberately coarse (half the link, half the CPU): the case's own operating
    // point is 21.1 % and 0.05 %, three and four orders of magnitude from the limits.
    if (!(cf.link_utilisation < 0.5))
        return fail(Errc::InvalidArgument,
                    "this operating point is not below congestion: (payload + header) / interval must stay under "
                    "half the link rate, or the end-to-end delay stops being the sum of the closed-form terms");
    if (!(cf.router_service_s * 2.0 < interval))
        return fail(Errc::InvalidArgument,
                    "this operating point is not below congestion: two forwarding-CPU services must fit into one "
                    "interarrival, or datagrams queue in the CPU and the per-hop delay stops being 1/rate");
    if (cf.dgram_bits > 8.0 * mtu_d)
        return fail(Errc::InvalidArgument,
                    "payload + header exceeds the MTU: the datagram would be fragmented and the per-hop delay, the "
                    "hop count and the sink's packet rate would all mean something else");

    // The chain is a line, so the partitioner has real work: node i is placed on partition
    // i mod parts and every link is a stream with a propagation delay, which is the lookahead the
    // engine needs. The requested count is honoured and the effective one reported.
    const std::uint32_t parts = rq.partitions == 0 ? 1u : rq.partitions;
    Network net({.seed = rq.seed, .partitions = parts, .threads = rq.threads});
    ip::register_models(net);
    (void)net.models().add(std::string(kModelTrafGen),
                           [] { return std::unique_ptr<Process>(std::make_unique<RawIpTrafficGen>()); });

    const std::size_t links = routers + 1;
    const auto mtu = static_cast<std::uint32_t>(mtu_d);
    const std::string h1_addr = chain_address(0, 1);
    const std::string h2_addr = chain_address(links - 1, 2);

    std::vector<ChainNode> chain;
    chain.reserve(links + 1);
    std::vector<kernel::PartitionId> placed;

    // h1: one interface on the first link, a default route to r1.
    {
        ip::NodeIpConfig h = chain_host(chain_iface(h1_addr, rate, mtu), chain_address(0, 2));
        const auto part = static_cast<kernel::PartitionId>(0);
        placed.push_back(part);
        chain.push_back(add_chain_node(net, "h1", h, part));
    }
    // r1..rN: two interfaces, and one static route to h2's subnet through the next hop.
    for (std::size_t k = 0; k < routers; ++k) {
        ip::NodeIpConfig r = chain_router(
            {chain_iface(chain_address(k, 2), rate, mtu), chain_iface(chain_address(k + 1, 1), rate, mtu)}, fwd);
        r.static_routes = {ip::StaticRouteConfig{subnet_of(links - 1), std::string(kMask), chain_address(k + 1, 2), 1}};
        const auto part = static_cast<kernel::PartitionId>((k + 1) % parts);
        placed.push_back(part);
        chain.push_back(add_chain_node(net, "r" + std::to_string(k + 1), r, part));
    }
    // h2: one interface on the last link, a default route back to the last router.
    {
        ip::NodeIpConfig h = chain_host(chain_iface(h2_addr, rate, mtu), chain_address(links - 1, 1));
        const auto part = static_cast<kernel::PartitionId>((routers + 1) % parts);
        placed.push_back(part);
        chain.push_back(add_chain_node(net, "h2", h, part));
    }
    for (const ChainNode& n : chain)
        if (n.node == kInvalidObjId || n.traf_gen == kInvalidObjId || n.encap == kInvalidObjId ||
            n.ip == kInvalidObjId)
            return fail(Errc::Run, "cannot build the chain node '" + n.name + "'");

    // Each stream carries propagation PLUS the datagram's transmission time. See the case notes:
    // our process engine has no transmitter module, so the serialisation a reference ptp
    // transmitter performs is folded into the stream delay. With a constant datagram size that is
    // numerically exact, and the operating point keeps the link queue it replaces empty.
    //
    // This line is what makes 99.86 % of the compared end-to-end delay (4 * 5.216 ms of 20.894 ms)
    // a constant the case supplies rather than a model result; the remaining 30 us is the three
    // forwarding-CPU services. What the delay comparison tests on our side is therefore the
    // NUMBER of hops and services and that nothing queues, not the size of a hop. The case notes
    // say so where the claim is made, and the framing itself is guarded in
    // sim/modules/ip/tests/test_ppp_framing.cpp.
    const SimTime hop_delay = SimTime::from_seconds(cf.per_link_s);
    for (std::size_t k = 0; k < links; ++k) {
        const ChainNode& left = chain[k];
        const ChainNode& right = chain[k + 1];
        const std::int32_t left_if = k == 0 ? 0 : 1;  // a router's second interface faces downstream
        connect_chain(net, left, left_if, right, 0, hop_delay);
    }

    // The flow: h1's generator sends to h2's address at a constant interarrival. The other
    // generators are configured with no destination, which is how the reference's own generator
    // says "no flow" ("None"), so they are silent and the direction measured is h1 -> h2 alone.
    char buf[64];
    std::snprintf(buf, sizeof buf, "constant (%.17g)", interval);
    net.set_attr(chain.front().traf_gen, "Packet Inter-Arrival Time", AttrValue{std::string(buf)});
    std::snprintf(buf, sizeof buf, "constant (%.17g)", payload_bytes);
    net.set_attr(chain.front().traf_gen, "Packet Size", AttrValue{std::string(buf)});
    net.set_attr(chain.front().traf_gen, "Destination IP Address", AttrValue{h2_addr});
    net.set_attr(chain.front().traf_gen, "Start Time", AttrValue{start});
    net.set_attr(chain.front().traf_gen, "Type of Service", AttrValue{static_cast<std::int64_t>(tos_d)});
    for (std::size_t k = 1; k < chain.size(); ++k) {
        net.set_attr(chain[k].traf_gen, "Destination IP Address", AttrValue{std::string("None")});
        net.set_attr(chain[k].traf_gen, "Start Time", AttrValue{-1.0});
    }

    if (auto r = net.run_until(SimTime::from_seconds(c.duration_s)); !r)
        return fail(Errc::Run, "the IP chain run was refused by the engine");
    const auto errors = net.errors();
    if (!errors.empty()) return fail(Errc::Run, "the IP chain run reported an error: " + errors.front().message);

    auto w = make_run_writer(rq);
    if (!w) return std::unexpected(w.error());
    if (auto r = net.write_results(*w); !r) return fail(Errc::Io, "writing results failed: " + r.error().message);
    if (auto r = w->close(); !r) return fail(Errc::Io, "closing the run directory failed: " + r.error().message);

    RunOutcome out;
    out.seed = rq.seed;
    out.dir = rq.out_dir;
    out.events = net.sim().events_executed();
    out.partitions = distinct_partition_count(placed);
    out.threads = rq.threads == 0 ? 1u : rq.threads;
    return out;
}

// ---- the case ---------------------------------------------------------------------------------

ValidationCase ip_forward_chain() {
    ValidationCase c;
    c.id = "ip-forward-chain";
    c.title = "Multi-hop IP forwarding: end-to-end delay, hop count and per-hop forwarding";
    c.description =
        "A chain h1 - r1 - r2 - r3 - h2 of four point-to-point hops carries one constant-bit-rate "
        "flow from h1 to h2. Every router forwards it on a static route (no routing protocol runs "
        "on any interface, so there is no control traffic at all), decrements the TTL and pays one "
        "forwarding-CPU service per datagram. The operating point is deliberately far below "
        "congestion - 21.1 % of a link and 0.05 % of a forwarding CPU - so the end-to-end delay is "
        "exactly the sum of four propagation delays, four transmission times and three CPU "
        "services, the sink's packet rate is exactly the offered rate, and every compared number "
        "has a closed form, so every comparison carries a third column: the closed form, the "
        "reference simulator and us - three independent parties on every statistic but the "
        "end-to-end delay, where our own number is mostly the per-hop constant the case supplies "
        "to the engine, there being no transmitter module to serialise a frame. What it exercises "
        "that no other case does is the IP "
        "forwarding path itself: the static-route lookup, the TTL decrement (visible as "
        "IP.Number of Hops = 33 - TTL at delivery, which is exactly one more than the number of "
        "transit routers), the per-hop forwarding statistics IP registers locally, and the "
        "accumulation of per-hop delays into an end-to-end delay. Both hosts run a raw IP traffic "
        "generator above ip_encap, which is the one way the installed library offers traffic to IP "
        "without the application and profile framework.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "ip-forward-chain";
    // Every parameter, and why it has this value. The long form, including the reference-side
    // counterpart of each one, is sim/validation/cases/ip-forward-chain.md.
    //  routers 3            - three transit nodes is the smallest chain in which a router has a
    //                         router on both sides (r2), which is what makes the middle hop's
    //                         statistics a test of forwarding rather than of originating or
    //                         delivering. It also makes the hop count 4, so an off-by-one in the
    //                         TTL decrement is visible as 3 or 5 and not as 1 or 2.
    //  link_rate_bps 1e6    - 1 Mbit/s, so the transmission time of one frame (4.216 ms) is four
    //                         times the propagation delay: the two terms of a hop's delay cannot
    //                         be confused with each other, and dropping either would be a 19 % or
    //                         an 81 % error rather than a rounding difference. Set explicitly on
    //                         the reference link too, so the DS3 link model's own symbol cannot
    //                         decide it.
    //  prop_delay_s 1e-3    - 1 ms per hop, non-zero on purpose so that the delay statistic shows
    //                         whether propagation is in it at all.
    //  payload_bytes 500    - 4000 bits of payload, 4160 with the 160-bit IPv4 header, 4216 on the
    //                         wire with the 56-bit PPP header a point-to-point interface adds on
    //                         both sides. Well under the 1500-byte MTU, so nothing is fragmented,
    //                         and a whole number of bytes because the reference's generator takes
    //                         its packet size in BYTES and truncates.
    //  interval_s 0.02      - 50 packets/s: 210.8 kbit/s of 1 Mbit/s (21.1 %) and 50 of 100000
    //                         forwarding operations per second (0.05 %). Both queues stay empty,
    //                         which is what makes the closed form exact.
    //  forwarding_rate_pps  - 100000 packets/s, SET EXPLICITLY ON BOTH SIDES
    //                         (`Datagram Forwarding Rate` of `IP Processing Information`, with
    //                         `Forwarding Rate Units` = packets/second) - 10 us per router. It
    //                         used to be left to the reference's default on the grounds that
    //                         100000 is the installed model's own; MEASURED 2026-12-10, that is
    //                         the ip_dispatch PROCESS model's default and the ROUTER NODE model
    //                         overrides it with 50000, so a router left alone charged 20 us. A
    //                         default nobody read is not a correspondence.
    //  start_s 1.0          - the first datagram leaves after the model has settled; the routes are
    //                         static, so there is nothing to converge and 1 s is ample.
    //  mtu_bytes 1500       - the reference host interface's own MTU default ("Ethernet").
    //  tos 0                - Best Effort. Ours is set explicitly; on the reference side it is
    //                         the host node model's own declared default for that field of the
    //                         flow row (READ BACK 2026-12-10: the attribute is declared with
    //                         default value Best Effort (0); the generator does not write it). So
    //                         it is a known default, not a pinned parameter. With no QoS scheme
    //                         anywhere the ToS reaches no decision and no compared number depends
    //                         on it.
    c.model.params = {{"routers", 3.0},
                      {"link_rate_bps", 1e6},
                      {"prop_delay_s", 1e-3},
                      {"payload_bytes", 500.0},
                      {"interval_s", 0.02},
                      {"start_s", 1.0},
                      {"forwarding_rate_pps", 100000.0},
                      {"mtu_bytes", 1500.0},
                      {"tos", 0.0}};
    // Ten widely separated seeds, the same list on both sides so the replications are paired. The
    // operating point is deterministic (a constant interarrival and a constant packet size into
    // empty queues), so they are here to PROVE that - all ten come out bit-identical on each side
    // - rather than to average anything. Separated rather than consecutive, which is the form the
    // reference simulator's seed-stream check settled on (sim/docs/validation.md section 12).
    c.seeds = {2, 9002, 17002, 25002, 33002, 41002, 49002, 57002, 65002, 73002};
    // The window edge is placed OFF the generator's write instants, which is step 4 of "adding a
    // case": the generator fires at 1.0 + 0.02k, so a whole-second warm-up would put a write
    // exactly on the edge, where a few picoseconds of the reference converter's own clock drift
    // decide a whole sample (25.6 % of the write instants measured in the coax capture drift far
    // enough to lose theirs). 10.005 is 0.25 of an interarrival off every instant. Both ends are
    // offset by the same amount, so the window is exactly 4500 interarrivals long and every sum
    // and count over it is exact: 4500 datagrams generated, 4500 delivered, 4500 forwarded by
    // each router.
    c.duration_s = 100.005;
    c.warmup_s = 10.005;
    // Four partitions and four threads: the chain is a line of five nodes with a millisecond of
    // propagation on every link, so this is the first case in which a *protocol* model is really
    // cut several ways. Every number must be bit-identical to the single-threaded one, which
    // `netlab-validate determinism ip-forward-chain` checks over seven configurations.
    c.partitions = 4;
    c.threads = 4;
    c.stats = {
        // 1. END-TO-END DELAY. The destination's own generator measures the packet's age when it
        //    destroys it, which is the span from the instant h1's generator created the packet to
        //    the instant h2's generator received it: four propagation delays, four transmission
        //    times and three forwarding-CPU services, and nothing else, because every queue is
        //    empty and every intra-node stream has zero delay.
        //    BAND: 3e-14 s absolute, sized the same way as the coax case's delay band and for the
        //    same reason - both sides compute this sample as the difference of two absolute
        //    simulation times held as DOUBLES, so each sample carries up to ulp(t) and the
        //    difference of the two window means at most 2 * ulp(duration_s). For a 100.005 s run
        //    ulp is 1.42e-14 s, so the bound is 2.85e-14, rounded to 3e-14. No relative term: the
        //    noise is ulp(TIME) and has nothing to do with the size of the delay. It still refuses
        //    everything this case exists to catch - one bit of frame size is 1e-6 s on this link,
        //    one missing router service 1e-5 s, the PPP header 5.6e-5 s per hop, one missing hop
        //    5.216e-3 s. MEASURED difference against the reference simulator: -1.1467e-14 s, 38 %
        //    of the band.
        stat("h2.traf_gen", "IP Traffic Generator.Delay (secs)", Reduction::Mean, "end-to-end delay", "sec",
             EquivalenceBand{.absolute = 3e-14},
             "...h2.traf_gen.IP Traffic Generator.Delay (secs)",
             "exact: 4 * (1 ms + 4216/1e6 s) + 3 * 1/100000 s = 20.894 ms - 4216 bits because a PPP "
             "interface adds a 56-bit header to the 4160-bit datagram on both sides, which is 224 us of "
             "this number and is MEASURED (sim/validation/cases/ip-forward-chain.md). MEASURED on the installed "
             "`ip_traf_gen`: the statistic is spelled 'Delay (secs)' - the group's own spelling, not '(sec)' - "
             "and is written as `now - op_pk_creation_time_get(packet)` when the destination's generator "
             "destroys the packet, so it spans generation to delivery and contains every per-hop term once."),
        // 2. PACKET RATE AT THE SINK. 4500 datagrams over a 90 s window that is a whole number of
        //    interarrivals long, so this is exactly 1/interval with nothing lost and nothing
        //    duplicated across four hops. The band is numerical noise only: both sides add 4500
        //    impulses of 1.0 and divide by the same window.
        stat("h2.traf_gen", "IP Traffic Generator.Traffic Received (packets/sec)", Reduction::SumPerTime,
             "sink packet rate", "packets/sec", EquivalenceBand{.absolute = 1e-9, .relative = 1e-12},
             "...h2.traf_gen.IP Traffic Generator.Traffic Received (packets/sec)",
             "exact: 1/interval = 50 packets/s. Written as an impulse pair (1 then 0) per received packet on "
             "both sides, which is what makes a sum/time reduction read packets per second."),
        // 3. THROUGHPUT AT THE SINK. The generator measures the total size of the packet it is
        //    handed, which is the payload after ip_encap has stripped the header, so this is the
        //    offered payload rate arriving unchanged.
        stat("h2.traf_gen", "IP Traffic Generator.Traffic Received (bits/sec)", Reduction::SumPerTime,
             "sink throughput", "bits/sec", EquivalenceBand{.absolute = 1e-9, .relative = 1e-12},
             "...h2.traf_gen.IP Traffic Generator.Traffic Received (bits/sec)",
             "exact: payload/interval = 4000 bits / 0.02 s = 200 kbit/s. The payload, not the 4160 bits on the "
             "wire: the generator measures the packet it receives from ip_encap, which has decapsulated it."),
        // 4. THE TTL DECREMENT, as the hop count. `IP.Number of Hops` is the one GLOBAL statistic
        //    of this group and is attested by name in a real export of the reference simulator
        //    (it is one of the 37 rows `-record_gstats TRUE` produces). It is written at delivery
        //    as 33 - TTL, so with the default TTL of 32 and three transit routers it is exactly 4.
        //    A band of 1e-12 accepts nothing but the exact integer.
        stat("(global)", "IP.Number of Hops", Reduction::Mean, "hop count", "hops",
             EquivalenceBand{.absolute = 1e-12}, "IP.Number of Hops",
             "exact: 33 - TTL at delivery = routers + 1 = 4. This is the TTL decrement made observable: each of "
             "the three routers decrements the TTL once, so 32 becomes 29 and 33 - 29 = 4. A router that forgot "
             "to decrement would read 3, one that decremented twice 5."),
        // 5. THE PER-HOP FORWARDING DELAY, at the MIDDLE router - the one that neither originates
        //    nor delivers, so the number is pure transit. Both sides register this statistic
        //    locally in the IP module and both write it per outgoing datagram as the datagram's
        //    age inside the node, which with an empty CPU queue is exactly one service time.
        //    That it equals 1/forwarding_rate to the last bit is the evidence that the CPU queue
        //    really is empty - the thing the operating point claims.
        stat("r2.ip", "IP.Processing Delay (sec)", Reduction::Mean, "per-hop forwarding delay", "sec",
             EquivalenceBand{.absolute = 3e-14}, "...r2.ip.IP.Processing Delay (sec)",
             "exact: 1/forwarding_rate = 10 us, because the CPU queue never holds a second datagram at 50 "
             "packets/s against 100000 forwarding operations per second. The same ulp(duration) band as the "
             "end-to-end delay and for the same reason: it is a difference of two absolute times held as "
             "doubles."),
        // 6+7. PER-HOP LOSSLESSNESS. The middle router receives 50 datagrams/s and sends 50/s; the
        //    pair is what says the forwarding path neither drops nor duplicates, and it is the
        //    per-hop counterpart of statistic 2 at the sink.
        stat("r2.ip", "IP.Traffic Received (packets/sec)", Reduction::SumPerTime, "router packet rate in",
             "packets/sec", EquivalenceBand{.absolute = 1e-9, .relative = 1e-12},
             "...r2.ip.IP.Traffic Received (packets/sec)",
             "exact: 1/interval = 50 packets/s. A locally originated datagram is never counted as received, so "
             "this is purely what arrived from r1."),
        stat("r2.ip", "IP.Traffic Sent (packets/sec)", Reduction::SumPerTime, "router packet rate out",
             "packets/sec", EquivalenceBand{.absolute = 1e-9, .relative = 1e-12},
             "...r2.ip.IP.Traffic Sent (packets/sec)",
             "exact: 1/interval = 50 packets/s, and equal to the received rate above - nothing is lost or "
             "duplicated in the middle of the chain."),
    };
    c.opnet_scenario = "NLIP-chain3";
    // The probe route, not -record_gstats TRUE: six of the seven numbers are LOCAL statistics of a
    // module (five of the generator's group, two of IP's), which -record_gstats TRUE cannot reach,
    // and the one global statistic can be probed in the same file. Every probe is set to capture
    // mode "normal", so a probe-collected vector is the raw sample series and reduces with exactly
    // our own arithmetic.
    c.opnet_probe = "NLIP-chain3";
    c.opnet_record_gstats = false;
    c.opnet_note =
        "The reference scenario is built by an EMA program, not in the GUI: `nlipchain.em.c` under "
        "~/netlab-oracles/opnet/ema/ writes NLIP-chain3.nt.m and NLIP-chain3.pb.m straight into "
        "the model directory. What it builds: a fixed subnet 'chain' holding one "
        "`ppp_ip_station_adv` host at each end and `routers` `slip2_gtwy_adv` routers between "
        "them, joined by `PPP_DS3` point-to-point duplex links whose `data rate` is OVERRIDDEN "
        "with the case's link_rate_bps and whose `delay` is overridden with its prop_delay_s as an "
        "explicit number of seconds, so neither the DS3 symbol nor the link model's "
        "distance-based default can decide a compared number. Those two node models are the ones "
        "that put IP directly on a point-to-point transmitter - no Ethernet MAC, no ARP - which is "
        "the module graph our own chain node is built from (traf_gen, ip_encap, ip). Each host "
        "carries `IP Host Parameters` with one `Interface Information` row (Address, Subnet Mask) "
        "and a `Default Route`; each router carries `IP Routing Parameters` with two interface "
        "rows, `Routing Protocol(s)` = None on both, and one `Static Routing Table` row "
        "(Destination Address = h2's subnet, Subnet Mask, Next Hop, Administrative Weight 1). Each "
        "router also carries `IP Processing Information` with `Processing Scheme` = Central "
        "Processing, `Datagram Forwarding Rate` = the case's forwarding_rate_pps and "
        "`Forwarding Rate Units` = packets/second. That attribute is SET and not left to the "
        "default: MEASURED 2026-12-10, 100000 packets/s is the ip_dispatch process model's "
        "default while the router node model's is 50000, and the first capture disagreed by "
        "exactly the resulting 10 us per router. Both node models put IP on PPP interfaces, where "
        "their IP layer adds a 56-bit PPP header per datagram - 224 us of their four-hop delay, "
        "and our own interfaces declare LowerLayer::Ppp so that the two scenarios are the same "
        "kind of link (that declaration reaches no number this case compares; see the case "
        "notes). Two reference-side values are NOT set by the program and are node-model defaults "
        "that were read back from the written model: `Type of Service` on the flow row, declared "
        "with default value Best Effort (0), and `QoS Information` on every interface row, "
        "promoted with the symbol None. MEASURED on the installed `ip_traf_gen`: its "
        "`Traffic Generation Parameters` rows carry `Packet Inter-Arrival Time`, `Packet Size` "
        "(in BYTES - the generator computes 8 * (int) outcome), `Destination IP Address`, "
        "`Start Time` and `Type of Service` - the program writes the first four - and it "
        "registers five local statistics under the "
        "group `IP Traffic Generator`, whose delay is spelled `Delay (secs)`. The generators of "
        "every node but h1 are left at `None`, which is how that model says 'no flow'.";
    return c;
}

}  // namespace netlab::validate
