// Same seed => bit-identical results for any partition count and any thread count
// (sim/CONTRACT.md).
#include <catch2/catch_test_macros.hpp>

#include <format>
#include <string>
#include <vector>

#include "frnet.hpp"

using namespace netlab;
using namespace netlab::framerelay;
using namespace netlab::framerelay::testing;

namespace {

// Everything a run produced, as text: every sample of every statistic of every module, the
// scalars, the global statistics and the log lines.
std::string digest(process::Network& net) {
    std::string out;
    for (const auto& m : net.modules()) {
        out += std::format("module {}\n", m->hname());
        for (const auto& st : m->stats()) {
            out += std::format("  stat {} [{}] {}\n", st.name, st.dim_index,
                               st.scope == process::StatScope::Local ? "local" : "global");
            for (const auto& sm : st.samples) out += std::format("    {} {}\n", sm.time.ps(), sm.value);
        }
        for (const auto& sc : m->scalars()) out += std::format("  scalar {} {}\n", sc.name, sc.value);
    }
    for (const std::string& name : net.global_stat_names()) {
        out += std::format("global {}\n", name);
        for (const auto& sm : net.global_stat(name)) out += std::format("  {} {}\n", sm.time.ps(), sm.value);
    }
    for (const std::string& line : net.logs()) out += std::format("log {}\n", line);
    return out;
}

// A network that exercises every mechanism of the module at once, and whose parts can be split
// across partitions because every link between two nodes carries a positive delay:
//
//   a --T1--\                              /--T1-- c
//            S1 --DS0-- S2 --T1-- S3 --T1--
//   b --T1--/                              \--T1-- d
//
// Four access devices, three switches, four PVCs in each direction, one DS0 bottleneck in the
// middle so the congestion machinery runs, one policed PVC above its CIR so frames are tagged
// and dropped, one zero-CIR PVC so every frame is tagged, and one shaped PVC so frames wait.
struct BigNet {
    Net net;
    ObjId a = kInvalidObjId, b = kInvalidObjId, c = kInvalidObjId, d = kInvalidObjId;
    ObjId s1 = kInvalidObjId, s2 = kInvalidObjId, s3 = kInvalidObjId;

    BigNet(std::uint32_t partitions, std::uint32_t threads, std::uint64_t seed = 7)
        : net(process::NetworkConfig{seed, partitions, threads, SimTime{}}) {
        auto part = [partitions](std::uint32_t i) { return i % partitions; };

        // a: policed above CIR (tags and drops). b: zero CIR (tags everything).
        AccessConfig ca;
        ca.pvcs = {pvc(16, 64'000, 6400, 3200, 0, "a to c")};
        ca.default_rate_bps = kRateT1;
        AccessConfig cb;
        cb.pvcs = {pvc(17, 0, 0, 0, 0, "b to d")};
        cb.default_rate_bps = kRateT1;
        // c: shaped. d: generously policed.
        AccessConfig cc;
        {
            AccessPvc p = pvc(300, 64'000, 6400, 3200, 0, "c to a");
            p.traffic_shaping = true;
            p.shaping_queue_frames = 8;
            cc.pvcs = {p};
        }
        cc.default_rate_bps = kRateT1;
        AccessConfig cd;
        cd.pvcs = {pvc(301, 1'000'000, 100'000, 0, 0, "d to b")};
        cd.default_rate_bps = kRateT1;

        a = net.add_access("a", ca, 1, {SendSpec{0.10, 120, 0.0005, 928, 0}}, part(0)).fr;
        b = net.add_access("b", cb, 1, {SendSpec{0.12, 80, 0.001, 1928, 0}}, part(1)).fr;
        c = net.add_access("c", cc, 1, {SendSpec{0.15, 40, 0.002, 928, 0}}, part(2)).fr;
        d = net.add_access("d", cd, 1, {SendSpec{0.17, 60, 0.001, 428, 0}}, part(3)).fr;

        SwitchConfig c1;
        c1.port_count = 3;  // 0: a, 1: b, 2: towards S2 (the DS0)
        c1.port_rate_bps = {kRateT1, kRateT1, kRateDs0};
        c1.default_rate_bps = kRateT1;
        c1.buffer_capacity_bits = 60'000;
        c1.table = {{0, 16, 2, 400}, {1, 17, 2, 401}, {2, 400, 0, 16}, {2, 401, 1, 17}};
        SwitchConfig c2;
        c2.port_count = 2;  // 0: S1, 1: S3
        c2.port_rate_bps = {kRateDs0, kRateT1};
        c2.default_rate_bps = kRateT1;
        c2.buffer_capacity_bits = 60'000;
        c2.table = {{0, 400, 1, 500}, {0, 401, 1, 501}, {1, 500, 0, 400}, {1, 501, 0, 401}};
        SwitchConfig c3;
        c3.port_count = 3;  // 0: S2, 1: c, 2: d
        c3.default_rate_bps = kRateT1;
        c3.buffer_capacity_bits = 60'000;
        c3.table = {{0, 500, 1, 300}, {0, 501, 2, 301}, {1, 300, 0, 500}, {2, 301, 0, 501}};

        s1 = net.add_switch("s1", c1, part(0));
        s2 = net.add_switch("s2", c2, part(1));
        s3 = net.add_switch("s3", c3, part(2));

        REQUIRE(net.link(a, 0, s1, 0, sec(0.001)));
        REQUIRE(net.link(b, 0, s1, 1, sec(0.001)));
        REQUIRE(net.link(s1, 2, s2, 0, sec(0.002)));
        REQUIRE(net.link(s2, 1, s3, 0, sec(0.002)));
        REQUIRE(net.link(s3, 1, c, 0, sec(0.001)));
        REQUIRE(net.link(s3, 2, d, 0, sec(0.001)));
    }
};

std::string run(std::uint32_t partitions, std::uint32_t threads) {
    BigNet n(partitions, threads);
    REQUIRE(n.net.run(sec(1.0)));
    // Nothing the kernel refused for coming later than the lookahead allows: a non-zero count
    // would mean the result could depend on the partitioning even if these runs happened to
    // agree.
    CHECK(n.net.network().late_cancels() == 0);
    return digest(n.net.network());
}

}  // namespace

TEST_CASE("the result is bit-identical for 1, 2 and 4 partitions and 1 and 4 threads",
          "[framerelay][determinism]") {
    const std::string base = run(1, 1);
    REQUIRE_FALSE(base.empty());
    // The scenario really does exercise the module: tagging, dropping, congestion and shaping
    // all have to appear in the digest, or this test would pass on an empty run.
    CHECK(base.find("Frame Relay PVC.Bit Usage Counter") != std::string::npos);
    CHECK(base.find("Frame Relay.Network Congestion Status") != std::string::npos);
    CHECK(base.find("Frame Relay PVC.DE Status") != std::string::npos);

    for (const auto [partitions, threads] : std::vector<std::pair<std::uint32_t, std::uint32_t>>{
             {1, 1}, {1, 4}, {2, 1}, {2, 4}, {4, 1}, {4, 4}}) {
        const std::string d = run(partitions, threads);
        INFO("partitions=" << partitions << " threads=" << threads);
        CHECK(d == base);
    }
}

TEST_CASE("the same configuration twice gives the same digest", "[framerelay][determinism]") {
    CHECK(run(2, 2) == run(2, 2));
}

TEST_CASE("the scenario produced the traffic the determinism check needs",
          "[framerelay][determinism]") {
    // Spelled out as counters rather than only as a digest, so a future change that quietly
    // stops generating congestion or drops is visible here and not only in a diff.
    BigNet n(1, 1);
    REQUIRE(n.net.run(sec(1.0)));
    const FrAccess* aa = n.net.access_process("a");
    const FrAccess* ab = n.net.access_process("b");
    const FrAccess* ac = n.net.access_process("c");
    REQUIRE(aa != nullptr);
    REQUIRE(ab != nullptr);
    REQUIRE(ac != nullptr);
    CHECK(aa->policer_counters(0).frames_discarded > 0);  // policed above CIR
    CHECK(aa->policer_counters(0).frames_tagged > 0);
    CHECK(ab->policer_counters(0).frames_tagged == ab->policer_counters(0).frames_offered);  // zero CIR
    CHECK(ac->counters(0).frames_sent > 0);  // shaping released frames
    CHECK(ac->counters(0).frames_discarded == 0);
    const FrSwitch* s1 = n.net.switch_process("s1");
    REQUIRE(s1 != nullptr);
    CHECK(s1->counters().dropped_total() > 0);  // the DS0 bottleneck congested
    CHECK(s1->counters().fecn_set + s1->counters().becn_set > 0);
}
