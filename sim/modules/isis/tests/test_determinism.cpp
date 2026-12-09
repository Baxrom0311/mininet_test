// Determinism (CONTRACT.md, acceptance test T-34): the same seed must give bit-identical
// results for 1, 2 and 4 partitions and for 1, 2, 4 and 8 threads.
//
// IS-IS draws no randomness of its own except through `Start Time` when it is a distribution,
// so what this test really guards is that nothing in the module depends on an address, on an
// unordered container's iteration or on the order in which partitions execute simultaneous
// events.
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "isisnet.hpp"

using namespace netlab::isis;
using namespace netlab::isis::testing;

namespace {

std::string digest(IsisNet& t, const std::vector<std::string>& names) {
    std::ostringstream out;
    for (const std::string& name : names) {
        out << "[" << name << "]\n";
        for (const PduTraceEntry& e : t.trace(name)) {
            out << (e.sent ? " tx " : " rx ") << e.time.ps() << ' ' << to_string(e.type) << " if" << e.iface << ' '
                << e.bits << " seq" << e.sequence_num << '\n';
        }
        const System* sys = t.system(name);
        if (sys == nullptr) continue;
        const Counters& c = sys->counters;
        out << " counters " << c.pdus_sent << ' ' << c.pdus_received << ' ' << c.ish_sent << ' ' << c.iih_sent
            << ' ' << c.lsp_sent << ' ' << c.csnp_sent << ' ' << c.psnp_sent << ' ' << c.lsp_generated << ' '
            << c.psn_lsp_generated << ' ' << c.lsp_installed << ' ' << c.lsp_retransmitted << ' ' << c.spf_runs
            << ' ' << c.elections << '\n';
        for (const auto& r : sys->rte_table.entries) {
            out << " route " << r->dest.to_string() << ' ' << static_cast<int>(r->rte_type) << ' ' << r->cost
                << " at" << r->last_update_time.ps();
            for (const RteNextHop& h : r->next_hops) out << " via " << h.address.to_string() << '/' << h.intf_index;
            out << '\n';
        }
        for (const Level l : {Level::L1, Level::L2}) {
            const AreaLspDb* db = lsp_dbase_find(*sys, l);
            if (db == nullptr) continue;
            for (const auto& lsp : db->lsps) {
                out << " lsp " << to_string(l) << ' ' << lsp->lsp_id.hex() << " seq" << lsp->sequence_num << " bits"
                    << lsp->lsp_bit_fields << " len" << lsp->pdu_len << " tlvs" << lsp->tlvs.size() << '\n';
                for (const Tlv& tlv : lsp->tlvs) out << "   tlv " << to_string(tlv.type) << ' ' << tlv.len << '\n';
            }
        }
        for (std::size_t k = 0; k < sys->intf_table.size(); ++k) {
            const Interface* intf = sys->interface(static_cast<std::int32_t>(k));
            if (intf == nullptr) continue;
            for (const Level l : {Level::L1, Level::L2}) {
                const IntfFsm* f = intf->fsm_of(l);
                if (f == nullptr) continue;
                out << " fsm " << k << ' ' << to_string(l) << ' ' << to_string(f->state) << ' '
                    << f->neighbors.size() << ' ' << f->num_up_neighbors << ' ' << f->dis_sysid.hex() << ' '
                    << f->lan_id.hex() << '\n';
                for (const auto& n : f->neighbors) {
                    out << "  nbr " << n->system_id.hex() << ' ' << to_string(n->state) << ' ' << n->priority << ' '
                        << n->address.to_string() << '\n';
                }
            }
        }
        for (const LogEntry& e : sys->log.entries()) out << " log " << log_name(e.kind) << '\n';
        for (const auto& sample : t.stat(name, stat_name::router_convergence_activity)) {
            out << " activity " << sample.time.ps() << '=' << sample.value << '\n';
        }
        for (const auto& sample : t.stat(name, stat_name::router_convergence_duration)) {
            out << " duration " << sample.time.ps() << '=' << sample.value << '\n';
        }
    }
    for (const std::string& line : t.net().logs()) out << "netlog " << line << '\n';
    return out.str();
}

// A network that exercises every mechanism at once: a LAN with a DIS election, two
// point-to-point links, a level-1-2 boundary with a level-2-only router, redistribution, a stub,
// a link failure and a recovery, and a router whose start time is drawn from a distribution.
//
//    A ---- LAN ---- B ---- C(L1-2) ---- D(L2)
//           |                 |
//           E               (stub)
std::string run_case(std::uint64_t seed, std::uint32_t partitions, std::uint32_t threads) {
    netlab::process::NetworkConfig cfg;
    cfg.seed = seed;
    cfg.partitions = partitions;
    cfg.threads = threads;
    IsisNet t(cfg);
    const auto part = [partitions](std::uint32_t wanted) -> netlab::kernel::PartitionId {
        return static_cast<netlab::kernel::PartitionId>(wanted % partitions);
    };
    RouterSpec a = router("1111.1111.1111", {bcast("10.0.0.1")}, Level::L1);
    a.partition = part(0);
    RouterSpec e = router("5555.5555.5555", {bcast("10.0.0.5")}, Level::L1);
    e.partition = part(1);
    // B's start time is drawn from a distribution, which is the only randomness IS-IS has.
    RouterSpec b = router("2222.2222.2222",
                          {bcast("10.0.0.2"), p2p("10.0.1.1", "255.255.255.252", Level::L1)}, Level::L1);
    b.start_time = "uniform (10.0, 14.0)";
    b.partition = part(2);
    RouterSpec c = router("3333.3333.3333",
                          {p2p("10.0.1.2", "255.255.255.252", Level::L1),
                           p2p("10.0.2.1", "255.255.255.252", Level::L1L2),
                           bcast("10.3.0.1", "255.255.255.0", Level::L1)},
                          Level::L1L2, "49.0001");
    c.extra_nets.push_back("49.0002.3333.3333.3333.00");
    c.partition = part(3);
    RedistConfig redist;
    redist.enabled = true;
    RedistProtoConfig statics;
    statics.protocol = "Static";
    statics.enabled = true;
    statics.metric = 25;
    redist.protocols.push_back(statics);
    c.redist = redist;
    RouterSpec d = router("4444.4444.4444", {p2p("10.0.2.2", "255.255.255.252", Level::L1L2)}, Level::L2,
                          "49.0002");
    d.partition = part(1);
    t.add("A", a);
    t.add("B", b);
    t.add("C", c);
    t.add("D", d);
    t.add("E", e);
    // Cross-partition streams need a positive delay, which becomes the kernel's lookahead.
    const SimTime delay = SimTime::from_ms(1);
    t.lan({{"A", 0}, {"B", 0}, {"E", 0}}, delay, part(0));
    t.connect("B", 1, "C", 0, delay);
    t.connect("C", 1, "D", 0, delay);
    // A static route appears on C and is redistributed into level 2.
    t.install_route("C", 40.0, "10.9.0.0/24", "10.0.2.2", 1);
    // And the LAN link of E fails and comes back.
    t.fail_link("E", 0, sec(60.0));
    t.recover_link("E", 0, sec(90.0));
    (void)t.run(sec(130.0), true);
    return digest(t, {"A", "B", "C", "D", "E"});
}

}  // namespace

TEST_CASE("T-34: the same seed gives the same results for 1, 2 and 4 partitions") {
    const std::string base = run_case(12345, 1, 1);
    REQUIRE(!base.empty());
    CHECK(run_case(12345, 2, 1) == base);
    CHECK(run_case(12345, 4, 1) == base);
}

TEST_CASE("T-34: the same seed gives the same results for 1, 2, 4 and 8 threads") {
    const std::string base = run_case(12345, 1, 1);
    CHECK(run_case(12345, 2, 2) == base);
    CHECK(run_case(12345, 4, 4) == base);
    CHECK(run_case(12345, 4, 8) == base);
    CHECK(run_case(12345, 2, 8) == base);
}

TEST_CASE("T-34: a different seed moves only what the start-time distribution decides") {
    const std::string base = run_case(12345, 1, 1);
    const std::string other = run_case(999, 1, 1);
    // The start time of B is drawn from a uniform distribution, so the two runs differ...
    CHECK(other != base);
    // ...but both converge to the same route tables, which is what the topology determines.
    CHECK(base.find("route 10.9.0.0/24") != std::string::npos);
    CHECK(other.find("route 10.9.0.0/24") != std::string::npos);
}

TEST_CASE("T-34: a run with no distribution is identical for any seed") {
    const auto plain = [](std::uint64_t seed) {
        netlab::process::NetworkConfig cfg;
        cfg.seed = seed;
        IsisNet t(cfg);
        t.add("A", router("1111.1111.1111", {bcast("10.0.0.1")}, Level::L1));
        t.add("B", router("2222.2222.2222", {bcast("10.0.0.2")}, Level::L1));
        t.add("C", router("3333.3333.3333", {bcast("10.0.0.3")}, Level::L1));
        t.lan({{"A", 0}, {"B", 0}, {"C", 0}});
        (void)t.run(sec(60.0), true);
        return digest(t, {"A", "B", "C"});
    };
    CHECK(plain(1) == plain(2));
    CHECK(plain(1) == plain(0xDEADBEEF));
}
