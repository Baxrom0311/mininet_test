// Determinism, concurrency and cost, audited rather than asserted.
//
// tests/test_determinism.cpp already compares digests across partition and thread counts, but it
// constructs its network with `NetworkConfig::end_lookahead` left at its default of zero, which
// sets the kernel's `max_run_ahead` to zero as well: in that mode partitions of a parallel run
// only ever execute *simultaneous* events together, so a parallel run walks the same global time
// line as a serial one and a real run-ahead bug cannot show. The cases here re-run the same kind
// of scenario with the run-ahead both finite (one link delay) and unbounded, which is where
// partitions genuinely diverge in simulation time, and they go up to 8 partitions and 8 threads.
//
// They also check two things no digest comparison can:
//   - that an independent half of the network added beside another half changes nothing about the
//     first half (the "adding a node must not perturb another node" requirement; this module draws
//     no random numbers, so the statement is about statistics, not streams);
//   - that the policer's interval lattice survives a frame and its own Tc timer landing on the
//     same picosecond in either order, which is a tie the FSM resolves one way and the reference
//     may resolve the other;
//   - that the policing result does not change when the module above the FRAD is registered
//     before the FRAD rather than after it. The event key is (time, priority, source_id,
//     sequence_no), so at a tie between the FRAD's own Tc self interrupt and a frame arriving from
//     the module above, the smaller module id wins - which is decided by the order a model builder
//     happened to create the two modules in. That order is not part of the model, so no measured
//     quantity may depend on it.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <format>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "frnet.hpp"
#include "ipnet.hpp"
#include "netlab/ip/types.hpp"

using namespace netlab;
using namespace netlab::framerelay;
using namespace netlab::framerelay::testing;

namespace {

// Everything a run produced, as text, keyed by the hierarchical NAME of each module rather than
// by its position in the registration order, and sorted - so two networks built in a different
// order are still comparable. Includes the reported errors, which `logs()` does not carry.
std::string digest(process::Network& net, const std::string& only_prefix = {}) {
    std::vector<std::string> blocks;
    for (const auto& m : net.modules()) {
        const std::string name = m->hname();
        if (!only_prefix.empty() && name.find(only_prefix) == std::string::npos) continue;
        std::string out = std::format("module {}\n", name);
        std::vector<std::string> stats;
        for (const auto& st : m->stats()) {
            std::string s = std::format("  stat {} [{}] {}\n", st.name, st.dim_index,
                                        st.scope == process::StatScope::Local ? "local" : "global");
            for (const auto& sm : st.samples) s += std::format("    {} {}\n", sm.time.ps(), sm.value);
            stats.push_back(std::move(s));
        }
        std::sort(stats.begin(), stats.end());
        for (const std::string& s : stats) out += s;
        for (const auto& sc : m->scalars()) out += std::format("  scalar {} {}\n", sc.name, sc.value);
        blocks.push_back(std::move(out));
    }
    std::sort(blocks.begin(), blocks.end());
    std::string all;
    for (const std::string& b : blocks) all += b;
    if (only_prefix.empty()) {
        for (const std::string& name : net.global_stat_names()) {
            all += std::format("global {}\n", name);
            for (const auto& sm : net.global_stat(name)) all += std::format("  {} {}\n", sm.time.ps(), sm.value);
        }
        for (const std::string& line : net.logs()) all += std::format("log {}\n", line);
        for (const auto& e : net.errors()) all += std::format("err {} {}\n", e.time.ps(), e.message);
    }
    return all;
}

// One "cell": two FRADs, a switch they share, and a second switch behind a DS0 bottleneck, with
// four PVCs covering every rate-enforcement mode the module has. `tag` prefixes every node name
// so two cells can live in one network without colliding, and `part` decides the partitions.
//
//   <tag>a --T1--\                                   /--T1-- <tag>c
//                 <tag>s1 --DS0-- <tag>s2 --T1-- <tag>s3
//   <tag>b --T1--/                                   \--T1-- <tag>d
struct Cell {
    ObjId a{}, b{}, c{}, d{}, s1{}, s2{}, s3{};

    Cell(Net& net, const std::string& tag, const std::vector<std::uint32_t>& part, std::size_t base) {
        auto P = [&](std::size_t i) { return part[(base + i) % part.size()]; };

        AccessConfig ca;  // policed well above its CIR: tags and drops
        ca.pvcs = {pvc(16, 64'000, 6400, 3200, 0, tag + " a to c")};
        ca.default_rate_bps = kRateT1;
        AccessConfig cb;  // zero CIR: every frame tagged, none dropped
        cb.pvcs = {pvc(17, 0, 0, 0, 0, tag + " b to d")};
        cb.default_rate_bps = kRateT1;
        AccessConfig cc;  // shaped with a bounded queue: frames wait, and some are refused
        {
            AccessPvc p = pvc(300, 64'000, 6400, 3200, 0, tag + " c to a");
            p.traffic_shaping = true;
            p.shaping_queue_frames = 8;
            cc.pvcs = {p};
        }
        cc.default_rate_bps = kRateT1;
        AccessConfig cd;  // generously policed
        cd.pvcs = {pvc(301, 1'000'000, 100'000, 0, 0, tag + " d to b")};
        cd.default_rate_bps = kRateT1;

        // The send instants are deliberately chosen so that some of them land exactly on a Tc
        // boundary (Tc is 100 ms for a, c and d): 0.100 s for a, 0.200 s for c and for d. That is
        // the frame-versus-timer tie the policer has to survive.
        a = net.add_access(tag + "a", ca, 1, {SendSpec{0.10, 120, 0.0005, 928, 0}}, P(0)).fr;
        b = net.add_access(tag + "b", cb, 1, {SendSpec{0.12, 80, 0.001, 1928, 0}}, P(1)).fr;
        c = net.add_access(tag + "c", cc, 1, {SendSpec{0.15, 40, 0.002, 928, 0}}, P(2)).fr;
        d = net.add_access(tag + "d", cd, 1, {SendSpec{0.17, 60, 0.001, 428, 0}}, P(3)).fr;

        SwitchConfig c1;
        c1.port_count = 3;
        c1.port_rate_bps = {kRateT1, kRateT1, kRateDs0};
        c1.default_rate_bps = kRateT1;
        c1.buffer_capacity_bits = 60'000;
        c1.table = {{0, 16, 2, 400}, {1, 17, 2, 401}, {2, 400, 0, 16}, {2, 401, 1, 17}};
        SwitchConfig c2;
        c2.port_count = 2;
        c2.port_rate_bps = {kRateDs0, kRateT1};
        c2.default_rate_bps = kRateT1;
        c2.buffer_capacity_bits = 60'000;
        c2.table = {{0, 400, 1, 500}, {0, 401, 1, 501}, {1, 500, 0, 400}, {1, 501, 0, 401}};
        SwitchConfig c3;
        c3.port_count = 3;
        c3.default_rate_bps = kRateT1;
        c3.buffer_capacity_bits = 60'000;
        c3.table = {{0, 500, 1, 300}, {0, 501, 2, 301}, {1, 300, 0, 500}, {2, 301, 0, 501}};

        s1 = net.add_switch(tag + "s1", c1, P(4));
        s2 = net.add_switch(tag + "s2", c2, P(5));
        s3 = net.add_switch(tag + "s3", c3, P(6));

        REQUIRE(net.link(a, 0, s1, 0, sec(0.001)));
        REQUIRE(net.link(b, 0, s1, 1, sec(0.001)));
        REQUIRE(net.link(s1, 2, s2, 0, sec(0.002)));
        REQUIRE(net.link(s2, 1, s3, 0, sec(0.002)));
        REQUIRE(net.link(s3, 1, c, 0, sec(0.001)));
        REQUIRE(net.link(s3, 2, d, 0, sec(0.001)));
    }
};

struct RunSpec {
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;
    SimTime run_ahead{};  // NetworkConfig::end_lookahead, i.e. kernel::Config::max_run_ahead
    int cells = 2;
    bool reverse_order = false;
};

// Evidence, from the kernel itself, about how the last `run()` was cut into windows. A parallel
// run that walks the same global time line as a serial one proves nothing about run-ahead, so a
// determinism case that claims to have opened the run-ahead has to be able to show that it did.
SimTime g_observed_run_ahead{};
std::uint64_t g_windows = 0;

std::string run(const RunSpec& r, const std::string& only_prefix = {}) {
    std::vector<std::uint32_t> part(14);
    for (std::size_t i = 0; i < part.size(); ++i) part[i] = static_cast<std::uint32_t>(i) % r.partitions;
    Net net(process::NetworkConfig{7, r.partitions, r.threads, r.run_ahead});
    std::vector<std::string> tags;
    for (int k = 0; k < r.cells; ++k) tags.push_back(std::format("x{}", k));
    if (r.reverse_order) std::reverse(tags.begin(), tags.end());
    for (std::size_t k = 0; k < tags.size(); ++k) {
        // The partition base walks with the tag the cell actually carries, not with the order the
        // cells happen to be built in, so reversing the build order keeps every node's partition.
        const std::size_t cell_index = r.reverse_order ? tags.size() - 1 - k : k;
        Cell cell(net, tags[k], part, cell_index * 7);
        (void)cell;
    }
    REQUIRE(net.run(sec(1.0)));
    // A refused cancellation is a result that could depend on the partitioning even if these runs
    // happen to agree.
    CHECK(net.network().late_cancels() == 0);
    g_observed_run_ahead = net.network().sim().observed_run_ahead();
    g_windows = net.network().sim().windows_executed();
    return digest(net.network(), only_prefix);
}

}  // namespace

// ---- the policer's lattice under a frame/timer tie ---------------------------------------------

TEST_CASE("the Tc timer and a frame on the same picosecond leave the same lattice either way",
          "[framerelay][determinism][policer]") {
    // Bc = 1000 at CIR 1000 is a one-second interval anchored at t = 0. A frame at 0.5 s, then a
    // frame AND the interval timer both at 1.0 s. The FSM can see those two in either order: the
    // timer is a self interrupt and the frame a stream interrupt, so the event key's source_id
    // decides, which means the order depends on whether a model builder created the FRAD before
    // or after the module above it. No Frame Relay process model in the reference sets an
    // interrupt priority either, so its order is its own kernel's tie-break and not something a
    // model defines. Neither order may corrupt the lattice or lose the frame's bits.
    const auto drive = [](bool timer_first) {
        Policer p(PvcRate{1000, 1000, 0}, SimTime{});
        (void)p.offer(SimTime::from_seconds(0.5), 900);
        std::uint64_t sample = 0;
        if (timer_first) {
            sample = p.close_interval(SimTime::from_seconds(1.0));
            (void)p.offer(SimTime::from_seconds(1.0), 900);
        } else {
            (void)p.offer(SimTime::from_seconds(1.0), 900);
            sample = p.close_interval(SimTime::from_seconds(1.0));
        }
        return std::tuple{sample, p.bit_usage_counter(), p.interval_start(), p.next_interval_start()};
    };
    const auto first = drive(true);
    const auto second = drive(false);
    // The sample the `Bit Usage Counter` statistic gets is the closed interval's 900 bits, the
    // counter in progress holds the new frame's 900, and the lattice sits on the 1 s point.
    CHECK(std::get<0>(first) == 900);
    CHECK(std::get<1>(first) == 900);
    CHECK(std::get<2>(first) == SimTime::from_seconds(1.0));
    CHECK(second == first);
}

TEST_CASE("an early close does not let the next on-lattice timer claim a stale interval",
          "[framerelay][determinism][policer]") {
    // `fr_access` always schedules its Tc interrupt exactly on the lattice, so a caller that
    // closes an interval EARLY is outside what the model does - but the bookkeeping that makes the
    // frame/timer tie safe must not turn an early close into a lost interval if anything ever does
    // it. 1 s intervals, a frame at 0.3 s, an early close at 0.5 s, then the lattice timer at
    // 1.0 s: the early close reports the 900 bits, and the 1.0 s timer must report the 400 bits
    // offered after it rather than handing back the 900 a second time.
    Policer p(PvcRate{1000, 1000, 0}, SimTime{});
    (void)p.offer(SimTime::from_seconds(0.3), 900);
    CHECK(p.close_interval(SimTime::from_seconds(0.5)) == 900);
    CHECK(p.offer(SimTime::from_seconds(0.7), 400) == PolicerVerdict::Conforming);
    CHECK(p.close_interval(SimTime::from_seconds(1.0)) == 400);
    CHECK(p.bit_usage_counter() == 0);
}

TEST_CASE("a frame on a Tc boundary does not push the lattice past the clock",
          "[framerelay][determinism][policer]") {
    // The failure this guards against is not a single wrong sample: once the lattice is a whole
    // interval ahead of the simulation clock, `now` never reaches `next_interval_start()` again,
    // so the lazy path is dead for the rest of the run and every later interval is measured
    // against the wrong window.
    Policer p(PvcRate{1000, 1000, 0}, SimTime{});
    (void)p.offer(SimTime::from_seconds(1.0), 900);  // the frame first
    (void)p.close_interval(SimTime::from_seconds(1.0));
    CHECK(p.interval_start() == SimTime::from_seconds(1.0));
    CHECK(p.next_interval_start() == SimTime::from_seconds(2.0));
    for (int k = 2; k <= 5; ++k) {
        const SimTime mid = SimTime::from_seconds(static_cast<double>(k) - 0.5);
        const SimTime edge = SimTime::from_seconds(static_cast<double>(k));
        (void)p.offer(mid, 900);
        CHECK(p.interval_start() == SimTime::from_seconds(static_cast<double>(k) - 1.0));
        (void)p.close_interval(edge);
        CHECK(p.interval_start() == edge);
    }
}

// ---- determinism with the run-ahead actually open ----------------------------------------------

TEST_CASE("the result is bit-identical for 1, 2, 4 and 8 partitions and threads, with the "
          "kernel's run-ahead open",
          "[framerelay][determinism]") {
    // 1 ms is the smallest delay on any link in the scenario, and SimTime::max() leaves the
    // run-ahead unbounded: between them they cover a window that is a single link hop wide and a
    // window bounded only by the lookahead graph. Nothing here calls `op_sim_end`, so neither
    // value may change which interrupts are delivered - only how the work is cut into windows.
    for (const SimTime run_ahead : {SimTime{}, sec(0.001), SimTime::max()}) {
        const std::string base = run(RunSpec{1, 1, run_ahead, 2, false});
        REQUIRE_FALSE(base.empty());
        // The scenario has to exercise the module, or this would pass on an empty run.
        CHECK(base.find("Frame Relay PVC.Bit Usage Counter") != std::string::npos);
        CHECK(base.find("Frame Relay.Network Congestion Status") != std::string::npos);
        CHECK(base.find("Frame Relay PVC.DE Status") != std::string::npos);
        // And it has to carry real VALUES, not just the registrations: the comparisons below are
        // only worth as much as the digest is. Measured at 22 module blocks (14 Frame Relay
        // modules and the 8 applications above the FRADs), 10 000-odd sample lines and about a
        // quarter of a megabyte; the floors below sit well under that, so ordinary changes to the
        // scenario will not trip them but hollowing the digest out will.
        const auto count_of = [&base](std::string_view needle) {
            std::size_t n = 0;
            for (std::size_t at = base.find(needle); at != std::string::npos;
                 at = base.find(needle, at + needle.size()))
                ++n;
            return n;
        };
        CHECK(count_of("module ") >= 14);
        CHECK(count_of("\n    ") >= 1000);  // indented sample lines: time and value
        CHECK(base.size() >= 50'000);
        for (const std::uint32_t partitions : {1u, 2u, 4u, 8u}) {
            for (const std::uint32_t threads : {1u, 2u, 4u, 8u}) {
                INFO("run_ahead=" << run_ahead.ps() << " partitions=" << partitions << " threads=" << threads);
                CHECK(run(RunSpec{partitions, threads, run_ahead, 2, false}) == base);
            }
        }
    }
}

TEST_CASE("the configurations run in a different order still agree", "[framerelay][determinism]") {
    // Nothing may be cached across runs inside one process: the same six configurations, visited
    // in two different sequences, have to produce the same six digests.
    const std::vector<RunSpec> specs = {
        {1, 1, SimTime::max(), 2, false}, {8, 8, SimTime::max(), 2, false}, {2, 4, sec(0.001), 2, false},
        {4, 2, sec(0.001), 2, false},     {8, 1, SimTime{}, 2, false},      {1, 8, SimTime{}, 2, false},
    };
    std::vector<std::string> forwards;
    for (const RunSpec& s : specs) forwards.push_back(run(s));
    std::vector<std::string> backwards(specs.size());
    for (std::size_t k = specs.size(); k-- > 0;) backwards[k] = run(specs[k]);
    CHECK(forwards == backwards);
    // And every one of them is the same result, which is the point of the whole exercise.
    for (const std::string& d : forwards) CHECK(d == forwards.front());
}

TEST_CASE("the build order of the network does not change its results", "[framerelay][determinism]") {
    // The two cells are built in the opposite sequence, which gives every object a different
    // objid while leaving each node's name, configuration and partition alone. Any ordering that
    // leaked an objid or a registration index into a result would show here.
    CHECK(run(RunSpec{4, 4, SimTime::max(), 2, true}) == run(RunSpec{4, 4, SimTime::max(), 2, false}));
}

TEST_CASE("a second, independent cell does not perturb the first", "[framerelay][determinism]") {
    // The module draws no random numbers, so "each process draws from its own stream" has no
    // content here; the statement that does have content is that adding seven nodes in their own
    // partitions leaves the first seven nodes' statistics bit-identical. A shared counter, a
    // shared lattice or an accumulation whose order depended on the other half would break it.
    const std::string one = run(RunSpec{4, 4, SimTime::max(), 1, false}, "x0");
    const std::string two = run(RunSpec{4, 4, SimTime::max(), 2, false}, "x0");
    REQUIRE_FALSE(one.empty());
    CHECK(one == two);
}

// ---- the module-registration order must not change a measurement -------------------------------

namespace {

// One FRAD and its traffic source, built so that the two modules can be created in either order.
// `app_first` registers the traffic source before the FRAD, which gives it the smaller module id
// and therefore the earlier place in the event key at any tie.
struct OrderRig {
    process::Network net;
    Builder b;
    std::shared_ptr<AppHooks> hooks = std::make_shared<AppHooks>();
    ObjId fr = kInvalidObjId;

    OrderRig(bool app_first, const AccessPvc& p, std::vector<SendSpec> sends)
        : net(process::NetworkConfig{7, 1, 1, SimTime::max()}), b(net) {
        hooks->sends = std::move(sends);
        auto h = hooks;
        (void)net.models().add("order_app", [h] { return std::unique_ptr<Process>(std::make_unique<TestApp>(h)); });
        AccessConfig cfg;
        cfg.pvcs = {p};
        cfg.default_rate_bps = kRateT1;
        const ObjId node = net.add_node("n", 0).value_or(kInvalidObjId);
        REQUIRE(node != kInvalidObjId);
        ModuleAttrs app_attrs;
        app_attrs.process_model = "order_app";
        ObjId app = kInvalidObjId;
        if (app_first) {
            app = net.add_module(node, "app", ModuleKind::Processor, app_attrs).value_or(kInvalidObjId);
            fr = b.attach_access(node, "fr", cfg, 1, 0);
        } else {
            fr = b.attach_access(node, "fr", cfg, 1, 0);
            app = net.add_module(node, "app", ModuleKind::Processor, app_attrs).value_or(kInvalidObjId);
        }
        REQUIRE(app != kInvalidObjId);
        REQUIRE(fr != kInvalidObjId);
        (void)net.add_stream(app, fr, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net.add_stream(fr, app, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    }

    const FrAccess* access() const {
        const ProcessorModule* m = net.module(fr);
        return m == nullptr ? nullptr : dynamic_cast<const FrAccess*>(m->process(m->root()));
    }
};

}  // namespace

TEST_CASE("the order the FRAD and the module above it were registered in changes nothing",
          "[framerelay][determinism][policer]") {
    // CIR 64 kbit/s with Bc 6400 is a 100 ms interval; 1000-bit frames every 5 ms put exactly 20
    // of them in each interval, and the frames at 0.100, 0.200, 0.300 and 0.400 s land exactly on
    // a Tc boundary. At each of those four instants the FRAD sees its own Tc self interrupt and
    // the frame from the module above at the same picosecond, in the order their module ids give.
    const AccessPvc p = pvc(16, 64'000, 6400, 3200);
    const std::vector<SendSpec> sends = {SendSpec{0.0, 100, 0.005, 928, 0}};
    std::vector<std::string> shapes;
    std::vector<std::vector<double>> buc;
    for (const bool app_first : {false, true}) {
        OrderRig r(app_first, p, sends);
        REQUIRE(r.net.run_until(sec(0.6), true));
        const FrAccess* a = r.access();
        REQUIRE(a != nullptr);
        const PolicerCounters& c = a->policer_counters(0);
        shapes.push_back(std::format("offered {} conforming {} tagged {} discarded {} forwarded {} lattice {}",
                                     c.frames_offered, c.frames_conforming, c.frames_tagged, c.frames_discarded,
                                     c.bits_forwarded, a->policer(0)->interval_start().ps()));
        std::vector<double> v;
        const auto* s = r.net.local_stat(r.fr, stat_name::kPvcBitUsageCounter, 0);
        if (s != nullptr) {
            for (const auto& sm : *s) v.push_back(sm.value);
        }
        buc.push_back(std::move(v));
    }
    INFO("fr first:  " << shapes[0]);
    INFO("app first: " << shapes[1]);
    CHECK(shapes[0] == shapes[1]);
    CHECK(buc[0] == buc[1]);
    // And the measurement itself has to be the right one: 20 frames of 1000 bits in each of the
    // five intervals the traffic covers, whichever order the tie came out in.
    REQUIRE(buc[0].size() >= 5);
    for (std::size_t k = 0; k < 5; ++k) CHECK(buc[0][k] == 20'000.0);
}

// ---- the switch's congestion status must describe the switch, not the last port looked at ------

TEST_CASE("the congestion status stays set while another port of the switch is still congested",
          "[framerelay][congestion]") {
    // One switch, three ports: port 0 faces the source, port 1 is a DS0 that the source can
    // swamp, port 2 is a T1 that drains as fast as it fills. The source sends on two PVCs at
    // once, DLCI 16 out of port 1 and DLCI 17 out of port 2.
    //
    // `Frame Relay.Network Congestion Status` is registered as "1 while any output buffer of any
    // switch is congested". Port 1's buffer stays over the 0.7 threshold for most of the run, so
    // the series must not come back to 0 before port 1 drains - a frame destined for the quiet
    // port 2 must not clear it.
    Net net(process::NetworkConfig{7, 1, 1, SimTime::max()});
    AccessConfig ca;
    ca.pvcs = {pvc(16, 0, 0, 0, 0, "to b"), pvc(17, 0, 0, 0, 0, "to c")};
    ca.default_rate_bps = kRateT1;
    AccessConfig cb;
    cb.pvcs = {pvc(100, 0, 0, 0, 0, "b")};
    cb.default_rate_bps = kRateDs0;
    AccessConfig cc;
    cc.pvcs = {pvc(200, 0, 0, 0, 0, "c")};
    cc.default_rate_bps = kRateT1;
    SwitchConfig cs;
    cs.port_count = 3;
    cs.port_rate_bps = {kRateT1, kRateDs0, kRateT1};
    cs.default_rate_bps = kRateT1;
    cs.buffer_capacity_bits = 80'000;
    cs.table = {{0, 16, 1, 100}, {0, 17, 2, 200}, {1, 100, 0, 16}, {2, 200, 0, 17}};
    // PVC 0 (DLCI 16) floods the DS0; PVC 1 (DLCI 17) trickles over the quiet T1 all the while.
    const ObjId a = net.add_access("a", ca, 1,
                                   {SendSpec{0.10, 200, 0.0002, 928, 0}, SendSpec{0.10, 200, 0.0002, 928, 1}}, 0)
                        .fr;
    const ObjId b = net.add_access("b", cb, 1, {}, 0).fr;
    const ObjId c = net.add_access("c", cc, 1, {}, 0).fr;
    const ObjId s = net.add_switch("s", cs, 0);
    REQUIRE(net.link(a, 0, s, 0, sec(0.001)));
    REQUIRE(net.link(s, 1, b, 0, sec(0.001)));
    REQUIRE(net.link(s, 2, c, 0, sec(0.001)));
    REQUIRE(net.run(sec(6.0)));

    const FrSwitch* sw = net.switch_process("s");
    REQUIRE(sw != nullptr);
    // The scenario has to have congested exactly the DS0 port and left the T1 port alone.
    CHECK(sw->counters().dropped_total() > 0);
    const auto samples = net.network().global_stat(stat_name::kNetworkCongestionStatus);
    REQUIRE(samples.size() >= 3);
    CHECK(samples.front().value == 0.0);
    CHECK(std::any_of(samples.begin(), samples.end(), [](const Sample& x) { return x.value == 1.0; }));

    // Every 1 -> 0 transition in the series has to coincide with the switch having no congested
    // port at all. The only quantity the model records per port is `congested()`, and that is
    // still true for port 1 long after a port-2 frame has pushed the global series back to 0, so
    // the honest check is on the series itself: it may not drop to 0 while frames are still being
    // discarded at the bottleneck, which is what the drop counters bracket in time.
    //
    // The sharpest form of the same statement, and the one that does not need the drop times: the
    // series must not flap. A correct "any port congested" series over this traffic rises once
    // when the DS0 fills and falls once when it drains, so it has at most four samples (the 0 at
    // registration, the rise, the fall, and at most one more if the DS0 refills).
    INFO("congestion status series has " << samples.size() << " samples");
    CHECK(samples.size() <= 4);
}

// ---- IP over Frame Relay across partitions -----------------------------------------------------

namespace {
namespace ipt = netlab::ip::testing;

// The same IP-over-FR cloud test_ip_over_fr.cpp builds, but over a partition and thread count and
// with the kernel's run-ahead open. Worth its own case for two reasons: the branch's determinism
// test exercises no module outside framerelay, and in THIS topology the IP module above the FRAD
// is created before it (the ip module's own helper builds the node), which is the opposite of the
// order frnet.hpp uses - so a result that depended on the two modules' relative ids would differ
// between the two test files rather than inside either one.
//
//   r1 (10.0.0.1/24) --DLCI 16-- S --DLCI 100-- r2 (10.0.0.2/24)
std::string ip_over_fr_digest(std::uint32_t partitions, std::uint32_t threads, SimTime run_ahead) {
    using netlab::ip::LowerLayer;
    ipt::Topology topo(process::NetworkConfig{7, partitions, threads, run_ahead});
    Builder b(topo.net());
    auto part = [partitions](std::uint32_t i) { return i % partitions; };
    auto& n1 = topo.add("r1", ipt::router({ipt::iface("10.0.0.1", "255.255.255.0", 1500, LowerLayer::FrameRelay)}),
                        part(0));
    auto& n2 = topo.add("r2", ipt::router({ipt::iface("10.0.0.2", "255.255.255.0", 1500, LowerLayer::FrameRelay)}),
                        part(1));
    // Enough datagrams to run the policer over several intervals, both ways.
    for (int k = 0; k < 24; ++k) {
        n1.hooks->sends.push_back(ipt::SendSpec{1.0 + 0.011 * static_cast<double>(k), "10.0.0.2", "", 8000});
        n2.hooks->sends.push_back(ipt::SendSpec{1.0 + 0.017 * static_cast<double>(k), "10.0.0.1", "", 4000});
    }
    AccessConfig c1;
    {
        AccessPvc p;
        p.dlci = 16;
        p.port = 0;
        p.rate = PvcRate{64'000, 8464, 4232};  // T = 0.13225 s: the run crosses several intervals
        p.name = "r1 to r2";
        c1.pvcs = {p};
    }
    c1.default_rate_bps = kRateT1;
    AccessConfig c2 = c1;
    c2.pvcs[0].dlci = 100;
    c2.pvcs[0].name = "r2 to r1";
    const ObjId fr1 = b.attach_access(n1.node, "fr", c1, 1, part(0));
    const ObjId fr2 = b.attach_access(n2.node, "fr", c2, 1, part(1));
    SwitchConfig cs;
    cs.port_count = 2;
    cs.default_rate_bps = kRateT1;
    cs.buffer_capacity_bits = 40'000;  // small enough that the cloud congests
    cs.table = {{0, 16, 1, 100}, {1, 100, 0, 16}};
    const ObjId sw = b.add_switch("s", cs, part(2));
    const auto wire = [&](ObjId ip, ObjId fr) {
        auto up = topo.net().add_stream(ip, fr, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
        auto down = topo.net().add_stream(fr, ip, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});
        REQUIRE(up.has_value());
        REQUIRE(down.has_value());
        topo.net().set_attr(*up, "ip addr index", AttrValue{static_cast<std::int64_t>(0)});
        topo.net().set_attr(*down, "ip addr index", AttrValue{static_cast<std::int64_t>(0)});
    };
    wire(n1.ip, fr1);
    wire(n2.ip, fr2);
    REQUIRE(b.link(fr1, 0, sw, 0, sec(0.001)));
    REQUIRE(b.link(sw, 1, fr2, 0, sec(0.001)));
    REQUIRE(topo.run(sec(4.0)));
    CHECK(topo.net().late_cancels() == 0);
    // The receive logs of both applications as well as every statistic: a datagram delivered to
    // the wrong application, or in a different order, has to show.
    std::string out = digest(topo.net());
    for (const auto* n : {&n1, &n2}) {
        out += std::format("app {}\n", n->name);
        for (const auto& r : n->hooks->rx) {
            out += std::format("  rx {} {} {} {} {} {}\n", r.time.ps(), r.bits, r.src.to_string(),
                               r.dest.to_string(), r.tos, r.incoming_iface);
        }
    }
    return out;
}

}  // namespace

TEST_CASE("IP over Frame Relay is bit-identical across partitions and threads",
          "[framerelay][determinism][ip]") {
    for (const SimTime run_ahead : {SimTime{}, sec(0.001), SimTime::max()}) {
        const std::string base = ip_over_fr_digest(1, 1, run_ahead);
        REQUIRE_FALSE(base.empty());
        // Not vacuous: datagrams really were delivered and the policer really acted.
        CHECK(base.find("  rx ") != std::string::npos);
        CHECK(base.find("Frame Relay PVC.Bit Usage Counter") != std::string::npos);
        for (const std::uint32_t partitions : {1u, 2u, 3u, 4u}) {
            for (const std::uint32_t threads : {1u, 2u, 4u}) {
                INFO("run_ahead=" << run_ahead.ps() << " partitions=" << partitions << " threads=" << threads);
                CHECK(ip_over_fr_digest(partitions, threads, run_ahead) == base);
            }
        }
    }
}

// ---- a PVC that cannot encode its DLCI must not lose frames silently ---------------------------

TEST_CASE("frames offered to a PVC with no usable DLCI are counted, not silently lost",
          "[framerelay][access]") {
    // `DLC Identifier` defaults to the reference's auto-assign value of -1, and this module has no
    // signalling to assign one with (open item 1). A PVC left at the default therefore cannot
    // build a frame at all. `init_enter` warns about it once; every frame it costs has to show up
    // in a counter and in the log, because a frame that leaves no trace anywhere is the one kind
    // of loss a validation run cannot explain.
    for (const std::int32_t dlci : {kDlciAutoAssign, std::int32_t{4096}}) {
        AccessConfig ca;
        ca.pvcs = {pvc(dlci, 0, 0, 0, 0, "unusable")};
        ca.default_rate_bps = kRateT1;
        Net net(process::NetworkConfig{7, 1, 1, SimTime::max()});
        const ObjId a = net.add_access("a", ca, 1, {SendSpec{0.1, 5, 0.01, 928, 0}}, 0).fr;
        REQUIRE(a != kInvalidObjId);
        REQUIRE(net.run(sec(1.0)));
        const FrAccess* fa = net.access_process("a");
        REQUIRE(fa != nullptr);
        const AccessPvcCounters& c = fa->counters(0);
        INFO("DLCI " << dlci);
        CHECK(c.frames_offered == 5);
        CHECK(c.frames_sent == 0);
        CHECK(c.frames_bad_dlci == 5);
        // Every offered frame is accounted for by exactly one outcome.
        CHECK(c.frames_sent + c.frames_discarded + c.frames_oversize + c.frames_queue_full +
                  c.frames_bad_dlci ==
              c.frames_offered);
        const std::vector<std::string> logs = net.network().logs();
        CHECK(std::count_if(logs.begin(), logs.end(), [](const std::string& l) {
                  return l.find("no encodable DLCI") != std::string::npos;
              }) == 5);
    }
}

// ---- the run-ahead test really is the harder one -----------------------------------------------

TEST_CASE("the run-ahead settings the determinism cases use are actually different",
          "[framerelay][determinism]") {
    // Without this, "bit-identical with the run-ahead open" could be an empty claim: if the
    // kernel's windows stayed in lockstep anyway, the parallel runs would have reproduced the
    // serial order for free and the comparison would have proved nothing beyond what the branch's
    // own test already proved.
    //
    // The witness is the window count. `max_run_ahead == 0` - the mode the branch's own
    // determinism test runs in - caps every window at the earliest unexecuted event, so a window
    // holds only simultaneous events; lifting the cap lets a window span a whole lookahead hop.
    // Measured on this scenario at 4 partitions: 1040 windows pinned, 418 with the cap lifted.
    //
    // `observed_run_ahead()` is the sharper witness but a weaker one here: it is a high-water
    // mark, and in a network where every serialisation (0.65-2 ms) is the same order as every
    // link delay (1-2 ms) the partitions mostly stay inside one instant even when they are
    // allowed to diverge. It does become non-zero at 8 partitions, which is what actually proves
    // that a partition ran ahead of the earliest unexecuted event rather than merely being
    // permitted to.
    struct Obs {
        std::uint64_t windows;
        SimTime ahead;
    };
    const auto observe = [](std::uint32_t partitions, SimTime ra) {
        (void)run(RunSpec{partitions, partitions, ra, 2, false});
        return Obs{g_windows, g_observed_run_ahead};
    };

    const Obs serial = observe(1, SimTime::max());
    CHECK(serial.windows == 1);           // one partition is one window
    CHECK(serial.ahead == SimTime{});     // and has nothing to run ahead of

    const Obs pinned = observe(4, SimTime{});
    const Obs one_hop = observe(4, sec(0.001));
    const Obs open = observe(4, SimTime::max());
    INFO("4 partitions: windows pinned " << pinned.windows << ", one hop " << one_hop.windows
                                         << ", open " << open.windows);
    CHECK(pinned.windows > 1);
    // Lifting the cap more than doubles the window width, so the three determinism cases above
    // really did run the kernel in three different regimes.
    CHECK(one_hop.windows * 2 < pinned.windows);
    CHECK(open.windows <= one_hop.windows);

    const Obs open8 = observe(8, SimTime::max());
    INFO("8 partitions, cap lifted: windows " << open8.windows << ", observed run-ahead "
                                              << open8.ahead.ps() << " ps");
    CHECK(open8.windows < pinned.windows);
    // A partition demonstrably executed an event later than the earliest event still unexecuted
    // anywhere - which is the thing `max_run_ahead == 0` forbids and this configuration allows.
    CHECK(open8.ahead > SimTime{});
}
