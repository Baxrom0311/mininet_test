// The three IGMP process models driven inside a real network: topology A of the spec's
// acceptance list -- one Ethernet segment, one router R, three hosts H1..H3
// (spec 3, 4.4, 10, 11, 12; acceptance tests 9-18, 47-50).
#include <algorithm>

#include <catch2/catch_test_macros.hpp>

#include "mcastfix.hpp"

using namespace netlab::multicast;
using namespace netlab::multicast::testing;

namespace {

// Topology A: hub with R on port 0 and H1..H3 on ports 1..3.
struct TopologyA {
    Net net;
    explicit TopologyA(bool igmp_efficiency = false, std::size_t hosts = 3,
                       const std::vector<std::string>& router_addrs = {"10.0.0.1"}) {
        net.add_hub("seg");
        for (std::size_t r = 0; r < router_addrs.size(); ++r) {
            McastSetup rs = router_setup({{router_addrs[r], 24}});
            rs.igmp_sim_efficiency = igmp_efficiency;
            add_static_rp(rs, router_addrs[r]);
            const std::string name = r == 0 ? "R" : "R" + std::to_string(r + 1);
            net.add_node(name, rs);
            net.attach("seg", static_cast<int>(r), name, 0);
        }
        for (std::size_t i = 0; i < hosts; ++i) {
            McastSetup hs = host_setup({{"10.0.0." + std::to_string(10 + i), 24}});
            hs.igmp_sim_efficiency = igmp_efficiency;
            net.add_node("H" + std::to_string(i + 1), hs);
            net.attach("seg", static_cast<int>(router_addrs.size() + i), "H" + std::to_string(i + 1), 0);
        }
    }
    void app(const std::string& host, std::vector<AppRequest> reqs) {
        AppConfig c;
        c.src_addr = a4("10.0.0.10");
        c.requests = std::move(reqs);
        net.add_app(host, std::move(c));
    }
};

// The times at which the node put an IGMP message of this type on the wire.
std::vector<SimTime> igmp_sends(McastNode& n, IgmpType type, netlab::netaddr::Ipv4Address group = {}) {
    std::vector<SimTime> out;
    for (const McastNode::SentRecord& r : n.sent) {
        if (r.protocol != netlab::ip::proto::igmp) continue;
        if (r.msg_type != static_cast<std::int32_t>(type)) continue;
        if (!group.is_unspecified() && r.dest != group) continue;
        out.push_back(r.time);
    }
    return out;
}

// A general query goes to 224.0.0.1; a group-specific query goes to the group itself.
std::vector<SimTime> general_queries(McastNode& n) {
    return igmp_sends(n, IgmpType::MembershipQuery, kAllSystems);
}
std::vector<SimTime> gs_queries(McastNode& n, netlab::netaddr::Ipv4Address group) {
    return igmp_sends(n, IgmpType::MembershipQuery, group);
}

}  // namespace

TEST_CASE("the multicast children are created per spec 3") {
    TopologyA t;
    t.net.run(1.0);
    McastNode* r = t.net.data("R");
    REQUIRE(r != nullptr);
    CHECK(r->is_mcast_router());
    CHECK(r->pim_sm.valid());
    CHECK_FALSE(r->igmp_host.valid());
    REQUIRE(r->igmp_ifaces.size() == 1);
    CHECK(r->igmp_ifaces[0].valid());
    CHECK(t.net.pim("R") != nullptr);
    CHECK(t.net.igmp_iface("R", 0) != nullptr);

    McastNode* h = t.net.data("H1");
    REQUIRE(h != nullptr);
    CHECK_FALSE(h->is_mcast_router());
    CHECK(h->igmp_host.valid());
    CHECK_FALSE(h->pim_sm.valid());
    CHECK(t.net.igmp_host("H1") != nullptr);
}

TEST_CASE("the start time is clamped up to 5 s (spec 3)") {
    McastSetup s = router_setup({{"10.0.0.1", 24}}, 0.5);
    Net net;
    net.add_node("R", s);
    net.run(1.0);
    REQUIRE(net.data("R") != nullptr);
    CHECK(net.data("R")->start_time == 5.0);

    McastSetup s2 = router_setup({{"10.0.0.1", 24}}, 65.0);
    Net net2;
    net2.add_node("R", s2);
    net2.run(1.0);
    CHECK(net2.data("R")->start_time == 65.0);
}

TEST_CASE("acceptance 49: the well-known groups are registered automatically") {
    TopologyA t;
    t.net.run(1.0);
    McastNode* r = t.net.data("R");
    REQUIRE(r != nullptr);
    CHECK(r->registrations.dest_is_local(kAllSystems, 0));
    CHECK(r->registrations.dest_is_local(kAllRouters, 0));
    CHECK(r->registrations.dest_is_local(kAllPimRouters, 0));
    McastNode* h = t.net.data("H1");
    CHECK(h->registrations.dest_is_local(kAllSystems, 0));
    CHECK_FALSE(h->registrations.dest_is_local(kAllRouters, 0));
    CHECK_FALSE(h->registrations.dest_is_local(kAllPimRouters, 0));
    // No IGMP report is ever sent for them.
    const IgmpHost* host = t.net.igmp_host("H1");
    REQUIRE(host != nullptr);
    CHECK(host->reports_sent() == 0);
}

TEST_CASE("acceptance 9: a router sends 2 startup queries then one per Query Interval") {
    TopologyA t;
    t.net.run(300.0);
    const IgmpRouterIface* intf = t.net.igmp_iface("R", 0);
    REQUIRE(intf != nullptr);
    CHECK(intf->timers().startup_query_count == 2);
    CHECK(intf->timers().startup_query_interval == 15);
    CHECK(intf->timers().query_interval == 60);
    // t = 5 (startup 1), 20 (startup 2), then 80, 140, 200, 260.
    CHECK(intf->general_queries_sent() == 6);
    McastNode* r = t.net.data("R");
    const std::vector<SimTime> sends = general_queries(*r);
    REQUIRE(sends.size() == 6);
    const double expected[] = {5.0, 20.0, 80.0, 140.0, 200.0, 260.0};
    for (std::size_t i = 0; i < 6; ++i) CHECK(sends[i] == SimTime::from_seconds(expected[i]));
}

TEST_CASE("acceptance 10: a join produces two unsolicited reports exactly 10 s apart") {
    TopologyA t;
    // t = 40 s is clear of the router's queries (5, 20, 80), so the repeat is not pulled forward
    // by a query sharing the group's one delay timer.
    t.app("H1", {AppRequest{40.0, a4("225.1.1.1"), 0, 1000, false}});
    t.net.run(70.0);
    const IgmpHost* host = t.net.igmp_host("H1");
    REQUIRE(host != nullptr);
    McastNode* h = t.net.data("H1");
    const std::vector<SimTime> sends = igmp_sends(*h, IgmpType::MembershipReport, a4("225.1.1.1"));
    // The unsolicited report goes out at once and the single repeat exactly one full
    // `Unsolicited Report Interval` later, with no randomisation (spec 10.4, 10.6);
    // `Robustness 2` means exactly one repeat.
    REQUIRE(sends.size() == 2);
    CHECK(sends[0] == SimTime::from_seconds(40.0));
    CHECK(sends[1] == SimTime::from_seconds(50.0));
    CHECK(host->reports_sent() == 2);
    // The registration happened in the root process, before the IGMP host process ran.
    CHECK(h->registrations.accept(a4("225.1.1.1"), 0, 1000));
    // The group's delay timer is idle again once the repeat has gone out.
    const IgmpHostGrp* e = host->find(a4("225.1.1.1"), 0);
    REQUIRE(e != nullptr);
    CHECK(e->unsolicited_count == 0);
    CHECK_FALSE(e->timer_on);
}

TEST_CASE("acceptance 11: with IGMP Sim Efficiency enabled a join sends exactly one report") {
    TopologyA t(true);
    t.app("H1", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false}});
    t.net.run(60.0);
    const IgmpHost* host = t.net.igmp_host("H1");
    REQUIRE(host != nullptr);
    McastNode* h = t.net.data("H1");
    // Exactly one report, at t = 20. The router sends a single startup query with efficiency on,
    // at t = 5, which this host does not answer because it has not joined yet.
    const std::vector<SimTime> sends = igmp_sends(*h, IgmpType::MembershipReport, a4("225.1.1.1"));
    REQUIRE(sends.size() == 1);
    CHECK(sends[0] == SimTime::from_seconds(20.0));
    CHECK(host->reports_sent() == 1);
    const IgmpHostGrp* e = host->find(a4("225.1.1.1"), 0);
    REQUIRE(e != nullptr);
    CHECK(e->unsolicited_count == 0);
    CHECK_FALSE(e->timer_on);
    // And the router sends only the one startup query.
    const IgmpRouterIface* intf = t.net.igmp_iface("R", 0);
    REQUIRE(intf != nullptr);
    CHECK(intf->general_queries_sent() == 1);
}

TEST_CASE("acceptance 12: report suppression leaves one report per query on the segment") {
    TopologyA t;
    t.app("H1", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false}});
    t.app("H2", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false}});
    t.app("H3", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false}});
    // Run past the first periodic query at t = 80 s but before the next one.
    t.net.run(100.0);
    std::size_t reports_at_query = 0;
    for (const std::string& name : std::vector<std::string>{"H1", "H2", "H3"}) {
        McastNode* h = t.net.data(name);
        REQUIRE(h != nullptr);
        for (const SimTime at : igmp_sends(*h, IgmpType::MembershipReport, a4("225.1.1.1")))
            if (at > SimTime::from_seconds(80.0)) ++reports_at_query;
    }
    CHECK(reports_at_query == 1);
    // Exactly one of the three hosts still has a running delay timer... none: the one that
    // reported cleared its own, the other two cancelled theirs.
    for (const std::string& name : std::vector<std::string>{"H1", "H2", "H3"}) {
        const IgmpHost* host = t.net.igmp_host(name);
        REQUIRE(host != nullptr);
        const IgmpHostGrp* e = host->find(a4("225.1.1.1"), 0);
        REQUIRE(e != nullptr);
        CHECK_FALSE(e->timer_on);
    }
    // Exactly one host sent the last report; the other two had theirs suppressed.
    std::size_t reporters = 0;
    for (const std::string& name : std::vector<std::string>{"H1", "H2", "H3"}) {
        const IgmpHostGrp* e = t.net.igmp_host(name)->find(a4("225.1.1.1"), 0);
        if (e->report_sent) ++reporters;
    }
    CHECK(reporters == 1);
}

TEST_CASE("acceptance 13: the report delay is drawn from (0, 1.0] s, one draw per query") {
    // The router writes `Query Response Time` (10) into a field the host reads as tenths of a
    // second, so the maximum response time is 1.0 s, not 10 s (spec 11.4, 26.2i).
    double sum = 0;
    std::size_t samples = 0;
    for (std::uint64_t seed = 1; seed <= 30; ++seed) {
        NetworkConfig cfg;
        cfg.seed = seed;
        Net fresh(cfg);
        fresh.add_hub("seg");
        McastSetup rs = router_setup({{"10.0.0.1", 24}});
        rs.igmp_sim_efficiency = false;
        add_static_rp(rs, "10.0.0.1");
        fresh.add_node("R", rs);
        fresh.attach("seg", 0, "R", 0);
        McastSetup hs = host_setup({{"10.0.0.10", 24}});
        hs.igmp_sim_efficiency = false;
        fresh.add_node("H1", hs);
        fresh.attach("seg", 1, "H1", 0);
        AppConfig c;
        c.src_addr = a4("10.0.0.10");
        // Joining at t = 40 s keeps the join away from a query, so the only report after the
        // t = 80 s query is that query's answer.
        c.requests = {AppRequest{40.0, a4("225.1.1.1"), 0, 1000, false}};
        fresh.add_app("H1", std::move(c));
        fresh.run(85.0);
        McastNode* h = fresh.data("H1");
        REQUIRE(h != nullptr);
        std::vector<SimTime> answers;
        for (const SimTime at : igmp_sends(*h, IgmpType::MembershipReport, a4("225.1.1.1")))
            if (at > SimTime::from_seconds(80.0)) answers.push_back(at);
        REQUIRE(answers.size() == 1);
        const double delay = answers[0].seconds() - 80.0;
        CHECK(delay > 0.0);
        CHECK(delay <= 1.0);
        sum += delay;
        ++samples;
    }
    REQUIRE(samples == 30);
    const double mean = sum / static_cast<double>(samples);
    CHECK(mean > 0.4);
    CHECK(mean < 0.6);
}

TEST_CASE("acceptance 14: a leave runs the last-member query procedure and expires at 2 s") {
    TopologyA t(false, 1);
    t.app("H1", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false},
                 AppRequest{100.0, a4("225.1.1.1"), 0, 1000, true}});
    t.net.run(150.0);
    McastNode* r = t.net.data("R");
    REQUIRE(r != nullptr);
    // Two group-specific queries, at t = 100 and t = 101.
    const std::vector<SimTime> gs = gs_queries(*r, a4("225.1.1.1"));
    REQUIRE(gs.size() == 2);
    CHECK(gs[0] == SimTime::from_seconds(100.0));
    CHECK(gs[1] == SimTime::from_seconds(101.0));
    // The per-group child is gone at t = 102: its parent's child list is empty again.
    const IgmpRouterIface* intf = t.net.igmp_iface("R", 0);
    REQUIRE(intf != nullptr);
    CHECK(intf->children().empty());
    // PIM-SM was told the last member left, so the (*,G) entry is gone.
    const PimSm* pim = t.net.pim("R");
    REQUIRE(pim != nullptr);
    CHECK(pim->routes().size() == 0);
}

TEST_CASE("acceptance 15: with efficiency on a leave removes the group in the same event") {
    TopologyA t(true, 1);
    t.app("H1", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false},
                 AppRequest{100.0, a4("225.1.1.1"), 0, 1000, true}});
    t.net.run(150.0);
    McastNode* r = t.net.data("R");
    // Spec correction: the exit executive of MEMBERS PRESENT notifies PIM-SM, unlinks the child
    // and destroys it, but the FSM still evaluates its transition conditions, so the LEAVE_RECVD
    // transition is taken and its enter executive emits exactly ONE group-specific query. The
    // timers it starts are delivered to a process that no longer exists and are dropped, so
    // there is no retransmission and no second query -- but the one query does reach the wire.
    const std::vector<SimTime> gs = gs_queries(*r, a4("225.1.1.1"));
    REQUIRE(gs.size() == 1);
    CHECK(gs[0] == SimTime::from_seconds(100.0));
    const IgmpRouterIface* intf = t.net.igmp_iface("R", 0);
    REQUIRE(intf != nullptr);
    CHECK(intf->children().empty());
}

TEST_CASE("acceptance 16: the lower-addressed router becomes the querier") {
    // R' (10.0.0.1) has a lower address than R (10.0.0.2).
    TopologyA t(false, 1, {"10.0.0.2", "10.0.0.1"});
    t.net.run(300.0);
    const IgmpRouterIface* high = t.net.igmp_iface("R", 0);
    const IgmpRouterIface* low = t.net.igmp_iface("R2", 0);
    REQUIRE(high != nullptr);
    REQUIRE(low != nullptr);
    CHECK_FALSE(high->is_querier());
    CHECK(low->is_querier());
    // Both send the one startup query at t = 5; afterwards only the lower address queries.
    CHECK(low->general_queries_sent() == 6);
    CHECK(high->general_queries_sent() == 1);
    CHECK(high->timers().querier_timeout == 120);
}

TEST_CASE("acceptance 17: a silent member expires after the Group Membership Interval") {
    TopologyA t(false, 1);
    // The host joins and the application never leaves, but we stop the host answering queries by
    // letting its group record expire: instead, model the silence by removing the host's
    // membership at the IP layer only (the IGMP host process keeps no state to answer with).
    t.app("H1", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false}});
    t.net.run_to(99.0);
    const IgmpRouterIface* intf = t.net.igmp_iface("R", 0);
    REQUIRE(intf != nullptr);
    REQUIRE(intf->children().size() == 1);
    CHECK(intf->timers().group_membership_interval == 130);
    // Silence the host: destroy its IGMP host process so no further report answers a query.
    ProcessorModule* hm = t.net.module("H1");
    REQUIRE(hm != nullptr);
    McastNode* h = t.net.data("H1");
    REQUIRE(hm->destroy_process(h->igmp_host).has_value());
    // The last report was at t <= 81 (the answer to the t = 80 query), so the group membership
    // timer expires by t = 211 at the latest.
    t.net.run(215.0);
    CHECK(intf->children().empty());
}

TEST_CASE("acceptance 18: a static membership group notifies PIM once with the -5 marker") {
    McastSetup rs = router_setup({{"10.0.0.1", 24}});
    rs.igmp_router.ifaces[0].membership_groups = {a4("225.2.2.2")};
    add_static_rp(rs, "10.0.0.1");
    Net net;
    net.add_node("R", rs);
    net.run(300.0);
    const PimSm* pim = net.pim("R");
    REQUIRE(pim != nullptr);
    // One (*,G) entry for the static group, whose oif is the local-group marker.
    REQUIRE(pim->routes().size() == 1);
    const RteEntry& e = pim->routes().at(0);
    CHECK(e.grp_addr == a4("225.2.2.2"));
    CHECK(e.wc_flag);
    CHECK(e.rpt_flag);
    REQUIRE(e.oifs.size() == 1);
    CHECK(e.oifs[0].out_intf == kLocalGroupIface);
    CHECK(e.oifs[0].local_entry);
    CHECK_FALSE(e.oifs[0].expires());
    // There is never a matching "-": the entry survives the whole run.
    CHECK(net.data("R")->log.count(LogKind::IgmpRouterInternalError) == 0);
}

TEST_CASE("acceptance 4.4: a multicast router refuses an application join") {
    McastSetup rs = router_setup({{"10.0.0.1", 24}});
    add_static_rp(rs, "10.0.0.1");
    Net net;
    net.add_node("R", rs);
    AppConfig c;
    c.requests = {AppRequest{10.0, a4("225.1.1.1"), 0, 1000, false}};
    net.add_app("R", std::move(c));
    net.run(20.0);
    McastNode* r = net.data("R");
    REQUIRE(r != nullptr);
    CHECK(r->registrations.accept(a4("225.1.1.1"), 0, 1000) == false);
    CHECK(r->log.count_text("refused: this node is a multicast router") == 1);
}

TEST_CASE("an application join on an interface without IGMP is refused with a log entry") {
    McastSetup hs = host_setup({{"10.0.0.10", 24}});
    hs.host_multicast_mode = false;  // no multicast, so no IGMP bit either
    Net net;
    net.add_node("H1", hs);
    AppConfig c;
    c.requests = {AppRequest{10.0, a4("225.1.1.1"), 0, 1000, false}};
    net.add_app("H1", std::move(c));
    net.run(20.0);
    McastNode* h = net.data("H1");
    REQUIRE(h != nullptr);
    CHECK_FALSE(h->registrations.accept(a4("225.1.1.1"), 0, 1000));
    CHECK(h->log.count_text("not multicast") == 1);
}

TEST_CASE("acceptance 50: two ports on one group give two records and one report") {
    TopologyA t(false, 1);
    t.app("H1", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false},
                 AppRequest{21.0, a4("225.1.1.1"), 0, 2000, false},
                 AppRequest{40.0, a4("225.1.1.1"), 0, 1000, true}});
    t.net.run(60.0);
    McastNode* h = t.net.data("H1");
    REQUIRE(h != nullptr);
    CHECK(h->registrations.size() >= 2);
    const IgmpHost* host = t.net.igmp_host("H1");
    REQUIRE(host != nullptr);
    // Two reports for the first join (the unsolicited one and its repeat, which the router's
    // t = 20 startup query pulls forward through the shared delay timer), none for the second
    // join and none for the partial leave; the group stays joined.
    CHECK(host->reports_sent() == 2);
    CHECK(host->leaves_sent() == 0);
    const IgmpHostGrp* e = host->find(a4("225.1.1.1"), 0);
    REQUIRE(e != nullptr);
    CHECK(e->num_of_apps == 1);
}

TEST_CASE("acceptance 47: the next hop is the subnet broadcast address, never a group MAC") {
    TopologyA t(false, 1);
    t.app("H1", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false}});
    t.net.run(40.0);
    McastNode* h = t.net.data("H1");
    REQUIRE(h != nullptr);
    REQUIRE_FALSE(h->sent.empty());
    for (const McastNode::SentRecord& r : h->sent) {
        CHECK(r.next_hop == a4("10.0.0.255"));
    }
}

TEST_CASE("acceptance 48: a non-member host discards the datagram at IP") {
    TopologyA t(false, 2);
    // H1 joins; H2 does not. H1's reports reach H2, which is not a member of 225.1.1.1.
    t.app("H1", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false}});
    t.net.run(40.0);
    McastNode* h2 = t.net.data("H2");
    REQUIRE(h2 != nullptr);
    CHECK(h2->datagrams_received >= 2);
    CHECK(h2->datagrams_delivered == 0);
    // The IGMP datagrams are accepted by the IGMP child (H2 is a member of 224.0.0.1), so the
    // discard count only grows for the group H2 never joined.
    McastNode* r = t.net.data("R");
    REQUIRE(r != nullptr);
    CHECK(r->datagrams_received >= 2);
}

TEST_CASE("the IGMP statistics are written as value-then-zero pairs") {
    TopologyA t(false, 1);
    t.app("H1", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false}});
    t.net.run(40.0);
    const ProcessorModule* hm = t.net.module("H1");
    REQUIRE(hm != nullptr);
    const ProcessorModule::StatRec* sent = hm->find_stat(stat_name::igmp_host_sent_pkts);
    REQUIRE(sent != nullptr);
    // Two reports, each written as a 1 and then a 0 at the same simulated time.
    REQUIRE(sent->samples.size() == 4);
    CHECK(sent->samples[0].value == 1.0);
    CHECK(sent->samples[1].value == 0.0);
    CHECK(sent->samples[0].time == sent->samples[1].time);
    const ProcessorModule::StatRec* bits = hm->find_stat(stat_name::igmp_host_sent_bits);
    REQUIRE(bits != nullptr);
    CHECK(bits->samples[0].value == 64.0);
    const ProcessorModule::StatRec* rcvd = hm->find_stat(stat_name::igmp_host_rcvd_pkts);
    REQUIRE(rcvd != nullptr);
    CHECK(rcvd->samples.size() % 2 == 0);
    CHECK(rcvd->samples.size() >= 2);
}

TEST_CASE("the router's IGMP statistics are one series per module, shared by its children") {
    TopologyA t(false, 1);
    t.app("H1", {AppRequest{20.0, a4("225.1.1.1"), 0, 1000, false},
                 AppRequest{100.0, a4("225.1.1.1"), 0, 1000, true}});
    t.net.run(150.0);
    const ProcessorModule* rm = t.net.module("R");
    REQUIRE(rm != nullptr);
    const ProcessorModule::StatRec* sent = rm->find_stat(stat_name::igmp_rte_sent_pkts);
    REQUIRE(sent != nullptr);
    // Four general queries (t = 5, 20, 80, 140) plus two group-specific ones from the group
    // child, all on the one series the module registered.
    McastNode* r = t.net.data("R");
    CHECK(general_queries(*r).size() == 4);
    CHECK(gs_queries(*r, a4("225.1.1.1")).size() == 2);
    CHECK(sent->samples.size() == 2 * 6);
}

TEST_CASE("an IGMP datagram arriving before the start time is dropped with one log entry") {
    Net net;
    net.add_hub("seg");
    McastSetup rs = router_setup({{"10.0.0.1", 24}}, 50.0);
    add_static_rp(rs, "10.0.0.1");
    net.add_node("R", rs);
    net.attach("seg", 0, "R", 0);
    McastSetup hs = host_setup({{"10.0.0.10", 24}});
    net.add_node("H1", hs);
    net.attach("seg", 1, "H1", 0);
    AppConfig c;
    c.requests = {AppRequest{10.0, a4("225.1.1.1"), 0, 1000, false},
                  AppRequest{12.0, a4("225.2.2.2"), 0, 1000, false}};
    net.add_app("H1", std::move(c));
    net.run(40.0);
    McastNode* r = net.data("R");
    REQUIRE(r != nullptr);
    CHECK(r->log.count_text("before the multicast start time") == 1);
    const IgmpRouterIface* intf = net.igmp_iface("R", 0);
    REQUIRE(intf != nullptr);
    CHECK(intf->children().empty());
}

// Correction 29.16: `Last Member Query Count`'s router-wide default is the literal 2, so raising
// the robustness variable alone does not lengthen the last-member procedure.
TEST_CASE("29.16: a robustness of 3 still puts exactly two group-specific queries on the wire") {
    Net net;
    net.add_hub("seg");
    McastSetup rs = router_setup({{"10.0.0.1", 24}});
    rs.igmp_sim_efficiency = false;
    rs.igmp_router.router_wide.robustness = 3;  // every other IGMP timer stays at its default
    add_static_rp(rs, "10.0.0.1");
    net.add_node("R", rs);
    net.attach("seg", 0, "R", 0);
    McastSetup hs = host_setup({{"10.0.0.10", 24}});
    net.add_node("H1", hs);
    net.attach("seg", 1, "H1", 0);
    AppConfig c;
    c.src_addr = a4("10.0.0.10");
    c.requests = {AppRequest{40.0, a4("225.1.1.1"), 0, 1000, false},
                  AppRequest{100.0, a4("225.1.1.1"), 0, 1000, true}};
    net.add_app("H1", std::move(c));
    net.run(150.0);

    const IgmpRouterIface* intf = net.igmp_iface("R", 0);
    REQUIRE(intf != nullptr);
    CHECK(intf->timers().robustness == 3);
    CHECK(intf->timers().last_member_query_count == 2);
    CHECK(intf->timers().timer_star() == 2.0);
    // timer* = (1000/1000) x 2 = 2 s, so the queries are at t = 100 and t = 101 and the group is
    // gone at 102 -- not three queries and a 3 s window.
    McastNode* r = net.data("R");
    REQUIRE(r != nullptr);
    const std::vector<SimTime> gs = gs_queries(*r, a4("225.1.1.1"));
    REQUIRE(gs.size() == 2);
    CHECK(gs[0] == SimTime::from_seconds(100.0));
    CHECK(gs[1] == SimTime::from_seconds(101.0));
    CHECK(intf->children().empty());
    // The startup count DOES follow the robustness variable: 3 startup queries, then the period.
    CHECK(general_queries(*r).size() >= 3);
}

// Correction 29.11, the IGMP half: a failed node's modules are disabled, so it neither sends
// nor counts anything until it recovers. Only PIM-SM was gated; the three IGMP models never
// looked at `node_failed`, so their self interrupts kept firing -- queries were built, the
// counters advanced and both `IGMP Router.IGMP Traffic Sent` series kept taking samples, which
// puts every aggregate of a scenario with a node failure out by those samples.
TEST_CASE("29.11: a failed node's IGMP stops querying and stops writing statistics") {
    Net net;
    McastSetup r = router_setup({{"10.0.5.1", 24}});
    net.add_node("R", r);
    McastSetup h = host_setup({{"10.0.5.2", 24}});
    net.add_node("H", h);
    net.link("R", 0, "H", 0);
    AppConfig c;
    c.src_addr = a4("10.0.5.2");
    c.requests = {AppRequest{10.0, a4("225.1.1.1"), 0, 1000, false}};
    net.add_app("H", std::move(c));
    net.run_to(99.0);

    const IgmpRouterIface* intf = net.igmp_iface("R", 0);
    const IgmpHost* host = net.igmp_host("H");
    REQUIRE(intf != nullptr);
    REQUIRE(host != nullptr);
    const auto sent_samples = [&net](const std::string& node) {
        const auto* rec = net.module(node)->find_stat(stat_name::igmp_rte_sent_pkts);
        return rec == nullptr ? 0u : rec->samples.size();
    };
    const std::uint64_t queries_before = intf->general_queries_sent();
    const std::size_t samples_before = sent_samples("R");
    const std::uint64_t reports_before = host->reports_sent();
    CHECK(queries_before >= 3);  // the startup queries plus the first period
    CHECK(samples_before >= queries_before);

    REQUIRE(post_fail_rec(*net.net, net.nodes["R"].mcast, FailRecEvent{FailRecKind::NodeFail, kIfaceUndef},
                          SimTime::from_seconds(100.0))
                .has_value());
    net.run_to(299.0);
    // The query interval is 60 s, so three more queries would have gone out at 140, 200 and 260.
    CHECK(intf->general_queries_sent() == queries_before);
    CHECK(sent_samples("R") == samples_before);
    // The group child's membership timer must not expire the membership while the node is down,
    // and must not notify PIM-SM of a leave.
    CHECK(intf->children().size() == 1);

    REQUIRE(post_fail_rec(*net.net, net.nodes["R"].mcast, FailRecEvent{FailRecKind::NodeRecover, kIfaceUndef},
                          SimTime::from_seconds(300.0))
                .has_value());
    net.run_to(400.0);
    // Querying resumes once the node is back, and the host answers again.
    CHECK(intf->general_queries_sent() > queries_before);
    CHECK(sent_samples("R") > samples_before);
    CHECK(host->reports_sent() > reports_before);
}

// ---- the attribute interface against the C++ setup path (spec 9.2, 9.3, 15.5) -----------------

TEST_CASE("an IGMP host attribute left alone keeps the C++ setup, and one that is set overrides it") {
    // The baseline is acceptance 10 above: robustness 2 and a 10 s unsolicited report interval
    // give two reports, at t = 40 and t = 50. Every run below stops at 75 s, before the
    // router's 80 s general query would draw a third report out of the host.
    SECTION("no attribute at all: the setup struct decides, as it always has") {
        TopologyA t;
        t.app("H1", {AppRequest{40.0, a4("225.1.1.1"), 0, 1000, false}});
        t.net.run(75.0);
        McastNode* h = t.net.data("H1");
        REQUIRE(h != nullptr);
        CHECK(h->setup.igmp_host.robustness == IgmpHostAttrs{}.robustness);
        CHECK(igmp_sends(*h, IgmpType::MembershipReport, a4("225.1.1.1")).size() == 2);
    }
    SECTION("an attribute set to its own declared default leaves the setup alone") {
        TopologyA t;
        t.net.net->set_attr(t.net.nodes.at("H1").mcast, attr_name::robustness_variable,
                            AttrValue{static_cast<std::int64_t>(IgmpHostAttrs{}.robustness)});
        t.app("H1", {AppRequest{40.0, a4("225.1.1.1"), 0, 1000, false}});
        t.net.run(75.0);
        McastNode* h = t.net.data("H1");
        REQUIRE(h != nullptr);
        CHECK(h->setup.igmp_host.robustness == 2);
        CHECK(igmp_sends(*h, IgmpType::MembershipReport, a4("225.1.1.1")).size() == 2);
    }
    SECTION("`Robustness Variable` moved off its default is obeyed: three repeats, not one") {
        TopologyA t;
        t.net.net->set_attr(t.net.nodes.at("H1").mcast, attr_name::robustness_variable, AttrValue{std::int64_t{4}});
        t.app("H1", {AppRequest{40.0, a4("225.1.1.1"), 0, 1000, false}});
        t.net.run(75.0);
        McastNode* h = t.net.data("H1");
        REQUIRE(h != nullptr);
        CHECK(h->setup.igmp_host.robustness == 4);
        const std::vector<SimTime> sends = igmp_sends(*h, IgmpType::MembershipReport, a4("225.1.1.1"));
        REQUIRE(sends.size() == 4);
        CHECK(sends[0] == SimTime::from_seconds(40.0));
        CHECK(sends[3] == SimTime::from_seconds(70.0));
    }
    SECTION("`Unsolicited Report Interval` moved off its default sets the gap") {
        TopologyA t;
        t.net.net->set_attr(t.net.nodes.at("H1").mcast, attr_name::unsolicited_report_interval, AttrValue{3.0});
        t.app("H1", {AppRequest{40.0, a4("225.1.1.1"), 0, 1000, false}});
        t.net.run(75.0);
        McastNode* h = t.net.data("H1");
        REQUIRE(h != nullptr);
        CHECK(h->setup.igmp_host.unsolicited_report_interval == 3.0);
        const std::vector<SimTime> sends = igmp_sends(*h, IgmpType::MembershipReport, a4("225.1.1.1"));
        REQUIRE(sends.size() == 2);
        CHECK(sends[1] == SimTime::from_seconds(43.0));
    }
    SECTION("`IGMP Sim Efficiency` set to Disabled overrides a setup that enabled it") {
        // The fixture built every node with efficiency ON; the simulation attribute turns it off,
        // so the join produces the periodic pair again instead of the single report.
        TopologyA t(true);
        t.net.net->set_sim_attr(attr_name::igmp_sim_efficiency, AttrValue{std::int64_t{0}});
        t.app("H1", {AppRequest{40.0, a4("225.1.1.1"), 0, 1000, false}});
        t.net.run(75.0);
        McastNode* h = t.net.data("H1");
        REQUIRE(h != nullptr);
        CHECK_FALSE(h->setup.igmp_sim_efficiency);
        CHECK(igmp_sends(*h, IgmpType::MembershipReport, a4("225.1.1.1")).size() == 2);
    }
}
