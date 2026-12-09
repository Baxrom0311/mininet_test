// Determinism: the same seed must give bit-identical results for any partition count and any
// thread count (sim/CONTRACT.md; acceptance test 75).
#include <format>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ospfnet.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

// Everything a run produced, as one string: the routing tables, the databases, the neighbour
// and interface states, the counters and every statistic sample.
std::string digest(Topology& topo, const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) {
        OspfRouter* r = topo.router(name);
        if (r == nullptr) {
            out += std::format("{}: no router\n", name);
            continue;
        }
        out += std::format("{} id={} spf={} orig={} inst={} routes={}\n", name, r->router_id.to_string(),
                           r->spf_runs, r->lsas_originated, r->lsas_installed, r->routes_installed);
        for (const RteEntry& e : r->table.current) {
            out += std::format("  rte {} type={} path={} cost={} area={}\n", e.dest_prefix.to_string(),
                               to_string(e.route_dest_type), to_string(e.path_type), e.cost,
                               e.area_id.to_string());
            for (const RtePath& p : e.path_list) {
                out += std::format("    hop {} if={}\n", p.next_hop.to_string(), p.out_intf_index);
            }
        }
        for (const auto& area : r->areas) {
            out += std::format("  area {} type={} transit={}\n", area->area_id.to_string(),
                               to_string(area->area_type), area->transit_capability ? 1 : 0);
            for (const LsaType t : {LsaType::RouterLinks, LsaType::NetworkLinks,
                                    LsaType::NetworkSummaryLinks, LsaType::AsbrSummaryLinks}) {
                const std::vector<LsaRef>* list = area->list_for(t);
                if (list == nullptr) continue;
                for (const LsaRef& l : *list) {
                    out += std::format("    lsa {} lsid={} adv={} seq={} age={} links={}\n",
                                       to_string(l->header.type), l->header.link_state_id.to_string(),
                                       l->header.router_id.to_string(), l->header.sequence_num,
                                       l->header.age, l->router.links.size());
                }
            }
        }
        for (const auto& i : r->interfaces) {
            out += std::format("  intf {} state={} dr={} bdr={} hellos={} elections={}\n",
                               i->interface_address.to_string(), to_string(i->oper_state),
                               i->dr_id.to_string(), i->backup_dr_id.to_string(), i->hellos_sent,
                               i->elections);
            for (const auto& n : i->neighbors) {
                out += std::format("    nbr {} addr={} state={} master={} seq={}\n", n->nbr_id.to_string(),
                                   n->ip_address.to_string(), to_string(n->state), n->master_status ? 1 : 0,
                                   n->sequence_num);
            }
        }
        // Every sample of the per-process and module statistics, time and value.
        for (const std::string_view sname : {stat_name::proc_hello_pkts, stat_name::proc_dd_pkts,
                                             stat_name::proc_lsu_mcast_pkts, stat_name::proc_lsr_pkts}) {
            const auto samples = topo.stat(name, sname, 0);
            out += std::format("  stat {} n={}\n", sname, samples.size());
            for (const netlab::process::Sample& s : samples) {
                out += std::format("    {} {}\n", s.time.ps(), s.value);
            }
        }
        const auto sent = topo.stat(name, stat_name::traffic_sent);
        out += std::format("  stat sent n={}\n", sent.size());
        for (const netlab::process::Sample& s : sent) {
            out += std::format("    {} {}\n", s.time.ps(), s.value);
        }
    }
    return out;
}

// The chain of acceptance test 72, with every node in partition `k % partitions`.
std::string run_chain(std::uint32_t partitions, std::uint32_t threads) {
    netlab::process::NetworkConfig cfg;
    cfg.seed = 4242;
    cfg.partitions = partitions;
    cfg.threads = threads;
    Topology topo(cfg);
    const char* addrs[4][2] = {{"10.0.1.1", ""},
                               {"10.0.1.2", "10.0.2.1"},
                               {"10.0.2.2", "10.0.3.1"},
                               {"10.0.3.2", ""}};
    std::vector<std::string> names;
    for (int k = 0; k < 4; ++k) {
        std::vector<std::pair<std::string, std::string>> ifs;
        ifs.emplace_back(addrs[k][0], "255.255.255.0");
        if (addrs[k][1][0] != '\0') ifs.emplace_back(addrs[k][1], "255.255.255.0");
        const std::string id = std::to_string(k + 1) + "." + std::to_string(k + 1) + "." +
                               std::to_string(k + 1) + "." + std::to_string(k + 1);
        const std::string name = "R" + std::to_string(k + 1);
        names.push_back(name);
        topo.add(p2p_router(name, ifs, id),
                 static_cast<netlab::kernel::PartitionId>(static_cast<std::uint32_t>(k) % partitions));
    }
    for (int k = 0; k < 3; ++k) {
        const std::int32_t a_if = k == 0 ? 0 : 1;
        topo.connect(Link{"R" + std::to_string(k + 1), a_if, "R" + std::to_string(k + 2), 0, 1.0});
    }
    REQUIRE(topo.run(150.0).has_value());
    return digest(topo, names);
}

// The broadcast segment of acceptance test 73.
std::string run_segment(std::uint32_t partitions, std::uint32_t threads) {
    netlab::process::NetworkConfig cfg;
    cfg.seed = 909;
    cfg.partitions = partitions;
    cfg.threads = threads;
    Topology topo(cfg);
    std::vector<std::string> names;
    std::vector<std::pair<std::string, std::int32_t>> members;
    for (int k = 1; k <= 5; ++k) {
        const std::string id = std::to_string(k) + "." + std::to_string(k) + "." + std::to_string(k) + "." +
                               std::to_string(k);
        const std::string name = "R" + std::to_string(k);
        names.push_back(name);
        topo.add(bcast_router(name, {{"10.0.0." + std::to_string(k), "255.255.255.0"}}, id),
                 static_cast<netlab::kernel::PartitionId>(static_cast<std::uint32_t>(k - 1) % partitions));
        members.emplace_back(name, 0);
    }
    topo.add_segment("LAN", members);
    REQUIRE(topo.run(200.0).has_value());
    return digest(topo, names);
}

}  // namespace

TEST_CASE("acceptance 75: the chain gives identical results for 1, 2 and 4 partitions") {
    const std::string one = run_chain(1, 1);
    CHECK(!one.empty());
    CHECK(run_chain(2, 1) == one);
    CHECK(run_chain(4, 1) == one);
}

TEST_CASE("acceptance 75: the chain gives identical results for 1, 2, 4 and 8 threads") {
    const std::string one = run_chain(1, 1);
    CHECK(run_chain(4, 2) == one);
    CHECK(run_chain(4, 4) == one);
    CHECK(run_chain(4, 8) == one);
    CHECK(run_chain(2, 8) == one);
}

TEST_CASE("acceptance 75: the broadcast segment is deterministic too") {
    const std::string one = run_segment(1, 1);
    CHECK(!one.empty());
    CHECK(run_segment(2, 1) == one);
    CHECK(run_segment(4, 1) == one);
    CHECK(run_segment(4, 4) == one);
    CHECK(run_segment(4, 8) == one);
}

TEST_CASE("the same seed twice gives the same run, and a different seed a different one") {
    const std::string a = run_chain(1, 1);
    const std::string b = run_chain(1, 1);
    CHECK(a == b);
    netlab::process::NetworkConfig cfg;
    cfg.seed = 7;
    Topology topo(cfg);
    topo.add(p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1"));
    topo.add(p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2"));
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(150.0).has_value());
    // A different topology under a different seed must not accidentally match.
    CHECK(digest(topo, {"R1", "R2"}) != a);
}

TEST_CASE("the LSA sequence counter is per router and reproducible") {
    // Spec 17.4: one global counter would make a partitioned run non-deterministic, so each
    // router has its own, starting at a value that is a pure function of the configuration.
    const std::string a = run_chain(1, 1);
    const std::string b = run_chain(4, 8);
    CHECK(a == b);
    // The digest contains the sequence numbers, so an identical digest is an identical
    // numbering: nothing about it depends on the partitioning or the thread count.
    CHECK(a.find("seq=") != std::string::npos);
}
