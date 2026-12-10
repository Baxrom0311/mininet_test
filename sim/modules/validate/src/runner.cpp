#include "netlab/validate/runner.hpp"

#include "case_eth_switched_lan.hpp"

#include <unistd.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <system_error>

#include "netlab/ethernet/builder.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/ethernet/shared.hpp"
#include "netlab/kernel/simulation.hpp"
#include "netlab/model/io.hpp"
#include "netlab/netmodel/behaviours.hpp"
#include "netlab/netmodel/instantiate.hpp"
#include "netlab/netmodel/partition.hpp"
#include "netlab/process/models.hpp"
#include "netlab/process/module.hpp"
#include "netlab/results/reader.hpp"
#include "netlab/results/writer.hpp"
#include "netlab/rng/distributions.hpp"

namespace netlab::validate {
namespace {

namespace fs = std::filesystem;

// How many partitions a placement really occupies. The requested count is an upper bound only:
// the netmodel partitioner returns k <= partitions groups, and a model whose objects must share a
// partition occupies exactly one. RunOutcome::partitions carries this so a determinism gate
// cannot report coverage it did not run.
std::uint32_t distinct_partitions(std::span<const kernel::PartitionId> assignment) {
    std::set<kernel::PartitionId> ids(assignment.begin(), assignment.end());
    return ids.empty() ? 1u : static_cast<std::uint32_t>(ids.size());
}

// Stable 64-bit digest of the run configuration (FNV-1a over a canonical string). std::hash is
// deliberately not used: its value is implementation defined and would land in meta.bin.
std::uint64_t config_hash(const ValidationCase& c, const RunRequest& rq) {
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

Result<void> ensure_dir(const fs::path& p) {
    std::error_code ec;
    fs::create_directories(p, ec);
    if (ec) return fail(Errc::Io, "cannot create " + p.string() + ": " + ec.message());
    return {};
}

Result<results::RunWriter> make_writer(const RunRequest& rq) {
    if (auto r = ensure_dir(rq.out_dir); !r) return std::unexpected(r.error());
    results::RunMeta meta;
    meta.run_id = rq.seed;
    meta.seed = rq.seed;
    meta.config_hash = config_hash(*rq.kase, rq);
    auto w = results::RunWriter::create(rq.out_dir, meta);
    if (!w) return fail(Errc::Io, "cannot create run directory " + rq.out_dir.string() + ": " + w.error().message);
    return std::move(*w);
}

// ---- a Poisson traffic source for the harness ------------------------------------------------
// This is a measurement instrument, not a protocol model: it offers packets to a transmitter at
// exponentially distributed intervals so that a case can put a known Poisson load on a medium.
// Protocol behaviour belongs in the protocol modules' process models.
class PoissonSource final : public netmodel::ProcessBehaviour {
public:
    PoissonSource(double mean_gap_s, std::uint64_t size_bits, double start_s)
        : mean_gap_(mean_gap_s), size_(size_bits), start_(start_s) {}

    void setup(netmodel::ModuleSetup& s) override {
        sent_ = &s.stat("Traffic Source.Traffic Sent (packets/sec)", netmodel::StatKind::SumPerTime);
    }
    void begin(netmodel::ModuleContext& c) override {
        c.schedule_self(SimTime::from_seconds(start_ + rng::exponential(c.rng(), mean_gap_)), 0);
    }
    void on_self(netmodel::ModuleContext& c, std::uint32_t code, std::uint64_t) override {
        if (code != 0) return;
        auto pk = packet::Packet::abstract(c.ids(), c.now(), size_);
        (void)c.send(0, std::move(pk));
        if (sent_) sent_->record(c.now(), 1.0);
        c.schedule_self(SimTime::from_seconds(rng::exponential(c.rng(), mean_gap_)), 0);
    }

private:
    double mean_gap_;
    std::uint64_t size_;
    double start_;
    netmodel::Statistic* sent_ = nullptr;
};

// ---- shared tail of a netmodel run ------------------------------------------------------------

Result<RunOutcome> finish_netmodel_run(netmodel::Network& net, const RunRequest& rq, SimTime until) {
    const auto parts = netmodel::partition_network(net, rq.partitions);
    kernel::Simulation sim(kernel::Config{.partitions = rq.partitions, .threads = rq.threads});
    if (auto r = net.attach(sim, parts); !r) return fail(Errc::Run, "attach failed: " + r.error().message);
    if (auto r = net.run(sim, until); !r) return fail(Errc::Run, "run failed: " + r.error().message);
    auto w = make_writer(rq);
    if (!w) return std::unexpected(w.error());
    if (auto r = net.write_results(*w); !r) return fail(Errc::Io, "writing results failed: " + r.error().message);
    if (auto r = w->close(); !r) return fail(Errc::Io, "closing the run directory failed: " + r.error().message);
    RunOutcome out;
    out.seed = rq.seed;
    out.dir = rq.out_dir;
    out.events = sim.events_executed();
    out.partitions = distinct_partitions(parts);
    out.threads = rq.threads == 0 ? 1u : rq.threads;
    return out;
}

// ---- case 1: a point-to-point link driven by a periodic source --------------------------------
// The model is built as a .nlm, serialised, loaded back and instantiated, so the case exercises
// the whole model path and not just the in-memory network.

model::Model build_ptp_model(const Params& p, double duration_s) {
    const double rate = param_or(p, "link_rate_bps", 1e6);
    const double prop = param_or(p, "prop_delay_s", 2e-3);
    const double bits = param_or(p, "packet_bits", 1000);
    const double interval = param_or(p, "interval_s", 0.01);
    // `pairs` independent sender/receiver pairs. One pair is the case we compare; several give the
    // partitioner something real to cut, which is what the determinism check needs.
    const auto pairs = static_cast<unsigned>(param_or(p, "pairs", 1));

    model::ModelBuilder b("validate-ptp-link");
    b.description("independent point-to-point links with one periodic source each (validation case)");

    model::ProcessModel src;
    src.name = "src_proc";
    src.attributes.push_back(model::AttrDef::make("interval", model::ValueKind::Double, model::Value::real(interval)));
    src.attributes.push_back(model::AttrDef::make("size", model::ValueKind::Int,
                                                  model::Value::integer(static_cast<std::int64_t>(bits))));
    src.attributes.push_back(model::AttrDef::make("count", model::ValueKind::Int, model::Value::integer(0)));
    b.process_model(src);
    model::ProcessModel snk;
    snk.name = "sink_proc";
    b.process_model(snk);
    model::ProcessModel fwd;
    fwd.name = "fwd_proc";
    b.process_model(fwd);

    const auto promoted = [](model::AttrDef d) {
        d.promoted = true;
        return d;
    };
    model::NodeModel host = model::make_node_model("host");
    host.attributes.push_back(promoted(model::AttrDef::make("src.interval", model::ValueKind::Double,
                                                            model::Value::real(interval))));
    host.attributes.push_back(promoted(model::AttrDef::make("src.count", model::ValueKind::Int,
                                                            model::Value::integer(0))));
    host.modules.push_back(model::Module{"src", model::ModuleKind::Processor, "src_proc", {}});
    host.modules.push_back(model::Module{"tx", model::ModuleKind::Transmitter, "", {}});
    host.modules.push_back(model::Module{"rx", model::ModuleKind::Receiver, "", {}});
    host.modules.push_back(model::Module{"sink", model::ModuleKind::Processor, "sink_proc", {}});
    host.connections.push_back(model::Connection{"s_src_tx", model::ConnKind::Stream, "src", 0, "tx", 0, "", ""});
    host.connections.push_back(model::Connection{"s_rx_sink", model::ConnKind::Stream, "rx", 0, "sink", 0, "", ""});
    b.node_model(host);

    model::LinkModel ppp;
    ppp.name = "ppp";
    ppp.kind = model::LinkKind::PointToPoint;
    ppp.rate_bps = rate;
    ppp.delay = SimTime::from_seconds(prop);
    b.link_model(ppp);

    model::Scenario sc;
    sc.name = "base";
    sc.seed = 1;
    sc.duration = SimTime::from_seconds(duration_s);
    for (unsigned i = 1; i <= pairs; ++i) {
        const std::string s_name = "s" + std::to_string(i);
        const std::string r_name = "r" + std::to_string(i);
        const std::string l_name = "l" + std::to_string(i);
        b.node(s_name, "host");
        b.node(r_name, "host");
        // The receiving side is a pure sink: its own source is pushed out of the run (one packet,
        // far beyond the horizon), so the measured direction carries the sender's traffic alone.
        b.node_attr(r_name, "src.interval", model::Value::real(duration_s * 1000.0));
        b.node_attr(r_name, "src.count", model::Value::integer(1));
        b.link(l_name, "ppp", s_name, r_name);
        sc.statistics.push_back(
            model::StatSelection{l_name, "point-to-point.throughput (bits/sec) -->", model::StatMode::Normal, true});
        sc.statistics.push_back(
            model::StatSelection{r_name, "Traffic Sink.End-to-End Delay (seconds)", model::StatMode::Normal, true});
    }
    b.scenario(sc);
    auto m = b.build();
    return m ? *m : model::Model{};
}

netmodel::ProcessRegistry ptp_registry() {
    netmodel::ProcessRegistry reg;
    reg.add("src_proc", [](const netmodel::ProcessSpec& spec) -> std::unique_ptr<netmodel::ProcessBehaviour> {
        double interval = 0.01;
        std::int64_t size = 1000, count = 0;
        for (const auto& a : spec.attrs) {
            if (a.name == "interval") interval = a.value.d;
            if (a.name == "size") size = a.value.i;
            if (a.name == "count") count = a.value.i;
        }
        const SimTime iv = SimTime::from_seconds(interval);
        return std::make_unique<netmodel::behaviours::PeriodicSource>(iv, iv, static_cast<std::uint64_t>(size),
                                                                     static_cast<std::uint64_t>(count));
    });
    reg.add("sink_proc", [](const netmodel::ProcessSpec&) -> std::unique_ptr<netmodel::ProcessBehaviour> {
        return std::make_unique<netmodel::behaviours::Sink>();
    });
    reg.add("fwd_proc", [](const netmodel::ProcessSpec&) -> std::unique_ptr<netmodel::ProcessBehaviour> {
        return std::make_unique<netmodel::behaviours::Forwarder>();
    });
    return reg;
}

Result<RunOutcome> run_from_model(const model::Model& m, const RunRequest& rq, const std::string& scenario) {
    // Round trip through the on-disk format: a case must validate the model path too.
    auto bytes = model::write(m);
    if (!bytes) return fail(Errc::Run, "cannot serialise the model: " + bytes.error().to_string());
    auto loaded = model::load(*bytes);
    if (!loaded) return fail(Errc::Run, "cannot load the serialised model: " + loaded.error().to_string());
    if (auto r = ensure_dir(rq.out_dir); !r) return std::unexpected(r.error());
    {
        std::FILE* f = std::fopen((rq.out_dir / "model.nlm").string().c_str(), "wb");
        if (!f) return fail(Errc::Io, "cannot write " + (rq.out_dir / "model.nlm").string());
        const std::size_t n = std::fwrite(bytes->data(), 1, bytes->size(), f);
        const bool ok = n == bytes->size();
        std::fclose(f);
        if (!ok) return fail(Errc::Io, "short write of " + (rq.out_dir / "model.nlm").string());
    }
    netmodel::InstantiateOptions opt;
    opt.scenario = scenario;
    opt.seed = rq.seed;
    const netmodel::ProcessRegistry reg = ptp_registry();
    auto inst = netmodel::instantiate(*loaded, reg, opt);
    if (!inst) return fail(Errc::Run, "instantiate failed: " + inst.error().message);
    return finish_netmodel_run(*inst->network, rq, inst->duration);
}

Result<RunOutcome> run_ptp_link(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    const model::Model m = build_ptp_model(c.model.params, c.duration_s);
    if (m.nodes.empty()) return fail(Errc::Run, "the point-to-point model failed validation");
    return run_from_model(m, rq, "base");
}

Result<RunOutcome> run_nlm_file(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    auto m = model::load_file(c.model.nlm_path);
    if (!m) return fail(Errc::Io, "cannot load " + c.model.nlm_path + ": " + m.error().to_string());
    return run_from_model(*m, rq, c.model.scenario);
}

// ---- case 2: M/M/1 built from the standard process models --------------------------------------

Result<RunOutcome> run_mm1(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    const double lambda = param_or(c.model.params, "lambda", 7.03125);
    const double service_rate = param_or(c.model.params, "service_rate_bps", 9600);
    const double mean_size = param_or(c.model.params, "mean_size_bits", 1024);
    const double stream_delay = param_or(c.model.params, "stream_delay_s", 1e-3);
    // Several independent queues, so a *stochastic* model can be cut more than two ways. With one
    // chain the node names and the placement are exactly what they have always been, so the
    // shipped case's numbers and its reference file are untouched.
    const double chains_d = param_or(c.model.params, "chains", 1);
    if (!(chains_d >= 1 && chains_d <= 64))
        return fail(Errc::InvalidArgument, "parameter 'chains' must be in [1, 64]");
    const auto chains = static_cast<std::uint32_t>(chains_d);

    process::Network net({.seed = rq.seed, .partitions = rq.partitions, .threads = rq.threads});
    process::models::register_std_models(net.models());
    process::ModuleAttrs sa;
    sa.process_model = "simple_source";
    process::ModuleAttrs qa;
    qa.process_model = "acb_fifo";
    process::ModuleAttrs ka;
    ka.process_model = "sink";
    // The generator and its queue sit on consecutive partitions, so chain i occupies 2i and 2i+1
    // modulo the partition count: every partition gets work and every chain keeps a cross-
    // partition stream (whose 1 ms delay is the lookahead the partitioner needs). For one chain
    // this is the original placement - src on 0, srv on 1 when there is more than one partition.
    const std::uint32_t parts = rq.partitions == 0 ? 1u : rq.partitions;
    // Which partitions the placement below actually reaches: with one chain and four requested
    // partitions only two of them get a module, and the outcome must say two and not four.
    std::vector<kernel::PartitionId> placed;
    std::vector<process::ObjId> srcs, sinks;
    for (std::uint32_t i = 0; i < chains; ++i) {
        const std::string suffix = chains == 1 ? std::string{} : std::to_string(i + 1);
        const auto p_src = static_cast<kernel::PartitionId>((2 * i) % parts);
        const auto p_srv = static_cast<kernel::PartitionId>((2 * i + 1) % parts);
        placed.push_back(p_src);
        placed.push_back(p_srv);
        auto n_src = net.add_node("src" + suffix, p_src);
        auto n_srv = net.add_node("srv" + suffix, p_srv);
        if (!n_src || !n_srv) return fail(Errc::Run, "cannot create the M/M/1 nodes");
        auto src = net.add_module(*n_src, "gen", process::ModuleKind::Processor, sa);
        auto q = net.add_module(*n_srv, "queue", process::ModuleKind::Queue, qa);
        auto sink = net.add_module(*n_srv, "sink", process::ModuleKind::Processor, ka);
        if (!src || !q || !sink) return fail(Errc::Run, "cannot create the M/M/1 modules");
        char buf[64];
        std::snprintf(buf, sizeof buf, "exponential (%.17g)", 1.0 / lambda);
        net.set_attr(*src, "Packet Interarrival Time", process::AttrValue{std::string(buf)});
        std::snprintf(buf, sizeof buf, "exponential (%.17g)", mean_size);
        net.set_attr(*src, "Packet Size", process::AttrValue{std::string(buf)});
        net.set_attr(*src, "Start Time", process::AttrValue{0.0});
        net.set_attr(*q, "service_rate", process::AttrValue{service_rate});
        if (!net.add_stream(*src, *q,
                            process::StreamAttrs{.src_index = 0, .dest_index = 0,
                                                 .delay = SimTime::from_seconds(stream_delay)}))
            return fail(Errc::Run, "cannot connect source to queue");
        if (!net.add_stream(*q, *sink, process::StreamAttrs{.src_index = 0, .dest_index = 0}))
            return fail(Errc::Run, "cannot connect queue to sink");
        srcs.push_back(*src);
        sinks.push_back(*sink);
    }

    if (auto r = net.run_until(SimTime::from_seconds(c.duration_s)); !r)
        return fail(Errc::Run, "the M/M/1 run was refused by the engine");
    const auto errors = net.errors();
    if (!errors.empty()) return fail(Errc::Run, "the M/M/1 run reported an error: " + errors.front().message);

    auto w = make_writer(rq);
    if (!w) return std::unexpected(w.error());
    if (auto r = net.write_results(*w); !r) return fail(Errc::Io, "writing results failed: " + r.error().message);
    if (auto r = w->close(); !r) return fail(Errc::Io, "closing the run directory failed: " + r.error().message);
    RunOutcome out;
    out.seed = rq.seed;
    out.dir = rq.out_dir;
    out.events = net.sim().events_executed();
    out.partitions = distinct_partitions(placed);
    out.threads = rq.threads == 0 ? 1u : rq.threads;

    // The mean number in the system is not a statistic of any one module: it is the difference of
    // two counting processes that live in different modules. The runner builds it from their own
    // sample series, time-averaged over the measurement window, and hands it over as a derived
    // number (see the case's comment on that statistic).
    // With several chains the number in the system is per chain; the case that declares this
    // derived statistic is the single-chain one, so it is built from the first chain.
    const Window win = c.window();
    std::vector<SimTime> arrivals, departures;
    if (const auto* a = net.local_stat(srcs.front(), "Generator.Traffic Sent (packets/sec)"))
        for (const auto& s : *a)
            if (s.value == 1.0) arrivals.push_back(s.time);  // the source writes 1 then 0 per packet
    if (const auto* d = net.local_stat(sinks.front(), "Traffic Sink.Traffic Received (packets)"))
        for (const auto& s : *d) departures.push_back(s.time);
    if (!arrivals.empty() && !departures.empty()) {
        std::size_t ia = 0, id = 0;
        std::int64_t n = 0;
        while (ia < arrivals.size() && arrivals[ia] < win.start) {
            ++ia;
            ++n;
        }
        while (id < departures.size() && departures[id] < win.start) {
            ++id;
            --n;
        }
        double area = 0;
        SimTime last = win.start;
        while (ia < arrivals.size() || id < departures.size()) {
            const bool take_arrival =
                id >= departures.size() || (ia < arrivals.size() && arrivals[ia] <= departures[id]);
            const SimTime t = take_arrival ? arrivals[ia] : departures[id];
            if (t > win.end) break;
            area += static_cast<double>(n) * (t - last).seconds();
            last = t;
            if (take_arrival) {
                ++n;
                ++ia;
            } else {
                --n;
                ++id;
            }
        }
        area += static_cast<double>(n) * (win.end - last).seconds();
        out.derived["mm1|Harness.Mean number in system (packets)|time-average"] = area / win.length_s();
    }
    return out;
}

// ---- case 3: N transmit-only stations and one monitor on a shared bus --------------------------

Result<RunOutcome> run_aloha_bus(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    const double stations_d = param_or(c.model.params, "stations", 120);
    if (!(stations_d >= 2 && stations_d <= 4096))
        return fail(Errc::InvalidArgument, "parameter 'stations' must be in [2, 4096]");
    const auto stations = static_cast<std::uint32_t>(stations_d);
    const double rate = param_or(c.model.params, "data_rate_bps", 1e6);
    const double bits = param_or(c.model.params, "packet_bits", 1024);
    const double offered_g = param_or(c.model.params, "offered_load_g", 0.4);
    if (!(rate > 0 && bits > 0 && offered_g > 0))
        return fail(Errc::InvalidArgument, "the bus case needs positive data_rate_bps, packet_bits and offered_load_g");
    const double tx_time = bits / rate;                                         // one packet time
    const double mean_gap = static_cast<double>(stations) * tx_time / offered_g;  // per-station mean interarrival

    netmodel::Network net(rq.seed);
    netmodel::LinkAttrs ba;
    ba.bus_delay_s_per_m = 0.0;  // all taps at the same place: the vulnerability window is exactly 2T
    auto bus = net.add_bus("bus", ba);
    if (!bus) return fail(Errc::Run, "cannot create the bus: " + bus.error().message);
    for (std::uint32_t i = 0; i < stations; ++i) {
        const std::string name = "s" + std::to_string(i);
        auto n = net.add_node(name);
        if (!n) return fail(Errc::Run, "cannot add " + name + ": " + n.error().message);
        auto s = net.add_processor(*n, "src",
                                  std::make_unique<PoissonSource>(mean_gap, static_cast<std::uint64_t>(bits), 0.0));
        netmodel::TxChannelAttrs ta;
        ta.data_rate_bps = rate;
        auto tx = net.add_transmitter(*n, "tx", netmodel::LinkKind::Bus, {ta});
        if (!s || !tx) return fail(Errc::Run, "cannot add the modules of " + name);
        if (auto r = net.add_stream(*n, netmodel::StreamSpec{*s, 0, *tx, 0}); !r)
            return fail(Errc::Run, "cannot wire " + name + ": " + r.error().message);
        if (auto r = net.add_bus_tap(*bus, netmodel::Endpoint{*n, *tx, netmodel::kNone}); !r)
            return fail(Errc::Run, "cannot tap " + name + ": " + r.error().message);
    }
    auto mon = net.add_node("mon");
    if (!mon) return fail(Errc::Run, "cannot add the monitor");
    netmodel::RxChannelAttrs ra;
    ra.data_rate_bps = rate;
    auto rx = net.add_receiver(*mon, "rx", netmodel::LinkKind::Bus, {ra});
    auto msink = net.add_processor(*mon, "sink", std::make_unique<netmodel::behaviours::Sink>());
    if (!rx || !msink) return fail(Errc::Run, "cannot add the monitor's modules");
    if (auto r = net.add_stream(*mon, netmodel::StreamSpec{*rx, 0, *msink, 0}); !r)
        return fail(Errc::Run, "cannot wire the monitor: " + r.error().message);
    if (auto r = net.add_bus_tap(*bus, netmodel::Endpoint{*mon, netmodel::kNone, *rx}); !r)
        return fail(Errc::Run, "cannot tap the monitor: " + r.error().message);

    net.request_vectors("mon.rx.channel [0]", "*");
    auto out = finish_netmodel_run(net, rq, SimTime::from_seconds(c.duration_s));
    if (!out) return out;
    // The offered load the case asked for, recorded so a report can show what was actually set up.
    out->derived["offered-load|G|mean"] = offered_g;
    return out;
}

// ---- case 4: a shared coaxial Ethernet segment (CSMA/CD) --------------------------------------
// N stations tapped onto one 10Base2 coax segment, built from the ethernet module's own process
// models (`ethernet_mac_v2` on a bus, `eth_defer_v2`, `eth_bus_tx/rx`, `eth_bus_medium`) through
// `EthBuilder`, i.e. exactly the node model a reference `ethcoax_station` is assembled from.
//
// The operating point is deliberately *schedule-collision-free*: every station offers a periodic
// stream and the streams are staggered by interval/N, which is far more than one frame time plus
// the propagation span, so no two transmissions ever overlap on the medium. That makes all three
// compared numbers exact rather than statistical, which is what a first comparison needs: a
// disagreement with the reference simulator is then a modelling difference and not noise. The
// collision regime of the same scenario has no closed form and is the operating point to compare
// once the reference side exists (see the case's description).
Result<RunOutcome> run_eth_coax_bus(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    const double stations_d = param_or(c.model.params, "stations", 4);
    if (!(stations_d >= 2 && stations_d <= 256))
        return fail(Errc::InvalidArgument, "parameter 'stations' must be in [2, 256]");
    const auto stations = static_cast<int>(stations_d);
    const double rate = param_or(c.model.params, "data_rate_bps", ethernet::kRate10M);
    const double tap_delay = param_or(c.model.params, "tap_delay_s", 2.5e-7);
    const double payload = param_or(c.model.params, "payload_bits", 1000);
    const double interval = param_or(c.model.params, "interval_s", 0.01);
    const double start = param_or(c.model.params, "start_s", 0.1);
    if (!(rate > 0 && tap_delay >= 0 && payload > 0 && interval > 0))
        return fail(Errc::InvalidArgument,
                    "the coax case needs positive data_rate_bps, payload_bits and interval_s and a non-negative "
                    "tap_delay_s");
    // The stagger has to keep the periodic streams apart: one frame on the wire, plus the whole
    // propagation span of the segment, plus one interframe gap, must fit into interval/N.
    const double frame_s = (payload + static_cast<double>(ethernet::kMacHeaderSize)) / rate;
    const double span_s = tap_delay * static_cast<double>(stations - 1);
    const double ifs_s = static_cast<double>(ethernet::kIfsSize) / rate;
    const double slot_s = interval / static_cast<double>(stations);
    if (!(slot_s > frame_s + span_s + ifs_s))
        return fail(Errc::InvalidArgument,
                    "this operating point is not collision-free by construction: interval/stations must exceed one "
                    "frame time plus the propagation span plus one interframe gap");

    // The medium and every tap must share a partition (the lookahead between two taps is the tap
    // distance), so this model runs on ONE partition whatever rq.partitions asks for. That is
    // recorded in the outcome below instead of being silently dropped: the determinism gate labels
    // its configurations with the effective count, so it can never report partition coverage that
    // this case cannot have.
    const std::uint32_t eff_partitions = 1;
    process::Network net({.seed = rq.seed, .partitions = eff_partitions, .threads = rq.threads});
    ethernet::EthShared shared;
    ethernet::EthBuilder b(net, shared);
    // The medium and every tap must share a partition: the lookahead between taps is the tap
    // distance, which is microseconds at most, so the partitioner keeps them together anyway.
    auto bus = b.add_bus("coax", stations, rate, 0);
    std::vector<ethernet::CoaxStation> st;
    st.reserve(static_cast<std::size_t>(stations));
    for (int i = 0; i < stations; ++i) {
        b.set_tap_offset(bus, i, SimTime::from_seconds(tap_delay * static_cast<double>(i)));
        ethernet::StationOptions opt;
        opt.address = 10 + i;  // explicit, so a destination can be named instead of guessed
        opt.with_traffic_stack = true;
        char buf[64];
        std::snprintf(buf, sizeof buf, "constant (%.17g)", interval);
        opt.interarrival = buf;
        std::snprintf(buf, sizeof buf, "constant (%.17g)", payload);
        opt.packet_size = buf;
        // Station i starts one slot after station i-1, which is what keeps the streams apart.
        opt.start_time = start + slot_s * static_cast<double>(i);
        st.push_back(b.add_coax_station("s" + std::to_string(i), bus, i, opt, 0));
    }
    // Every station sends to its right-hand neighbour, the last one to its left-hand neighbour, so
    // every frame travels exactly one tap spacing and the propagation term of the delay is the same
    // for all of them. Pinning both ends of the destination range to one address removes the
    // random destination choice of the generic LLC.
    for (int i = 0; i < stations; ++i) {
        const std::int64_t dest = 10 + (i + 1 < stations ? i + 1 : i - 1);
        net.set_attr(st[static_cast<std::size_t>(i)].mac_if, "low dest address", process::AttrValue{dest});
        net.set_attr(st[static_cast<std::size_t>(i)].mac_if, "high dest address", process::AttrValue{dest});
    }

    if (auto r = net.run_until(SimTime::from_seconds(c.duration_s)); !r)
        return fail(Errc::Run, "the coax bus run was refused by the engine");
    const auto errors = net.errors();
    if (!errors.empty()) return fail(Errc::Run, "the coax bus run reported an error: " + errors.front().message);

    auto w = make_writer(rq);
    if (!w) return std::unexpected(w.error());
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

}  // namespace

// Exposed so that a runner can live beside its own case definition instead of in this file: the
// run directory is the harness's whole contract with a runner, and every runner has to create it
// the same way - same meta, same configuration hash. A second copy of that hash would be a second
// definition of "the same run", so there is one.
Result<results::RunWriter> make_run_writer(const RunRequest& rq) { return make_writer(rq); }

void RunnerRegistry::add(std::string name, CaseRunner r) { runners_[std::move(name)] = std::move(r); }

const CaseRunner* RunnerRegistry::find(const std::string& name) const {
    const auto it = runners_.find(name);
    return it == runners_.end() ? nullptr : &it->second;
}

std::vector<std::string> RunnerRegistry::names() const {
    std::vector<std::string> out;
    out.reserve(runners_.size());
    for (const auto& [k, v] : runners_) out.push_back(k);
    return out;
}

RunnerRegistry builtin_runners() {
    RunnerRegistry r;
    r.add("ptp-link", run_ptp_link);
    r.add("mm1-queue", run_mm1);
    r.add("aloha-bus", run_aloha_bus);
    r.add("eth-coax-bus", run_eth_coax_bus);
    r.add("eth-switched-lan", run_eth_switched_lan);  // src/case_eth_switched_lan.cpp
    r.add("nlm", run_nlm_file);
    return r;
}

Result<std::map<std::string, Result<double>>> measure_run_each(const ValidationCase& c, const RunOutcome& o) {
    auto reader = results::RunReader::open(o.dir);
    if (!reader) return fail(Errc::Io, "cannot open run directory " + o.dir.string() + ": " + reader.error().message);
    const std::string run = "run " + std::to_string(o.seed) + ": ";
    // A runner may only substitute a number for a statistic the *case* marks derived. Letting a
    // runner override any statistic would make the harness report a value the simulator never
    // recorded as a measurement, which is the one thing this module must not do.
    for (const auto& [key, value] : o.derived) {
        const StatTarget* t = c.find_stat(key);
        if (t && !t->derived)
            return fail(Errc::Statistic, run + "the runner handed over a value for '" + key +
                                             "', which the case does not mark derived: only a derived statistic may "
                                             "be substituted for a measurement");
    }
    const Window win = c.window();
    std::map<std::string, Result<double>> out;
    for (const auto& t : c.stats) {
        const std::string key = t.key.to_string();
        if (t.derived) {
            const auto it = o.derived.find(key);
            out.emplace(key, it != o.derived.end()
                                 ? Result<double>{it->second}
                                 : fail(Errc::Statistic, run + "the case marks '" + key +
                                                             "' derived but the runner produced no value for it"));
            continue;
        }
        auto v = reader->open_vector(t.key.owner, t.key.name);
        if (!v) {
            out.emplace(key, fail(Errc::Statistic, run + "statistic '" + t.key.owner + "' / '" + t.key.name +
                                                       "' is not in the results (" + v.error().message + ")"));
            continue;
        }
        if (!v->complete()) {
            out.emplace(key, fail(Errc::Statistic, run + "statistic '" + key + "' has a damaged tail: " + v->problem()));
            continue;
        }
        std::vector<Sample> samples;
        samples.reserve(static_cast<std::size_t>(v->size()));
        v->for_each([&](std::int64_t t_ps, double value) { samples.push_back(Sample{SimTime::from_ps(t_ps), value}); });
        auto value = reduce(t.key.reduction, samples, win);
        if (!value) {
            out.emplace(key, fail(value.error().code, run + "'" + key + "': " + value.error().message));
            continue;
        }
        out.emplace(key, *value);
    }
    return out;
}

Result<std::map<std::string, double>> measure_run(const ValidationCase& c, const RunOutcome& o) {
    auto each = measure_run_each(c, o);
    if (!each) return std::unexpected(each.error());
    std::map<std::string, double> out;
    for (auto& [key, v] : *each) {
        if (!v) return std::unexpected(v.error());
        out[key] = *v;
    }
    return out;
}

namespace {

fs::path case_work_dir(const RunOptions& opt, const std::string& case_id) {
    // The default lives under the temporary directory, which is shared: two harness processes
    // running at the same time (a GCC and a Clang suite, say) would otherwise use the same path,
    // and each one wipes a case's directory before it runs it. The process id keeps them apart.
    // It never reaches a result, so nothing about the numbers depends on it.
    const fs::path root = opt.work_dir.empty()
                              ? fs::temp_directory_path() / ("netlab-validate-" + std::to_string(::getpid()))
                              : opt.work_dir;
    return root / case_id;
}

// What `capture_reference` records about the reduction every captured number went through, and
// whether it still matches the case. The two numbers compared here, unlike a seed list, are not
// independently valid under a change: our side is reduced over the case's CURRENT window and the
// reference's over the window it was captured with, so a `warmup_s` or `duration_s` edit silently
// compares two different measurements. That edit is not hypothetical for this project - the coax
// case's own notes plan to move its warm-up - so a mismatch is an error, not a warning.
struct ReferenceScope {
    std::string error;    // the captured reference is not comparable with the case as it stands
    std::string warning;  // the reference does not say, so this could not be checked
};

std::optional<double> leading_number(const char* s) {
    char* end = nullptr;
    const double v = std::strtod(s, &end);
    if (end == s) return std::nullopt;
    return v;
}

// Six decimals: that is what `meta window` and `meta case-duration` are written with, so a
// difference below half of the last digit is not expressible in the file and cannot be checked.
constexpr double kScopeTol = 5e-7;

std::string seconds6(double s) { return std::to_string(s); }

ReferenceScope reference_scope(const ReferenceSet& ref, const ValidationCase& c) {
    ReferenceScope out;
    const std::string win = ref.meta_value("window");
    if (win.empty()) {
        out.warning = "the captured reference carries no 'meta window' line, so it cannot be checked that it was "
                      "reduced over the window this case measures ([" +
                      seconds6(c.window().start.seconds()) + ", " + seconds6(c.window().end.seconds()) + ") s)";
    } else {
        const auto dots = win.find("..");
        std::optional<double> a, b;
        if (dots != std::string::npos) {
            a = leading_number(win.c_str());
            b = leading_number(win.c_str() + dots + 2);
        }
        if (!a || !b) {
            out.warning = "the captured reference's 'meta window' line is not readable ('" + win + "')";
        } else if (std::fabs(*a - c.window().start.seconds()) > kScopeTol ||
                   std::fabs(*b - c.window().end.seconds()) > kScopeTol) {
            out.error = "the captured reference was reduced over the window [" + seconds6(*a) + ", " +
                        seconds6(*b) + ") s, the case now measures [" + seconds6(c.window().start.seconds()) + ", " +
                        seconds6(c.window().end.seconds()) + ") s - the two numbers are not comparable, re-capture it";
        }
    }
    const std::string dur = ref.meta_value("case-duration");
    if (dur.empty()) {
        if (out.warning.empty())
            out.warning = "the captured reference carries no 'meta case-duration' line, so it cannot be checked that "
                          "it came from runs of the same length as the case's (" +
                          seconds6(c.duration_s) + " s)";
    } else if (auto d = leading_number(dur.c_str()); !d) {
        if (out.warning.empty())
            out.warning = "the captured reference's 'meta case-duration' line is not readable ('" + dur + "')";
    } else if (std::fabs(*d - c.duration_s) > kScopeTol) {
        const std::string msg = "the captured reference came from runs of " + seconds6(*d) +
                                " s, the case now runs " + seconds6(c.duration_s) +
                                " s - the two numbers are not comparable, re-capture it";
        out.error = out.error.empty() ? msg : out.error + "; " + msg;
    }
    return out;
}

Verdict worst(Verdict a, Verdict b) {
    const auto rank = [](Verdict v) {
        switch (v) {
            case Verdict::Error: return 4;
            case Verdict::Fail: return 3;
            case Verdict::Inconclusive: return 2;
            case Verdict::NoReference: return 1;
            case Verdict::Pass: return 0;
        }
        return 4;
    };
    return rank(a) >= rank(b) ? a : b;
}

}  // namespace

Result<CaseResult> run_case(const ValidationCase& c, const RunnerRegistry& runners, const RunOptions& opt) {
    if (auto r = c.validate(); !r) return std::unexpected(r.error());
    CaseResult res;
    res.case_id = c.id;
    res.title = c.title;
    res.description = c.description;
    res.state = c.state;
    res.blocked_by = c.blocked_by;
    res.seeds = c.seeds;
    res.duration_s = c.duration_s;
    res.warmup_s = c.warmup_s;
    res.partitions = c.partitions;
    res.threads = c.threads;
    res.level = c.level;

    if (c.state == CaseState::Pending) {
        for (const auto& t : c.stats) {
            Comparison cmp;
            cmp.stat = t.key.to_string();
            cmp.verdict = Verdict::NoReference;
            cmp.note = "case is pending: " + c.blocked_by;
            cmp.alpha = 1.0 - c.level;
            res.comparisons.push_back(std::move(cmp));
        }
        res.verdict = Verdict::NoReference;
        res.note = "pending: " + c.blocked_by;
        return res;
    }

    const CaseRunner* runner = nullptr;
    if (c.model.kind == ModelKind::Nlm) {
        runner = runners.find("nlm");
        if (!runner) return fail(Errc::NotFound, "no runner registered for .nlm models");
    } else {
        runner = runners.find(c.model.builder);
        if (!runner) return fail(Errc::NotFound, "case '" + c.id + "': no runner named '" + c.model.builder + "'");
    }

    auto bundle = load_reference_bundle(opt.reference_root, c.id);
    if (!bundle) return std::unexpected(bundle.error());
    // Checked once per case, before any run: a captured reference reduced over a different window
    // or produced by runs of a different length is refused for every statistic it covers.
    ReferenceScope scope;
    if (bundle->opnet) {
        scope = reference_scope(*bundle->opnet, c);
        if (!scope.error.empty()) res.warnings.push_back("captured reference: " + scope.error);
        if (!scope.warning.empty()) res.warnings.push_back("captured reference: " + scope.warning);
    }

    const fs::path work = case_work_dir(opt, c.id);
    std::map<std::string, std::vector<double>> measured;
    // Why a statistic is short of values, kept per statistic and first-come: a number that cannot
    // be measured costs its own comparison (Verdict::Error with the reason) and nothing else, so
    // the report of every other case and statistic survives.
    std::map<std::string, std::string> stat_errors;
    for (std::uint64_t seed : c.seeds) {
        RunRequest rq;
        rq.kase = &c;
        rq.seed = seed;
        rq.partitions = c.partitions;
        rq.threads = c.threads;
        rq.out_dir = work / ("seed-" + std::to_string(seed));
        std::error_code ec;
        fs::remove_all(rq.out_dir, ec);
        auto out = (*runner)(rq);
        if (!out) return std::unexpected(out.error());
        auto vals = measure_run_each(c, *out);
        if (!vals) return std::unexpected(vals.error());
        for (const auto& [k, v] : *vals) {
            if (v)
                measured[k].push_back(*v);
            else
                stat_errors.try_emplace(k, v.error().message);
        }
        if (!opt.keep_runs) fs::remove_all(rq.out_dir, ec);
    }
    if (!opt.keep_runs) {
        std::error_code ec;
        fs::remove_all(work, ec);
    }

    for (const auto& t : c.stats) {
        const std::string key = t.key.to_string();
        const auto it = measured.find(key);
        Comparison cmp;
        cmp.stat = key;
        cmp.alpha = 1.0 - c.level;
        if (it == measured.end() || it->second.size() != c.seeds.size()) {
            cmp.verdict = Verdict::Error;
            const auto err = stat_errors.find(key);
            cmp.note = err != stat_errors.end()
                           ? err->second
                           : "statistic was not measured in every run (" +
                                 std::to_string(it == measured.end() ? 0 : it->second.size()) + " of " +
                                 std::to_string(c.seeds.size()) + ")";
            res.comparisons.push_back(std::move(cmp));
            res.warnings.push_back(key + ": not measured in every run");
            continue;
        }
        auto ours = summarize(it->second, c.level);
        if (!ours) {
            cmp.verdict = Verdict::Error;
            cmp.note = ours.error().message;
            res.comparisons.push_back(std::move(cmp));
            continue;
        }
        const ReferenceSet* ref = bundle->best_for(key);
        if (!ref) {
            cmp.ours = *ours;
            cmp.verdict = Verdict::NoReference;
            cmp.note = "no reference number for this statistic yet";
            res.comparisons.push_back(std::move(cmp));
            res.warnings.push_back("no reference for " + key);
            continue;
        }
        const ReferenceEntry* e = ref->find(key);
        if (ref->kind == ReferenceKind::Opnet && !scope.error.empty()) {
            // Not a Fail: nothing is known about whether the two models disagree, only that these
            // two numbers do not measure the same thing.
            cmp.ours = *ours;
            cmp.kind = ref->kind;
            cmp.verdict = Verdict::Error;
            cmp.note = scope.error;
            res.comparisons.push_back(std::move(cmp));
            continue;
        }
        if (!e->samples.empty() && ref->kind == ReferenceKind::Opnet) {
            // A reference captured for a different seed list still compares (the two samples are
            // independent either way), but it is almost always a stale file, so it is visible.
            std::vector<std::uint64_t> ref_seeds;
            ref_seeds.reserve(e->samples.size());
            for (const auto& [seed, v] : e->samples) ref_seeds.push_back(seed);
            std::sort(ref_seeds.begin(), ref_seeds.end());
            std::vector<std::uint64_t> ours_seeds = c.seeds;
            std::sort(ours_seeds.begin(), ours_seeds.end());
            if (ref_seeds != ours_seeds)
                res.warnings.push_back(key + ": the captured reference covers " + std::to_string(ref_seeds.size()) +
                                       " seed(s) that are not the case's " + std::to_string(ours_seeds.size()) +
                                       " - re-capture it if the seed list changed");
            auto rs = reference_summary(*e, c.level);
            if (!rs) return std::unexpected(rs.error());
            cmp = compare_to_reference(key, *ours, *rs, t.band, c.level);
        } else if (e->value) {
            cmp = compare_to_analytic(key, *ours, *e->value, t.band, c.level);
            cmp.kind = ref->kind;
        } else {
            cmp.ours = *ours;
            cmp.verdict = Verdict::NoReference;
            // Reachable only for a hand-written captured file: `build_reference` always writes a
            // `value`, and an analytic entry with samples but no value is refused when the bundle
            // is loaded.
            cmp.note = "reference entry has no 'value' line";
            res.comparisons.push_back(std::move(cmp));
            continue;
        }
        if (ref->kind == ReferenceKind::Analytic)
            res.warnings.push_back(key + ": compared against analytic ground truth, not against the reference simulator");
        res.comparisons.push_back(std::move(cmp));
    }
    res.verdict = res.comparisons.empty() ? Verdict::Error : Verdict::Pass;
    for (const auto& cmp : res.comparisons) res.verdict = worst(res.verdict, cmp.verdict);
    return res;
}

SuiteResult summarize_suite(std::vector<CaseResult> cases) {
    SuiteResult s;
    s.cases = std::move(cases);
    s.verdict = Verdict::Pass;
    for (const auto& c : s.cases) {
        s.verdict = worst(s.verdict, c.verdict);
        for (const auto& cmp : c.comparisons) switch (cmp.verdict) {
                case Verdict::Pass: ++s.passed; break;
                case Verdict::Fail: ++s.failed; break;
                case Verdict::Inconclusive: ++s.inconclusive; break;
                case Verdict::NoReference: ++s.no_reference; break;
                case Verdict::Error: ++s.errored; break;
            }
    }
    return s;
}

std::string DeterminismReport::summary() const {
    std::string s = std::to_string(configurations.size()) + " effective configuration" +
                    (configurations.size() == 1 ? "" : "s") + " (";
    for (std::size_t i = 0; i < configurations.size(); ++i) {
        if (i) s += ", ";
        s += configurations[i];
    }
    s += ")";
    if (duplicates)
        s += ", " + std::to_string(duplicates) + " of the " + std::to_string(requested) +
             " requested repeated one of them because the model cannot use that many partitions";
    return s;
}

Result<DeterminismReport> check_determinism(const ValidationCase& c, const RunnerRegistry& runners,
                                            const RunOptions& opt, const std::vector<DeterminismConfig>& configs) {
    if (auto r = c.validate(); !r) return std::unexpected(r.error());
    if (c.state == CaseState::Pending) return fail(Errc::InvalidArgument, "case '" + c.id + "' is pending");
    if (configs.size() < 2) return fail(Errc::InvalidArgument, "a determinism check needs at least two configurations");
    const CaseRunner* runner = c.model.kind == ModelKind::Nlm ? runners.find("nlm") : runners.find(c.model.builder);
    if (!runner) return fail(Errc::NotFound, "case '" + c.id + "': no runner");
    const fs::path work = case_work_dir(opt, c.id) / "determinism";

    DeterminismReport report;
    report.requested = configs.size();
    std::map<std::string, std::vector<double>> baseline;
    std::string baseline_name;
    std::set<std::string> seen;
    for (const auto& cfg : configs) {
        // The label is the configuration the RUNS reported, not the one requested: see
        // DeterminismReport. It is only known after the first run of this configuration.
        std::string name;
        std::map<std::string, std::vector<double>> here;
        for (std::uint64_t seed : c.seeds) {
            RunRequest rq;
            rq.kase = &c;
            rq.seed = seed;
            rq.partitions = cfg.partitions;
            rq.threads = cfg.threads;
            rq.out_dir = work / (std::to_string(cfg.partitions) + "-" + std::to_string(cfg.threads) + "-" +
                                 std::to_string(seed));
            std::error_code ec;
            fs::remove_all(rq.out_dir, ec);
            auto out = (*runner)(rq);
            if (!out) return std::unexpected(out.error());
            const std::string eff = std::to_string(out->partitions) + "p/" + std::to_string(out->threads) + "t";
            if (name.empty()) {
                name = eff;
                report.max_partitions = std::max(report.max_partitions, out->partitions);
                report.max_threads = std::max(report.max_threads, out->threads);
            } else if (name != eff) {
                // Two seeds of one configuration landing on different partition counts would make
                // the label meaningless, and would itself be a determinism defect.
                return fail(Errc::Run, "case '" + c.id + "': seed " + std::to_string(seed) + " ran as " + eff +
                                           " while an earlier seed of the same requested configuration ran as " +
                                           name);
            }
            auto vals = measure_run(c, *out);
            if (!vals) return std::unexpected(vals.error());
            for (const auto& [k, v] : *vals) here[k].push_back(v);
            fs::remove_all(rq.out_dir, ec);
        }
        if (seen.insert(name).second) {
            report.configurations.push_back(name);
        } else {
            ++report.duplicates;
        }
        if (baseline.empty()) {
            baseline = std::move(here);
            baseline_name = name;
            continue;
        }
        if (baseline.size() != here.size()) return fail(Errc::Run, name + " produced a different set of statistics");
        for (const auto& [key, vals] : baseline) {
            const auto it = here.find(key);
            if (it == here.end()) return fail(Errc::Run, name + " is missing statistic '" + key + "'");
            for (std::size_t i = 0; i < vals.size(); ++i) {
                // Bit-identical is the contract, so compare the bit patterns and not with a tolerance.
                if (std::bit_cast<std::uint64_t>(vals[i]) != std::bit_cast<std::uint64_t>(it->second[i])) {
                    char a[40], b[40];
                    std::snprintf(a, sizeof a, "%.17g", vals[i]);
                    std::snprintf(b, sizeof b, "%.17g", it->second[i]);
                    return fail(Errc::Run, "statistic '" + key + "', seed " + std::to_string(c.seeds[i]) + ": " +
                                               baseline_name + " gives " + a + ", " + name + " gives " + b);
                }
            }
        }
    }
    std::error_code ec;
    fs::remove_all(work, ec);
    return report;
}

}  // namespace netlab::validate
