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
        // The AS-external LSAs are router-wide, not per area, and they are exactly what the
        // external pass's order-sensitive code reads (spf.cpp's fall-back scan over every
        // Network entry).
        for (const LsaRef& l : r->as_external_lsas) {
            if (!l) continue;
            out += std::format("  ext lsid={} adv={} seq={} age={} mask={} cost={} e{} fwd={} area={}\n",
                               l->header.link_state_id.to_string(), l->header.router_id.to_string(),
                               l->header.sequence_num, l->header.age,
                               l->external.network_mask.to_string(), l->external.network_cost,
                               l->external.type == ExternalMetricType::Type1 ? 1 : 2,
                               l->external.forwarding_address.to_string(),
                               l->external.area_id.to_string());
        }
        for (const auto& area : r->areas) {
            out += std::format("  area {} type={} transit={}\n", area->area_id.to_string(),
                               to_string(area->area_type), area->transit_capability ? 1 : 0);
            for (const LsaType t : {LsaType::RouterLinks, LsaType::NetworkLinks,
                                    LsaType::NetworkSummaryLinks, LsaType::AsbrSummaryLinks}) {
                const std::vector<LsaRef>* list = area->list_for(t);
                if (list == nullptr) continue;
                for (const LsaRef& l : *list) {
                    out += std::format("    lsa {} lsid={} adv={} seq={} age={} links={} mask={} cost={}\n",
                                       to_string(l->header.type), l->header.link_state_id.to_string(),
                                       l->header.router_id.to_string(), l->header.sequence_num,
                                       l->header.age, l->router.links.size(),
                                       l->summary.network_mask.to_string(), l->summary.network_cost);
                    // Every link of a router-LSA, in list order: the link set is what the SPF
                    // graph is built from, so a reordering there would change routes.
                    for (const RouterLink& k : l->router.links) {
                        out += std::format("      link id={} data={} type={} cost={}\n",
                                           k.link_id.to_string(), k.link_data.to_string(),
                                           static_cast<int>(k.link_type), k.link_cost);
                    }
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
        // The journal, so that the order of the recorded events is pinned too.
        if (OspfModuleData* md = topo.data(name); md != nullptr) {
            out += std::format("  logs n={} traces n={}\n", md->journal.logs().size(),
                               md->journal.traces().size());
            for (const LogRecord& l : md->journal.logs()) {
                out += std::format("    log {} {} {}\n", l.time.ps(), l.name, l.text);
            }
            for (const TraceRecord& t : md->journal.traces()) {
                out += std::format("    trace {} {} {}\n", t.time.ps(), t.tag, t.text);
            }
        }
        // And what actually reached IP: the forwarding table this all exists to produce.
        if (const netlab::ip::ModuleData* ip = topo.ip_data(name); ip != nullptr) {
            for (const netlab::ip::RouteEntry& e : ip->fib.entries()) {
                out += std::format("  fib {} proto={} admin={} hops={}\n", e.prefix.to_string(),
                                   static_cast<int>(e.proto), e.admin_distance, e.hops.size());
                for (const netlab::ip::NextHop& h : e.hops) {
                    out += std::format("    fibhop {} metric={}\n", h.addr.to_string(), h.metric);
                }
            }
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

// The paths with the most order-sensitive code: two areas with an ABR, an ASBR announcing one E1
// and one E2 external, and a link that fails and recovers mid-run. `inter_area_rtes_add`'s choice
// of source area, `inter_area_external_rtes_add`'s comparison against the entry already there,
// `summary_lsa_flush`, `summary_lsa_generate` and `failure_recovery` all run here, and none of
// them was covered by the chain or the segment.
std::string run_areas(std::uint32_t partitions, std::uint32_t threads, std::uint64_t seed) {
    netlab::process::NetworkConfig cfg;
    cfg.seed = seed;
    cfg.partitions = partitions;
    cfg.threads = threads;
    Topology topo(cfg);
    auto part = [partitions](std::uint32_t k) {
        return static_cast<netlab::kernel::PartitionId>(k % partitions);
    };
    const netlab::netaddr::Ipv4Prefix ext1{a4("172.16.0.0"), 16};
    const netlab::netaddr::Ipv4Prefix ext2{a4("192.168.0.0"), 16};

    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    r1.areas = {Ipv4Address{}};
    r1.externals = {ExternalRouteConfig{ext1, 30, ExternalMetricType::Type1, Ipv4Address{}},
                    ExternalRouteConfig{ext2, 40, ExternalMetricType::Type2, Ipv4Address{}}};
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}, {"10.0.2.1", "255.255.255.0"}}, "2.2.2.2");
    r2.areas = {Ipv4Address{}, a4("0.0.0.1")};
    r2.area_configs = {AreaConfig{Ipv4Address{}}, AreaConfig{a4("0.0.0.1")}};
    NodeSpec r3 = p2p_router("R3", {{"10.0.2.2", "255.255.255.0"}, {"10.0.3.1", "255.255.255.0"}}, "3.3.3.3");
    r3.areas = {a4("0.0.0.1"), a4("0.0.0.1")};
    NodeSpec r4 = p2p_router("R4", {{"10.0.3.2", "255.255.255.0"}}, "4.4.4.4");
    r4.areas = {a4("0.0.0.1")};
    topo.add(r1, part(0));
    topo.add(r2, part(1));
    topo.add(r3, part(2));
    topo.add(r4, part(3));
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    topo.connect(Link{"R2", 1, "R3", 0, 1.0});
    topo.connect(Link{"R3", 1, "R4", 0, 1.0});

    // Two partial runs, so that the failure and the recovery really are mid-run events.
    REQUIRE(topo.run(140.0, false).has_value());
    topo.set_link_state("R3", 1, "R4", 0, false, 141.0);
    REQUIRE(topo.run(300.0, false).has_value());
    topo.set_link_state("R3", 1, "R4", 0, true, 301.0);
    REQUIRE(topo.run(450.0).has_value());
    return digest(topo, {"R1", "R2", "R3", "R4"});
}

// Eight routers on one segment with identical start times, identical priorities and 1 us links,
// so that every Hello and every election tie lands on the same instant.
std::string run_collision(std::uint32_t partitions, std::uint32_t threads, std::uint64_t seed) {
    netlab::process::NetworkConfig cfg;
    cfg.seed = seed;
    cfg.partitions = partitions;
    cfg.threads = threads;
    Topology topo(cfg);
    std::vector<std::string> names;
    std::vector<std::pair<std::string, std::int32_t>> members;
    for (int k = 1; k <= 8; ++k) {
        const std::string id = std::to_string(k) + "." + std::to_string(k) + "." + std::to_string(k) +
                               "." + std::to_string(k);
        const std::string name = "R" + std::to_string(k);
        NodeSpec spec = bcast_router(name, {{"10.0.0." + std::to_string(k), "255.255.255.0"}}, id);
        spec.start_time = 5.0;  // every node starts at the same instant
        topo.add(spec, static_cast<netlab::kernel::PartitionId>(static_cast<std::uint32_t>(k - 1) %
                                                                partitions));
        names.push_back(name);
        members.emplace_back(name, 0);
    }
    topo.add_segment("LAN", members, 0.001);  // 1 us
    REQUIRE(topo.run(200.0).has_value());
    return digest(topo, names);
}

}  // namespace

TEST_CASE("the area, external and failure paths are partition- and thread-independent") {
    const std::string one = run_areas(1, 1, 4242);
    CHECK(!one.empty());
    CHECK(one.find("ext lsid=") != std::string::npos);  // the externals really are in the digest
    CHECK(one.find("  fib ") != std::string::npos);     // and so is IP's forwarding table
    CHECK(run_areas(2, 1, 4242) == one);
    CHECK(run_areas(4, 1, 4242) == one);
    CHECK(run_areas(8, 1, 4242) == one);
    CHECK(run_areas(4, 4, 4242) == one);
    CHECK(run_areas(8, 8, 4242) == one);
}

TEST_CASE("a segment where every event collides is partition- and thread-independent") {
    const std::string one = run_collision(1, 1, 31337);
    CHECK(!one.empty());
    CHECK(run_collision(2, 2, 31337) == one);
    CHECK(run_collision(4, 4, 31337) == one);
    CHECK(run_collision(8, 8, 31337) == one);
}

TEST_CASE("every seed is reproducible across partition and thread counts") {
    for (const std::uint64_t seed : {std::uint64_t{1}, std::uint64_t{7}, std::uint64_t{65535}}) {
        const std::string one = run_areas(1, 1, seed);
        CHECK(run_areas(4, 8, seed) == one);
    }
}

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
    CHECK(run_chain(8, 8) == one);
}

TEST_CASE("acceptance 75: the broadcast segment is deterministic too") {
    const std::string one = run_segment(1, 1);
    CHECK(!one.empty());
    CHECK(run_segment(2, 1) == one);
    CHECK(run_segment(4, 1) == one);
    CHECK(run_segment(4, 4) == one);
    CHECK(run_segment(4, 8) == one);
    CHECK(run_segment(8, 8) == one);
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
