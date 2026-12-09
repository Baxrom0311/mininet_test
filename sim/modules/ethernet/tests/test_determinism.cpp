// Same seed => bit-identical results for any partition count and any thread count
// (determinism requirement 35-37 of the Ethernet spec and sim/CONTRACT.md).
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <format>
#include <string>
#include <vector>

#include "netlab/ethernet/bridge.hpp"
#include "netlab/ethernet/bus.hpp"
#include "netlab/ethernet/hub.hpp"
#include "netlab/ethernet/stp.hpp"
#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;

namespace {

// Everything a run produced, as text: every sample of every local statistic of every module, the
// scalars, the global statistics, the log lines and the state the models expose.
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

// A topology that exercises every mechanism of the module at once:
//   * a hub with three half-duplex stations (collisions, backoff, deference)
//   * a triangle of three switches with one blocked port (STP) and a host each
//   * a coax segment with two stations
//   * the hub and the switch cluster joined by a 5 us link
// A hub (and a bus) shares state with its stations, so each of those clusters - including the
// switch that sits on the hub segment - stays in one partition; everything else may be split.
// Every cross-partition link has a positive delay.
struct BigNet {
    Scenario s;
    HubNode hub;
    std::vector<StationNode> hub_st;
    std::vector<SwitchNode> sw;
    std::vector<StationNode> host;
    BusNode bus;
    std::vector<CoaxStation> coax;

    BigNet(std::uint32_t partitions, std::uint32_t threads, std::uint64_t seed = 7)
        : s(seed, partitions, threads) {
        auto part = [partitions](std::uint32_t i) { return kernel::PartitionId{i % partitions}; };
        // Hub cluster: partition 0.
        hub = s.build->add_hub("hub", 4, part(0));
        for (int i = 0; i < 3; ++i) {
            hub_st.push_back(add_test_station(s, std::format("HS{}", i), false, 10 + i, part(0)));
            LinkSpec spec;
            spec.rate = kRate10M;
            spec.delay = us(1);
            s.build->connect(hub.ports[static_cast<std::size_t>(i)], hub_st.back().port, spec);
        }
        // Switch cluster: one partition per switch.
        // SW0 carries the hub segment, so it shares the hub's partition; the other two
        // switches (and their hosts) may be anywhere.
        for (int i = 0; i < 3; ++i) {
            const kernel::PartitionId pid = i == 0 ? part(0) : part(static_cast<std::uint32_t>(i));
            host.push_back(add_test_station(s, std::format("H{}", i), true, 20 + i, pid));
            sw.push_back(s.build->add_switch(std::format("SW{}", i), 4, pid));
        }
        s.n().set_attr(sw[0].dispatch, "Bridge Configuration.Priority", process::AttrValue{std::int64_t{4096}});
        auto link = [&](int a, int pa, int b, int pb) {
            LinkSpec spec;
            spec.rate = kRate100M;
            spec.delay = us(2);
            s.build->connect(sw[static_cast<std::size_t>(a)].ports[static_cast<std::size_t>(pa)],
                             sw[static_cast<std::size_t>(b)].ports[static_cast<std::size_t>(pb)], spec);
        };
        link(0, 0, 1, 0);
        link(0, 1, 2, 0);
        link(1, 1, 2, 1);
        for (int i = 0; i < 3; ++i) {
            LinkSpec spec;
            spec.rate = kRate100M;
            spec.delay = us(1);
            s.build->connect(host[static_cast<std::size_t>(i)].port,
                             sw[static_cast<std::size_t>(i)].ports[2], spec);
        }
        // The hub's fourth port joins the switch cluster.
        {
            LinkSpec spec;
            spec.rate = kRate10M;
            spec.delay = us(5);
            s.build->connect(hub.ports[3], sw[0].ports[3], spec);
        }
        // Coax segment, one partition.
        const kernel::PartitionId bus_part = part(partitions > 1 ? 1 : 0);
        bus = s.build->add_bus("coax", 2, kRate10M, bus_part);
        for (int i = 0; i < 2; ++i) {
            s.build->set_tap_offset(bus, i, SimTime::from_ps(static_cast<std::int64_t>(i) * us(1).ps()));
            StationOptions opt;
            opt.with_traffic_stack = false;
            opt.higher_model = "eth_test_llc";
            opt.address = 30 + i;
            coax.push_back(s.build->add_coax_station(std::format("CS{}", i), bus, i, opt, bus_part));
        }
    }

    void offer_traffic() {
        // Half-duplex stations on the hub all start together, so they collide and back off.
        for (std::size_t i = 0; i < hub_st.size(); ++i) {
            set_injector(s.n(), hub_st[i].mac_if, 1000,
                         10 + static_cast<std::int64_t>((i + 1) % hub_st.size()), kProtoIp);
            inject(s.n(), hub_st[i].mac_if, SimTime::from_seconds(1.0), 6);
        }
        // Hosts behind the switches talk to each other and broadcast.
        for (std::size_t i = 0; i < host.size(); ++i) {
            set_injector(s.n(), host[i].mac_if, 800, 20 + static_cast<std::int64_t>((i + 1) % host.size()), kProtoIp);
            inject(s.n(), host[i].mac_if, SimTime::from_seconds(5.0), 4);
            inject(s.n(), host[i].mac_if, SimTime::from_seconds(6.0), 2);
        }
        for (std::size_t i = 0; i < coax.size(); ++i) {
            set_injector(s.n(), coax[i].mac_if, 1200, 30 + static_cast<std::int64_t>((i + 1) % coax.size()), kProtoIp);
            inject(s.n(), coax[i].mac_if, SimTime::from_seconds(2.0), 5);
        }
    }
};

std::string run(std::uint32_t partitions, std::uint32_t threads) {
    BigNet n(partitions, threads);
    n.offer_traffic();
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(8.0)));
    // Nothing the kernel refused: a cross-partition cancellation that a single partition would
    // have accepted would make the result depend on the partitioning.
    CHECK(n.s.n().late_cancels() == 0);
    return digest(n.s.n());
}

}  // namespace

TEST_CASE("the mixed topology delivers traffic through every mechanism", "[determinism]") {
    BigNet n(1, 1);
    n.offer_traffic();
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(8.0)));
    // Collisions happened on the hub and on the coax segment ...
    double hub_collisions = 0;
    for (const auto& st : n.hub_st) hub_collisions += stat_sum(n.s.n(), st.mac, "Ethernet.Collision Count");
    CHECK(hub_collisions > 0);
    double coax_collisions = 0;
    for (const auto& st : n.coax) coax_collisions += stat_sum(n.s.n(), st.mac, "Ethcoax.Collision Count");
    CHECK(coax_collisions > 0);
    // ... and every station received what was sent to it.
    // Each station keeps the six (four) frames addressed to it plus the broadcast rounds that
    // the switches flood through the whole bridged network; the isolated coax segment sees only
    // its own five unicasts.
    for (const auto& st : n.hub_st) CHECK(llc_of(n.s.n(), st.mac_if)->received().size() >= 6);
    for (const auto& st : n.coax) CHECK(llc_of(n.s.n(), st.mac_if)->received().size() == 5);
    for (const auto& h : n.host) CHECK(llc_of(n.s.n(), h.mac_if)->received().size() >= 4);
    // The spanning tree converged: exactly one blocked port in the triangle.
    int blocked = 0;
    for (const auto& sw : n.sw) {
        auto* d = proc_of<BridgeDispatch>(n.s.n(), sw.dispatch);
        for (const PortInfo& p : d->shared().ports)
            if (p.used && p.state == PortState::Blocking) ++blocked;
    }
    CHECK(blocked == 1);
}

TEST_CASE("identical results for 1, 2 and 4 partitions", "[determinism]") {
    const std::string one = run(1, 1);
    CHECK(run(2, 1) == one);
    CHECK(run(4, 1) == one);
}

TEST_CASE("identical results for 1, 2, 4 and 8 threads", "[determinism]") {
    const std::string one = run(4, 1);
    CHECK(run(4, 2) == one);
    CHECK(run(4, 4) == one);
    CHECK(run(4, 8) == one);
}

TEST_CASE("the same seed repeats, a different seed does not", "[determinism]") {
    auto run_seed = [](std::uint64_t seed) {
        BigNet n(1, 1, seed);
        n.offer_traffic();
        REQUIRE(n.s.n().run_until(SimTime::from_seconds(8.0)));
        return digest(n.s.n());
    };
    const std::string a = run_seed(7);
    CHECK(run_seed(7) == a);
    CHECK(run_seed(8) != a);
}

TEST_CASE("splitting a shared medium across partitions is refused", "[determinism]") {
    // The hub writes the deference cells of its clients, so the cluster must not be split.
    Scenario s(1, 2, 1);
    auto hub = s.build->add_hub("hub", 2, 0);
    auto a = add_test_station(s, "A", false, kAutoAssignAddr, 0);
    auto b = add_test_station(s, "B", false, kAutoAssignAddr, 1);  // wrong partition
    LinkSpec spec;
    spec.rate = kRate10M;
    spec.delay = us(1);
    s.build->connect(hub.ports[0], a.port, spec);
    s.build->connect(hub.ports[1], b.port, spec);
    (void)s.n().run_until(SimTime::from_seconds(0.01));
    CHECK(s.n().sim_ended());
    CHECK(s.n().end_message().find("must share one partition") != std::string::npos);
}

namespace {

// Three stations on a four-port switch whose traffic stack picks destinations out of the
// address pool, with S2's address written *after* the link was attached - the case that made
// the pool resolve twice and handed out partition-dependent addresses.
struct LateAddress {
    Scenario s;
    std::vector<StationNode> st;
    SwitchNode sw;

    LateAddress(std::uint32_t partitions, std::uint32_t threads, std::int64_t late_address = 0)
        : s(1, partitions, threads) {
        auto part = [partitions](std::uint32_t i) { return kernel::PartitionId{i % partitions}; };
        for (int i = 0; i < 3; ++i) {
            StationOptions opt;
            opt.interarrival = "constant (0.05)";
            opt.packet_size = "constant (512)";
            opt.start_time = 1.0;
            st.push_back(s.build->add_station(std::format("S{}", i), opt, part(static_cast<std::uint32_t>(i))));
        }
        sw = s.build->add_switch("SW", 4, part(0), SwitchOptions{FastStart::Default});
        for (int i = 0; i < 3; ++i) {
            LinkSpec spec;
            spec.rate = kRate100M;
            spec.delay = us(1);
            s.build->connect(st[static_cast<std::size_t>(i)].port, sw.ports[static_cast<std::size_t>(i)], spec);
        }
        // Configured only now, long after connect() saw "Auto Assigned".
        s.n().set_attr(st[2].mac, "MAC Parameters.Address", process::AttrValue{late_address});
    }
};

std::string run_late(std::uint32_t partitions, std::uint32_t threads) {
    LateAddress n(partitions, threads);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(2.0)));
    std::string out = digest(n.s.n());
    for (const auto& st : n.st) out += std::format("addr {}\n", mac_of(n.s.n(), st.mac)->address());
    for (ObjId mac : n.sw.macs) out += std::format("swaddr {}\n", mac_of(n.s.n(), mac)->address());
    return out;
}

}  // namespace

TEST_CASE("an address configured after the link is honoured, whatever the partitioning",
          "[determinism][address]") {
    LateAddress n(1, 1);
    REQUIRE(n.s.n().run_until(SimTime::from_seconds(2.0)));
    // S2 claims the static address 0, so the two automatic MACs are bumped past it: the pool is
    // resolved from the attributes, not from a snapshot taken at connect() time.
    CHECK(mac_of(n.s.n(), n.st[2].mac)->address() == 0);
    CHECK(mac_of(n.s.n(), n.st[0].mac)->address() != 0);
    CHECK(mac_of(n.s.n(), n.st[1].mac)->address() != 0);
    CHECK_FALSE(n.s.n().sim_ended());
    // No two MACs share an address.
    std::vector<std::int64_t> addrs;
    for (const auto& st : n.st) addrs.push_back(mac_of(n.s.n(), st.mac)->address());
    for (ObjId mac : n.sw.macs) addrs.push_back(mac_of(n.s.n(), mac)->address());
    std::sort(addrs.begin(), addrs.end());
    CHECK(std::adjacent_find(addrs.begin(), addrs.end()) == addrs.end());

    const std::string one = run_late(1, 1);
    CHECK(run_late(2, 1) == one);
    CHECK(run_late(4, 2) == one);
    CHECK(run_late(4, 4) == one);
    CHECK(run_late(1, 1) == one);  // and the same run repeats
}

TEST_CASE("changing an address after the pool was resolved ends the simulation",
          "[determinism][address]") {
    // Once an address has been handed out it must never change: the pool refuses the
    // registration and the MAC reports it instead of silently re-resolving.
    LateAddress n(1, 1);
    CHECK(n.s.shared->addresses().address_of(n.st[0].mac).has_value());  // resolves the pool
    n.s.n().set_attr(n.st[0].mac, "MAC Parameters.Address", process::AttrValue{std::int64_t{77}});
    (void)n.s.n().run_until(SimTime::from_seconds(0.001));
    CHECK(n.s.n().sim_ended());
    CHECK(n.s.n().end_message().find("after the address pool was resolved") != std::string::npos);
}
