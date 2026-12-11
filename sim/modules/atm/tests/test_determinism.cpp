// Determinism, harder than the module's own claim.
//
// The builder's test compares a signature built from a hand-picked list of statistics over three
// partition counts and two thread counts. Three things were missing and each of them is a way a
// real divergence could have hidden:
//
//  * the eleven `ATM Switch.*` statistics were in no signature at all, so a switch-side series
//    could have reordered without any test noticing;
//  * only the LAST switch's cell loss ratios were kept (`r.clr[c]` is assigned, not accumulated,
//    inside the loop over switches), so a difference in any earlier switch was invisible;
//  * 8 partitions and 2 or 8 threads were never tried, and neither was running one configuration
//    again after another had left static state behind.
//
// `full_signature()` closes the first two; the tests below close the third.
#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <new>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "atmnet.hpp"
#include "netlab/atm/scenario.hpp"

using namespace netlab;
using namespace netlab::atm;
using namespace netlab::atm::testing;

namespace {

// The same loaded scenario the module's own determinism test uses: three flows of three service
// categories over three switches, a port slow enough that queues build and cells are lost, one
// contract that discards and one that tags.
ScenarioConfig loaded_three_flow() {
    ScenarioConfig base;
    base.horizon = 0.4;
    base.switches = 3;
    base.switch_rate = 8.0e6;
    base.switch_buffer_cells = 400;
    base.seed = 7;
    Flow a;
    a.name = "a";
    a.category = ServiceCategory::Cbr;
    a.interarrival = 0.002;
    a.sdu_bits = 376;
    a.vpi = 1;
    a.vci = 40;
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
    return base;
}

// A signature is hundreds of kilobytes. Comparing the strings directly makes a failure unreadable
// (and a megabyte of Catch2 output), so compare and report the first place they part company.
std::string first_difference(const std::string& want, const std::string& got) {
    const std::size_t n = std::min(want.size(), got.size());
    std::size_t i = 0;
    while (i < n && want[i] == got[i]) ++i;
    if (i == n && want.size() == got.size()) return {};
    const std::size_t from = i > 120 ? i - 120 : 0;
    return std::format("first difference at byte {} of {}/{}\n  want ...{}\n   got ...{}", i, want.size(),
                       got.size(), want.substr(from, 240), got.substr(from, 240));
}

std::size_t distinct_partitions(const ScenarioResult& r) {
    std::set<kernel::PartitionId> p(r.node_partitions.begin(), r.node_partitions.end());
    return p.size();
}

}  // namespace

TEST_CASE("every statistic of the loaded scenario is identical for 1, 2, 4 and 8 partitions and threads") {
    // The full sweep - horizon 0.4 s, partitions 1/2/4/8 crossed with threads 1/2/4/8, all
    // sixteen - was run once during the review and passed; it costs 5 minutes under ASan, which
    // is too much for a gate that runs on every build. What is committed is the same comparison
    // over a shorter horizon and the corners of the grid: 1 thread and 8 threads against 2, 4 and
    // 8 partitions. See sim/docs/atm.md section 13 for the full measurement.
    ScenarioConfig base = loaded_three_flow();
    base.horizon = 0.15;
    base.partitions = 1;
    base.threads = 1;
    const ScenarioResult ref = run_scenario(base);
    REQUIRE(ref.errors == 0);
    const std::string want = ref.full_signature();

    // The signature has to carry the switch statistics the old one left out, or this test is the
    // old test again under a new name.
    REQUIRE(want.size() > 60000);
    bool saw_switch_stat = false;
    bool saw_global_clr = false;
    for (const auto& [key, samples] : ref.all_stats) {
        if (key.find("ATM Switch.Queuing Delay") != std::string::npos && !samples.empty()) saw_switch_stat = true;
        if (key.find("(global)|ATM.CBR Cell Loss Ratio") != std::string::npos && !samples.empty()) {
            saw_global_clr = true;
        }
    }
    REQUIRE(saw_switch_stat);
    REQUIRE(saw_global_clr);
    REQUIRE(ref.clr_per_switch.size() == 3);
    REQUIRE_FALSE(ref.vc_counters.empty());

    for (std::uint32_t parts : {1u, 2u, 4u, 8u}) {
        for (std::uint32_t threads : {1u, 8u}) {
            ScenarioConfig cfg = base;
            cfg.partitions = parts;
            cfg.threads = threads;
            const ScenarioResult got = run_scenario(cfg);
            INFO("partitions " << parts << " threads " << threads);
            CHECK(got.errors == 0);
            CHECK(got.late_cancels == 0);
            CHECK(first_difference(want, got.full_signature()).empty());
            INFO(first_difference(want, got.full_signature()));
            // And the partitioning really is different, or the comparison is several runs of one
            // simulation. 7 nodes: with 8 partitions they land in 5 distinct ones.
            if (parts == 1) {
                CHECK(distinct_partitions(got) == 1);
            } else {
                CHECK(distinct_partitions(got) >= 2);
            }
        }
    }
}

TEST_CASE("the same configuration run again after other configurations gives the same answer") {
    // A cached value that survives a run, or a static registry that is not fully reset, shows up
    // here and nowhere else: every determinism test that runs each configuration exactly once,
    // in a fixed order, is blind to it.
    ScenarioConfig base = loaded_three_flow();
    base.horizon = 0.1;
    base.partitions = 1;
    base.threads = 1;
    const std::string first = run_scenario(base).full_signature();
    REQUIRE(first.size() > 30000);

    ScenarioConfig other = base;
    other.partitions = 4;
    other.threads = 4;
    (void)run_scenario(other);
    other.partitions = 2;
    other.threads = 1;
    (void)run_scenario(other);
    // A completely different topology in between, so the static setup registry is rewritten.
    ScenarioConfig small;
    small.horizon = 0.05;
    (void)run_scenario(small);

    const std::string again = run_scenario(base).full_signature();
    INFO(first_difference(first, again));
    CHECK(first_difference(first, again).empty());
}

TEST_CASE("the configured connection-lookup delay is charged to every cell") {
    // `AtmSwitch::lookup_delay` existed, the scenario format parsed `vc_lookup=` / `vp_lookup=`
    // and `sim/docs/atm.md` claimed fact F16 was reproduced - but no code path ever added the
    // lookup time to a cell's journey, and the only test of it called the getter. A switch
    // configured with a 20 us lookup behaved exactly like one configured with none.
    const double tx = static_cast<double>(kCellBits) / kRateOc3;
    auto floor_of = [&](SimTime vc_lookup) {
        ScenarioConfig cfg;
        cfg.horizon = 0.3;
        cfg.switches = 1;
        cfg.link_delay = SimTime::from_us(100);
        cfg.delays.vc_lookup = vc_lookup;
        Flow f;
        f.name = "probe";
        f.interarrival = 0.01;  // far below the line rate: no queueing anywhere
        f.sdu_bits = 376;       // 2 cells
        f.stop = 0.2;
        cfg.flows = {f};
        const ScenarioResult r = run_scenario(cfg);
        REQUIRE(r.errors == 0);
        REQUIRE(r.link_failures == 0);
        REQUIRE(r.flows.front().sdus_delivered == r.flows.front().sdus_sent);
        std::vector<double> d;
        for (const process::Sample& s : r.flows.front().cell_delays) d.push_back(s.value);
        REQUIRE(d.size() == r.flows.front().cells_sent);
        return *std::min_element(d.begin(), d.end());
    };

    // Two links of 100 us and two cell serialisations (the host's port and the switch's).
    const double without = floor_of(SimTime{});
    REQUIRE_THAT(without, Catch::Matchers::WithinAbs(2 * 100e-6 + 2 * tx, 1e-12));

    // The same journey plus one connection lookup, because the cell crosses one switch.
    const double with20 = floor_of(SimTime::from_us(20));
    CHECK_THAT(with20 - without, Catch::Matchers::WithinAbs(20e-6, 1e-12));
    const double with6 = floor_of(SimTime::from_us(6));
    CHECK_THAT(with6 - without, Catch::Matchers::WithinAbs(6e-6, 1e-12));
}

TEST_CASE("a lookup delay does not break determinism over partitions and threads") {
    ScenarioConfig base = loaded_three_flow();
    base.horizon = 0.1;
    base.delays.vc_lookup = SimTime::from_us(5);
    base.delays.vp_lookup = SimTime::from_us(2);
    base.partitions = 1;
    base.threads = 1;
    const std::string want = run_scenario(base).full_signature();
    REQUIRE(want.size() > 30000);
    for (std::uint32_t parts : {4u, 8u}) {
        for (std::uint32_t threads : {4u}) {
            ScenarioConfig cfg = base;
            cfg.partitions = parts;
            cfg.threads = threads;
            INFO("partitions " << parts << " threads " << threads);
            const std::string got = run_scenario(cfg).full_signature();
            INFO(first_difference(want, got));
            CHECK(first_difference(want, got).empty());
        }
    }
}

TEST_CASE("the results do not move when the partitions are allowed to run ahead of each other") {
    // This is the determinism test with teeth, and the module did not have it.
    //
    // `process::NetworkConfig::end_lookahead` defaults to 0, which the process module hands to
    // the kernel as `max_run_ahead = 0`: partitions then execute only SIMULTANEOUS events
    // concurrently. Measured on the four-switch, four-flow benchmark in a release build, a
    // 1-second run is one window at one partition and 446001 windows at two or more - one barrier
    // per distinct event time - and four threads came out 3.3x SLOWER than one. So a "4 threads"
    // result at the default setting proves far less than it sounds: there is almost nothing for
    // two threads to do at the same time.
    //
    // With a positive run-ahead below the smallest cross-partition stream delay (the links are
    // 100 us) the partitions really do work in parallel, and THAT is where a reordering would
    // show. The answers must not move.
    // The full sweep - run-ahead 1, 50 and 100 us crossed with 2, 4 and 8 partitions and 1, 4 and
    // 8 threads, all twenty-seven - was run once during the review and passed. What is committed
    // is the two extreme run-aheads against the two extreme partition counts at 8 threads.
    ScenarioConfig base = loaded_three_flow();
    base.horizon = 0.1;
    base.partitions = 1;
    base.threads = 1;
    const std::string want = run_scenario(base).full_signature();
    REQUIRE(want.size() > 30000);

    for (SimTime ahead : {SimTime::from_us(1), SimTime::from_us(100)}) {
        for (std::uint32_t parts : {2u, 8u}) {
            for (std::uint32_t threads : {8u}) {
                ScenarioConfig cfg = base;
                cfg.end_lookahead = ahead;
                cfg.partitions = parts;
                cfg.threads = threads;
                const ScenarioResult got = run_scenario(cfg);
                INFO("run-ahead " << ahead.ps() << " ps, partitions " << parts << " threads " << threads);
                INFO(first_difference(want, got.full_signature()));
                CHECK(got.errors == 0);
                CHECK(got.late_cancels == 0);
                CHECK(first_difference(want, got.full_signature()).empty());
                // And the run-ahead really did widen the windows, or this is the old test again.
                CHECK(got.windows > 1);
            }
        }
    }
}

TEST_CASE("a run-ahead wide enough to overlap the partitions really does fewer windows") {
    // The companion fact: the number of windows falls sharply once the partitions are allowed to
    // run ahead. Without this, the test above could be passing because the run-ahead changed
    // nothing at all.
    ScenarioConfig base = loaded_three_flow();
    base.horizon = 0.05;
    base.partitions = 4;
    base.threads = 1;
    const ScenarioResult tight = run_scenario(base);
    ScenarioConfig wide = base;
    wide.end_lookahead = SimTime::from_us(100);
    const ScenarioResult loose = run_scenario(wide);
    INFO("windows: " << tight.windows << " at run-ahead 0, " << loose.windows << " at 100 us");
    CHECK(tight.events == loose.events);
    CHECK(loose.windows < tight.windows / 10);
}

TEST_CASE("a scenario link with no delay is refused instead of silently vanishing") {
    // Before the fix: `AtmBuilder::connect` discarded the kernel's refusal. With `partitions 1`
    // a delay-less link worked; with `partitions 2` the two ends landed in different partitions,
    // the kernel refused the stream for having no lookahead, nothing reported it, and the
    // scenario ran with the link missing - 0 cells delivered instead of 1006, from the same file.
    constexpr std::string_view text = R"(
partitions 2
duration 0.5
switch sw ports=2 rate=155.52M
host src rate=155.52M
host dst rate=155.52M
link src:0 sw:0
link dst:0 sw:1 delay=100us
vc v host=src vpi=1 vci=40 category=cbr
xc sw in=0/1/40 out=1/2/140 category=cbr
term dst vpi=2 vci=140 category=cbr
source src vc=v interarrival=0.002 size=376 start=0 stop=0.4
sink dst
)";
    auto r = Scenario::parse(text);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().line == 7);
    CHECK(r.error().message.find("delay>0") != std::string::npos);

    // With a delay it parses, runs and delivers, at one partition and at two.
    auto with_delay = [text](std::uint32_t parts) {
        clear_atm_setups();
        std::string t(text);
        const std::size_t at = t.find("link src:0 sw:0");
        t.replace(at, std::string_view("link src:0 sw:0").size(), "link src:0 sw:0 delay=100us");
        t.replace(t.find("partitions 2"), std::string_view("partitions 2").size(),
                  std::format("partitions {}", parts));
        auto s = Scenario::parse(t);
        REQUIRE(s.has_value());
        REQUIRE((*s)->run() == 0);
        const AtmUniProcess* d = (*s)->host_process("dst");
        REQUIRE(d != nullptr);
        return d->cells_received();
    };
    const std::uint64_t one = with_delay(1);
    CHECK(one > 300);
    CHECK(with_delay(2) == one);
    clear_atm_setups();
}

TEST_CASE("a network built where a destroyed one used to live does not inherit its setups") {
    // The setup registry used to be keyed by the network's ADDRESS. A network destroyed without
    // `clear_atm_setups_for` - which only `Scenario`'s destructor calls, not `AtmBuilder`'s -
    // left its entries in a process-global map, and a later network at the same address found
    // them: a module whose own setup had never been installed silently adopted a dead scenario's
    // ports, cross-connects, policers and weights.
    //
    // Placement-new into one buffer makes the two networks share an address with certainty rather
    // than hoping the allocator reuses the block, so this is a deterministic reproduction and not
    // an allocator-dependent one.
    clear_atm_setups();
    alignas(process::Network) static unsigned char storage[sizeof(process::Network)];
    void* const slot = static_cast<void*>(storage);

    process::ObjId first_module = process::kInvalidObjId;
    {
        auto* a = new (slot) process::Network(process::NetworkConfig{});
        AtmBuilder b(*a);
        SwitchNode sw = b.add_switch("gone", 4, SwitchOptions{}, 0);
        REQUIRE(sw.module != process::kInvalidObjId);
        REQUIRE(b.add_cross_connect(sw, 0, 1, 40, 1, 2, 140, ServiceCategory::Cbr) >= 0);
        b.commit();
        first_module = sw.module;
        REQUIRE(switch_setup_of(*a, first_module) != nullptr);
        // Deliberately NOT cleared: that is the mistake being guarded against.
        a->~Network();
    }

    auto* b2 = new (slot) process::Network(process::NetworkConfig{});
    register_models(*b2);
    // The same build order, so this module gets the same objid the dead switch had.
    process::ModuleAttrs attrs;
    attrs.process_model = std::string(model::atm_switch);
    const auto node = b2->add_node("fresh", 0);
    REQUIRE(node.has_value());
    const auto mod = b2->add_module(*node, "ATM_switch", process::ModuleKind::Processor, attrs);
    REQUIRE(mod.has_value());
    REQUIRE(*mod == first_module);

    // Nothing was ever registered for THIS network, so the lookup must miss.
    CHECK(switch_setup_of(*b2, *mod) == nullptr);
    (void)b2->run_until(SimTime::from_ms(1));
    const AtmSwitchProcess* p = switch_process_of(*b2, *mod);
    REQUIRE(p != nullptr);
    // And the switch must have no ports and no connections, not the dead scenario's four.
    CHECK(p->fabric().port_count() == 0);
    b2->~Network();
    clear_atm_setups();
}

TEST_CASE("a host whose formats were never registered says so instead of registering them mid-run") {
    // `AtmUniProcess::init_enter` used to call `register_formats` on the network's shared
    // `packet::FormatRegistry`, and `init_enter` runs as a begin-simulation EVENT - so two hosts
    // in different partitions reach it concurrently at t = 0 and the registry is a plain vector
    // plus map with no lock. It never fired in the module's own tests because `register_models`
    // had always put the formats there first and the call stopped at `find`; a caller that
    // registers the model by hand, as here, is the path that would have written to the registry
    // from inside a parallel run.
    clear_atm_setups();
    process::Network net({.partitions = 2, .threads = 2});
    // The model by hand, deliberately WITHOUT register_models and therefore without the formats.
    REQUIRE(net.models().add<AtmUniProcess>("atm_uni").has_value());
    REQUIRE(net.formats().find(fmt_name::cell) == nullptr);

    process::ModuleAttrs a;
    a.process_model = "atm_uni";
    const auto node = net.add_node("h", 0);
    REQUIRE(node.has_value());
    const auto mod = net.add_module(*node, "aal5", process::ModuleKind::Processor, a);
    REQUIRE(mod.has_value());
    HostSetup setup;
    setup.port.rate_bps = kRateOc3;
    set_host_setup(net, *mod, setup);

    (void)net.run_until(SimTime::from_ms(1));
    // No format was created behind the kernel's back, and the reason is in the log.
    CHECK(net.formats().find(fmt_name::cell) == nullptr);
    bool said_so = false;
    for (const std::string& l : net.logs()) {
        if (l.find("is not registered") != std::string::npos) said_so = true;
    }
    CHECK(said_so);
    clear_atm_setups();
}

TEST_CASE("two different seeds give the same statistics, because the module draws no random numbers") {
    ScenarioConfig cfg = loaded_three_flow();
    cfg.horizon = 0.1;
    cfg.seed = 1;
    const std::string a = run_scenario(cfg).full_signature();
    cfg.seed = 123456789;
    const std::string b = run_scenario(cfg).full_signature();
    INFO(first_difference(a, b));
    CHECK(first_difference(a, b).empty());
    CHECK(a.size() > 30000);
}

TEST_CASE("clearing the setup registry mid-run does not take a running network's configuration away") {
    // Every process keeps a raw view of its setup for the whole run and dereferences it on every
    // cell, so whatever the registry hands out has to outlive the run. It used to hand out a
    // pointer into a map node: `clear_atm_setups()` - which every test in this module calls
    // before it builds - destroyed the node and left any process still running dereferencing
    // freed memory on its next cell. Nothing in the suite triggered it, because run_scenario
    // builds and runs inside one function; a caller that keeps a network alive across a second
    // build does. The registry now hands out a shared pointer, so the process keeps its own
    // configuration alive. Under AddressSanitizer this test is the proof: with the old code the
    // second run_until reads freed memory.
    clear_atm_setups();
    constexpr std::string_view kText = R"(
seed 3
duration 1.2

switch sw ports=2 rate=155.52M buffer=2000
host src rate=155.52M buffer=10000
host dst rate=155.52M buffer=10000

link src:0 sw:0 delay=100us
link dst:0 sw:1 delay=100us

vc cbr1 host=src vpi=1 vci=40 category=cbr
xc sw in=0/1/40 out=1/2/140 category=cbr
term dst vpi=2 vci=140 category=cbr

source src vc=cbr1 interarrival=0.002 size=376 start=0 stop=1.005
sink dst
)";
    auto parsed = Scenario::parse(kText);
    REQUIRE(parsed.has_value());
    Scenario& sc = **parsed;

    // Far enough that init has run and every process has taken its setup.
    REQUIRE(sc.net().run_until(SimTime::from_ms(20), false).has_value());
    const AtmUniProcess* dst = sc.host_process("dst");
    REQUIRE(dst != nullptr);
    const std::uint64_t early = dst->cells_received();
    REQUIRE(early > 0);

    // The hazard: another build in the same process wipes the registry while this one runs.
    clear_atm_setups();

    REQUIRE(sc.net().run_until(SimTime::from_ms(400)).has_value());
    // And the run carries on switching cells with the configuration it already holds.
    CHECK(dst->cells_received() > early);
    CHECK(dst->reassembly_errors() == 0);
    clear_atm_setups();
}

// Hidden, like the cost tests: eight switches at a real run-ahead over four partition counts is
// a minute of work and the gate already carries the shorter sweep above. Run it with
// `netlab_atm_tests "[.wide]"`; the result is recorded in sim/docs/atm.md section 13.1.
TEST_CASE("the widest scenario the harness builds is identical over 1, 2, 4 and 8 partitions",
          "[.wide]") {
    ScenarioConfig base = loaded_three_flow();
    base.horizon = 0.3;
    base.switches = 8;                           // 10 nodes, so 8 partitions are all occupied
    base.end_lookahead = SimTime::from_us(100);  // the link delay, so partitions really overlap
    base.delays.vc_lookup = SimTime::from_us(5);
    base.delays.vp_lookup = SimTime::from_us(2);
    base.partitions = 1;
    base.threads = 1;
    const ScenarioResult ref = run_scenario(base);
    REQUIRE(ref.errors == 0);
    REQUIRE(ref.clr_per_switch.size() == 8);
    const std::string want = ref.full_signature();

    for (std::uint32_t parts : {2u, 4u, 8u}) {
        ScenarioConfig cfg = base;
        cfg.partitions = parts;
        cfg.threads = 8;
        const ScenarioResult got = run_scenario(cfg);
        INFO("partitions " << parts);
        CHECK(got.errors == 0);
        CHECK(got.late_cancels == 0);
        CHECK(distinct_partitions(got) >= 2);
        // More than one window, or the run-ahead did not take and nothing overlapped.
        CHECK(got.windows > 1);
        CHECK(first_difference(want, got.full_signature()).empty());
        INFO(first_difference(want, got.full_signature()));
    }
}
