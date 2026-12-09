// Determinism: the same seed must give bit-identical results for 1, 2 and 4 partitions and for
// 1, 2, 4 and 8 threads, and a different seed must move the randomised decisions.
// Spec acceptance test 35; CONTRACT.md determinism rules.
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include "ipnet.hpp"
#include "netlab/ip/stats.hpp"

using namespace netlab::ip;
using namespace netlab::ip::testing;

namespace {

// Everything a run produced that a result file would contain, as one canonical string.
std::string digest(Topology& topo, const std::vector<std::string>& nodes) {
    std::ostringstream out;
    for (const std::string& name : nodes) {
        const netlab::process::ProcessorModule* m = topo.net().module(topo.node(name).ip);
        if (m == nullptr) continue;
        out << "[" << name << "]\n";
        for (const auto& rec : m->stats()) {
            out << rec.name << '#' << rec.dim_index << '@' << static_cast<int>(rec.scope) << ':';
            for (const auto& sample : rec.samples) out << sample.time.ps() << '=' << sample.value << ',';
            out << '\n';
        }
        // What the application above IP saw, in arrival order.
        for (const Rx& r : topo.node(name).hooks->rx) {
            out << "rx " << r.time.ps() << ' ' << r.src.to_string() << "->" << r.dest.to_string() << ' ' << r.bits
                << ' ' << r.tos << '\n';
        }
        // The forwarding state the run left behind.
        if (const ModuleData* md = topo.data(name); md != nullptr) {
            out << "fwd " << md->forwarded_packets << " deliv " << md->delivered_packets << " drop "
                << md->dropped_packets << " ident " << md->dgram_id << '\n';
            for (const auto& [reason, count] : md->drops_by_reason) {
                out << "  drop " << to_string(reason) << '=' << count << '\n';
            }
            for (const RouteEntry& e : md->fib.entries()) {
                out << "  route " << e.prefix.to_string() << ' ' << to_string(e.proto) << ' ' << e.admin_distance;
                for (const NextHop& h : e.hops) out << " via " << h.addr.to_string() << '/' << h.port.iface;
                out << '\n';
            }
        }
    }
    for (const std::string& line : topo.net().logs()) out << "log " << line << '\n';
    return out.str();
}

// A network that exercises every randomised decision the module has: equal-cost multipath next
// hops (one uniform draw per packet), RED on an output queue, ping start times, fragmentation,
// reassembly, broadcast and a link failure with a recovery.
//
//        A ---\                       /--- D
//               R1 === R2 (two links)
//        B ---/                       \--- E
std::string run_case(std::uint64_t seed, std::uint32_t partitions, std::uint32_t threads) {
    netlab::process::NetworkConfig cfg;
    cfg.seed = seed;
    cfg.partitions = partitions;
    cfg.threads = threads;
    Topology topo(cfg);

    auto part = [partitions](std::uint32_t wanted) -> netlab::kernel::PartitionId {
        return static_cast<netlab::kernel::PartitionId>(wanted % partitions);
    };

    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig b = host({iface("10.0.5.2", "255.255.255.0")}, "10.0.5.1");
    // R1 has two equal-cost paths to 10.0.4.0/24 through R2, which forces a per-packet draw.
    NodeIpConfig r1 = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0"),
                              iface("10.0.3.1", "255.255.255.0"), iface("10.0.5.1", "255.255.255.0")},
                             50000);
    r1.static_routes = {StaticRouteConfig{"10.0.4.0", "255.255.255.0", "10.0.2.2", 1},
                        StaticRouteConfig{"10.0.4.0", "255.255.255.0", "10.0.3.2", 1}};
    r1.multipath_threshold = -1;
    NodeIpConfig r2 = router({iface("10.0.2.2", "255.255.255.0"), iface("10.0.3.2", "255.255.255.0"),
                              iface("10.0.4.1", "255.255.255.0")},
                             50000);
    r2.static_routes = {StaticRouteConfig{"10.0.1.0", "255.255.255.0", "10.0.2.1", 1},
                        StaticRouteConfig{"10.0.5.0", "255.255.255.0", "10.0.2.1", 1}};
    // RED on the interface towards D and E, so the queue draws as well.
    r2.interfaces[2].qos_scheme = QueueScheme::Fifo;
    r2.interfaces[2].qos_profile = "Red Profile";
    r2.interfaces[2].reserved_bandwidth_type = BandwidthType::Absolute;
    r2.interfaces[2].max_reserved_bandwidth = 2e6;
    r2.interfaces[2].buffer_size = 1000000;
    QueueProfile red = default_profile_fifo();
    red.name = "Red Profile";
    red.aggregate_limit = 1000;
    red.queues[0].queue_limit = 1000;
    red.queues[0].red = RedMode::Red;
    red.queues[0].red_params.exponential_weight = 4;
    red.queues[0].red_params.rows = {RedParams::Row{0, 1, 4, 2}};
    r2.qos_profiles = {red};
    NodeIpConfig d = host({iface("10.0.4.2", "255.255.255.0")}, "10.0.4.1");

    // A pings D, which adds the ICMP path and its timers.
    PingDemandConfig ping;
    ping.pattern = "Default";
    ping.start_time = 2.0;
    ping.destination = "10.0.4.2";
    ping.destination_node = "D";
    a.ping_demands = {ping};

    topo.add("A", a, part(0));
    topo.add("B", b, part(1));
    topo.add("R1", r1, part(0));
    topo.add("R2", r2, part(1));
    topo.add("D", d, part(1));
    // Cross-partition streams need a positive delay, which these all have.
    topo.connect("A", 0, "R1", 0, SimTime::from_ms(1));
    topo.connect("B", 0, "R1", 3, SimTime::from_ms(1));
    topo.connect("R1", 1, "R2", 0, SimTime::from_ms(2));
    topo.connect("R1", 2, "R2", 1, SimTime::from_ms(2));
    topo.connect("R2", 2, "D", 0, SimTime::from_ms(1));

    // A sends a burst of datagrams, some of which need fragmenting, plus one broadcast.
    SendSpec burst;
    burst.at = 1.0;
    burst.dest = "10.0.4.2";
    burst.payload_bits = 1000 * 8;
    burst.count = 20;
    burst.interval = 0.001;
    SendSpec big = burst;
    big.at = 3.0;
    big.payload_bits = 3000 * 8;
    big.count = 5;
    big.interval = 0.01;
    SendSpec bcast;
    bcast.at = 4.0;
    bcast.dest = "255.255.255.255";
    bcast.payload_bits = 400 * 8;
    bcast.count = 1;
    topo.node("A").hooks->sends = {burst, big, bcast};
    // B sends a stream of its own towards D, so both partitions originate traffic.
    SendSpec from_b;
    from_b.at = 1.5;
    from_b.dest = "10.0.4.2";
    from_b.payload_bits = 800 * 8;
    from_b.count = 15;
    from_b.interval = 0.002;
    topo.node("B").hooks->sends = {from_b};

    // A link failure and a recovery on one of the two equal-cost paths.
    (void)post_iface_event(topo.net(), topo.node("R1").ip, 1, true, sec(5));
    (void)post_iface_event(topo.net(), topo.node("R1").ip, 1, false, sec(7));

    const auto ok = topo.run(sec(12));
    REQUIRE(ok.has_value());
    // A cross-partition cancellation the kernel refused would make the result depend on the
    // partitioning, which this module must never do.
    CHECK(topo.net().late_cancels() == 0);
    return digest(topo, {"A", "B", "R1", "R2", "D"});
}

}  // namespace

TEST_CASE("the same seed gives identical results for 1, 2 and 4 partitions") {
    const std::string one = run_case(12345, 1, 1);
    CHECK_FALSE(one.empty());
    CHECK(run_case(12345, 2, 1) == one);
    CHECK(run_case(12345, 4, 1) == one);
}

TEST_CASE("the same seed gives identical results for 1, 2, 4 and 8 threads") {
    const std::string one = run_case(12345, 4, 1);
    CHECK(run_case(12345, 4, 2) == one);
    CHECK(run_case(12345, 4, 4) == one);
    CHECK(run_case(12345, 4, 8) == one);
}

TEST_CASE("a repeated run with the same configuration is byte-identical") {
    CHECK(run_case(999, 2, 2) == run_case(999, 2, 2));
}

TEST_CASE("a different seed moves the randomised decisions") {
    // Load balancing, RED and the ping start distribution all draw from the seeded streams, so
    // the two digests must differ; if they did not, nothing random would be in the path.
    CHECK(run_case(1, 1, 1) != run_case(2, 1, 1));
}

TEST_CASE("the FIB iterates in prefix order, independent of insertion order") {
    // The ordering guarantee the digest above relies on.
    Fib a;
    Fib b;
    for (Fib* f : {&a, &b}) {
        f->set_usage_threshold(-1);
        f->set_port_resolver([](netaddr::Ipv4Address) { return PortInfo{}; });
    }
    const char* forward[] = {"10.0.0.0/8", "10.1.0.0/16", "10.1.2.0/24", "11.0.0.0/8"};
    AddOptions opt;
    opt.indirect_next_hop = true;
    NextHop hop;
    hop.port = PortInfo{0, 0};
    for (const char* s : forward) {
        (void)a.add(netaddr::Ipv4Prefix::parse(s).value(), hop, RouteProto::Static, 1, 0, opt);
    }
    for (std::size_t k = 4; k-- > 0;) {
        (void)b.add(netaddr::Ipv4Prefix::parse(forward[k]).value(), hop, RouteProto::Static, 1, 0, opt);
    }
    std::string sa;
    std::string sb;
    for (const RouteEntry& e : a.entries()) sa += e.prefix.to_string() + ";";
    for (const RouteEntry& e : b.entries()) sb += e.prefix.to_string() + ";";
    CHECK(sa == sb);
    CHECK(sa == "10.0.0.0/8;10.1.0.0/16;10.1.2.0/24;11.0.0.0/8;");
}

TEST_CASE("routing records are addressed by handle, never by pointer") {
    // A pointer value must never influence a result (CONTRACT.md); the pool hands out
    // generation-tagged handles and refuses a stale one.
    RteInfoPool pool;
    const std::int64_t first = pool.create();
    REQUIRE(pool.get(first) != nullptr);
    pool.get(first)->iface_index = 7;
    pool.destroy(first);
    CHECK(pool.get(first) == nullptr);
    const std::int64_t second = pool.create();
    CHECK(second != first);               // the generation moved on
    REQUIRE(pool.get(second) != nullptr);
    CHECK(pool.get(second)->iface_index == kIfaceInvalid);  // and the slot was cleared
    CHECK(pool.live() == 1);
    pool.destroy(second);
    CHECK(pool.live() == 0);
}
