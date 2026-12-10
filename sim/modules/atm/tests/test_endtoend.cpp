// A whole ATM scenario through the process models: a source, AAL5 segmentation, one or more
// switches, reassembly and a sink. Then the two claims that matter most: CBR is protected from
// UBR in a real run, and the results do not depend on the partitioning or the thread count.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "atmnet.hpp"

using namespace netlab;
using namespace netlab::atm;
using namespace netlab::atm::testing;
using Catch::Matchers::WithinAbs;

namespace {

std::vector<double> values(const std::vector<process::Sample>& s) {
    std::vector<double> v;
    v.reserve(s.size());
    for (const process::Sample& x : s) v.push_back(x.value);
    return v;
}

// The population variance of the samples, which is what every reference statistic whose name
// ends in "Delay Variation" carries.
double variance(const std::vector<double>& v) {
    if (v.empty()) return 0;
    double m = 0;
    for (double x : v) m += x;
    m /= static_cast<double>(v.size());
    double ss = 0;
    for (double x : v) ss += (x - m) * (x - m);
    return ss / static_cast<double>(v.size());
}

double stdev(const std::vector<double>& v) {
    if (v.size() < 2) return 0;
    return std::sqrt(variance(v));
}

double spread(const std::vector<double>& v) {
    if (v.empty()) return 0;
    return *std::max_element(v.begin(), v.end()) - *std::min_element(v.begin(), v.end());
}

}  // namespace

TEST_CASE("an SDU crosses one switch and arrives whole") {
    // The source stops well before the horizon, so every cell it produced has drained and the
    // counts can be compared exactly rather than approximately.
    ScenarioConfig cfg;
    cfg.horizon = 1.5;
    cfg.switches = 1;
    Flow f;
    f.name = "single";
    f.interarrival = 0.01;  // 100 SDUs/s
    f.sdu_bits = 4096;      // 512 octets -> 520 with the trailer -> 528 -> 11 cells
    f.start = 0.0;
    f.stop = 1.005;
    cfg.flows = {f};

    const ScenarioResult r = run_scenario(cfg);
    REQUIRE(r.errors == 0);
    REQUIRE(r.flows.size() == 1);
    const FlowResult& fl = r.flows.front();

    const Aal5Sizing z = aal5_sizing(512);
    CHECK(z.cells == 11);
    CHECK(z.pdu_octets == 528);

    CHECK(fl.sdus_sent == 101);  // t = 0, 0.01, ..., 1.00 inclusive
    CHECK(fl.sdus_delivered == fl.sdus_sent);
    CHECK(fl.cells_sent == fl.sdus_sent * z.cells);
    CHECK(fl.cells_received == fl.cells_sent);
    CHECK(fl.reassembly_errors == 0);

    // The switch saw every cell on its ingress port and sent every one on the egress port.
    REQUIRE(r.switch_ports.size() == 1);
    REQUIRE(r.switch_ports[0].size() == 2);
    CHECK(r.switch_ports[0][0].cells_rcvd == fl.cells_sent);
    CHECK(r.switch_ports[0][0].bits_rcvd == fl.cells_sent * kCellBits);
    CHECK(r.switch_ports[0][1].cells_sent == fl.cells_sent);
    CHECK(r.switch_ports[0][1].bits_sent == fl.cells_sent * kCellBits);
    CHECK(r.switch_ports[0][0].cells_dropped == 0);
    CHECK(r.switch_ports[0][1].cells_dropped == 0);
    CHECK(r.switch_ports[0][0].unknown_vc == 0);
    CHECK(r.switch_backlog.at(0) == 0);
    // Nothing was lost, so every class's cell loss ratio is zero.
    for (double c : r.clr) CHECK(c == 0.0);
    // The default category is UBR, so that is the only class with delay samples.
    CHECK(r.class_cell_delay[4].size() == fl.cells_received);
    CHECK(r.class_cell_delay[0].empty());
}

TEST_CASE("the cell delay over a three-switch PVC is the serialisation and propagation it should be") {
    ScenarioConfig cfg;
    cfg.horizon = 0.6;
    cfg.switches = 3;
    cfg.link_delay = SimTime::from_us(100);
    Flow f;
    f.name = "chain";
    f.interarrival = 0.01;
    f.sdu_bits = 376;  // 47 octets -> 55 data octets -> 96 -> 2 cells
    f.stop = 0.505;
    cfg.flows = {f};

    const ScenarioResult r = run_scenario(cfg);
    REQUIRE(r.errors == 0);
    const FlowResult& fl = r.flows.front();
    CHECK(aal5_sizing(47).cells == 2);
    CHECK(fl.sdus_sent == 51);
    CHECK(fl.cells_sent == fl.sdus_sent * 2);
    CHECK(fl.sdus_delivered == fl.sdus_sent);
    CHECK(fl.reassembly_errors == 0);

    // Four links of 100 us plus four cell serialisations at OC-3 (2.726 us each): the host's
    // port, then one per switch, because a port hands the cell over when its last bit has gone.
    // The load is tiny, so queueing adds nothing and the minimum cell delay is exactly that sum.
    const double tx = static_cast<double>(kCellBits) / kRateOc3;
    const double floor_delay = 4 * 100e-6 + 4 * tx;
    const std::vector<double> cd = values(fl.cell_delays);
    REQUIRE(cd.size() == fl.cells_sent);
    const double smallest = *std::min_element(cd.begin(), cd.end());
    const double largest = *std::max_element(cd.begin(), cd.end());
    INFO("floor " << floor_delay << " smallest " << smallest << " largest " << largest);
    CHECK_THAT(smallest, WithinAbs(floor_delay, 5e-9));
    // The second cell of each PDU waits one extra serialisation behind the first, and no more:
    // the whole point of a bounded-delay path.
    CHECK_THAT(largest, WithinAbs(floor_delay + tx, 5e-9));
}

TEST_CASE("CBR is protected from UBR when the switch port is the bottleneck") {
    // One CBR flow and one greedy UBR flow meet on the same egress port, and the port is much
    // slower than the two sources together, so the queue fills and cells are really lost.
    ScenarioConfig cfg;
    cfg.horizon = 1.0;
    cfg.switches = 1;
    cfg.link_rate = kRateOc3;
    cfg.switch_rate = 4.0e6;  // 9433.96 cells/s on the egress port
    cfg.switch_buffer_cells = 2000;
    cfg.thresholds.efci = 1.0;
    cfg.thresholds.clp0_epd = 1.1;
    cfg.thresholds.clp1_epd = 1.1;
    cfg.thresholds.clp0_ppd = 1.1;
    cfg.thresholds.clp1_ppd = 1.1;

    Flow cbr;
    cbr.name = "cbr";
    cbr.category = ServiceCategory::Cbr;
    cbr.interarrival = 0.002;  // 500 SDUs/s
    cbr.sdu_bits = 376;        // 2 cells each -> 1000 cells/s
    cbr.vpi = 1;
    cbr.vci = 40;
    cbr.stop = 0.9;
    Flow ubr;
    ubr.name = "ubr";
    ubr.category = ServiceCategory::Ubr;
    ubr.interarrival = 0.0005;  // 2000 SDUs/s
    ubr.sdu_bits = 3000;        // 375 octets -> 383 -> 384 -> 8 cells -> 16000 cells/s offered
    ubr.vpi = 2;
    ubr.vci = 50;
    ubr.stop = 0.9;
    cfg.flows = {cbr, ubr};

    const ScenarioResult r = run_scenario(cfg);
    REQUIRE(r.errors == 0);
    REQUIRE(r.flows.size() == 2);
    const FlowResult& cbr_r = r.flows[0];
    const FlowResult& ubr_r = r.flows[1];

    // The egress port is port 2 of the switch (ports 0 and 1 face the two sources).
    REQUIRE(r.switch_ports[0].size() == 3);
    const AtmSwitch::PortCounters& egress = r.switch_ports[0][2];
    CHECK(egress.cells_dropped > 0);  // the port really was the bottleneck
    // Every cell the switch received was forwarded, dropped, or is still queued.
    CHECK(egress.cells_rcvd == 0);
    const std::uint64_t in = r.switch_ports[0][0].cells_rcvd + r.switch_ports[0][1].cells_rcvd;
    CHECK(in == egress.cells_sent + egress.cells_dropped + r.switch_backlog.at(0));
    CHECK(r.switch_ports[0][0].cells_dropped == 0);
    CHECK(r.switch_ports[0][1].cells_dropped == 0);

    // The CBR class lost nothing; the UBR class absorbed the whole shortfall. This is the
    // claim: strict category order means the slack comes out of UBR, not out of CBR.
    CHECK(r.clr[static_cast<std::size_t>(ServiceCategory::Cbr)] == 0.0);
    CHECK(r.clr[static_cast<std::size_t>(ServiceCategory::Ubr)] > 0.3);

    // The CBR flow's cell delay stays at the floor while the UBR flow's grows until the buffer
    // is full, because the backlog in front of a UBR cell is the whole queue.
    const std::vector<double> cbr_cd = values(r.class_cell_delay[static_cast<std::size_t>(ServiceCategory::Cbr)]);
    const std::vector<double> ubr_cd = values(r.class_cell_delay[static_cast<std::size_t>(ServiceCategory::Ubr)]);
    REQUIRE(cbr_cd.size() > 800);
    REQUIRE(ubr_cd.size() > 5000);
    const double tx_fast = static_cast<double>(kCellBits) / kRateOc3;
    const double tx_slow = static_cast<double>(kCellBits) / cfg.switch_rate;
    const double floor_delay = 2 * cfg.link_delay.seconds() + tx_fast + tx_slow;
    const double worst_cbr = *std::max_element(cbr_cd.begin(), cbr_cd.end());
    const double worst_ubr = *std::max_element(ubr_cd.begin(), ubr_cd.end());
    INFO("CBR worst " << worst_cbr << " floor " << floor_delay << " one slow slot " << tx_slow
                      << "; CBR spread " << spread(cbr_cd) << " UBR spread " << spread(ubr_cd)
                      << " UBR worst " << worst_ubr);
    // A CBR cell waits at most for the cell already in the server plus the other CBR cell of
    // its own PDU: two slow slots over the floor, and not a cell more.
    CHECK(worst_cbr <= floor_delay + 2 * tx_slow + 1e-9);
    // The UBR flow, by contrast, ends up waiting behind a nearly full buffer.
    CHECK(worst_ubr > 0.9 * cfg.switch_buffer_cells * tx_slow);
    CHECK(worst_ubr > 100 * worst_cbr);
    // And the delay variation follows: CBR is steady, UBR is not.
    CHECK(stdev(cbr_cd) < 2 * tx_slow);
    CHECK(stdev(ubr_cd) > 50 * stdev(cbr_cd));

    // Both sources offered what they were asked to, counted in whole PDUs.
    CHECK(cbr_r.cells_sent == cbr_r.sdus_sent * 2);
    CHECK(ubr_r.cells_sent == ubr_r.sdus_sent * 8);
}

TEST_CASE("the per-class cell delay variation statistic is the running variance of the class") {
    // The reference writes a delay and a delay-variation sample for every cell, and the
    // variation value is the VARIANCE of the delay samples so far - its own helper computes
    // sum(x^2)/n - mean^2 and nothing takes a square root of it, which is also why the name
    // carries no unit while every delay name ends in "(sec)". Check ours is the same quantity,
    // and that it is NOT the deviation: the two differ by orders of magnitude at these delays,
    // so a reader comparing the series against the reference would be badly wrong either way.
    ScenarioConfig cfg;
    cfg.horizon = 0.3;
    cfg.switches = 2;
    Flow f;
    f.name = "v";
    f.interarrival = 0.005;
    f.sdu_bits = 1024;
    f.stop = 0.25;
    cfg.flows = {f};
    const ScenarioResult r = run_scenario(cfg);
    REQUIRE(r.errors == 0);

    const std::size_t ubr = static_cast<std::size_t>(ServiceCategory::Ubr);
    const std::vector<double> d = values(r.class_cell_delay[ubr]);
    const std::vector<double> v = values(r.class_cell_cdv[ubr]);
    REQUIRE(d.size() > 100);
    REQUIRE(v.size() == d.size());
    // Recompute the variance over the whole series and compare with the last sample written.
    CHECK_THAT(v.back(), WithinAbs(variance(d), 1e-20));
    CHECK(v.front() == 0.0);  // one sample has no spread
    // The distinction is not academic at these magnitudes.
    const double sd = stdev(d);
    REQUIRE(sd > 1e-9);
    CHECK(v.back() < sd / 100.0);

    // The same series is written to the global statistic of the same name, because the
    // reference registers each ATM-group statistic both local and global (atm.md 9.1).
    const std::vector<double> gd = values(r.global_cell_delay);
    const std::vector<double> gv = values(r.global_cell_cdv);
    REQUIRE(gd.size() == d.size());
    REQUIRE(gv.size() == v.size());
    CHECK(gv.back() == v.back());
    CHECK(!r.global_aal5_delay.empty());
    CHECK(!r.global_aal5_dv.empty());
    CHECK_THAT(values(r.global_aal5_dv).back(), WithinAbs(variance(values(r.global_aal5_delay)), 1e-20));
}

TEST_CASE("a switch charges its VP/VC lookup delay to every cell it forwards") {
    // The reference hands a forwarded cell on with exactly the configured lookup delay
    // (atm.md fact F16), so the delay has to show up in the cell transfer delay of a real run.
    // Two runs of the same scenario, one with a lookup delay and one without: the difference
    // must be the delay, once per switch, and nothing else.
    ScenarioConfig base;
    base.horizon = 0.3;
    base.switches = 3;
    Flow f;
    f.name = "l";
    f.interarrival = 0.01;
    f.sdu_bits = 320;  // 40 octets -> one cell, so no cell ever waits behind its own PDU
    f.stop = 0.2;
    base.flows = {f};

    ScenarioConfig slow = base;
    slow.delays.vc_lookup = SimTime::from_us(6);
    slow.delays.vp_lookup = SimTime::from_us(2);

    const ScenarioResult fast_r = run_scenario(base);
    const ScenarioResult slow_r = run_scenario(slow);
    REQUIRE(fast_r.errors == 0);
    REQUIRE(slow_r.errors == 0);
    const std::vector<double> fast_d = values(fast_r.flows.front().cell_delays);
    const std::vector<double> slow_d = values(slow_r.flows.front().cell_delays);
    REQUIRE(fast_d.size() > 10);
    REQUIRE(slow_d.size() == fast_d.size());
    // Every hop is VC-switched here, and there are three of them.
    const double want = 3 * SimTime::from_us(6).seconds();
    const double fast_min = *std::min_element(fast_d.begin(), fast_d.end());
    const double slow_min = *std::min_element(slow_d.begin(), slow_d.end());
    INFO("floor without lookup " << fast_min << " with lookup " << slow_min);
    CHECK_THAT(slow_min - fast_min, WithinAbs(want, 1e-12));
    // And no cell is left behind in the switch when the run ends.
    for (std::uint32_t b : slow_r.switch_backlog) CHECK(b == 0);
    CHECK(slow_r.flows.front().sdus_delivered == slow_r.flows.front().sdus_sent);
}

TEST_CASE("a lookup delay does not disturb determinism over partitions and threads") {
    ScenarioConfig base;
    base.horizon = 0.3;
    base.switches = 3;
    base.delays.vc_lookup = SimTime::from_us(6);
    Flow a;
    a.name = "a";
    a.category = ServiceCategory::Cbr;
    a.interarrival = 0.001;
    a.sdu_bits = 800;
    Flow b;
    b.name = "b";
    b.vpi = 7;
    b.vci = 200;
    b.interarrival = 0.0004;
    b.sdu_bits = 3200;
    base.flows = {a, b};

    std::string want;
    for (std::uint32_t parts : {1u, 2u, 4u}) {
        for (std::uint32_t threads : {1u, 4u}) {
            ScenarioConfig cfg = base;
            cfg.partitions = parts;
            cfg.threads = threads;
            const ScenarioResult r = run_scenario(cfg);
            REQUIRE(r.errors == 0);
            const std::string got = r.signature();
            REQUIRE(got.size() > 1000);
            if (want.empty()) {
                want = got;
            } else {
                INFO("partitions " << parts << " threads " << threads);
                CHECK(got == want);
            }
        }
    }
}

TEST_CASE("the same scenario is bit-identical under 1, 2 and 4 partitions and 1 and 4 threads") {
    ScenarioConfig base;
    base.horizon = 0.4;
    base.switches = 3;
    base.switch_rate = 8.0e6;  // loaded enough that queues form and cells are lost
    base.switch_buffer_cells = 400;
    Flow a;
    a.name = "a";
    a.category = ServiceCategory::Cbr;
    a.interarrival = 0.002;
    a.sdu_bits = 376;
    a.vpi = 1;
    a.vci = 40;
    // 1000 cells/s offered against a 400 cell/s contract and almost no tolerance: the CBR
    // scheme's single bucket discards, which is the other half of the policer's behaviour.
    a.contract.pcr = 400;
    a.contract.pcr0 = 400;
    a.contract.cdvt = 0.0001;
    Flow b;
    b.name = "b";
    b.category = ServiceCategory::Ubr;
    b.interarrival = 0.0005;
    b.sdu_bits = 3000;
    b.vpi = 2;
    b.vci = 50;
    Flow c;
    c.name = "c";
    c.category = ServiceCategory::NrtVbr;
    c.interarrival = 0.001;
    c.sdu_bits = 1024;
    c.vpi = 3;
    c.vci = 60;
    c.contract.pcr = 5000;
    c.contract.pcr0 = 5000;
    c.contract.scr = 500;
    c.contract.scr0 = 500;
    c.contract.mbs = 10;
    c.contract.mbs0 = 10;
    c.contract.cdvt = 0.001;
    base.flows = {a, b, c};

    base.seed = 7;
    base.partitions = 1;
    base.threads = 1;
    const ScenarioResult ref = run_scenario(base);
    REQUIRE(ref.errors == 0);
    const std::string want = ref.signature();

    // The run has to be doing something, or the claim is empty: cells on three classes, cells
    // lost in a switch queue, cells discarded by a policer and cells tagged by another.
    REQUIRE(want.size() > 100000);
    REQUIRE(ref.flows.front().sdus_delivered > 50);
    std::uint64_t dropped = 0, discards = 0, tags = 0;
    for (const auto& ports : ref.switch_ports) {
        for (const auto& p : ports) {
            dropped += p.cells_dropped;
            discards += p.upc_discards;
            tags += p.upc_tags;
        }
    }
    INFO("reference run: " << dropped << " cells dropped, " << discards << " discarded and " << tags
                           << " tagged by a policer");
    REQUIRE(dropped > 0);
    REQUIRE(discards > 0);
    REQUIRE(tags > 0);
    for (std::size_t cat : {std::size_t{0}, std::size_t{2}, std::size_t{4}})
        REQUIRE(ref.class_cell_delay[cat].size() > 10);

    for (std::uint32_t parts : {1u, 2u, 4u}) {
        for (std::uint32_t threads : {1u, 4u}) {
            ScenarioConfig cfg = base;
            cfg.partitions = parts;
            cfg.threads = threads;
            const ScenarioResult got = run_scenario(cfg);
            INFO("partitions " << parts << " threads " << threads);
            CHECK(got.errors == 0);
            CHECK(got.signature() == want);
        }
    }
}

TEST_CASE("a different seed changes nothing, because nothing in the ATM module is random") {
    // Worth pinning: the ATM module makes no random draws at all. A statistic that moved with
    // the seed would mean a hidden source of randomness, which is exactly what a determinism
    // claim has to rule out.
    ScenarioConfig cfg;
    cfg.horizon = 0.3;
    cfg.seed = 1;
    const std::string a = run_scenario(cfg).signature();
    cfg.seed = 999;
    const std::string b = run_scenario(cfg).signature();
    CHECK(a == b);
    CHECK(a.size() > 1000);
}
