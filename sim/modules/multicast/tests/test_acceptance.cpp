// The remaining acceptance tests of the spec's list: the shared LAN without Assert (41), the
// custom multicast routing hook (45, 46), determinism across partitions and threads (51), the
// convergence dimension indices (52) and a convergence test on a chain with hand-computed
// routing tables and timing (53).
#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "mcastfix.hpp"

using namespace netlab::multicast;
using namespace netlab::multicast::testing;

namespace {

constexpr std::string_view kG = "225.1.1.1";

// A digest of everything a run produced, for the determinism test: every node's sends in order,
// its route table and what its application received.
std::string digest(Net& net) {
    std::string out;
    for (const auto& [name, node] : net.nodes) {
        McastNode* d = mcast_node_of(node.mcast);
        if (d == nullptr) continue;
        out += "node " + name + "\n";
        for (const McastNode::SentRecord& r : d->sent) {
            out += "  s " + netlab::to_string(r.time) + " if" + std::to_string(r.iface) + " " + r.dest.to_string() +
                   " nh=" + r.next_hop.to_string() + " p=" + std::to_string(r.protocol) + " t=" +
                   std::to_string(r.msg_type) + " b=" + std::to_string(r.bits) + "\n";
        }
        out += "  rx=" + std::to_string(d->datagrams_received) + " tx=" + std::to_string(d->datagrams_sent) +
               " drop=" + std::to_string(d->datagrams_dropped) + " up=" + std::to_string(d->datagrams_delivered) +
               "\n";
        if (const PimSm* pim = net.pim(name); pim != nullptr) {
            for (const PimSm::MrouteRow& row : pim->mroute_table()) {
                out += "  r " + row.group.to_string() + " " + row.source.to_string() + " " +
                       std::string(to_string(row.type)) + " iif=" + std::to_string(row.in_intf) + " oif=";
                for (const std::int32_t o : row.out_intfs) out += std::to_string(o) + ",";
                out += "\n";
            }
            out += "  hello=" + std::to_string(pim->hellos_sent()) + " jp=" + std::to_string(pim->join_prunes_sent()) +
                   " reg=" + std::to_string(pim->registers_sent()) + " rs=" +
                   std::to_string(pim->register_stops_sent()) + " spt=" + std::to_string(pim->spt_switchovers()) + "\n";
        }
        if (const AppRecord* rec = net.app_record(name); rec != nullptr) {
            for (const auto& [at, group] : rec->received) out += "  a " + netlab::to_string(at) + " " + group.to_string() + "\n";
        }
    }
    return out;
}

// S - R0(RP) - { R1, R2 } - segment B - H, used for the duplicate-forwarding test.
struct TopologyC {
    Net net;

    TopologyC() {
        net.add_hub("A");
        net.add_hub("B");
        McastSetup s = host_setup({{"10.0.1.2", 24}});
        net.add_node("S", s);
        net.attach("A", 1, "S", 0);

        // R0: IF0 on segment A, IF1 to R1, IF2 to R2. It is the RP.
        McastSetup r0 = router_setup({{"10.0.1.1", 24}, {"10.0.5.1", 24}, {"10.0.6.1", 24}});
        r0.pim_sim_efficiency = false;
        add_static_rp(r0, "10.0.1.1");
        add_route(r0, "10.0.2.0", 24, "10.0.5.2", 1);
        net.add_node("R0", r0);
        net.attach("A", 0, "R0", 0);

        // R1: IF0 to R0, IF1 on segment B.
        McastSetup r1 = router_setup({{"10.0.5.2", 24}, {"10.0.2.1", 24}});
        r1.pim_sim_efficiency = false;
        add_static_rp(r1, "10.0.1.1");
        add_route(r1, "10.0.1.0", 24, "10.0.5.1", 0);
        net.add_node("R1", r1);
        net.link("R1", 0, "R0", 1);
        net.attach("B", 0, "R1", 1);

        // R2: IF0 to R0, IF1 on segment B with the higher address, so it is the DR there.
        McastSetup r2 = router_setup({{"10.0.6.2", 24}, {"10.0.2.2", 24}});
        r2.pim_sim_efficiency = false;
        add_static_rp(r2, "10.0.1.1");
        add_route(r2, "10.0.1.0", 24, "10.0.6.1", 0);
        net.add_node("R2", r2);
        net.link("R2", 0, "R0", 2);
        net.attach("B", 1, "R2", 1);

        McastSetup h = host_setup({{"10.0.2.10", 24}});
        net.add_node("H", h);
        net.attach("B", 2, "H", 0);
    }
};

}  // namespace

TEST_CASE("acceptance 41: without Assert two routers on one segment both forward") {
    TopologyC t;
    AppConfig hc;
    hc.src_addr = a4("10.0.2.10");
    hc.requests = {AppRequest{20.0, a4(kG), 0, 1000, false}};
    t.net.add_app("H", std::move(hc));
    AppConfig sc;
    sc.src_addr = a4("10.0.1.2");
    AppSource src;
    src.start = 40.0;
    src.stop = 42.0;
    src.interval = 1.0;
    src.group = a4(kG);
    src.payload_bits = 1000;
    sc.sources = {src};
    t.net.add_app("S", std::move(sc));

    t.net.run_to(30.0);
    PimSm* p0 = t.net.pim("R0");
    PimSm* p1 = t.net.pim("R1");
    PimSm* p2 = t.net.pim("R2");
    REQUIRE(p0 != nullptr);
    REQUIRE(p1 != nullptr);
    REQUIRE(p2 != nullptr);
    // R2 is the DR on segment B (10.0.2.2 > 10.0.2.1), so it alone acts on H's membership and
    // builds the shared tree towards the RP over its own point-to-point link.
    REQUIRE(p2->routes().size() == 1);
    CHECK(p2->routes().at(0).in_intf == 0);
    REQUIRE(p2->routes().at(0).oifs.size() == 1);
    CHECK(p2->routes().at(0).oifs[0].out_intf == 1);
    CHECK(p1->routes().size() == 0);
    REQUIRE(p0->routes().size() == 1);
    REQUIRE(p0->routes().at(0).oifs.size() == 1);
    CHECK(p0->routes().at(0).oifs[0].out_intf == 2);

    // PIM-SM's own rules cannot give R1 an outgoing interface on segment B as well: only the DR
    // acts on IGMP, and a join from a third router on B would have to have its RPF through B,
    // which makes that router's incoming and outgoing interface the same and loops the segment
    // for ever (a multicast datagram's TTL is never decremented on this path -- see the spec
    // correction). So the second forwarder's downstream state is installed directly here, which
    // is exactly what a join/prune would have installed, and the property under test is what
    // happens when two routers hold it at once.
    RteEntry fresh;
    fresh.grp_addr = a4(kG);
    fresh.src_addr = a4("10.0.1.1");
    fresh.wc_flag = true;
    fresh.rpt_flag = true;
    fresh.in_intf = 0;
    fresh.in_intf_addr = a4("10.0.5.1");
    RteEntry& e1 = p1->routes().add(std::move(fresh), true);
    (void)oif_add(p1->routes(), e1, 1, a4("10.0.2.2"), 210.0, false);
    // ... and the RP is given the matching outgoing interface towards R1.
    (void)oif_add(p0->routes(), p0->routes().at(0), 1, a4("10.0.5.2"), 210.0, false);

    t.net.run(60.0);
    const AppRecord* rec = t.net.app_record("H");
    REQUIRE(rec != nullptr);
    // Three datagrams, each delivered twice: once by R1 and once by R2. Nothing prunes the
    // loser, because PIM-SM in OPNET 14.5 has no Assert at all (spec 19.6, 26.6).
    CHECK(rec->received.size() == 6);
    std::map<std::int64_t, std::size_t> per_instant;
    for (const auto& [at, group] : rec->received) {
        CHECK(group == a4(kG));
        ++per_instant[at.ps()];
    }
    REQUIRE(per_instant.size() == 3);
    for (const auto& [ps, count] : per_instant) {
        (void)ps;
        CHECK(count == 2);
    }
    // Each router discarded the other's copy, because it arrived on the wrong interface: the RPF
    // check is what keeps the segment from looping here.
    CHECK(t.net.data("R1")->discards[DiscardReason::NoMulticastRoute] >= 3);
    CHECK(t.net.data("R2")->discards[DiscardReason::NoMulticastRoute] >= 3);
}

TEST_CASE("acceptance 45: a CUSTOM node creates only the custom child and refuses joins") {
    McastSetup r = router_setup({{"10.0.0.1", 24}, {"10.0.1.1", 24}});
    r.protocol = McastProtocol::Custom;
    Net net;
    net.add_node("R", r);
    AppConfig c;
    c.requests = {AppRequest{10.0, a4(kG), 0, 1000, false}};
    net.add_app("R", std::move(c));
    net.run(20.0);
    McastNode* d = net.data("R");
    REQUIRE(d != nullptr);
    CHECK(d->custom_mrp.valid());
    CHECK_FALSE(d->pim_sm.valid());
    CHECK_FALSE(d->igmp_host.valid());
    for (const auto& h : d->igmp_ifaces) CHECK_FALSE(h.valid());
    CHECK(net.custom("R") != nullptr);
    CHECK(net.pim("R") == nullptr);
    // The well-known groups are not registered either, because IGMP is never instantiated.
    CHECK(d->registrations.size() == 0);
    // An application join request is refused with a log entry.
    CHECK(d->log.count_text("custom multicast") == 1);
    CHECK_FALSE(d->registrations.accept(a4(kG), 0, 1000));
}

TEST_CASE("acceptance 45: an empty custom table drops every multicast datagram silently") {
    McastSetup r = router_setup({{"10.0.0.1", 24}, {"10.0.1.1", 24}});
    r.protocol = McastProtocol::Custom;
    McastSetup s = host_setup({{"10.0.0.2", 24}});
    Net net;
    net.add_node("R", r);
    net.add_node("S", s);
    net.link("S", 0, "R", 0);
    AppConfig sc;
    sc.src_addr = a4("10.0.0.2");
    AppSource src;
    src.start = 10.0;
    src.stop = 12.0;
    src.group = a4(kG);
    src.payload_bits = 800;
    sc.sources = {src};
    net.add_app("S", std::move(sc));
    net.run(20.0);
    const CustomMrp* mrp = net.custom("R");
    REQUIRE(mrp != nullptr);
    CHECK(mrp->dropped() == 3);
    CHECK(mrp->replicated() == 0);
    McastNode* d = net.data("R");
    CHECK(d->datagrams_received == 3);
    CHECK(d->datagrams_sent == 0);
    CHECK(d->discards[DiscardReason::NoMulticastRoute] == 3);
    // Counted in IP.Multicast Traffic Dropped, and silent in the log.
    const ProcessorModule* m = net.module("R");
    REQUIRE(m != nullptr);
    const ProcessorModule::StatRec* dropped = m->find_stat(stat_name::ip_mcast_dropped_pkts);
    REQUIRE(dropped != nullptr);
    CHECK(dropped->samples.size() == 6);
    CHECK(d->log.count(LogKind::PimPacketDrop) == 0);
}

TEST_CASE("acceptance 46: one custom route replicates to its out ports in order") {
    McastSetup r = router_setup({{"10.0.0.1", 24}, {"10.0.1.1", 24}, {"10.0.2.1", 24}, {"10.0.3.1", 24}});
    r.protocol = McastProtocol::Custom;
    McastSetup s = host_setup({{"10.0.2.2", 24}});
    McastSetup h3 = host_setup({{"10.0.3.2", 24}});
    McastSetup h4 = host_setup({{"10.0.0.2", 24}});
    Net net;
    net.add_node("R", r);
    net.add_node("S", s);
    net.add_node("H3", h3);
    net.add_node("H4", h4);
    net.link("S", 0, "R", 2);
    net.link("H3", 0, "R", 3);
    net.link("H4", 0, "R", 0);
    AppConfig sc;
    sc.src_addr = a4("10.0.2.2");
    AppSource src;
    src.start = 10.0;
    src.stop = 11.0;
    src.group = a4(kG);
    src.payload_bits = 800;
    sc.sources = {src};
    net.add_app("S", std::move(sc));

    net.run_to(5.0);
    CustomMrp* mrp = net.custom("R");
    REQUIRE(mrp != nullptr);
    CustomMrpTable* table = mrp->routes();
    REQUIRE(table != nullptr);
    CHECK(table == custom_mrp_table_of(net.nodes["R"].mcast));
    // {in_port (2,0), 225.1.1.1} -> [(3,0), (0,0)]
    REQUIRE(table->entry_add(McastPortInfo{2, 0}, a4(kG), {McastPortInfo{3, 0}, McastPortInfo{0, 0}}));
    CHECK_FALSE(table->entry_add(McastPortInfo{2, 0}, a4(kG), {}));  // already present
    CHECK(table->entry_exists(McastPortInfo{2, 0}, a4(kG)));
    CHECK_FALSE(table->entry_exists(McastPortInfo{1, 0}, a4(kG)));

    net.run(20.0);
    CHECK(mrp->replicated() == 4);  // two datagrams, two out ports each
    CHECK(mrp->dropped() == 0);
    McastNode* d = net.data("R");
    REQUIRE(d->sent.size() == 4);
    // In the order the out-port list holds them.
    CHECK(d->sent[0].iface == 3);
    CHECK(d->sent[1].iface == 0);
    CHECK(d->sent[2].iface == 3);
    CHECK(d->sent[3].iface == 0);
    CHECK(d->sent[0].time == d->sent[1].time);
    // The table mutators behave as the spec's API table says.
    CHECK(table->entry_update(McastPortInfo{2, 0}, a4(kG), McastPortInfo{1, 0}, CustomMrpTable::UpdateAction::Add));
    CHECK(table->all()[0].out_ports.size() == 3);
    CHECK(table->entry_update(McastPortInfo{2, 0}, a4(kG), McastPortInfo{1, 0}, CustomMrpTable::UpdateAction::Delete));
    CHECK(table->all()[0].out_ports.size() == 2);
    CHECK(table->entry_delete(McastPortInfo{2, 0}, a4(kG)));
    CHECK(table->size() == 0);
    CHECK_FALSE(table->entry_delete(McastPortInfo{2, 0}, a4(kG)));
}

// Spec 21.3 carries BOTH halves of the out port through the deferred send and writes them into
// the shared memory together. The hook instead wrote `ptc.minor_port` before each send, and the
// deferred send then overwrote it with 0 unconditionally, so a row's minor port reached nothing
// and a loop over several out ports left the last row's value in a single-slot memory nobody
// resets. The minor port now travels with its own datagram, and forwarding still goes by the
// major port alone, which is the documented limit while the interface table has no
// subinterface rows.
TEST_CASE("the custom hook carries an out-port's minor port with its own datagram") {
    const auto run = [](std::int32_t minor_a, std::int32_t minor_b) {
        McastSetup r = router_setup({{"10.0.0.1", 24}, {"10.0.1.1", 24}, {"10.0.2.1", 24}, {"10.0.3.1", 24}});
        r.protocol = McastProtocol::Custom;
        Net net;
        net.add_node("R", r);
        net.add_node("S", host_setup({{"10.0.2.2", 24}}));
        net.add_node("H3", host_setup({{"10.0.3.2", 24}}));
        net.add_node("H4", host_setup({{"10.0.0.2", 24}}));
        net.link("S", 0, "R", 2);
        net.link("H3", 0, "R", 3);
        net.link("H4", 0, "R", 0);
        AppConfig sc;
        sc.src_addr = a4("10.0.2.2");
        AppSource src;
        src.start = 10.0;
        src.stop = 11.0;
        src.group = a4(kG);
        src.payload_bits = 800;
        sc.sources = {src};
        net.add_app("S", std::move(sc));
        net.run_to(5.0);
        CustomMrp* mrp = net.custom("R");
        REQUIRE(mrp != nullptr);
        REQUIRE(mrp->routes() != nullptr);
        // The incoming port is matched on both halves; the out ports carry the minor port
        // under test.
        REQUIRE(mrp->routes()->entry_add(McastPortInfo{2, 0}, a4(kG),
                                         {McastPortInfo{3, minor_a}, McastPortInfo{0, minor_b}}));
        net.run(20.0);
        std::string out;
        for (const McastNode::SentRecord& rec : net.data("R")->sent)
            out += "if" + std::to_string(rec.iface) + "@" + netlab::to_string(rec.time) + " ";
        // The last copy handed down carries the minor port of the LAST out-port row, which is
        // what the shared memory holds afterwards -- not the 0 the deferred send used to write.
        CHECK(net.data("R")->ptc.minor_port == minor_b);
        CHECK(mrp->replicated() == 4);
        return out;
    };
    const std::string plain = run(0, 0);
    CHECK_FALSE(plain.empty());
    CHECK(run(7, 9) == plain);
}

TEST_CASE("acceptance 51: the result is bit-identical for 1, 2 and 4 partitions and 1..8 threads") {
    const auto build = [](NetworkConfig cfg) {
        auto net = std::make_unique<Net>(cfg);
        // Cross-partition streams need a non-zero delay, so every run uses the same 1 us.
        net->stream_delay = SimTime::from_us(1);
        const auto part = [&cfg](std::size_t i) {
            return static_cast<netlab::kernel::PartitionId>(i % cfg.partitions);
        };
        McastSetup s = host_setup({{"10.0.1.2", 24}});
        net->add_node("S", s, part(0));
        McastSetup r1 = router_setup({{"10.0.1.1", 24}, {"10.0.2.1", 24}});
        r1.pim_sim_efficiency = false;
        add_static_rp(r1, "10.0.2.2");
        add_route(r1, "10.0.3.0", 24, "10.0.2.2", 1);
        add_route(r1, "10.0.4.0", 24, "10.0.2.2", 1);
        net->add_node("R1", r1, part(1));
        McastSetup r2 = router_setup({{"10.0.2.2", 24}, {"10.0.3.2", 24}});
        r2.pim_sim_efficiency = false;
        add_static_rp(r2, "10.0.2.2");
        add_route(r2, "10.0.1.0", 24, "10.0.2.1", 0);
        add_route(r2, "10.0.4.0", 24, "10.0.3.3", 1);
        net->add_node("R2", r2, part(2));
        McastSetup r3 = router_setup({{"10.0.3.3", 24}, {"10.0.4.3", 24}});
        r3.pim_sim_efficiency = false;
        add_static_rp(r3, "10.0.2.2");
        add_route(r3, "10.0.1.0", 24, "10.0.3.2", 0);
        add_route(r3, "10.0.2.0", 24, "10.0.3.2", 0);
        net->add_node("R3", r3, part(3));
        McastSetup d = host_setup({{"10.0.4.4", 24}});
        // The receiver's partition is deliberately NOT part(0): with both application nodes on
        // partition 0 for every partition count, the only multi-partition test in the module
        // never ran two application processes on two threads, and the fixture's own registries
        // were never exercised across partitions.
        net->add_node("D", d, part(1));
        net->link("S", 0, "R1", 0);
        net->link("R1", 1, "R2", 0);
        net->link("R2", 1, "R3", 0);
        net->link("R3", 1, "D", 0);
        AppConfig rc;
        rc.src_addr = a4("10.0.4.4");
        rc.requests = {AppRequest{20.0, a4(kG), 0, 1000, false}, AppRequest{25.0, a4("225.2.2.2"), 0, 2000, false},
                       AppRequest{200.0, a4(kG), 0, 1000, true}};
        net->add_app("D", std::move(rc));
        AppConfig sc;
        sc.src_addr = a4("10.0.1.2");
        AppSource src;
        src.start = 50.0;
        src.stop = 150.0;
        src.interval = 2.0;
        src.group = a4(kG);
        src.payload_bits = 1000;
        sc.sources = {src};
        net->add_app("S", std::move(sc));
        return net;
    };

    std::string reference;
    for (const std::uint32_t partitions : {1u, 2u, 4u}) {
        for (const std::uint32_t threads : {1u, 2u, 4u, 8u}) {
            NetworkConfig cfg;
            cfg.seed = 12345;
            cfg.partitions = partitions;
            cfg.threads = threads;
            auto net = build(cfg);
            net->run(250.0);
            CHECK(net->net->errors().empty());
            const std::string d = digest(*net);
            CHECK_FALSE(d.empty());
            if (reference.empty()) {
                reference = d;
            } else {
                CHECK(d == reference);
            }
        }
    }
    // The run really did something.
    CHECK(reference.find("spt=") != std::string::npos);
    CHECK(reference.find("  a ") != std::string::npos);
}

TEST_CASE("acceptance 52: a group gets a convergence dimension index, and 21 groups do not overrun") {
    // A router with 21 static membership groups: every one of them triggers a table change, so
    // every one is assigned its own dimension index. OPNET's handle array holds exactly 20 and
    // indexes past the end for the 21st (deviation 26.4g).
    McastSetup r = router_setup({{"10.0.0.1", 24}});
    add_static_rp(r, "10.0.0.1");
    for (int i = 0; i < 21; ++i) {
        r.igmp_router.ifaces[0].membership_groups.push_back(
            netlab::netaddr::Ipv4Address{225, 1, 1, static_cast<std::uint8_t>(i + 1)});
    }
    Net net;
    net.add_node("R", r);
    net.run(60.0);
    const PimSm* pim = net.pim("R");
    REQUIRE(pim != nullptr);
    CHECK(pim->routes().size() == 21);
    const ProcessorModule* m = net.module("R");
    REQUIRE(m != nullptr);
    std::size_t registered = 0;
    for (int i = 0; i < 21; ++i)
        if (m->find_stat(stat_name::pim_router_convg_activity, i) != nullptr) ++registered;
    CHECK(registered == 21);
    CHECK(m->find_stat(stat_name::pim_router_convg_activity, 21) == nullptr);
    CHECK(net.net->errors().empty());
}

TEST_CASE("acceptance 53: a chain converges to the hand-computed shared trees") {
    // R1(RP) - R2 - R3 - R4 - R5 - R6, with D4 behind R4 and D6 behind R6. D4 joins G1 and D6
    // joins G2 at t = 20 s. The links carry no delay, so every join propagates inside the same
    // event and the trees are complete at t = 20 s exactly.
    //
    // Hand-computed shared trees:
    //   G1 = 225.1.1.1: R4 (the DR on D4's subnet) -> R3 -> R2 -> R1 (the RP)
    //   G2 = 225.2.2.2: R6 (the DR on D6's subnet) -> R5 -> R4 -> R3 -> R2 -> R1
    // so R1..R4 hold two (*,G) entries each and R5, R6 hold one.
    constexpr int kRouters = 6;
    Net net;
    const std::string rp = "10.0.1.1";  // R1's own first interface
    for (int i = 1; i <= kRouters; ++i) {
        // IF0 faces the previous router (R1's is the RP's own subnet), IF1 the next router,
        // IF2 the local host subnet. The link between Ri and R(i+1) is 10.1.i.0/24 with
        // Ri = .1 and R(i+1) = .2.
        const std::string if0 = i == 1 ? rp : "10.1." + std::to_string(i - 1) + ".2";
        std::vector<std::pair<std::string, unsigned>> addrs = {
            {if0, 24},
            {"10.1." + std::to_string(i) + ".1", 24},
            {"10.2." + std::to_string(i) + ".1", 24},
        };
        McastSetup r = router_setup(addrs);
        r.pim_sim_efficiency = false;
        add_static_rp(r, rp);
        // The only RPF target of a shared tree is the RP, which every router but R1 reaches
        // through IF0 and the previous router.
        if (i > 1) add_route(r, "10.0.1.0", 24, "10.1." + std::to_string(i - 1) + ".1", 0);
        net.add_node("R" + std::to_string(i), r);
    }
    for (int i = 1; i < kRouters; ++i) {
        net.link("R" + std::to_string(i), 1, "R" + std::to_string(i + 1), 0);
    }
    // Two receivers.
    McastSetup d4 = host_setup({{"10.2.4.10", 24}});
    net.add_node("D4", d4);
    net.link("D4", 0, "R4", 2);
    McastSetup d6 = host_setup({{"10.2.6.10", 24}});
    net.add_node("D6", d6);
    net.link("D6", 0, "R6", 2);
    AppConfig c4;
    c4.src_addr = a4("10.2.4.10");
    c4.requests = {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false}};
    net.add_app("D4", std::move(c4));
    AppConfig c6;
    c6.src_addr = a4("10.2.6.10");
    c6.requests = {AppRequest{20.0, a4("225.2.2.2"), 0, 1000, false}};
    net.add_app("D6", std::move(c6));

    net.run_to(21.0);
    CHECK(net.net->errors().empty());
    const int expected[kRouters] = {2, 2, 2, 2, 1, 1};
    for (int i = 1; i <= kRouters; ++i) {
        const PimSm* pim = net.pim("R" + std::to_string(i));
        REQUIRE(pim != nullptr);
        CHECK(pim->routes().size() == static_cast<std::size_t>(expected[i - 1]));
        for (std::size_t k = 0; k < pim->routes().size(); ++k) {
            const RteEntry& e = pim->routes().at(k);
            CHECK(classify(e) == EntryType::SharedTree);
            CHECK(e.src_addr == a4(rp));
            CHECK_FALSE(e.oifs.empty());
            // The RP keeps its incoming interface undefined; everyone else points back at the
            // RP over IF0.
            if (i == 1) {
                CHECK(e.in_intf == kIfaceUndef);
            } else {
                CHECK(e.in_intf == 0);
            }
        }
    }
    // The downstream interface of every transit router is the one facing the next hop of the
    // tree: IF1 towards the receiver, except at the receiver's own DR where it is IF2.
    const PimSm* p3 = net.pim("R3");
    REQUIRE(p3 != nullptr);
    for (std::size_t k = 0; k < p3->routes().size(); ++k) {
        REQUIRE(p3->routes().at(k).oifs.size() == 1);
        CHECK(p3->routes().at(k).oifs[0].out_intf == 1);
    }
    const PimSm* p4 = net.pim("R4");
    REQUIRE(p4 != nullptr);
    for (std::size_t k = 0; k < p4->routes().size(); ++k) {
        const RteEntry& e = p4->routes().at(k);
        REQUIRE(e.oifs.size() == 1);
        if (e.grp_addr == a4("225.1.1.1")) {
            CHECK(e.oifs[0].out_intf == 2);  // its own receiver's subnet
            CHECK(e.oifs[0].local_entry);
        } else {
            CHECK(e.oifs[0].out_intf == 1);  // onwards to R5
            CHECK(e.oifs[0].downstream_entry);
        }
    }
    net.run(60.0);
}
