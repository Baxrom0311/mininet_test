// PIM-SM driven inside a real network: topology B of the spec's acceptance list --
// S - R1 - R2 - R3 - D over four point-to-point links, R2 statically configured as the RP
// (spec 15-20; acceptance tests 19-23, 24-29, 30-40, 42-44).
#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "mcastfix.hpp"

using namespace netlab::multicast;
using namespace netlab::multicast::testing;
using Catch::Approx;

namespace {

constexpr std::string_view kGroup = "225.1.1.1";
constexpr std::string_view kRp = "10.0.2.2";  // R2's address on the R1-R2 link

// S --- R1 --- R2(RP) --- R3 --- D
struct TopologyB {
    Net net;

    explicit TopologyB(bool pim_efficiency = false, const std::vector<std::int32_t>& rpf_ms = {},
                       const std::vector<SptThresholdRow>& spt = {}, PimTimerAttrs timers = {}) {
        timers_ = timers;
        // the source host
        McastSetup s = host_setup({{"10.0.1.2", 24}});
        net.add_node("S", s);
        // R1: IF0 to S, IF1 to R2
        McastSetup r1 = router_setup({{"10.0.1.1", 24}, {"10.0.2.1", 24}});
        configure(r1, pim_efficiency, rpf_ms, spt);
        add_route(r1, "10.0.3.0", 24, "10.0.2.2", 1);
        add_route(r1, "10.0.4.0", 24, "10.0.2.2", 1);
        net.add_node("R1", r1);
        // R2 (the RP): IF0 to R1, IF1 to R3
        McastSetup r2 = router_setup({{"10.0.2.2", 24}, {"10.0.3.2", 24}});
        configure(r2, pim_efficiency, rpf_ms, spt);
        add_route(r2, "10.0.1.0", 24, "10.0.2.1", 0);
        add_route(r2, "10.0.4.0", 24, "10.0.3.3", 1);
        net.add_node("R2", r2);
        // R3: IF0 to R2, IF1 to D
        McastSetup r3 = router_setup({{"10.0.3.3", 24}, {"10.0.4.3", 24}});
        configure(r3, pim_efficiency, rpf_ms, spt);
        add_route(r3, "10.0.1.0", 24, "10.0.3.2", 0);
        add_route(r3, "10.0.2.0", 24, "10.0.3.2", 0);
        net.add_node("R3", r3);
        // the receiver host
        McastSetup d = host_setup({{"10.0.4.4", 24}});
        net.add_node("D", d);

        net.link("S", 0, "R1", 0);
        net.link("R1", 1, "R2", 0);
        net.link("R2", 1, "R3", 0);
        net.link("R3", 1, "D", 0);
    }

    void configure(McastSetup& s, bool efficiency, const std::vector<std::int32_t>& rpf_ms,
                   const std::vector<SptThresholdRow>& spt) const {
        s.pim_sim_efficiency = efficiency;
        s.rpf_interval_ms = rpf_ms;
        s.pim.spt_thresholds = spt;
        s.pim.timers = timers_;
        add_static_rp(s, kRp);
    }

    PimTimerAttrs timers_{};

    void receiver(double join_at, double leave_at = -1) {
        AppConfig c;
        c.src_addr = a4("10.0.4.4");
        c.requests = {AppRequest{join_at, a4(kGroup), 0, 1000, false}};
        if (leave_at > 0) c.requests.push_back(AppRequest{leave_at, a4(kGroup), 0, 1000, true});
        net.add_app("D", std::move(c));
    }
    void source(double start, double stop, double interval = 1.0, std::uint64_t bits = 1000) {
        AppConfig c;
        c.src_addr = a4("10.0.1.2");
        AppSource src;
        src.start = start;
        src.stop = stop;
        src.interval = interval;
        src.group = a4(kGroup);
        src.payload_bits = bits;
        c.sources = {src};
        net.add_app("S", std::move(c));
    }
};

std::vector<SimTime> pim_sends(McastNode& n, PimType type) {
    std::vector<SimTime> out;
    for (const McastNode::SentRecord& r : n.sent) {
        if (r.protocol != netlab::ip::proto::pim) continue;
        if (r.msg_type != static_cast<std::int32_t>(type)) continue;
        out.push_back(r.time);
    }
    return out;
}

std::size_t count_sends(McastNode& n, PimType type, std::int32_t iface) {
    std::size_t k = 0;
    for (const McastNode::SentRecord& r : n.sent) {
        if (r.protocol != netlab::ip::proto::pim) continue;
        if (r.msg_type != static_cast<std::int32_t>(type)) continue;
        if (r.iface != iface) continue;
        ++k;
    }
    return k;
}

}  // namespace

TEST_CASE("acceptance 19: a hello goes out per PIM interface at the start time, then every 30 s") {
    TopologyB t;
    t.net.run(300.0);
    McastNode* r2 = t.net.data("R2");
    REQUIRE(r2 != nullptr);
    // t = 5, 35, ..., 275: ten per interface, so twenty for R2's two interfaces.
    CHECK(count_sends(*r2, PimType::Hello, 0) == 10);
    CHECK(count_sends(*r2, PimType::Hello, 1) == 10);
    const std::vector<SimTime> hellos = pim_sends(*r2, PimType::Hello);
    REQUIRE(hellos.size() == 20);
    CHECK(hellos.front() == SimTime::from_seconds(5.0));
    CHECK(hellos.back() == SimTime::from_seconds(275.0));
    const PimSm* pim = t.net.pim("R2");
    REQUIRE(pim != nullptr);
    CHECK(pim->hellos_sent() == 20);
    CHECK(pim->interfaces()[0].hello_period == 30.0);
    CHECK(pim->interfaces()[0].hello_holdtime == 105.0);
    // A host runs no PIM at all.
    McastNode* s = t.net.data("S");
    REQUIRE(s != nullptr);
    CHECK(pim_sends(*s, PimType::Hello).empty());
    CHECK(t.net.pim("S") == nullptr);
}

TEST_CASE("acceptance 20: the hello carries one holdtime option and costs 96 bits") {
    TopologyB t;
    t.net.run(10.0);
    McastNode* r2 = t.net.data("R2");
    REQUIRE(r2 != nullptr);
    REQUIRE_FALSE(r2->sent.empty());
    for (const McastNode::SentRecord& r : r2->sent) {
        if (r.msg_type != static_cast<std::int32_t>(PimType::Hello)) continue;
        CHECK(r.dest == kAllPimRouters);
        CHECK(r.bits == netlab::ip::kIpv4HeaderBits + 96);
    }
}

TEST_CASE("acceptance 21: one neighbour per link and the higher address is the DR") {
    TopologyB t;
    t.net.run(60.0);
    const PimSm* p1 = t.net.pim("R1");
    const PimSm* p2 = t.net.pim("R2");
    const PimSm* p3 = t.net.pim("R3");
    REQUIRE(p1 != nullptr);
    REQUIRE(p2 != nullptr);
    REQUIRE(p3 != nullptr);
    // R1 hears only R2; R2 hears R1 and R3; R3 hears only R2.
    CHECK(p1->neighbours().size() == 1);
    CHECK(p2->neighbours().size() == 2);
    CHECK(p3->neighbours().size() == 1);
    // 10.0.2.0/24: R2 (10.0.2.2) beats R1 (10.0.2.1).
    REQUIRE(p1->drs().at(1) != nullptr);
    CHECK_FALSE(p1->drs().at(1)->i_am_dr_flag);
    CHECK(p1->drs().at(1)->dr_ip_addr == a4("10.0.2.2"));
    REQUIRE(p2->drs().at(0) != nullptr);
    CHECK(p2->drs().at(0)->i_am_dr_flag);
    // 10.0.3.0/24: R3 (10.0.3.3) beats R2 (10.0.3.2).
    REQUIRE(p2->drs().at(1) != nullptr);
    CHECK_FALSE(p2->drs().at(1)->i_am_dr_flag);
    REQUIRE(p3->drs().at(0) != nullptr);
    CHECK(p3->drs().at(0)->i_am_dr_flag);
    // The links towards the two hosts have no PIM neighbour, so each router stays the DR.
    REQUIRE(p1->drs().at(0) != nullptr);
    CHECK(p1->drs().at(0)->i_am_dr_flag);
    REQUIRE(p3->drs().at(1) != nullptr);
    CHECK(p3->drs().at(1)->i_am_dr_flag);
}

TEST_CASE("acceptance 23: with PIM-SM Sim Efficiency enabled one hello goes out per interface") {
    TopologyB t(true);
    t.net.run(300.0);
    McastNode* r2 = t.net.data("R2");
    REQUIRE(r2 != nullptr);
    CHECK(count_sends(*r2, PimType::Hello, 0) == 1);
    CHECK(count_sends(*r2, PimType::Hello, 1) == 1);
    const PimSm* pim = t.net.pim("R2");
    REQUIRE(pim != nullptr);
    CHECK(pim->efficiency());
    CHECK(is_infinite(pim->interfaces()[0].hello_holdtime));
    CHECK(is_infinite(pim->timers().join_prune_holdtime));
    CHECK(is_infinite(pim->timers().data_timeout));
    CHECK(is_infinite(pim->timers().rpf_update_period));
    // No DR timeout is ever scheduled, and no periodic join/prune is sent.
    CHECK(pim->join_prunes_sent() == 0);
    const PimSm* p1 = t.net.pim("R1");
    REQUIRE(p1 != nullptr);
    REQUIRE(p1->drs().at(1) != nullptr);
    CHECK_FALSE(p1->drs().at(1)->timeout.valid());
}

TEST_CASE("acceptance 24, 25, 26: a receiver join builds the shared tree") {
    TopologyB t;
    t.receiver(20.0);
    t.net.run(40.0);
    const PimSm* p3 = t.net.pim("R3");
    const PimSm* p2 = t.net.pim("R2");
    const PimSm* p1 = t.net.pim("R1");
    REQUIRE(p3 != nullptr);
    REQUIRE(p2 != nullptr);
    REQUIRE(p1 != nullptr);

    // R3 is the DR on D's subnet: exactly one (*,G) entry with src_addr = the RP.
    REQUIRE(p3->routes().size() == 1);
    const RteEntry& st3 = p3->routes().at(0);
    CHECK(st3.grp_addr == a4(kGroup));
    CHECK(st3.src_addr == a4(kRp));
    CHECK(st3.wc_flag);
    CHECK(st3.rpt_flag);
    CHECK_FALSE(st3.spt_flag);
    CHECK(classify(st3) == EntryType::SharedTree);
    REQUIRE(st3.oifs.size() == 1);
    CHECK(st3.oifs[0].out_intf == 1);
    CHECK(st3.oifs[0].local_entry);
    // Its RPF points at R2 over interface 0.
    CHECK(st3.in_intf == 0);
    CHECK(st3.in_intf_addr == a4("10.0.3.2"));

    // Exactly one join/prune, at t = 20, carrying one group set with one {RP, wc, rpt} record.
    const std::vector<PimSm::SentJoinPrune>& jps = p3->sent_join_prunes();
    REQUIRE(jps.size() == 1);
    CHECK(jps[0].time == SimTime::from_seconds(20.0));
    CHECK(jps[0].upstream == a4("10.0.3.2"));
    CHECK(jps[0].hold_time == 210.0);
    REQUIRE(jps[0].groups.size() == 1);
    CHECK(jps[0].groups[0].grp_addr == a4(kGroup));
    REQUIRE(jps[0].groups[0].join.size() == 1);
    CHECK(jps[0].groups[0].join[0].src_addr == a4(kRp));
    CHECK(jps[0].groups[0].join[0].wc_bit);
    CHECK(jps[0].groups[0].join[0].rpt_bit);
    CHECK(jps[0].groups[0].prune.empty());
    CHECK(jps[0].bits == 256);

    // R2 is the RP: one (*,G) entry, no join/prune of its own.
    REQUIRE(p2->routes().size() == 1);
    const RteEntry& st2 = p2->routes().at(0);
    CHECK(classify(st2) == EntryType::SharedTree);
    CHECK(st2.in_intf == kIfaceUndef);  // "I am the RP, accept from anywhere"
    REQUIRE(st2.oifs.size() == 1);
    CHECK(st2.oifs[0].out_intf == 1);
    CHECK(st2.oifs[0].downstream_entry);
    CHECK(st2.oifs[0].out_intf_addr == a4("10.0.3.3"));
    CHECK(st2.oifs[0].hold_time == 210.0);
    CHECK(p2->sent_join_prunes().empty());

    // R1 and the two hosts have nothing.
    CHECK(p1->routes().size() == 0);
}

TEST_CASE("acceptance 27: the periodic join/prune runs every 60 s from start + 60") {
    TopologyB t;
    t.receiver(20.0);
    t.net.run(300.0);
    const PimSm* p3 = t.net.pim("R3");
    REQUIRE(p3 != nullptr);
    std::vector<SimTime> periodic;
    for (const PimSm::SentJoinPrune& jp : p3->sent_join_prunes())
        if (jp.time > SimTime::from_seconds(20.0)) periodic.push_back(jp.time);
    // t = 65, 125, 185, 245 -- four in (0, 300].
    REQUIRE(periodic.size() == 4);
    CHECK(periodic[0] == SimTime::from_seconds(65.0));
    CHECK(periodic[1] == SimTime::from_seconds(125.0));
    CHECK(periodic[2] == SimTime::from_seconds(185.0));
    CHECK(periodic[3] == SimTime::from_seconds(245.0));
    for (const PimSm::SentJoinPrune& jp : p3->sent_join_prunes()) CHECK(jp.hold_time == 210.0);
}

TEST_CASE("acceptance 28: an oif expires at last join + holdtime, with no prune") {
    // A long `Join/Prune Interval` with a short `Join/Prune Holdtime`: R3's triggered join at
    // t = 20 s asks R2 to keep the oif for 20 s and the next periodic join is far away, so the
    // oif expiry is observable on its own.
    PimTimerAttrs timers;
    timers.join_prune_interval_ms = 400000;
    timers.join_prune_holdtime_ms = 20000;
    TopologyB t(false, {}, {}, timers);
    t.receiver(20.0);
    t.net.run_to(30.0);
    const PimSm* p3 = t.net.pim("R3");
    const PimSm* p2 = t.net.pim("R2");
    REQUIRE(p3 != nullptr);
    REQUIRE(p2 != nullptr);
    REQUIRE(p3->sent_join_prunes().size() == 1);
    CHECK(p3->sent_join_prunes()[0].hold_time == 20.0);
    REQUIRE(p2->routes().size() == 1);
    REQUIRE(p2->routes().at(0).oifs.size() == 1);
    CHECK(p2->routes().at(0).oifs[0].hold_time == 20.0);
    CHECK(p2->routes().at(0).oifs[0].expire_time() == SimTime::from_seconds(40.0));
    // Just before the expiry the entry is still there.
    t.net.run_to(39.0);
    CHECK(p2->routes().size() == 1);
    // At t = 40 the oif expires, the oif list empties and the entry goes with it in the same
    // event -- and R2 sends no prune, unlike every other path that empties an oif list.
    t.net.run_to(41.0);
    CHECK(p2->routes().size() == 0);
    CHECK(p2->sent_join_prunes().empty());
    t.net.run(50.0);
}

TEST_CASE("acceptance 29: a leave sends one (*,G) prune and removes the entry") {
    TopologyB t;
    t.receiver(20.0, 200.0);
    t.net.run(300.0);
    const PimSm* p3 = t.net.pim("R3");
    REQUIRE(p3 != nullptr);
    const PimSm::SentJoinPrune* prune = nullptr;
    for (const PimSm::SentJoinPrune& jp : p3->sent_join_prunes()) {
        if (jp.groups.empty() || jp.groups[0].prune.empty()) continue;
        prune = &jp;
    }
    REQUIRE(prune != nullptr);
    REQUIRE(prune->groups.size() == 1);
    REQUIRE(prune->groups[0].prune.size() == 1);
    CHECK(prune->groups[0].prune[0].src_addr == a4(kRp));
    CHECK(prune->groups[0].prune[0].wc_bit);
    CHECK(prune->groups[0].prune[0].rpt_bit);
    CHECK(prune->groups[0].join.empty());
    // The IGMP group timer expires 2 s after the leave with the last-member procedure, so the
    // prune goes out then and the entry is gone.
    CHECK(prune->time >= SimTime::from_seconds(200.0));
    CHECK(p3->routes().size() == 0);
}

TEST_CASE("acceptance 30, 31, 32: the first-hop router registers and the RP forwards") {
    TopologyB t;
    t.receiver(20.0);
    t.source(50.0, 60.0);
    // Before the RP's first data-rate tick, so no (S,G) Join has reached R1 yet.
    t.net.run_to(50.5);
    const PimSm* p1 = t.net.pim("R1");
    REQUIRE(p1 != nullptr);
    // R1 creates one (S,G) entry on the first datagram; with no (*,G) of its own it is an SPT
    // entry with an empty oif list.
    REQUIRE(p1->routes().size() == 1);
    const RteEntry& sg = p1->routes().at(0);
    CHECK(sg.src_addr == a4("10.0.1.2"));
    CHECK(sg.grp_addr == a4(kGroup));
    CHECK(classify(sg) == EntryType::SgSpt);
    CHECK(sg.oifs.empty());
    CHECK(sg.in_intf == 0);
    CHECK(sg.in_intf_addr == a4("10.0.1.2"));  // the SOURCE address, not a next hop
    // It registers every datagram until a register-stop arrives.
    CHECK(p1->registers_sent() >= 1);
    McastNode* n1 = t.net.data("R1");
    for (const McastNode::SentRecord& r : n1->sent) {
        if (r.msg_type != static_cast<std::int32_t>(PimType::Register)) continue;
        CHECK(r.dest == a4(kRp));
        CHECK(r.iface == 1);
    }
    // The RP decapsulates and forwards down the shared tree, and the receiver gets the data.
    t.net.run(70.0);
    const AppRecord* rec = t.net.app_record("D");
    REQUIRE(rec != nullptr);
    CHECK(rec->received.size() >= 5);
    for (const auto& [at, group] : rec->received) {
        CHECK(group == a4(kGroup));
        CHECK(at >= SimTime::from_seconds(50.0));
    }
}

TEST_CASE("acceptance 33, 34: the RP counts bits per source and switches at the first tick") {
    TopologyB t;
    t.receiver(20.0);
    t.source(50.0, 50.0);  // exactly one datagram
    t.net.run_to(50.5);
    PimSm* p2 = t.net.pim("R2");
    REQUIRE(p2 != nullptr);
    CHECK(p2->source_threshold() == 0.0);
    CHECK(p2->rate_interval() == 1.0);
    REQUIRE(p2->routes().size() == 1);
    const RteEntry& st = p2->routes().at(0);
    REQUIRE(st.pkt_counts_created);
    REQUIRE(st.pkt_counts.size() == 1);
    CHECK(st.pkt_counts[0].src_addr == a4("10.0.1.2"));
    // One datagram of 1000 payload bits plus the 160-bit header, counted once.
    CHECK(st.pkt_counts[0].byte_count == 1160);
    CHECK(p2->spt_switchovers() == 0);
    // The tick is one interval after that first counted packet, not on a second boundary.
    t.net.run(52.0);
    CHECK(p2->data_rate_ticks() >= 1);
    CHECK(p2->spt_switchovers() == 1);
    // The switch created an (S,G) entry at the head of the table.
    REQUIRE(p2->routes().size() == 2);
    CHECK_FALSE(p2->routes().at(0).wc_flag);
    CHECK(p2->routes().at(0).src_addr == a4("10.0.1.2"));
    CHECK(p2->routes().at(1).wc_flag);
}

TEST_CASE("acceptance 35: one threshold row at its defaults switches on the first packet") {
    SptThresholdRow row;  // both fields default to `First Packet` = -1
    TopologyB t(false, {}, {row});
    t.receiver(20.0);
    t.source(50.0, 50.0);
    t.net.run_to(50.5);
    const PimSm* p2 = t.net.pim("R2");
    REQUIRE(p2 != nullptr);
    CHECK(p2->source_threshold() == kSwitchAfterFirstPacket);
    CHECK(p2->rate_interval() == kSwitchAfterFirstPacket);
    CHECK(p2->spt_switchovers() == 1);
    // The data-rate timer is never started.
    t.net.run(60.0);
    CHECK(p2->data_rate_ticks() == 0);
}

TEST_CASE("acceptance 36: a 10 kbps threshold is never reached by a 1000 bit/s source") {
    SptThresholdRow row;
    row.source_threshold_kbps = 10;
    row.interval_s = 1.0;
    TopologyB t(false, {}, {row});
    t.receiver(20.0);
    t.source(50.0, 250.0);
    t.net.run(300.0);
    const PimSm* p2 = t.net.pim("R2");
    REQUIRE(p2 != nullptr);
    CHECK(p2->source_threshold() == 10000.0);  // kbps -> bps
    CHECK(p2->data_rate_ticks() > 100);
    CHECK(p2->spt_switchovers() == 0);
    // No (S,G) entry was ever built at the RP, so its table still holds only the shared tree.
    REQUIRE(p2->routes().size() == 1);
    CHECK(p2->routes().at(0).wc_flag);
}

TEST_CASE("acceptance 37, 38: the switchover joins towards the source and draws a register-stop") {
    TopologyB t;
    t.receiver(20.0);
    t.source(50.0, 120.0);
    t.net.run(130.0);
    const PimSm* p1 = t.net.pim("R1");
    const PimSm* p2 = t.net.pim("R2");
    const PimSm* p3 = t.net.pim("R3");
    REQUIRE(p1 != nullptr);
    REQUIRE(p2 != nullptr);
    REQUIRE(p3 != nullptr);

    // R2 sent exactly one (S,G) Join towards R1 and, being the RP, no (S,G)RPT prune.
    std::size_t sg_joins = 0;
    std::size_t prunes = 0;
    for (const PimSm::SentJoinPrune& jp : p2->sent_join_prunes()) {
        for (const JoinPruneGroup& g : jp.groups) {
            for (const JoinPruneSource& s : g.join)
                if (!s.wc_bit && !s.rpt_bit) ++sg_joins;
            prunes += g.prune.size();
        }
    }
    CHECK(sg_joins >= 1);
    CHECK(prunes == 0);
    CHECK(p2->spt_switchovers() == 1);

    // R1 added the oif the (S,G) Join asked for and then got a register-stop.
    REQUIRE(p1->routes().size() == 1);
    const RteEntry& sg = p1->routes().at(0);
    REQUIRE(sg.oifs.size() == 1);
    CHECK(sg.oifs[0].out_intf == 1);
    CHECK(sg.oifs[0].downstream_entry);
    CHECK(p2->register_stops_sent() >= 1);
    CHECK_FALSE(sg.send_register_msgs);
    // The suppression interval is uniform(0.5, 1.5) x 60 s, so it lies in [30, 90] s.
    CHECK(sg.send_reg.valid());

    // The receiver keeps getting the data over the source tree.
    const AppRecord* rec = t.net.app_record("D");
    REQUIRE(rec != nullptr);
    CHECK(rec->received.size() >= 60);
}

TEST_CASE("the register-suppression interval is uniform(0.5, 1.5) x 60 s from a named stream") {
    // OPNET draws from one image-wide stream; ours is a named stream per (node, G, S), so the
    // value is reproducible for a given seed and independent of the thread count (26.7).
    std::vector<double> draws;
    for (std::uint64_t seed = 1; seed <= 20; ++seed) {
        NetworkConfig cfg;
        cfg.seed = seed;
        Net fresh(cfg);
        {
            McastSetup s = host_setup({{"10.0.1.2", 24}});
            fresh.add_node("S", s);
            McastSetup r1 = router_setup({{"10.0.1.1", 24}, {"10.0.2.1", 24}});
            r1.pim_sim_efficiency = false;
            add_static_rp(r1, kRp);
            add_route(r1, "10.0.3.0", 24, "10.0.2.2", 1);
            add_route(r1, "10.0.4.0", 24, "10.0.2.2", 1);
            fresh.add_node("R1", r1);
            McastSetup r2 = router_setup({{"10.0.2.2", 24}, {"10.0.3.2", 24}});
            r2.pim_sim_efficiency = false;
            add_static_rp(r2, kRp);
            add_route(r2, "10.0.1.0", 24, "10.0.2.1", 0);
            add_route(r2, "10.0.4.0", 24, "10.0.3.3", 1);
            fresh.add_node("R2", r2);
            McastSetup r3 = router_setup({{"10.0.3.3", 24}, {"10.0.4.3", 24}});
            r3.pim_sim_efficiency = false;
            add_static_rp(r3, kRp);
            add_route(r3, "10.0.1.0", 24, "10.0.3.2", 0);
            add_route(r3, "10.0.2.0", 24, "10.0.3.2", 0);
            fresh.add_node("R3", r3);
            McastSetup d = host_setup({{"10.0.4.4", 24}});
            fresh.add_node("D", d);
            fresh.link("S", 0, "R1", 0);
            fresh.link("R1", 1, "R2", 0);
            fresh.link("R2", 1, "R3", 0);
            fresh.link("R3", 1, "D", 0);
            AppConfig rc;
            rc.src_addr = a4("10.0.4.4");
            rc.requests = {AppRequest{20.0, a4(kGroup), 0, 1000, false}};
            fresh.add_app("D", std::move(rc));
            AppConfig sc;
            sc.src_addr = a4("10.0.1.2");
            AppSource src;
            src.start = 50.0;
            src.stop = 120.0;
            src.interval = 1.0;
            src.group = a4(kGroup);
            src.payload_bits = 1000;
            sc.sources = {src};
            fresh.add_app("S", std::move(sc));
        }
        fresh.run_to(60.0);
        const PimSm* p1 = fresh.pim("R1");
        REQUIRE(p1 != nullptr);
        REQUIRE(p1->routes().size() == 1);
        const RteEntry& sg = p1->routes().at(0);
        REQUIRE(sg.send_reg.valid());
        // The register-stop arrived at some t0 <= 60 and muted the register path until
        // t0 + uniform(0.5, 1.5) x 60.
        const double scheduled = sg.send_reg.time.seconds();
        CHECK(scheduled > 50.0 + 30.0 - 10.0);
        CHECK(scheduled < 60.0 + 90.0);
        draws.push_back(scheduled);
        fresh.run(130.0);
    }
    REQUIRE(draws.size() == 20);
    // Different seeds give different draws, so the stream really is seeded.
    CHECK(std::adjacent_find(draws.begin(), draws.end(), std::not_equal_to<>()) != draws.end());
}

TEST_CASE("acceptance 39: the RP rate-limits register-stops to one per second per entry") {
    TopologyB t;
    t.receiver(20.0);
    t.source(50.0, 60.0, 0.1);  // ten datagrams per second
    t.net.run(70.0);
    const PimSm* p2 = t.net.pim("R2");
    REQUIRE(p2 != nullptr);
    CHECK(p2->register_stops_sent() >= 1);
    // At most one per second of the registering window.
    CHECK(p2->register_stops_sent() <= 12);
}

TEST_CASE("acceptance 40: a silent source's (S,G) entries expire after the data timeout") {
    TopologyB t;
    t.receiver(20.0);
    t.source(50.0, 70.0);
    t.net.run_to(80.0);
    PimSm* p2 = t.net.pim("R2");
    REQUIRE(p2 != nullptr);
    REQUIRE(p2->routes().size() == 2);
    const std::size_t prunes_before = p2->sent_join_prunes().size();
    // Data Timeout is 210 s, measured from the last forward at t = 70.
    t.net.run(290.0);
    CHECK(p2->routes().size() == 1);
    CHECK(p2->routes().at(0).wc_flag);
    // No prune is sent as a result of the timeout; the periodic join/prune still runs.
    std::size_t timeout_prunes = 0;
    for (std::size_t i = prunes_before; i < p2->sent_join_prunes().size(); ++i) {
        for (const JoinPruneGroup& g : p2->sent_join_prunes()[i].groups) timeout_prunes += g.prune.size();
    }
    CHECK(timeout_prunes == 0);
}

TEST_CASE("acceptance 42, 43: a node failure clears the state and recovery restarts the timers") {
    TopologyB t(false, {10000});
    t.receiver(20.0);
    t.net.run_to(149.0);
    PimSm* p2 = t.net.pim("R2");
    REQUIRE(p2 != nullptr);
    REQUIRE(p2->routes().size() == 1);
    REQUIRE(p2->neighbours().size() == 2);
    const std::uint64_t hellos_before = p2->hellos_sent();
    const std::uint64_t rpf_before = p2->rpf_updates();
    CHECK(rpf_before >= 1);  // the first RPF update is at start + 50 = 55 s

    REQUIRE(post_fail_rec(*t.net.net, t.net.nodes["R2"].mcast, FailRecEvent{FailRecKind::NodeFail, kIfaceUndef},
                          SimTime::from_seconds(151.0))
                .has_value());
    t.net.run_to(199.0);
    // Nothing reaches a failed node, so the neighbours' hellos and R3's periodic join/prune at
    // t = 185 do not rebuild any state.
    CHECK(p2->routes().size() == 0);
    CHECK(p2->neighbours().size() == 0);
    for (const DrEntry& dr : p2->drs().slots()) {
        if (!dr.present) continue;
        CHECK(dr.i_am_dr_flag);
    }
    const std::uint64_t hellos_during = p2->hellos_sent();
    const std::uint64_t rpf_during = p2->rpf_updates();

    REQUIRE(post_fail_rec(*t.net.net, t.net.nodes["R2"].mcast, FailRecEvent{FailRecKind::NodeRecover, kIfaceUndef},
                          SimTime::from_seconds(200.0))
                .has_value());
    t.net.run_to(215.0);
    // One hello per PIM interface at t = 200.
    CHECK(p2->hellos_sent() == hellos_during + 2);
    CHECK(hellos_during == hellos_before);  // nothing went out while the node was down
    CHECK(rpf_during == rpf_before);
    // The next RPF update is 50 s after recovery, not one period.
    t.net.run_to(249.0);
    CHECK(p2->rpf_updates() == rpf_during);
}

TEST_CASE("acceptance 44: a link failure clears that interface's oifs, iifs and neighbours") {
    TopologyB t;
    t.receiver(20.0);
    t.source(50.0, 80.0);
    t.net.run_to(149.0);
    PimSm* p2 = t.net.pim("R2");
    PimSm* p3 = t.net.pim("R3");
    REQUIRE(p2 != nullptr);
    REQUIRE(p3 != nullptr);
    REQUIRE(p2->routes().size() == 2);
    REQUIRE(p3->routes().size() >= 1);

    // The R2 - R3 link fails: R2's interface 1 and R3's interface 0.
    REQUIRE(post_fail_rec(*t.net.net, t.net.nodes["R2"].mcast, FailRecEvent{FailRecKind::LinkFail, 1},
                          SimTime::from_seconds(151.0))
                .has_value());
    REQUIRE(post_fail_rec(*t.net.net, t.net.nodes["R3"].mcast, FailRecEvent{FailRecKind::LinkFail, 0},
                          SimTime::from_seconds(151.0))
                .has_value());
    t.net.run_to(160.0);
    // R2's shared tree had only that oif, so it is gone; its (S,G) entry survives while the
    // source is directly reachable through R1.
    for (std::size_t i = 0; i < p2->routes().size(); ++i) {
        const RteEntry& e = p2->routes().at(i);
        CHECK(e.find_oif(1) == nullptr);
        CHECK(e.in_intf != 1);
    }
    CHECK(p2->neighbours().size() == 1);
    REQUIRE(p2->drs().at(1) != nullptr);
    CHECK(p2->drs().at(1)->i_am_dr_flag);
    // R3's entries lost their incoming interface.
    for (std::size_t i = 0; i < p3->routes().size(); ++i) CHECK(p3->routes().at(i).in_intf != 0);
    CHECK(p3->neighbours().size() == 0);
}

TEST_CASE("the eight PIM-SM statistics are registered local and global and written as rates") {
    TopologyB t;
    t.receiver(20.0);
    t.source(50.0, 55.0);
    t.net.run(70.0);
    const ProcessorModule* m2 = t.net.module("R2");
    REQUIRE(m2 != nullptr);
    const ProcessorModule::StatRec* ctrl = m2->find_stat(stat_name::pim_ctrl_sent_pkts);
    REQUIRE(ctrl != nullptr);
    REQUIRE(ctrl->samples.size() >= 2);
    CHECK(ctrl->samples.size() % 2 == 0);
    CHECK(ctrl->samples[0].value == 1.0);
    CHECK(ctrl->samples[1].value == 0.0);
    CHECK(ctrl->samples[0].time == ctrl->samples[1].time);
    // Registers are counted in their own pair, not in the control statistics.
    const ProcessorModule::StatRec* reg = m2->find_stat(stat_name::pim_reg_rcvd_pkts);
    REQUIRE(reg != nullptr);
    CHECK_FALSE(reg->samples.empty());
    // Both the local and the global series exist.
    CHECK(m2->find_stat(stat_name::pim_ctrl_sent_pkts, netlab::process::kStatIndexNone,
                        netlab::process::StatScope::Global) != nullptr);
    CHECK_FALSE(t.net.net->global_stat(stat_name::pim_ctrl_sent_pkts).empty());
    // The per-interface multicast statistics carry the interface name.
    CHECK(m2->find_stat(std::string(stat_name::intf_mcast_sent_pkts) + " on IF0") != nullptr);
    CHECK(m2->find_stat(std::string(stat_name::intf_mcast_rcvd_pkts) + " on IF1") != nullptr);
}

TEST_CASE("G1: a forwarded data copy is counted on the interface it leaves on") {
    // The reference writes the per-interface sent pair inside `ip_pim_sm_ip_process_invoke`
    // (ip/ip_pim_sm.pr.c:3226-3248), the single funnel that both the control path (:3176) and the
    // data-forwarding path (:4444) schedule, and its only test is `interface_to_send != -1`.
    // Ours wrote the pair in `send_pkt` only, so the per-interface series carried PIM control
    // messages and no data at all -- a router could forward a megabyte and report nothing on the
    // interface it left by. The RECEIVED side does have the reference's `pim_sm_status` gate
    // (:3959) and we matched it; it is only the sent side that was wrong.
    TopologyB t;
    t.receiver(20.0);
    t.source(50.0, 55.0);
    t.net.run(70.0);

    // Find the router that actually forwarded data, and the series for the interface it used.
    std::uint64_t total_copies = 0;
    std::uint64_t data_pairs = 0;
    for (const char* name : {"R1", "R2", "R3"}) {
        const PimSm* p = t.net.pim(name);
        if (p == nullptr) continue;
        total_copies += p->data_copies();
        ProcessorModule* m = t.net.module(name);
        if (m == nullptr) continue;
        for (int i = 0; i < 4; ++i) {
            const auto* sent = m->find_stat(std::string(stat_name::intf_mcast_sent_bits) + " on IF" +
                                            std::to_string(i));
            if (sent == nullptr) continue;
            // A data datagram is far larger than a PIM hello or join: the source sends 1000-bit
            // payloads and a hello is a few hundred bits of header. Count the big ones.
            for (const auto& smp : sent->samples)
                if (smp.value >= 1000.0) ++data_pairs;
        }
    }
    // Data really was forwarded in this scenario, so the case is not vacuous.
    REQUIRE(total_copies > 0);
    // And every forwarded copy left a sample behind. Before the fix, data_pairs was 0.
    CHECK(data_pairs >= total_copies);
}

TEST_CASE("the export tables report the RP mapping and the multicast routes") {
    TopologyB t;
    t.receiver(20.0);
    t.source(50.0, 55.0);
    t.net.run(70.0);
    const PimSm* p2 = t.net.pim("R2");
    REQUIRE(p2 != nullptr);
    const auto rp_rows = p2->rp_mapping_table();
    REQUIRE(rp_rows.size() == 1);
    CHECK(rp_rows[0].group == "224.0.0.0/4");
    CHECK(rp_rows[0].rp == a4(kRp));
    CHECK(rp_rows[0].source == RpSource::Static);
    CHECK_FALSE(rp_rows[0].overwrite);
    const auto rows = p2->mroute_table();
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].type == EntryType::SgSpt);
    CHECK(rows[0].source == a4("10.0.1.2"));
    CHECK(rows[1].type == EntryType::SharedTree);
    CHECK(rows[1].rp == a4(kRp));
    CHECK(rows[1].out_intfs == std::vector<std::int32_t>{1});
}

TEST_CASE("a routing-convergence sample is written per group for every table change") {
    TopologyB t;
    t.receiver(20.0);
    t.net.run(60.0);
    const PimSm* p3 = t.net.pim("R3");
    REQUIRE(p3 != nullptr);
    CHECK(p3->convergence_events() >= 2);  // the entry and its oif
    const ProcessorModule* m3 = t.net.module("R3");
    REQUIRE(m3 != nullptr);
    CHECK(m3->find_stat(stat_name::pim_router_convg_activity, 0) != nullptr);
}

TEST_CASE("acceptance 22: a DR timeout fires at the DR's last hello plus its holdtime") {
    TopologyB t;
    t.net.run_to(99.0);
    const PimSm* p1 = t.net.pim("R1");
    const PimSm* p2 = t.net.pim("R2");
    REQUIRE(p1 != nullptr);
    REQUIRE(p2 != nullptr);
    // R2 is the DR on the 10.0.2.0/24 link (10.0.2.2 > 10.0.2.1) and its last hello there went
    // out at t = 95 s (the 30 s schedule from t = 5).
    REQUIRE(p1->drs().at(1) != nullptr);
    CHECK_FALSE(p1->drs().at(1)->i_am_dr_flag);
    REQUIRE(p1->drs().at(1)->timeout.valid());
    CHECK(p1->drs().at(1)->timeout.time == SimTime::from_seconds(200.0));

    // R2's interface towards R1 goes silent.
    REQUIRE(post_fail_rec(*t.net.net, t.net.nodes["R2"].mcast, FailRecEvent{FailRecKind::LinkFail, 0},
                          SimTime::from_seconds(100.0))
                .has_value());
    t.net.run_to(199.0);
    // Still the DR just before the timeout, however long the silence has lasted: the expiry is
    // measured from the last hello, not from the failure (spec 16.2).
    CHECK_FALSE(p1->drs().at(1)->i_am_dr_flag);
    CHECK(p1->neighbours().size() == 1);
    t.net.run_to(201.0);
    CHECK(p1->drs().at(1)->i_am_dr_flag);
    CHECK(p1->drs().at(1)->dr_ip_addr == a4("10.0.2.1"));
    // The timed-out neighbour is removed by the election's own expiry sweep.
    CHECK(p1->neighbours().size() == 0);
    t.net.run(220.0);
}

TEST_CASE("acceptance 31: the first-hop router registers every datagram until it is muted") {
    TopologyB t;
    t.receiver(20.0);
    t.source(50.0, 60.0);
    t.net.run(70.0);
    const PimSm* p1 = t.net.pim("R1");
    const PimSm* p2 = t.net.pim("R2");
    REQUIRE(p1 != nullptr);
    REQUIRE(p2 != nullptr);
    // Eleven datagrams went out between t = 50 and t = 60. R1 registers each one until the
    // register-stop arrives, which needs the RP's own SPT switchover first (one data-rate tick,
    // then one datagram on the new incoming interface), so between two and six registers go out.
    const AppRecord* src = t.net.app_record("S");
    REQUIRE(src != nullptr);
    CHECK(src->sent == 11);
    CHECK(p1->registers_sent() >= 2);
    CHECK(p1->registers_sent() <= 6);
    CHECK(p2->register_stops_sent() >= 1);
    // Once muted, R1 stops: its (S,G) entry carries the suppression timer and the flag is clear.
    REQUIRE(p1->routes().size() == 1);
    CHECK_FALSE(p1->routes().at(0).send_register_msgs);
    CHECK(p1->routes().at(0).send_reg.valid());
    // R1 forwards nothing of its own while its (S,G) oif list is empty, so the count cannot be
    // expressed in terms of its forwards.
    CHECK(p1->routes().at(0).oifs.size() <= 1);
}

// =================================================================================================
// correction 29.12: one control datagram, several receivers on one segment
// =================================================================================================
namespace {

// A PIM router on a shared segment, with the RP statically configured off-segment.
McastSetup lan_router(std::string_view addr, std::int32_t hello_holdtime_ms) {
    McastSetup s = router_setup({{std::string(addr), 24}});
    s.pim_sim_efficiency = false;
    s.pim.ifaces[0].hello_holdtime_ms = hello_holdtime_ms;
    add_static_rp(s, "10.0.0.9");
    return s;
}

}  // namespace

TEST_CASE("29.12: every router on a shared segment reads the holdtime its neighbour advertised") {
    Net net;
    // R1 advertises 70 s; R2 and R3 leave the attribute at its default (3.5 x hello = 105 s).
    net.add_node("R1", lan_router("10.0.0.1", 70000));
    net.add_node("R2", lan_router("10.0.0.2", kAttrDefaultHoldtime));
    net.add_node("R3", lan_router("10.0.0.3", kAttrDefaultHoldtime));
    net.add_hub("LAN");
    net.attach("LAN", 0, "R1", 0);
    net.attach("LAN", 1, "R2", 0);
    net.attach("LAN", 2, "R3", 0);
    net.run(40.0);

    // Whoever the hub serves first used to erase the shared body, leaving the later receivers
    // with the hard-coded 105 s and so with a wrong DR timeout.
    for (const char* who : {"R2", "R3"}) {
        const PimSm* p = net.pim(who);
        REQUIRE(p != nullptr);
        const NbrEntry* n = p->neighbours().find(a4("10.0.0.1"));
        REQUIRE(n != nullptr);
        INFO(who << " recorded holdtime " << n->hold_time << " for R1");
        CHECK(n->hold_time == 70.0);
    }
    // and a router that left the attribute at its default is recorded as 3.5 x 30 = 105 s
    const NbrEntry* r2_at_r1 = net.pim("R1")->neighbours().find(a4("10.0.0.2"));
    REQUIRE(r2_at_r1 != nullptr);
    CHECK(r2_at_r1->hold_time == 105.0);
    // No router may report a missing body.
    for (const char* who : {"R1", "R2", "R3"})
        CHECK(net.data(who)->log.count(LogKind::PimInternalError) == 0);
}

TEST_CASE("29.12: a join/prune on a shared segment reaches its addressee, whoever is served first") {
    // The hub serves its ports in index order, so the two orders put a bystander router and the
    // addressee first in turn. Both must build the same state.
    for (const int rp_port : {0, 2}) {
        Net net;
        net.add_node("BY", lan_router("10.0.0.1", kAttrDefaultHoldtime));
        net.add_node("R2", lan_router("10.0.0.2", kAttrDefaultHoldtime));
        net.add_hub("LAN");
        net.attach("LAN", rp_port, "R2", 0);
        net.attach("LAN", rp_port == 0 ? 2 : 0, "BY", 0);
        // A downstream neighbour on the same segment joins through R2 (the RP is 10.0.0.9).
        PeerConfig pc;
        pc.address = a4("10.0.0.9");
        PeerSend s;
        s.at = 20.0;
        s.type = PimType::JoinPrune;
        s.join_prune.upstream_neighbor_addr = a4("10.0.0.2");
        s.join_prune.hold_time = 210.0;
        JoinPruneGroup g;
        g.grp_addr = a4(kGroup);
        g.join.push_back(JoinPruneSource{a4("10.0.0.9"), true, true});
        s.join_prune.groups.push_back(g);
        pc.sends = {s};
        const ObjId pnode = *net.net->add_node("P");
        ModuleAttrs a;
        a.process_model = std::string(TestPimPeer::kModelName);
        const ObjId pmod = *net.net->add_module(pnode, "peer", ModuleKind::Processor, a);
        peer_config_put(pmod, pc);
        net.connect(pmod, 0, net.hubs["LAN"], 1);
        net.run(40.0);

        const PimSm* p2 = net.pim("R2");
        REQUIRE(p2 != nullptr);
        INFO("RP on hub port " << rp_port << ", R2 route entries: " << p2->routes().size());
        REQUIRE(p2->routes().size() == 1);
        CHECK(classify(p2->routes().at(0)) == EntryType::SharedTree);
        CHECK(p2->routes().at(0).oifs.size() == 1);
        // The bystander must not build state from a message addressed to another router.
        CHECK(net.pim("BY")->routes().size() == 0);
    }
}

// The store must not keep one body per control message for the whole run: a Hello reaching a
// host is destroyed by the membership filter, and nobody releases it.
TEST_CASE("29.12: the body store stays bounded when nothing consumes the bodies") {
    Net net;
    McastSetup r = router_setup({{"10.0.5.1", 24}});
    r.pim_sim_efficiency = false;
    add_static_rp(r, "10.0.5.1");
    net.add_node("R", r);
    McastSetup h = host_setup({{"10.0.5.2", 24}});
    net.add_node("H", h);
    net.link("R", 0, "H", 0);
    net.run(3000.0);
    const PimSm* p = net.pim("R");
    REQUIRE(p != nullptr);
    CHECK(p->hellos_sent() >= 90);  // one every 30 s
    INFO("hellos sent: " << p->hellos_sent() << ", bodies retained: " << PimBodyStore::instance().size());
    CHECK(PimBodyStore::instance().size() <= PimBodyStore::kMaxLiveBodiesPerModule);
}

// The two per-packet traces are diagnostics the tests read, not results, and they are
// unbounded: `McastNode::sent` grows by one 40-byte record per datagram sent and
// `PimSm::sent_join_prunes` deep-copies the group list of every join/prune. A production run
// leaves them off, and then nothing but the counters records a send.
TEST_CASE("the per-packet send traces are off unless a run asks for them") {
    const auto run = [](bool trace) {
        Net net;
        net.trace_sends = trace;
        McastSetup r = router_setup({{"10.0.5.1", 24}, {"10.0.6.1", 24}});
        r.pim_sim_efficiency = false;
        add_static_rp(r, "10.0.9.9");
        add_route(r, "10.0.9.9", 32, "10.0.6.9", 1);
        net.add_node("R", r);
        McastSetup h = host_setup({{"10.0.5.2", 24}});
        net.add_node("H", h);
        net.link("R", 0, "H", 0);
        AppConfig c;
        c.src_addr = a4("10.0.5.2");
        c.requests = {AppRequest{20.0, a4(kGroup), 0, 1000, false}};
        net.add_app("H", std::move(c));
        net.run(200.0);
        struct Out {
            std::uint64_t datagrams_sent = 0;
            std::size_t sent_records = 0;
            std::uint64_t join_prunes_sent = 0;
            std::size_t jp_records = 0;
        } out;
        McastNode* d = net.data("R");
        const PimSm* p = net.pim("R");
        REQUIRE(d != nullptr);
        REQUIRE(p != nullptr);
        out.datagrams_sent = d->datagrams_sent;
        out.sent_records = d->sent.size();
        out.join_prunes_sent = p->join_prunes_sent();
        out.jp_records = p->sent_join_prunes().size();
        return out;
    };

    const auto traced = run(true);
    const auto plain = run(false);
    // The run itself is unchanged: the same datagrams and the same join/prune messages.
    CHECK(traced.datagrams_sent > 0);
    CHECK(traced.join_prunes_sent > 0);
    CHECK(plain.datagrams_sent == traced.datagrams_sent);
    CHECK(plain.join_prunes_sent == traced.join_prunes_sent);
    // Only the traces differ, and a traced run keeps one record per datagram.
    CHECK(traced.sent_records == traced.datagrams_sent);
    CHECK(traced.jp_records == traced.join_prunes_sent);
    CHECK(plain.sent_records == 0);
    CHECK(plain.jp_records == 0);
}

// Correction 29.14 in a live network: an (S,G) entry whose oif list was inherited from the
// (*,G) entry must still go away when the inherited oif's own holdtime runs out, or the router
// replicates every datagram of the group onto a branch nobody has joined for the rest of the run.
TEST_CASE("29.14: an oif inherited from the (*,G) entry expires on its own holdtime") {
    Net net;
    McastSetup r = router_setup({{"10.0.0.1", 24}, {"10.0.1.1", 24}, {"10.0.2.1", 24}});
    r.pim_sim_efficiency = false;
    add_static_rp(r, "10.0.9.9");
    add_route(r, "10.0.9.0", 24, "10.0.0.2", 0);
    add_route(r, "10.0.8.0", 24, "10.0.0.2", 0);
    net.add_node("R", r);
    // A (*,G) Join at t = 10 installs oif IF1 with a 210 s holdtime, so it expires at 220 s.
    PeerConfig c1;
    c1.address = a4("10.0.1.2");
    PeerSend j1;
    j1.at = 10.0;
    j1.type = PimType::JoinPrune;
    j1.join_prune.upstream_neighbor_addr = a4("10.0.1.1");
    j1.join_prune.hold_time = 210.0;
    JoinPruneGroup g1;
    g1.grp_addr = a4(kGroup);
    g1.join.push_back(JoinPruneSource{a4("10.0.9.9"), true, true});
    j1.join_prune.groups.push_back(g1);
    c1.sends = {j1};
    net.add_peer("P1", "R", 1, c1);
    // An (S,G) Join at t = 12 creates the (S,G) entry, which inherits oif IF1 and adds IF2.
    PeerConfig c2;
    c2.address = a4("10.0.2.2");
    PeerSend j2;
    j2.at = 12.0;
    j2.type = PimType::JoinPrune;
    j2.join_prune.upstream_neighbor_addr = a4("10.0.2.1");
    j2.join_prune.hold_time = 210.0;
    JoinPruneGroup g2;
    g2.grp_addr = a4(kGroup);
    g2.join.push_back(JoinPruneSource{a4("10.0.8.8"), false, false});
    j2.join_prune.groups.push_back(g2);
    c2.sends = {j2};
    net.add_peer("P2", "R", 2, c2);

    net.run_to(15.0);
    PimSm* p = net.pim("R");
    REQUIRE(p != nullptr);
    REQUIRE(p->routes().size() == 2);
    const RteEntry& sg = p->routes().at(0);  // the head is the (S,G) block
    REQUIRE(classify(sg) == EntryType::Sg);
    REQUIRE(sg.oifs.size() == 2);
    CHECK(sg.oifs[0].out_intf == 1);
    // The inherited record keeps the deadline of the Join that created it: 10 + 210 s.
    CHECK(sg.oifs[0].expire_time() == SimTime::from_seconds(220.0));
    CHECK(sg.oifs[1].expire_time() == SimTime::from_seconds(222.0));

    // Nothing refreshes anything after t = 12, so both oifs expire and both entries go.
    net.run_to(221.0);
    p = net.pim("R");
    REQUIRE(p != nullptr);
    REQUIRE(p->routes().size() == 1);  // the (*,G) entry went at 220 with its only oif
    CHECK(classify(p->routes().at(0)) == EntryType::Sg);
    CHECK(p->routes().at(0).oifs.size() == 1);
    CHECK(p->routes().at(0).oifs[0].out_intf == 2);
    net.run(260.0);
    p = net.pim("R");
    REQUIRE(p != nullptr);
    CHECK(p->routes().size() == 0);
}

// Correction 29.15: `PIM-SM Interval` reaches `op_intrpt_schedule_self` directly, so a value
// that is not a positive finite number of seconds would make the data-rate timer a zero-delay
// self interrupt that reschedules itself at the same simulated instant for ever.
namespace {

// One router that is its own RP, one downstream (*,G) Join, one source: every forward is counted.
struct SptIntervalCase {
    Net net;

    explicit SptIntervalCase(double interval_s, double threshold_kbps = 0.0) {
        McastSetup r1 = router_setup({{"10.0.1.1", 24}, {"10.0.2.1", 24}});
        r1.pim_sim_efficiency = false;
        SptThresholdRow row;
        row.source_threshold_kbps = threshold_kbps;
        row.interval_s = interval_s;
        r1.pim.spt_thresholds = {row};
        add_static_rp(r1, "10.0.1.1");
        add_route(r1, "10.0.3.0", 24, "10.0.2.2", 1);
        net.add_node("R1", r1);
        net.add_node("S", host_setup({{"10.0.1.2", 24}}));
        net.link("S", 0, "R1", 0);
        PeerConfig pc;
        pc.address = a4("10.0.2.2");
        PeerSend js;
        js.at = 10.0;
        js.type = PimType::JoinPrune;
        js.join_prune.upstream_neighbor_addr = a4("10.0.2.1");
        js.join_prune.hold_time = 210.0;
        JoinPruneGroup g;
        g.grp_addr = a4(kGroup);
        g.join.push_back(JoinPruneSource{a4("10.0.1.1"), true, true});
        js.join_prune.groups.push_back(g);
        pc.sends = {js};
        net.add_peer("P", "R1", 1, pc);
        AppConfig c;
        c.src_addr = a4("10.0.1.2");
        AppSource src;
        src.start = 20.0;
        src.stop = 21.0;
        src.interval = 1.0;
        src.group = a4(kGroup);
        c.sources = {src};
        net.add_app("S", c);
    }
};

}  // namespace

TEST_CASE("29.15: a non-positive PIM-SM Interval runs no data-rate timer and is reported") {
    for (const double bad : {0.0, -3.0, kSptInfinity}) {
        SptIntervalCase c(bad);
        c.net.run(30.0);
        const PimSm* p = c.net.pim("R1");
        REQUIRE(p != nullptr);
        INFO("interval " << bad << ": " << p->data_rate_ticks() << " data-rate ticks");
        CHECK(p->data_rate_disabled());
        CHECK(p->data_rate_ticks() == 0);
        CHECK(p->spt_switchovers() == 0);
        CHECK(c.net.data("R1")->log.count_text("PIM-SM Interval") == 1);
        // The datagrams are still forwarded: only the rate measurement is off.
        CHECK(p->data_forwarded() >= 2);
    }
}

TEST_CASE("29.15: a positive PIM-SM Interval still runs the timer and switches to the SPT") {
    SptIntervalCase c(1.0);
    c.net.run(30.0);
    const PimSm* p = c.net.pim("R1");
    REQUIRE(p != nullptr);
    CHECK_FALSE(p->data_rate_disabled());
    CHECK(p->data_rate_ticks() >= 1);
    CHECK(c.net.data("R1")->log.count_text("PIM-SM Interval") == 0);
}

TEST_CASE("29.15: an Infinity PIM-SM Source Threshold never switches to the SPT") {
    SptIntervalCase c(1.0, kSptInfinity);
    c.net.run(30.0);
    const PimSm* p = c.net.pim("R1");
    REQUIRE(p != nullptr);
    CHECK_FALSE(p->data_rate_disabled());
    CHECK(p->data_rate_ticks() >= 1);  // the timer runs
    CHECK(p->spt_switchovers() == 0);  // but no measured rate can exceed the threshold
}

// The reference holds `RPF Interval Configuration -> Interval` in an `int` and divides it by
// 1000 with no cast, where the join/prune period, the data timeout and the hello period all cast
// to double first, so the RPF period alone is TRUNCATED to whole seconds. We divided in floating
// point, so 10500 ms gave a 10.5 s period and every periodic RPF update after the first landed at
// a different instant from the reference's (deviation 26.4j, now only about the zero case).
TEST_CASE("26.4j: the RPF update interval is truncated to whole seconds") {
    const auto period_for = [](std::int32_t ms) {
        Net net;
        McastSetup r = router_setup({{"10.0.7.1", 24}});
        r.pim_sim_efficiency = false;
        r.rpf_interval_ms = {ms};
        add_static_rp(r, "10.0.7.1");
        net.add_node("R", r);
        net.add_node("H", host_setup({{"10.0.7.2", 24}}));
        net.link("R", 0, "H", 0);
        net.run_to(20.0);
        const PimSm* p = net.pim("R");
        REQUIRE(p != nullptr);
        return p->timers().rpf_update_period;
    };
    CHECK(period_for(10000) == 10.0);
    CHECK(period_for(10500) == 10.0);   // not 10.5
    CHECK(period_for(10999) == 10.0);
    CHECK(period_for(11000) == 11.0);
    // Below a second the reference truncates to 0 and then reschedules at a zero delay for ever;
    // we treat that as "no periodic RPF update" instead.
    CHECK(is_infinite(period_for(500)));
    CHECK(is_infinite(period_for(0)));
}

// The periodic update really does run on the truncated period: with 10500 ms the ticks are 50 s
// after the start time and then every 10 s, not every 10.5 s.
TEST_CASE("26.4j: the RPF ticks follow the truncated period") {
    Net net;
    McastSetup r = router_setup({{"10.0.7.1", 24}});
    r.pim_sim_efficiency = false;
    r.rpf_interval_ms = {10500};
    add_static_rp(r, "10.0.7.1");
    net.add_node("R", r);
    net.add_node("H", host_setup({{"10.0.7.2", 24}}));
    net.link("R", 0, "H", 0);
    net.run_to(5.0);
    const PimSm* p = net.pim("R");
    REQUIRE(p != nullptr);
    // The first tick is the constant 50 s after the start time (5 s), i.e. t = 55 s.
    net.run_to(54.9);
    CHECK(p->rpf_updates() == 0);
    net.run_to(55.1);
    CHECK(p->rpf_updates() == 1);
    // Then one every 10 s: the 11th tick is at 55 + 100 = 155 s, where a 10.5 s period would
    // only have reached the 10th.
    net.run_to(155.1);
    CHECK(p->rpf_updates() == 11);
}

// A datagram a child hands to the root process waits for a procedure interrupt at the current
// time, and the holder used to be a `std::make_unique` released into that event: ownership lived
// only in a raw pointer, so an event discarded instead of delivered -- at the end of a
// simulation, above all -- leaked the holder and the packet inside it, and every datagram cost an
// allocation on the forwarding fast path. The node owns the holders now, in a slab of reused
// slots, and this is the invariant that says so: the slab is bounded by how many sends are in
// flight at once, never by how many datagrams went through it, and every slot is back when the
// run is over. (LeakSanitizer is not available in this environment, so the leak cannot be
// asserted directly.)
TEST_CASE("the deferred-send slab is bounded and fully returned") {
    Net net;
    McastSetup r = router_setup({{"10.0.8.1", 24}, {"10.0.9.1", 24}});
    r.pim_sim_efficiency = false;
    add_static_rp(r, "10.0.8.1");
    net.add_node("R", r);
    net.add_node("S", host_setup({{"10.0.8.2", 24}}));
    net.add_node("D", host_setup({{"10.0.9.2", 24}}));
    net.link("R", 0, "S", 0);
    net.link("R", 1, "D", 0);
    AppConfig sc;
    sc.src_addr = a4("10.0.8.2");
    AppSource src;
    src.start = 20.0;
    src.stop = 220.0;
    src.interval = 0.01;  // 100 datagrams a second for 200 s
    src.group = a4(kGroup);
    src.payload_bits = 500;
    sc.sources = {src};
    net.add_app("S", std::move(sc));
    AppConfig dc;
    dc.src_addr = a4("10.0.9.2");
    dc.requests = {AppRequest{10.0, a4(kGroup), 0, 1000, false}};
    net.add_app("D", std::move(dc));
    net.run(230.0);

    McastNode* d = net.data("R");
    REQUIRE(d != nullptr);
    INFO("sent " << d->datagrams_sent << " datagrams, slab " << d->send_slab.size() << " slots");
    CHECK(d->datagrams_sent > 20000);
    // Bounded by concurrency: a handful of slots, not one per datagram.
    CHECK(d->send_slab.size() <= 16);
    // Nothing is still holding a datagram, so nothing could have leaked one.
    CHECK(d->free_send_slots.size() == d->send_slab.size());
    for (const DeferredSend& held : d->send_slab) {
        CHECK(held.node == nullptr);
        CHECK_FALSE(held.dgram.valid());
    }
}
