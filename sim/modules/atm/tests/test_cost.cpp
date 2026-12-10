// What the ATM module costs: events per second of wall clock, memory per node and per
// connection, and how both grow when the scenario does.
//
// Every test here is HIDDEN (the `[.cost]` tag): it measures wall clock and resident memory, and
// neither belongs in a gate - the machine is shared, the numbers move with the load, and a
// threshold on them would fail for reasons that have nothing to do with the model. Nothing here
// asserts a time. Run them deliberately:
//
//     netlab_atm_tests "[.cost]" --success
//
// and read the WARN lines. The figures in sim/docs/atm.md section 14.1 came from this file in a
// build configured with -DNETLAB_SANITIZE=OFF -DCMAKE_BUILD_TYPE=Release, because the default
// build is -O0 with ASan and UBSan and its timings say more about the sanitizer than the model.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "atmnet.hpp"

using namespace netlab;
using namespace netlab::atm;
using namespace netlab::atm::testing;

namespace {

// Resident set size in kibibytes, from /proc/self/statm (page count * page size). Linux only,
// which is where this project is built.
std::uint64_t rss_kib() {
    std::FILE* f = std::fopen("/proc/self/statm", "r");
    if (f == nullptr) return 0;
    unsigned long long size = 0, resident = 0;
    const int n = std::fscanf(f, "%llu %llu", &size, &resident);
    std::fclose(f);
    if (n != 2) return 0;
    return static_cast<std::uint64_t>(resident) * 4u;  // 4 KiB pages
}

struct Cost {
    double seconds = 0;
    std::uint64_t events = 0;
    std::uint64_t windows = 0;
    std::uint64_t max_outbox = 0;
    std::uint64_t rss_growth_kib = 0;
    std::uint64_t cells = 0;
    std::uint64_t sdus = 0;
};

Cost measure(const ScenarioConfig& cfg) {
    const std::uint64_t before = rss_kib();
    const auto t0 = std::chrono::steady_clock::now();
    const ScenarioResult r = run_scenario(cfg);
    const auto t1 = std::chrono::steady_clock::now();
    Cost c;
    c.seconds = std::chrono::duration<double>(t1 - t0).count();
    c.events = r.events;
    c.windows = r.windows;
    c.max_outbox = r.max_outbox;
    const std::uint64_t after = rss_kib();
    c.rss_growth_kib = after > before ? after - before : 0;
    for (const FlowResult& f : r.flows) {
        c.cells += f.cells_sent;
        c.sdus += f.sdus_sent;
    }
    return c;
}

std::string line(const std::string& label, const Cost& c) {
    const double eps = c.seconds > 0 ? static_cast<double>(c.events) / c.seconds : 0;
    return std::format("{}: {} events in {:.3f} s = {:.0f} events/s | {} cells | {} windows | "
                       "peak outbox {} | RSS +{} KiB",
                       label, c.events, c.seconds, eps, c.cells, c.windows, c.max_outbox,
                       c.rss_growth_kib);
}

// Three flows over `switches` switches, offered load scaled by `load`.
ScenarioConfig bench(int switches, int flows, double load) {
    ScenarioConfig cfg;
    cfg.horizon = 1.0;
    cfg.switches = switches;
    cfg.switch_rate = kRateOc3;
    cfg.link_rate = kRateOc3;
    cfg.switch_buffer_cells = 2000;
    cfg.flows.clear();
    for (int i = 0; i < flows; ++i) {
        Flow f;
        f.name = std::format("f{}", i);
        f.category = ServiceCategory::Ubr;
        f.interarrival = 0.001 / load;
        f.sdu_bits = 8000;  // 1000 octets -> 1008 -> 1056 -> 22 cells
        f.vpi = static_cast<std::uint32_t>(1 + i);
        f.vci = kFirstUserVci + static_cast<std::uint32_t>(10 * i);
        cfg.flows.push_back(f);
    }
    return cfg;
}

}  // namespace

TEST_CASE("cost: events per second and how it scales with nodes and with load", "[.cost]") {
    // One switch, one flow: the baseline.
    const Cost base = measure(bench(1, 1, 1.0));
    WARN(line("1 switch  1 flow   load 1x", base));

    // Double the nodes. The same traffic crosses twice as many switches, so the event count
    // should roughly double and the per-event cost should not change.
    const Cost two_sw = measure(bench(2, 1, 1.0));
    WARN(line("2 switches 1 flow  load 1x", two_sw));
    const Cost four_sw = measure(bench(4, 1, 1.0));
    WARN(line("4 switches 1 flow  load 1x", four_sw));
    const Cost eight_sw = measure(bench(8, 1, 1.0));
    WARN(line("8 switches 1 flow  load 1x", eight_sw));

    // Double the offered load. Twice the cells over the same topology.
    const Cost load2 = measure(bench(1, 1, 2.0));
    WARN(line("1 switch  1 flow   load 2x", load2));
    const Cost load4 = measure(bench(1, 1, 4.0));
    WARN(line("1 switch  1 flow   load 4x", load4));

    // More flows: the per-VC scheduler has more queues to scan per dequeue, which is the only
    // place in the module where per-cell work grows with the configuration.
    const Cost f4 = measure(bench(1, 4, 1.0));
    WARN(line("1 switch  4 flows  load 1x", f4));
    const Cost f8 = measure(bench(1, 8, 1.0));
    WARN(line("1 switch  8 flows  load 1x", f8));

    // Nothing here is a threshold; these two only catch a scenario that did not run.
    CHECK(base.events > 1000);
    CHECK(eight_sw.events > base.events);
}

TEST_CASE("cost: what a partitioned run buys, with max_run_ahead at its default of zero", "[.cost]") {
    // The process network leaves `end_lookahead` at 0, which the kernel turns into
    // `max_run_ahead = 0`: partitions then only run SIMULTANEOUS events concurrently. A thread
    // count above one therefore buys close to nothing on this model and costs barriers. This
    // test measures how much.
    ScenarioConfig cfg = bench(4, 4, 1.0);
    for (std::uint32_t parts : {1u, 2u, 4u, 8u}) {
        for (std::uint32_t threads : {1u, 4u}) {
            if (parts == 1 && threads == 4) continue;
            ScenarioConfig c = cfg;
            c.partitions = parts;
            c.threads = threads;
            const Cost m = measure(c);
            WARN(line(std::format("4 switches 4 flows partitions {} threads {}", parts, threads), m));
        }
    }
    CHECK(true);
}

TEST_CASE("cost: per-cell work against the number of VCs sharing an output port", "[.cost]") {
    // `PortQueues::dequeue` scans the VCs of a category in round-robin order until it finds one
    // with a cell, so a port carrying many mostly-idle VCs pays O(VCs) per cell served. The total
    // offered load is held constant here, so any change in events per second is that scan and not
    // extra traffic. If it falls roughly linearly with the VC count, the scan is the cost.
    for (int flows : {4, 16, 64, 128}) {
        ScenarioConfig cfg = bench(1, flows, 1.0);
        // Same total cells whatever the number of flows.
        for (Flow& f : cfg.flows) f.interarrival = 0.001 * static_cast<double>(flows) / 4.0;
        const Cost m = measure(cfg);
        WARN(line(std::format("1 switch, {:3d} VCs on the egress port, constant total load", flows), m));
    }
    CHECK(true);
}

TEST_CASE("cost: what a positive run-ahead buys", "[.cost]") {
    // The same benchmark with the kernel allowed to let partitions run ahead of each other, up to
    // a tenth of and then the whole of the smallest cross-partition stream delay (100 us).
    ScenarioConfig cfg = bench(4, 4, 1.0);
    for (SimTime ahead : {SimTime{}, SimTime::from_us(10), SimTime::from_us(100)}) {
        for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
            ScenarioConfig c = cfg;
            c.end_lookahead = ahead;
            c.partitions = 8;
            c.threads = threads;
            const Cost m = measure(c);
            WARN(line(std::format("8 partitions, run-ahead {} us, {} threads",
                                  ahead.ps() / 1000000, threads),
                      m));
        }
    }
    CHECK(true);
}

TEST_CASE("cost: memory per node, per connection and per cell in flight", "[.cost]") {
    // What a topology costs before anything runs. The networks are kept alive in a vector,
    // because measuring RSS around a build-and-destroy cycle measures the allocator's high-water
    // mark rather than the topology.
    {
        std::vector<std::unique_ptr<process::Network>> keep;
        auto build = [&keep](int switches) {
            clear_atm_setups();
            auto net = std::make_unique<process::Network>(process::NetworkConfig{});
            AtmBuilder b(*net);
            SwitchOptions so;
            std::vector<SwitchNode> sws;
            for (int i = 0; i < switches; ++i) sws.push_back(b.add_switch(std::format("s{}", i), 4, so, 0));
            for (int i = 0; i + 1 < switches; ++i) {
                REQUIRE(b.connect(sws[static_cast<std::size_t>(i)].ports[1],
                                  sws[static_cast<std::size_t>(i + 1)].ports[0], SimTime::from_us(10)));
            }
            b.commit();
            keep.push_back(std::move(net));
        };
        const std::uint64_t r0 = rss_kib();
        for (int i = 0; i < 20; ++i) build(2);
        const std::uint64_t r1 = rss_kib();
        for (int i = 0; i < 20; ++i) build(32);
        const std::uint64_t r2 = rss_kib();
        const double per_small = static_cast<double>(r1 - r0) / (20.0 * 2.0);
        const double per_large = static_cast<double>(r2 - r1) / (20.0 * 32.0);
        WARN(std::format("topology only, 20 networks each: 2 switches {:.1f} KiB a switch, "
                         "32 switches {:.1f} KiB a switch (+{} and +{} KiB total)",
                         per_small, per_large, r1 - r0, r2 - r1));
    }
    // And what a cross-connect costs, on one switch, built but not run.
    {
        std::vector<std::unique_ptr<process::Network>> keep;
        auto build = [&keep](int conns) {
            clear_atm_setups();
            auto net = std::make_unique<process::Network>(process::NetworkConfig{});
            AtmBuilder b(*net);
            SwitchNode sw = b.add_switch("s", 2, SwitchOptions{}, 0);
            for (int i = 0; i < conns; ++i) {
                (void)b.add_cross_connect(sw, 0, 1, kFirstUserVci + static_cast<std::uint32_t>(i), 1, 2,
                                          kFirstUserVci + static_cast<std::uint32_t>(i),
                                          ServiceCategory::Ubr);
            }
            b.commit();
            keep.push_back(std::move(net));
        };
        const std::uint64_t r0 = rss_kib();
        for (int i = 0; i < 10; ++i) build(10);
        const std::uint64_t r1 = rss_kib();
        for (int i = 0; i < 10; ++i) build(1010);
        const std::uint64_t r2 = rss_kib();
        WARN(std::format("cross-connects: 10 x 10 conns +{} KiB, 10 x 1010 conns +{} KiB, so about "
                         "{:.0f} bytes a connection",
                         r1 - r0, r2 - r1, static_cast<double>(r2 - r1) * 1024.0 / (10.0 * 1000.0)));
    }

    // The statistics are the dominant run-time cost: every op_stat_write keeps its sample
    // forever, and the switch writes thirteen samples per cell (received packets and bits as a
    // 1-then-0 pair, sent likewise, plus all five class cell-loss ratios).
    auto run_cost = [](double load) {
        ScenarioConfig cfg = bench(1, 1, load);
        const std::uint64_t before = rss_kib();
        const ScenarioResult r = run_scenario(cfg);
        const std::uint64_t after = rss_kib();
        std::uint64_t samples = 0;
        for (const auto& [key, s] : r.all_stats) samples += s.size();
        return std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>{
            after > before ? after - before : 0, samples, r.flows.front().cells_sent};
    };
    const auto [rss1, samples1, cells1] = run_cost(1.0);
    const auto [rss4, samples4, cells4] = run_cost(4.0);
    WARN(std::format("one switch, {} cells: +{} KiB and {} statistic samples ({:.1f} samples a cell)",
                     cells1, rss1, samples1,
                     cells1 > 0 ? static_cast<double>(samples1) / static_cast<double>(cells1) : 0.0));
    WARN(std::format("one switch, {} cells: +{} KiB and {} statistic samples ({:.1f} samples a cell)",
                     cells4, rss4, samples4,
                     cells4 > 0 ? static_cast<double>(samples4) / static_cast<double>(cells4) : 0.0));
    CHECK(cells4 > cells1);
}
