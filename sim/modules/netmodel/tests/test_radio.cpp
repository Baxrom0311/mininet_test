// Radio: Friis link budget, SNR/BER, interference segments, closure, mobility.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <numbers>

#include "test_helpers.hpp"

using namespace nmtest;
using Catch::Matchers::WithinRel;
using behaviours::PeriodicSource;
using behaviours::Sink;

namespace {
struct RadioNode {
    NodeIndex node;
    ModuleIndex src, tx, rx, sink;
    Recorder* rec;
};

TxChannelAttrs tx_attrs(double power_w, double rate = 1e6, double fmin = 2.4e9, double bw = 20e6, const char* mod = "bpsk") {
    TxChannelAttrs a;
    a.data_rate_bps = rate;
    a.power_w = power_w;
    a.min_frequency_hz = fmin;
    a.bandwidth_hz = bw;
    a.modulation = mod;
    return a;
}
RxChannelAttrs rx_attrs(double rate = 1e6, double fmin = 2.4e9, double bw = 20e6, const char* mod = "bpsk", double nf = 1.0) {
    RxChannelAttrs a;
    a.data_rate_bps = rate;
    a.min_frequency_hz = fmin;
    a.bandwidth_hz = bw;
    a.modulation = mod;
    a.noise_figure = nf;
    a.ecc_threshold = 0.0;
    return a;
}

RadioNode add_radio(Network& net, const std::string& name, Position pos, std::unique_ptr<ProcessBehaviour> source, TxChannelAttrs ta,
                    RxChannelAttrs ra, Trajectory traj = {}) {
    RadioNode r{};
    r.node = *net.add_node(name, pos, std::move(traj));
    r.src = *net.add_processor(r.node, "src", std::move(source));
    r.tx = *net.add_transmitter(r.node, "tx", LinkKind::Radio, {ta});
    r.rx = *net.add_receiver(r.node, "rx", LinkKind::Radio, {ra});
    auto rec = std::make_unique<Recorder>();
    r.rec = rec.get();
    r.sink = *net.add_processor(r.node, "sink", std::move(rec));
    REQUIRE(net.add_stream(r.node, StreamSpec{r.src, 0, r.tx, 0}));
    REQUIRE(net.add_stream(r.node, StreamSpec{r.rx, 0, r.sink, 0}));
    return r;
}
}  // namespace

TEST_CASE("radio two-node link budget equals Friis; SNR from thermal noise", "[radio]") {
    Network net(31);
    const double pt = 0.1, d = 1000.0;
    auto a = add_radio(net, "A", {0, 0, 0}, std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(10), 8000, 5), tx_attrs(pt),
                       rx_attrs());
    auto b = add_radio(net, "B", {d, 0, 0}, std::make_unique<Sink>(), tx_attrs(pt), rx_attrs());
    // the default rxgroup includes the transmitting node's own receiver: exclude it here
    RadioDefaults rd;
    rd.include_same_node = false;
    REQUIRE(net.set_radio_pipeline(default_radio_pipeline(rd)));
    REQUIRE(run_network(net, SimTime::from_seconds(1)));

    const double centre = 2.4e9 + 10e6;
    const double lambda = kSpeedOfLight / centre;
    const double expect = pt * std::pow(lambda / (4 * std::numbers::pi * d), 2);
    auto* pw = net.stats().find("B.rx.channel [0]", "radio receiver.received power (W)");
    REQUIRE(pw != nullptr);
    REQUIRE(pw->count() == 5);
    REQUIRE_THAT(pw->samples().mean(), WithinRel(expect, 1e-12));
    const double noise = 290.0 * 1.379e-23 * 20e6 + 1e-26 * 20e6;  // noise figure 1: thermal floor k T0 B plus ambient
    auto* snr = net.stats().find("B.rx.channel [0]", "radio receiver.signal/noise ratio (dB)");
    REQUIRE(snr != nullptr);
    REQUIRE(snr->count() >= 5);
    REQUIRE_THAT(snr->samples().mean(), WithinRel(10 * std::log10(expect / noise), 1e-9));
    REQUIRE(snr->samples().mean() > 20.0);
    REQUIRE(snr->samples().mean() < 22.0);  // ~20.9 dB with the real thermal floor (not ~77 dB without it)
    // SNR ~ 21 dB -> BPSK BER ~ 1e-54 -> everything accepted; A's own receiver hears nothing.
    REQUIRE(net.rx_channel(b.node, b.rx, 0).packets_accepted == 5);
    REQUIRE(net.rx_channel(a.node, a.rx, 0).packets_received == 0);
    REQUIRE(b.rec->arrivals.size() == 5);
    // arrival = start + 8 ms + d/c (1000 m / c = 3.3356409520 us -> 3335641 ps)
    REQUIRE(b.rec->arrivals[0] == SimTime::from_ms(9) + SimTime::from_ps(3'335'641));
    auto* cl = net.stats().find("A.tx.channel [0]", "radio transmitter.% of receiver channels passing closure stage");
    REQUIRE(cl != nullptr);
    REQUIRE(cl->samples().mean() == 100.0);
    auto* vl = net.stats().find("A.tx.channel [0]", "radio transmitter.# of receiver channels marked \"valid\" by channel match stage");
    REQUIRE(vl != nullptr);
    REQUIRE(vl->samples().mean() == 1.0);
}

TEST_CASE("radio: low SNR produces bit errors via the modulation curve", "[radio]") {
    // Choose a noise figure so that SNR lands near 4 dB: BPSK BER ~ 1.25e-2 -> 8000-bit packets are rejected.
    Network net(32);
    const double pt = 1e-2, d = 1000.0;
    const double centre = 2.41e9, lambda = kSpeedOfLight / centre;
    const double prx = pt * std::pow(lambda / (4 * std::numbers::pi * d), 2);
    const double target_snr_lin = std::pow(10.0, 0.4);
    const double noise_w = prx / target_snr_lin;
    // noise = nf * k T0 B + ambient  =>  nf = (noise - ambient) / (k T0 B); must come out >= 1
    const double nf = (noise_w - 1e-26 * 20e6) / (290.0 * 1.379e-23 * 20e6);
    REQUIRE(nf > 1.0);
    auto a = add_radio(net, "A", {0, 0, 0}, std::make_unique<PeriodicSource>(SimTime{}, SimTime::from_ms(10), 8000, 100), tx_attrs(pt),
                       rx_attrs());
    auto b = add_radio(net, "B", {d, 0, 0}, std::make_unique<Sink>(), tx_attrs(pt), rx_attrs(1e6, 2.4e9, 20e6, "bpsk", nf));
    RadioDefaults rd;
    rd.include_same_node = false;
    REQUIRE(net.set_radio_pipeline(default_radio_pipeline(rd)));
    REQUIRE(run_network(net, SimTime::from_seconds(2)));
    const auto& rx = net.rx_channel(b.node, b.rx, 0);
    REQUIRE(rx.packets_received == 100);
    REQUIRE(rx.packets_rejected == 100);
    // expected errors: 8e5 bits * BER(4 dB) with BER = 0.5 erfc(sqrt(2.512)) = 0.01250; sigma = sqrt(n p) ~ 100
    const double ber = 0.5 * std::erfc(std::sqrt(target_snr_lin));
    const double expected = 8e5 * ber, sigma = std::sqrt(8e5 * ber * (1 - ber));
    REQUIRE(std::abs(static_cast<double>(rx.bit_errors) - expected) < 5 * sigma);
    (void)a;
}

TEST_CASE("radio: interference lowers SNR of overlapping receptions (segments)", "[radio]") {
    auto run = [](bool interferer) {
        Network net(33);
        auto a = add_radio(net, "A", {0, 0, 0}, std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_seconds(1), 8000, 1),
                           tx_attrs(0.1), rx_attrs());
        auto c = add_radio(net, "C", {0, 500, 0}, std::make_unique<Sink>(), tx_attrs(0.1), rx_attrs());
        if (interferer) {
            // starts 4 ms into A's 8 ms packet, same channel -> valid for C, interferes with A's packet
            add_radio(net, "B", {0, 1000, 0}, std::make_unique<PeriodicSource>(SimTime::from_ms(5), SimTime::from_seconds(1), 8000, 1),
                      tx_attrs(0.1), rx_attrs());
        }
        RadioDefaults rd;
        rd.include_same_node = false;
        REQUIRE(net.set_radio_pipeline(default_radio_pipeline(rd)));
        REQUIRE(run_network(net, SimTime::from_seconds(1)));
        auto* snr = net.stats().find("C.rx.channel [0]", "radio receiver.signal/noise ratio (dB)");
        REQUIRE(snr != nullptr);
        (void)a;
        return std::pair{snr->samples().min(), net.rx_channel(c.node, c.rx, 0).packets_received};
    };
    auto [clean_min, clean_n] = run(false);
    auto [noisy_min, noisy_n] = run(true);
    REQUIRE(clean_n == 1);
    REQUIRE(noisy_n == 2);
    // A and B are both 500 m from C: equal received powers, so the interfered segment sits at
    // SINR = P / (P + N) just below 0 dB, while the clean reception is ~27 dB above the thermal floor.
    REQUIRE(clean_min > 25.0);
    REQUIRE(noisy_min < 0.0);
    REQUIRE(noisy_min > -0.1);
    REQUIRE(noisy_min < clean_min - 20.0);
}

TEST_CASE("radio: closure range, chanmatch ignore and mobility-aware propagation", "[radio]") {
    Network net(34);
    auto a = add_radio(net, "A", {0, 0, 0}, std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(100), 1000, 3), tx_attrs(0.1),
                       rx_attrs());
    // B is out of range (closure), C is on another band (ignore), D moves away from 100 m to 10 km.
    auto b = add_radio(net, "B", {5000, 0, 0}, std::make_unique<Sink>(), tx_attrs(0.1), rx_attrs());
    auto c = add_radio(net, "C", {100, 0, 0}, std::make_unique<Sink>(), tx_attrs(0.1), rx_attrs(1e6, 5.0e9));
    auto traj = *Trajectory::make({{SimTime::from_ms(200), {10000, 0, 0}}});
    auto d = add_radio(net, "D", {100, 0, 0}, std::make_unique<Sink>(), tx_attrs(0.1), rx_attrs(), traj);
    RadioDefaults rd;
    rd.include_same_node = false;
    rd.max_range_m = 2000.0;
    REQUIRE(net.set_radio_pipeline(default_radio_pipeline(rd)));
    REQUIRE(run_network(net, SimTime::from_seconds(1)));
    REQUIRE(net.rx_channel(b.node, b.rx, 0).packets_received == 0);
    REQUIRE(net.rx_channel(c.node, c.rx, 0).packets_received == 0);
    // D: first packet at 100 m (t=1 ms), second at 101 ms (D at 100 + 9900*0.505 = 5099.5 m -> out of range), third out of range
    REQUIRE(net.rx_channel(d.node, d.rx, 0).packets_received == 1);
    auto* ig = net.stats().find("A.tx.channel [0]", "radio transmitter.# of receiver channels marked \"ignore\" by channel match stage");
    REQUIRE(ig != nullptr);
    REQUIRE(ig->samples().mean() == 1.0);
    auto* cl = net.stats().find("A.tx.channel [0]", "radio transmitter.# of receiver channels passing closure stage");
    REQUIRE(cl != nullptr);
    REQUIRE(cl->samples().max() == 2.0);  // C and D at t = 1 ms
    REQUIRE(cl->samples().min() == 1.0);  // only C later
    // Percentages: closure relative to the receiver group (3 candidates), channel match relative to
    // the channels that passed closure (first packet: 2 passed, 1 valid + 1 ignore -> 50 % each;
    // later packets: 1 passed, ignore -> 100 % ignore, 0 % valid).
    auto* clp = net.stats().find("A.tx.channel [0]", "radio transmitter.% of receiver channels passing closure stage");
    auto* vlp = net.stats().find("A.tx.channel [0]", "radio transmitter.% of receiver channels marked \"valid\" by channel match stage");
    auto* igp = net.stats().find("A.tx.channel [0]", "radio transmitter.% of receiver channels marked \"ignore\" by channel match stage");
    REQUIRE((clp && vlp && igp));
    REQUIRE_THAT(clp->samples().max(), WithinRel(200.0 / 3.0, 1e-12));
    REQUIRE_THAT(clp->samples().min(), WithinRel(100.0 / 3.0, 1e-12));
    REQUIRE(vlp->samples().max() == 50.0);
    REQUIRE(vlp->samples().min() == 0.0);
    REQUIRE(igp->samples().min() == 50.0);
    REQUIRE(igp->samples().max() == 100.0);
    REQUIRE(igp->count() == 3);
    // mobility: D's position at 100 ms
    REQUIRE_THAT(net.position(d.node, SimTime::from_ms(100)).x, WithinRel(100 + 9900 * 0.5, 1e-12));
    (void)a;
}

TEST_CASE("radio receivers default to bpsk and must name a known modulation curve", "[radio]") {
    REQUIRE(RxChannelAttrs{}.modulation == "bpsk");
    REQUIRE(TxChannelAttrs{}.modulation == "bpsk");
    Network net(35);
    auto a = add_radio(net, "A", {0, 0, 0}, std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(10), 8000, 2), tx_attrs(0.1, 1e6, 2.4e9, 20e6, "mymod"),
                       rx_attrs(1e6, 2.4e9, 20e6, "mymod"));
    auto b = add_radio(net, "B", {1000, 0, 0}, std::make_unique<Sink>(), tx_attrs(0.1, 1e6, 2.4e9, 20e6, "mymod"), rx_attrs(1e6, 2.4e9, 20e6, "mymod"));
    {
        auto part = partition_network(net, 1);
        kernel::Simulation sim(kernel::Config{1, 1});
        auto r = net.attach(sim, part);
        REQUIRE_FALSE(r);  // 'mymod' is not in the table: would otherwise be silently error free
        REQUIRE(r.error().code == Errc::InvalidArgument);
    }
    net.modulations().add("mymod", *ModulationCurve::from_points({{-10.0, 0.5}, {60.0, 0.5}}));  // always half the bits wrong
    REQUIRE(run_network(net, SimTime::from_seconds(1)));
    REQUIRE(net.rx_channel(b.node, b.rx, 0).packets_received == 2);
    REQUIRE(net.rx_channel(b.node, b.rx, 0).packets_rejected == 2);
    REQUIRE(net.rx_channel(b.node, b.rx, 0).bit_errors > 7000);
    (void)a;
}

TEST_CASE("radio receiver throughput counts accepted packets only", "[radio]") {
    Network net(36);
    auto a = add_radio(net, "A", {0, 0, 0}, std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(10), 8000, 4), tx_attrs(0.1, 1e6, 2.4e9, 20e6, "half"),
                       rx_attrs(1e6, 2.4e9, 20e6, "half"));
    auto b = add_radio(net, "B", {1000, 0, 0}, std::make_unique<Sink>(), tx_attrs(0.1, 1e6, 2.4e9, 20e6, "half"), rx_attrs(1e6, 2.4e9, 20e6, "half"));
    net.modulations().add("half", *ModulationCurve::from_points({{-10.0, 0.5}, {60.0, 0.5}}));
    RadioDefaults rd;
    rd.include_same_node = false;
    REQUIRE(net.set_radio_pipeline(default_radio_pipeline(rd)));
    REQUIRE(run_network(net, SimTime::from_seconds(1)));
    const auto& rx = net.rx_channel(b.node, b.rx, 0);
    REQUIRE(rx.packets_received == 4);
    REQUIRE(rx.packets_accepted == 0);
    auto* thr = net.stats().find("B.rx.channel [0]", "radio receiver.throughput (packets/sec)");
    REQUIRE(thr != nullptr);
    REQUIRE(thr->count() == 0);  // nothing successfully received
    auto* loss = net.stats().find("B.rx.channel [0]", "radio receiver.packet loss ratio");
    REQUIRE(loss->count() == 4);
    REQUIRE(loss->samples().mean() == 1.0);
    (void)a;
}

TEST_CASE("radio receiver statwires carry received power and busy transitions", "[radio][statwire]") {
    // The statwire fan-out of the transceiver-published statistics is resolved once in attach();
    // this covers the two radio receiver wires (busy and received power) besides the ptp/bus ones.
    Network net(37);
    const double pt = 0.1, d = 1000.0;
    auto a = add_radio(net, "A", {0, 0, 0}, std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(10), 8000, 2), tx_attrs(pt),
                       rx_attrs());
    auto b = add_radio(net, "B", {d, 0, 0}, std::make_unique<Sink>(), tx_attrs(pt), rx_attrs());
    auto rec = std::make_unique<Recorder>();
    auto* mac = rec.get();
    auto mac_mod = *net.add_processor(b.node, "mac", std::move(rec));
    StatWireSpec pw;
    pw.src = b.rx;
    pw.src_stat = "channel [0] radio receiver.received power (W)";
    pw.dst = mac_mod;
    pw.dst_stat = "rx power";
    REQUIRE(net.add_statwire(b.node, pw));
    StatWireSpec bw = pw;
    bw.src_stat = "channel [0] radio receiver.busy";
    bw.dst_stat = "rx busy";
    REQUIRE(net.add_statwire(b.node, bw));
    RadioDefaults rd;
    rd.include_same_node = false;
    REQUIRE(net.set_radio_pipeline(default_radio_pipeline(rd)));
    REQUIRE(run_network(net, SimTime::from_seconds(1)));

    const double centre = 2.4e9 + 10e6;
    const double expect = pt * std::pow(kSpeedOfLight / centre / (4 * std::numbers::pi * d), 2);
    std::vector<Recorder::Sample> power, busy;
    for (const auto& s : mac->wires) (s.wire == 0 ? power : busy).push_back(s);
    REQUIRE(power.size() == 2);  // one per valid reception start
    REQUIRE(busy.size() == 4);   // 1 at every rx start, 0 when the channel falls idle
    for (const auto& s : power) REQUIRE_THAT(s.value, WithinRel(expect, 1e-12));
    REQUIRE(busy[0].value == 1.0);
    REQUIRE(busy[1].value == 0.0);
    REQUIRE(busy[0].time == power[0].time);
    REQUIRE(busy[1].time == busy[0].time + SimTime::from_ms(8));  // 8000 bits at 1 Mbit/s
    (void)a;
}
