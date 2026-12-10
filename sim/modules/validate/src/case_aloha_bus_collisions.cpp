#include "case_aloha_bus_collisions.hpp"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "netlab/kernel/simulation.hpp"
#include "netlab/netmodel/behaviours.hpp"
#include "netlab/netmodel/network.hpp"
#include "netlab/netmodel/partition.hpp"
#include "netlab/results/writer.hpp"
#include "netlab/rng/distributions.hpp"
#include "run_support.hpp"

namespace netlab::validate {
namespace {

// Three independent buses in one network, one per offered load. "a" is the lightest.
constexpr std::size_t kLoads = 3;
constexpr const char* kLoadPrefix[kLoads] = {"a", "b", "c"};
constexpr const char* kLoadLabel[kLoads] = {"G=0.25", "G=0.5", "G=1"};
constexpr double kLoadDefault[kLoads] = {0.25, 0.5, 1.0};

// The offered load of load point k, in packets per packet time.
double load_g(const Params& p, std::size_t k) {
    return param_or(p, std::string("offered_load_g_") + kLoadPrefix[k], kLoadDefault[k]);
}

std::string station_name(std::size_t k, std::uint32_t i) {
    return std::string(kLoadPrefix[k]) + std::to_string(i);
}

// The monitor's receiver channel: the owner of every compared statistic. The module is called
// `bus_rx0` and the monitor `mon<k>` on BOTH sides, so an owner here and the reference's
// `<subnet>.<node>.<module>.<submodule>` differ only by the subnet the reference puts them in.
std::string monitor_channel(std::size_t k) {
    return std::string("mon") + kLoadPrefix[k] + ".bus_rx0.channel [0]";
}

// ---- a Poisson traffic source ------------------------------------------------------------------
// A measurement instrument, not a protocol model: it offers packets to a transmitter at
// exponentially distributed intervals so that a case can put a known Poisson load on a medium.
// Protocol behaviour belongs in the protocol modules' process models. This is the only case that
// uses it, which is why it lives here rather than in runner.cpp.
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

// The four statistics of one load point, all read off the monitor's receiver channel.
//
// EVERY reduction here is `sum`, `count` or `mean`, and that is a property of the capture route
// rather than a preference: these numbers come from a SUMMARY export of the reference simulator
// (one row per statistic, clipped to the measurement window) whose columns are an element count, a
// sample mean and the extremes. `sum-per-time` and `count-per-time` are refused from a summary
// export by `header_value()` - its columns describe a file, not a window - so a rate is compared
// as the window's `sum` or `count`, which is the same claim divided by a window length both sides
// share.
//
// Three MEASURED facts about the reference side decide which statistic carries which quantity, and
// all three were established on a four-station diagnostic run before any band was written down:
//
//  * `bus receiver.packet loss ratio` is written ONCE PER RECEPTION, accepted or not. Its element
//    count is therefore the offered load, and its mean is the loss ratio. This is the only
//    statistic of the four that counts transmissions.
//  * `bus receiver.throughput (packets/sec)` and `(bits/sec)` are written only for an ACCEPTED
//    reception, twice each (a zero and then the value), so their element count is not a packet
//    count but their SUM is exactly the accepted packets and the accepted bits.
//  * the bus LINK statistic `bus.throughput (packets/sec)` is NOT the offered load: its series was
//    sample-for-sample identical to the monitor receiver's, i.e. it counts accepted receptions
//    (the union over the bus's receivers) and not transmissions. Our own bus link records that
//    statistic at the END OF EACH TRANSMISSION instead, which is a different quantity on a lossy
//    medium; see sim/docs/ethernet.md E-V9. Nothing here is compared through the link, so the
//    difference does not enter this case's verdicts.
//
// `bus receiver.collision status` was rejected as the loss statistic for a measured reason too: it
// had 1181 elements against the loss ratio's 1919 on the same run, so it is written on channel
// state changes and not once per reception.
std::vector<StatTarget> load_stats(std::size_t k, double band_offered, double band_loss, double band_good) {
    const std::string owner = monitor_channel(k);
    const std::string at = std::string(" (") + kLoadLabel[k] + ")";
    const std::string pat = "...mon" + std::string(kLoadPrefix[k]) + ".bus_rx0.channel [0].bus receiver.";
    return {
        stat(owner, "bus receiver.packet loss ratio", Reduction::Count, "offered packets" + at, "packets",
             EquivalenceBand{.relative = band_offered}, pat + "packet loss ratio",
             "THE CONTROL. One sample per reception, accepted or not, so this is the number of packets the "
             "stations put on the medium in the window: G x window / packet time. It carries no collision "
             "behaviour at all, and if it disagrees the two scenarios are not the same scenario and the other "
             "three numbers mean nothing."),
        stat(owner, "bus receiver.packet loss ratio", Reduction::Mean, "loss ratio" + at, "fraction",
             EquivalenceBand{.relative = band_loss}, pat + "packet loss ratio",
             "The fraction of receptions destroyed by an overlapping transmission. With the bit error rate set "
             "to zero on both sides a reception is rejected if and only if it collided, so this is the "
             "collision probability of unslotted ALOHA: 1 - exp(-2G(N-1)/N)."),
        stat(owner, "bus receiver.throughput (packets/sec)", Reduction::Sum, "accepted packets" + at, "packets",
             EquivalenceBand{.relative = band_good}, pat + "throughput (packets/sec)",
             "The useful throughput, as the count of packets the monitor accepted in the window: "
             "G exp(-2G(N-1)/N) x window / packet time. This is the number the ALOHA throughput curve is "
             "about, and the load points straddle its peak at G = 0.5."),
        stat(owner, "bus receiver.throughput (bits/sec)", Reduction::Sum, "accepted bits" + at, "bits",
             EquivalenceBand{.relative = band_good}, pat + "throughput (bits/sec)",
             "The same packets in bits, which pins the frame geometry: a station offers 1024 bits and the "
             "monitor must account for 1024 bits, with no MAC header anywhere. Measured on the reference "
             "side, accepted bits / accepted packets = 1024 exactly - the generator's `Packet Format` is "
             "NONE, so the packet on the wire is unformatted and carries no overhead."),
    };
}

}  // namespace

ValidationCase aloha_bus_collisions() {
    ValidationCase c;
    c.id = "aloha-bus-collisions";
    c.title = "Shared bus: collision loss and useful throughput at three offered loads";
    c.description =
        "120 transmit-only stations offer Poisson traffic of fixed-length packets to a shared bus; "
        "one receive-only monitor taps the same bus. The stations have no receiver and no MAC, so "
        "carrier sense is not merely disabled but physically impossible: a station transmits the "
        "instant its source hands it a packet, whatever the medium is doing. Every tap sits at the "
        "same place and the medium's per-metre delay is zero, so propagation is exactly zero and a "
        "reception is destroyed exactly when another transmission overlaps it - the vulnerability "
        "period is two packet times and the medium is unslotted (pure) ALOHA. Closed form at "
        "offered load G packets per packet time, over N stations that cannot collide with "
        "themselves: loss ratio 1 - exp(-2G(N-1)/N) and useful throughput S = G exp(-2G(N-1)/N). "
        "The scenario is run at three loads at once, on three independent buses in one network: G "
        "= 0.25 below the throughput peak, G = 0.5 at it, and G = 1 past it, where collisions "
        "dominate and two thirds of the offered load never arrives. It is the second independent "
        "reading on collision detection after eth-coax-collisions, and the first that takes the "
        "deference machinery out of the picture entirely.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "aloha-bus";
    c.model.params = {{"stations", 120.0},
                      {"data_rate_bps", 1e6},
                      {"packet_bits", 1024.0},
                      {"offered_load_g_a", kLoadDefault[0]},
                      {"offered_load_g_b", kLoadDefault[1]},
                      {"offered_load_g_c", kLoadDefault[2]}};
    // 24 seeds: the first 24 four-digit blocks of the decimal expansion of e, in order, fixed
    // before a single number was looked at. A SAMPLED list and deliberately not an arithmetic
    // ladder - sim/docs/validation.md 12.1 measured that the reference simulator's first random
    // draw of a run is an affine function of the seed, so an arithmetic list sweeps a rank-1
    // lattice instead of sampling, and every number this case compares has real spread. The list
    // passes both of the checks rip-convergence uses: no run of equal successive differences
    // (longest run 1), and a largest order-statistic gap of 0.21 of the support against a 0.30
    // limit; Spearman's rank correlation between value and position is -0.04.
    c.seeds = {7182, 8182, 8459, 452,  3536, 287,  4713, 5266, 2497, 7572, 4709, 3699,
               9595, 7496, 6967, 6277, 2407, 6630, 3535, 4759, 4571, 3821, 7852, 5166};
    c.duration_s = 45.0;
    c.warmup_s = 5.0;
    // Bands, every one of them sized from theory BEFORE the capture, and none of them touched
    // afterwards. The recipe: 5 x the standard error of the DIFFERENCE of the two 24-run means,
    // from the closed-form per-run spread of the statistic, with the variance doubled on the three
    // collision-coupled statistics because a collision destroys two packets at once and their
    // outcomes are not independent draws. Five standard errors rather than three because the
    // harness passes a comparison only when a TOST at alpha = 0.05 clears the band, which needs
    // the band to exceed roughly 1.7 standard errors MORE than the observed difference; at three
    // the correct model would land inconclusive about one time in five. The per-run spread is the
    // Poisson one: a window of 40 s is 39062.5 packet times, the offered count has relative
    // standard deviation 1/sqrt(G x 39062.5) and the accepted count 1/sqrt(S x 39062.5), and the
    // loss ratio has standard deviation sqrt(p(1-p)/offered). Worked out per load point in
    // sim/validation/cases/aloha-bus-collisions.md.
    c.stats.clear();
    {
        const double band_offered[kLoads] = {0.015, 0.010, 0.0075};
        const double band_loss[kLoads] = {0.026, 0.012, 0.005};
        const double band_good[kLoads] = {0.027, 0.024, 0.028};
        for (std::size_t k = 0; k < kLoads; ++k) {
            auto s = load_stats(k, band_offered[k], band_loss[k], band_good[k]);
            c.stats.insert(c.stats.end(), s.begin(), s.end());
        }
    }
    c.opnet_scenario = "NLAL-aloha3";
    c.opnet_probe = "NLAL-aloha3";
    c.opnet_record_gstats = false;
    c.opnet_note =
        "The reference scenario is built, not drawn: an external-model-access program writes the "
        "two node models, the three station variants, the network and the probe list, and the "
        "scenario is never opened in a GUI. The station is a source module wired straight to a bus "
        "transmitter - no receiver, no MAC, nothing that could sense the medium - and the monitor "
        "is a bus receiver wired to a sink. The bus link carries a zero per-metre delay and a zero "
        "bit error rate, the transmitter channel runs at the case's data rate, and the source "
        "sends unformatted packets of the case's size at exponential intervals from t = 0. Three "
        "such buses sit in one network model, one per offered load, with no object in common. The "
        "generator, the capture script and the call-level recipe live outside this repository in "
        "the reference-tooling tree; sim/validation/cases/aloha-bus-collisions.md records what the "
        "scenario is and how each statistic was identified.";
    return c;
}

// ---- the model ---------------------------------------------------------------------------------

Result<RunOutcome> run_aloha_bus(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    const double stations_d = param_or(c.model.params, "stations", 120);
    if (!(stations_d >= 2 && stations_d <= 4096) || stations_d != static_cast<double>(static_cast<int>(stations_d)))
        return fail(Errc::InvalidArgument, "parameter 'stations' must be a whole number in [2, 4096]");
    const auto stations = static_cast<std::uint32_t>(stations_d);
    const double rate = param_or(c.model.params, "data_rate_bps", 1e6);
    const double bits = param_or(c.model.params, "packet_bits", 1024);
    if (!(rate > 0 && bits > 0))
        return fail(Errc::InvalidArgument, "the ALOHA bus case needs a positive data_rate_bps and packet_bits");
    const double tx_time = bits / rate;  // one packet time

    netmodel::Network net(rq.seed);
    std::vector<double> g(kLoads);
    for (std::size_t k = 0; k < kLoads; ++k) {
        g[k] = load_g(c.model.params, k);
        if (!(g[k] > 0 && g[k] <= 4))
            return fail(Errc::InvalidArgument, "every offered load G must lie in (0, 4]");
        // The closed form this case compares against assumes a station never queues behind itself:
        // its own packets are serialised by the transmitter, so the offered process on the wire is
        // Poisson only while a station is almost always idle. At G/N the condition is arithmetic.
        if (!(g[k] / static_cast<double>(stations) < 0.05))
            return fail(Errc::InvalidArgument,
                        "offered load per station must stay below 5% of the medium, or the stations queue "
                        "behind themselves and the offered process on the wire is no longer Poisson: add "
                        "stations or lower G");
    }

    for (std::size_t k = 0; k < kLoads; ++k) {
        const std::string pre = kLoadPrefix[k];
        // Per-station mean interarrival: N stations together offer g packets per packet time.
        const double mean_gap = static_cast<double>(stations) * tx_time / g[k];

        netmodel::LinkAttrs ba;
        ba.bus_delay_s_per_m = 0.0;  // all taps at the same place: the vulnerability window is exactly 2T
        auto bus = net.add_bus("bus" + pre, ba);
        if (!bus) return fail(Errc::Run, "cannot create bus" + pre + ": " + bus.error().message);
        for (std::uint32_t i = 0; i < stations; ++i) {
            const std::string name = station_name(k, i);
            auto n = net.add_node(name);
            if (!n) return fail(Errc::Run, "cannot add " + name + ": " + n.error().message);
            auto s = net.add_processor(*n, "src",
                                      std::make_unique<PoissonSource>(mean_gap, static_cast<std::uint64_t>(bits), 0.0));
            netmodel::TxChannelAttrs ta;
            ta.data_rate_bps = rate;
            auto tx = net.add_transmitter(*n, "bus_tx0", netmodel::LinkKind::Bus, {ta});
            if (!s || !tx) return fail(Errc::Run, "cannot add the modules of " + name);
            if (auto r = net.add_stream(*n, netmodel::StreamSpec{*s, 0, *tx, 0}); !r)
                return fail(Errc::Run, "cannot wire " + name + ": " + r.error().message);
            if (auto r = net.add_bus_tap(*bus, netmodel::Endpoint{*n, *tx, netmodel::kNone}); !r)
                return fail(Errc::Run, "cannot tap " + name + ": " + r.error().message);
        }
        const std::string mon_name = "mon" + pre;
        auto mon = net.add_node(mon_name);
        if (!mon) return fail(Errc::Run, "cannot add " + mon_name);
        netmodel::RxChannelAttrs ra;
        ra.data_rate_bps = rate;
        auto rx = net.add_receiver(*mon, "bus_rx0", netmodel::LinkKind::Bus, {ra});
        auto msink = net.add_processor(*mon, "sink", std::make_unique<netmodel::behaviours::Sink>());
        if (!rx || !msink) return fail(Errc::Run, "cannot add the modules of " + mon_name);
        if (auto r = net.add_stream(*mon, netmodel::StreamSpec{*rx, 0, *msink, 0}); !r)
            return fail(Errc::Run, "cannot wire " + mon_name + ": " + r.error().message);
        if (auto r = net.add_bus_tap(*bus, netmodel::Endpoint{*mon, netmodel::kNone, *rx}); !r)
            return fail(Errc::Run, "cannot tap " + mon_name + ": " + r.error().message);

        // Every compared statistic is read back as a full sample series, so every one of them has
        // to be asked for by name before the run; `measure_run_each()` reads the series and not a
        // summary, and a statistic nobody requested is simply not there afterwards.
        net.request_vectors(monitor_channel(k), "*");
    }

    const auto parts = netmodel::partition_network(net, rq.partitions);
    kernel::Simulation sim(kernel::Config{.partitions = rq.partitions, .threads = rq.threads});
    if (auto r = net.attach(sim, parts); !r) return fail(Errc::Run, "attach failed: " + r.error().message);
    if (auto r = net.run(sim, SimTime::from_seconds(c.duration_s)); !r)
        return fail(Errc::Run, "run failed: " + r.error().message);
    auto w = make_run_writer(rq);
    if (!w) return std::unexpected(w.error());
    if (auto r = net.write_results(*w); !r) return fail(Errc::Io, "writing results failed: " + r.error().message);
    if (auto r = w->close(); !r) return fail(Errc::Io, "closing the run directory failed: " + r.error().message);
    RunOutcome out;
    out.seed = rq.seed;
    out.dir = rq.out_dir;
    out.events = sim.events_executed();
    out.partitions = distinct_partitions(parts);
    out.threads = rq.threads == 0 ? 1u : rq.threads;
    // The offered loads the case asked for, recorded so a report can show what was set up.
    for (std::size_t k = 0; k < kLoads; ++k)
        out.derived[std::string("offered-load|G ") + kLoadPrefix[k] + "|mean"] = g[k];
    return out;
}

}  // namespace netlab::validate
