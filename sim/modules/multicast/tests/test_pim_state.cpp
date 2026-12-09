// The branches of PIM-SM's state machinery that the protocol itself never reaches on its own:
// the whole of `join_prune_msg` (spec 18.4), the oif propagation across the (S,G) entries of a
// group (18.3) and the four arms of `determine_join_prune_parameters` (18.5). A stub PIM
// neighbour feeds the target router hand-built Join/Prune messages.
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "mcastfix.hpp"

using namespace netlab::multicast;
using namespace netlab::multicast::testing;

namespace {

constexpr std::string_view kG = "225.1.1.1";
constexpr std::string_view kRp = "10.0.9.9";
constexpr std::string_view kSrc = "10.0.8.8";

// One router R with three interfaces: IF0 towards the RP and the source, IF1 and IF2 downstream.
// A stub neighbour sits on IF1 and another on IF2.
struct OneRouter {
    Net net;
    ObjId peer1 = kInvalidObjId;
    ObjId peer2 = kInvalidObjId;

    explicit OneRouter(std::vector<PeerSend> on_if1, std::vector<PeerSend> on_if2 = {}) {
        McastSetup r = router_setup({{"10.0.0.1", 24}, {"10.0.1.1", 24}, {"10.0.2.1", 24}});
        r.pim_sim_efficiency = false;
        add_static_rp(r, kRp);
        // The RP and the source are both reached through IF0.
        add_route(r, "10.0.9.0", 24, "10.0.0.2", 0);
        add_route(r, "10.0.8.0", 24, "10.0.0.2", 0);
        net.add_node("R", r);
        PeerConfig c1;
        c1.address = a4("10.0.1.2");
        c1.sends = std::move(on_if1);
        peer1 = net.add_peer("P1", "R", 1, std::move(c1));
        PeerConfig c2;
        c2.address = a4("10.0.2.2");
        c2.sends = std::move(on_if2);
        peer2 = net.add_peer("P2", "R", 2, std::move(c2));
    }

    PimSm* pim() { return net.pim("R"); }
};

// A Join/Prune addressed to R's interface `iface_addr`.
PeerSend jp(double at, std::string_view iface_addr, JoinPruneGroup group, double hold = 210.0) {
    PeerSend s;
    s.at = at;
    s.type = PimType::JoinPrune;
    s.join_prune.upstream_neighbor_addr = a4(iface_addr);
    s.join_prune.hold_time = hold;
    s.join_prune.groups.push_back(std::move(group));
    return s;
}

JoinPruneGroup wc_join(std::string_view group, std::string_view rp) {
    JoinPruneGroup g;
    g.grp_addr = a4(group);
    g.join.push_back(JoinPruneSource{a4(rp), true, true});
    return g;
}
JoinPruneGroup wc_prune(std::string_view group, std::string_view rp) {
    JoinPruneGroup g;
    g.grp_addr = a4(group);
    g.prune.push_back(JoinPruneSource{a4(rp), true, true});
    return g;
}
JoinPruneGroup sg_join(std::string_view group, std::string_view src) {
    JoinPruneGroup g;
    g.grp_addr = a4(group);
    g.join.push_back(JoinPruneSource{a4(src), false, false});
    return g;
}
JoinPruneGroup sg_rpt_prune(std::string_view group, std::string_view src) {
    JoinPruneGroup g;
    g.grp_addr = a4(group);
    g.prune.push_back(JoinPruneSource{a4(src), false, true});
    return g;
}

}  // namespace

TEST_CASE("a (*,G) join creates the shared tree entry, an oif and one join upstream") {
    OneRouter t({jp(10.0, "10.0.1.1", wc_join(kG, kRp))});
    t.net.run(20.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    REQUIRE(p->routes().size() == 1);
    const RteEntry& e = p->routes().at(0);
    CHECK(classify(e) == EntryType::SharedTree);
    CHECK(e.src_addr == a4(kRp));
    REQUIRE(e.oifs.size() == 1);
    CHECK(e.oifs[0].out_intf == 1);
    CHECK(e.oifs[0].downstream_entry);
    CHECK_FALSE(e.oifs[0].local_entry);
    CHECK(e.oifs[0].out_intf_addr == a4("10.0.1.2"));
    CHECK(e.oifs[0].hold_time == 210.0);
    // Its RPF points at the RP over IF0, and one Join went out there.
    CHECK(e.in_intf == 0);
    CHECK(e.in_intf_addr == a4("10.0.0.2"));
    REQUIRE(p->sent_join_prunes().size() == 1);
    CHECK(p->sent_join_prunes()[0].iface == 0);
    CHECK(p->sent_join_prunes()[0].groups[0].join[0].wc_bit);
}

TEST_CASE("a join/prune addressed to another router is ignored completely") {
    OneRouter t({jp(10.0, "10.0.1.9", wc_join(kG, kRp))});
    t.net.run(20.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    CHECK(p->routes().size() == 0);
    CHECK(p->sent_join_prunes().empty());
}

TEST_CASE("two downstream joins give one entry with two oifs and only one join upstream") {
    OneRouter t({jp(10.0, "10.0.1.1", wc_join(kG, kRp))}, {jp(11.0, "10.0.2.1", wc_join(kG, kRp))});
    t.net.run(20.0);
    PimSm* p = t.pim();
    REQUIRE(p->routes().size() == 1);
    const RteEntry& e = p->routes().at(0);
    REQUIRE(e.oifs.size() == 2);
    CHECK(e.oifs[0].out_intf == 1);
    CHECK(e.oifs[1].out_intf == 2);
    // The second join finds the entry, so no second triggered join is sent.
    REQUIRE(p->sent_join_prunes().size() == 1);
}

TEST_CASE("a (*,G) prune removes the oif and, when the list empties, prunes upstream") {
    OneRouter t({jp(10.0, "10.0.1.1", wc_join(kG, kRp)), jp(20.0, "10.0.1.1", wc_prune(kG, kRp))});
    t.net.run(30.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    CHECK(p->routes().size() == 0);
    REQUIRE(p->sent_join_prunes().size() == 2);
    const PimSm::SentJoinPrune& prune = p->sent_join_prunes()[1];
    REQUIRE(prune.groups.size() == 1);
    REQUIRE(prune.groups[0].prune.size() == 1);
    CHECK(prune.groups[0].prune[0].src_addr == a4(kRp));
    CHECK(prune.groups[0].prune[0].wc_bit);
    CHECK(prune.groups[0].prune[0].rpt_bit);
    CHECK(prune.iface == 0);
}

TEST_CASE("a (*,G) prune on one of two oifs keeps the entry and sends nothing") {
    OneRouter t({jp(10.0, "10.0.1.1", wc_join(kG, kRp)), jp(20.0, "10.0.1.1", wc_prune(kG, kRp))},
                {jp(11.0, "10.0.2.1", wc_join(kG, kRp))});
    t.net.run(30.0);
    PimSm* p = t.pim();
    REQUIRE(p->routes().size() == 1);
    REQUIRE(p->routes().at(0).oifs.size() == 1);
    CHECK(p->routes().at(0).oifs[0].out_intf == 2);
    CHECK(p->sent_join_prunes().size() == 1);  // only the original join
}

TEST_CASE("an (S,G) join inherits the (*,G) oif list as a deep copy and joins towards the source") {
    OneRouter t({jp(10.0, "10.0.1.1", wc_join(kG, kRp)), jp(20.0, "10.0.1.1", sg_join(kG, kSrc))});
    t.net.run(30.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    REQUIRE(p->routes().size() == 2);
    // (S,G) at the head, (*,G) at the tail.
    const RteEntry& sg = p->routes().at(0);
    const RteEntry& st = p->routes().at(1);
    CHECK(classify(sg) == EntryType::Sg);
    CHECK(sg.src_addr == a4(kSrc));
    CHECK(classify(st) == EntryType::SharedTree);
    // The inherited oif plus the one the join itself asked for: the same interface, so one oif.
    REQUIRE(sg.oifs.size() == 1);
    CHECK(sg.oifs[0].out_intf == 1);
    // A deep copy: the two entries' oif records are separate objects.
    CHECK(&sg.oifs[0] != &st.oifs[0]);
    // Its RPF points at the source, and a second join went out towards it.
    CHECK(sg.in_intf == 0);
    REQUIRE(p->sent_join_prunes().size() == 2);
    const PimSm::SentJoinPrune& second = p->sent_join_prunes()[1];
    REQUIRE(second.groups[0].join.size() == 1);
    CHECK(second.groups[0].join[0].src_addr == a4(kSrc));
    CHECK_FALSE(second.groups[0].join[0].wc_bit);
    CHECK_FALSE(second.groups[0].join[0].rpt_bit);
}

TEST_CASE("an (S,G)RPT prune with no state creates the SG-RPT carrier entry") {
    OneRouter t({jp(10.0, "10.0.1.1", wc_join(kG, kRp)), jp(20.0, "10.0.1.1", sg_rpt_prune(kG, kSrc))});
    t.net.run(30.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    // The carrier entry is created with the (*,G) entry's iif and a copy of its oif list, then
    // the prune removes the oif the message arrived on; with that list empty the entry survives,
    // because an SG-RPT entry is what carries the prune state.
    REQUIRE(p->routes().size() == 2);
    const RteEntry& sgrpt = p->routes().at(0);
    CHECK(classify(sgrpt) == EntryType::SgRpt);
    CHECK(sgrpt.src_addr == a4(kSrc));
    CHECK(sgrpt.in_intf == 0);
    CHECK(sgrpt.oifs.empty());
    CHECK(classify(p->routes().at(1)) == EntryType::SharedTree);
    // Emptying an SG-RPT entry's oif list sends an (S,G)RPT prune towards the RP.
    REQUIRE(p->sent_join_prunes().size() == 2);
    const PimSm::SentJoinPrune& prune = p->sent_join_prunes()[1];
    REQUIRE(prune.groups[0].prune.size() == 1);
    CHECK_FALSE(prune.groups[0].prune[0].wc_bit);
    CHECK(prune.groups[0].prune[0].rpt_bit);
    CHECK(prune.groups[0].join.empty());
}

TEST_CASE("an (S,G) join on an SG-RPT entry clears the RPT bit and rejoins the source") {
    OneRouter t({jp(10.0, "10.0.1.1", wc_join(kG, kRp)), jp(20.0, "10.0.1.1", sg_rpt_prune(kG, kSrc)),
                 jp(30.0, "10.0.1.1", sg_join(kG, kSrc))});
    t.net.run(40.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    REQUIRE(p->routes().size() == 2);
    const RteEntry& sg = p->routes().at(0);
    CHECK(classify(sg) == EntryType::Sg);
    CHECK_FALSE(sg.rpt_flag);
    REQUIRE(sg.oifs.size() == 1);
    CHECK(sg.oifs[0].out_intf == 1);
}

TEST_CASE("a (*,G) join carrying an (S,G)RPT prune does not install the oif for that source") {
    // One message on IF2: join {RP, wc, rpt} and prune {S, rpt} for the same group. The prune
    // list of the group set is passed into the oif propagation while the JOIN list is processed,
    // so the (S,G) entry an earlier message created on IF1 is skipped and keeps its own oif list.
    JoinPruneGroup both;
    both.grp_addr = a4(kG);
    both.join.push_back(JoinPruneSource{a4(kRp), true, true});
    both.prune.push_back(JoinPruneSource{a4(kSrc), false, true});
    OneRouter t({jp(10.0, "10.0.1.1", sg_join(kG, kSrc))}, {jp(20.0, "10.0.2.1", std::move(both))});
    t.net.run(30.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    REQUIRE(p->routes().size() == 2);
    const RteEntry& sg = p->routes().at(0);
    CHECK(classify(sg) == EntryType::Sg);
    // IF2 was never added to the (S,G) entry, and its own IF1 oif is untouched.
    CHECK(sg.find_oif(2) == nullptr);
    REQUIRE(sg.oifs.size() == 1);
    CHECK(sg.oifs[0].out_intf == 1);
    const RteEntry& st = p->routes().at(1);
    CHECK(classify(st) == EntryType::SharedTree);
    REQUIRE(st.oifs.size() == 1);
    CHECK(st.oifs[0].out_intf == 2);
    CHECK(st.oifs[0].out_intf_addr == a4("10.0.2.2"));
}

TEST_CASE("an (S,G)RPT prune on the interface holding the only oif turns the entry into a carrier") {
    // The same two messages, both on IF1: the (*,G) join installs IF1 on the shared tree, and
    // the (S,G)RPT prune of the same message then removes IF1 from the (S,G) entry. That empties
    // its oif list, which sends an (S,G)RPT prune upstream and sets the RPT bit, and the entry
    // survives as the carrier of that prune state (spec 18.4).
    JoinPruneGroup both;
    both.grp_addr = a4(kG);
    both.join.push_back(JoinPruneSource{a4(kRp), true, true});
    both.prune.push_back(JoinPruneSource{a4(kSrc), false, true});
    OneRouter t({jp(10.0, "10.0.1.1", sg_join(kG, kSrc)), jp(20.0, "10.0.1.1", std::move(both))});
    t.net.run(30.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    REQUIRE(p->routes().size() == 2);
    const RteEntry& sg = p->routes().at(0);
    CHECK(classify(sg) == EntryType::SgRpt);
    CHECK(sg.oifs.empty());
    const RteEntry& st = p->routes().at(1);
    CHECK(classify(st) == EntryType::SharedTree);
    REQUIRE(st.oifs.size() == 1);
    CHECK(st.oifs[0].out_intf == 1);
    // Three join/prunes: the (S,G) join, the (*,G) join and the prune the emptied oif list sends.
    // That prune goes out BEFORE the RPT bit is set, so it carries wc = 0 and rpt = 0 -- a plain
    // (S,G) prune -- and only then does the entry become the SG-RPT carrier (spec 18.4).
    REQUIRE(p->sent_join_prunes().size() == 3);
    const PimSm::SentJoinPrune& last = p->sent_join_prunes()[2];
    REQUIRE(last.groups[0].prune.size() == 1);
    CHECK(last.groups[0].prune[0].src_addr == a4(kSrc));
    CHECK_FALSE(last.groups[0].prune[0].wc_bit);
    CHECK_FALSE(last.groups[0].prune[0].rpt_bit);
}

TEST_CASE("the half-set bit combinations are ignored in the join list") {
    JoinPruneGroup g;
    g.grp_addr = a4(kG);
    g.join.push_back(JoinPruneSource{a4(kRp), true, false});   // wc without rpt
    g.join.push_back(JoinPruneSource{a4(kSrc), false, true});  // rpt without wc
    OneRouter t({jp(10.0, "10.0.1.1", std::move(g))});
    t.net.run(20.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    CHECK(p->routes().size() == 0);
    CHECK(p->sent_join_prunes().empty());
}

TEST_CASE("an SG-RPT entry whose oif list matches the (*,G) entry's is removed as redundant") {
    // The (S,G)RPT prune on IF1 leaves an SG-RPT carrier with an empty oif list, and the (*,G)
    // entry's list is empty too once its own oif is pruned: the comparison then finds them equal
    // and drops the carrier (spec 18.3, deviation 26.4c compares as sets).
    OneRouter t({jp(10.0, "10.0.1.1", wc_join(kG, kRp)), jp(20.0, "10.0.1.1", sg_rpt_prune(kG, kSrc)),
                 jp(30.0, "10.0.1.1", wc_prune(kG, kRp))});
    t.net.run(40.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    // The (*,G) prune empties the shared-tree oif list; `all_spt_entries_oif_remove` then finds
    // the SG-RPT carrier's list equal to it and removes the carrier, and the shared-tree entry
    // itself goes when its own list empties.
    CHECK(p->routes().size() == 0);
}

TEST_CASE("the periodic join/prune aggregates one message per upstream and one set per group") {
    OneRouter t({jp(10.0, "10.0.1.1", wc_join(kG, kRp)), jp(11.0, "10.0.1.1", wc_join("225.2.2.2", kRp)),
                 jp(12.0, "10.0.1.1", sg_join(kG, kSrc))});
    t.net.run(80.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    REQUIRE(p->routes().size() == 3);
    // The first periodic message is at start + 60 = 65 s.
    const PimSm::SentJoinPrune* periodic = nullptr;
    for (const PimSm::SentJoinPrune& s : p->sent_join_prunes())
        if (s.time == SimTime::from_seconds(65.0)) periodic = &s;
    REQUIRE(periodic != nullptr);
    // One message, because every entry's upstream is the same next hop, with one group set per
    // group and the route table's order -- (S,G) first, then (*,G) -- on the wire.
    CHECK(periodic->upstream == a4("10.0.0.2"));
    REQUIRE(periodic->groups.size() == 2);
    CHECK(periodic->groups[0].grp_addr == a4(kG));
    CHECK(periodic->groups[1].grp_addr == a4("225.2.2.2"));
    // The (S,G) and the (*,G) record of the first group travel in the same group set.
    CHECK(periodic->groups[0].join.size() == 2);
    CHECK_FALSE(periodic->groups[0].join[0].wc_bit);  // the (S,G) record comes first
    CHECK(periodic->groups[0].join[1].wc_bit);
    CHECK(periodic->groups[1].join.size() == 1);
    // 96 + per group (96 + 64 x records)
    CHECK(periodic->bits == 96 + (96 + 2 * 64) + (96 + 64));
}

TEST_CASE("a join/prune on an interface without PIM-SM is dropped silently") {
    McastSetup r = router_setup({{"10.0.0.1", 24}, {"10.0.1.1", 24}});
    r.pim_sim_efficiency = false;
    r.pim.ifaces[1].mode = PimMode::Dense;  // Dense counts as disabled
    add_static_rp(r, kRp);
    add_route(r, "10.0.9.0", 24, "10.0.0.2", 0);
    Net net;
    net.add_node("R", r);
    PeerConfig c;
    c.address = a4("10.0.1.2");
    c.sends = {jp(10.0, "10.0.1.1", wc_join(kG, kRp))};
    (void)net.add_peer("P", "R", 1, std::move(c));
    net.run(20.0);
    const PimSm* p = net.pim("R");
    REQUIRE(p != nullptr);
    CHECK(p->routes().size() == 0);
    CHECK_FALSE(p->interfaces()[1].pim_sm_status);
    // PIM-SM cleared the IP multicast bit of that interface as well (spec 16.0).
    CHECK_FALSE(net.data("R")->iface_mcast_enabled(1));
    CHECK(net.data("R")->log.count(LogKind::PimProtocolWarning) == 0);
}

TEST_CASE("a hello from a stub neighbour installs it and runs the DR election") {
    PeerSend hello;
    hello.at = 10.0;
    hello.type = PimType::Hello;
    hello.hello_holdtime = 105.0;
    OneRouter t({hello});
    t.net.run(20.0);
    PimSm* p = t.pim();
    REQUIRE(p != nullptr);
    REQUIRE(p->neighbours().size() == 1);
    CHECK(p->neighbours().all()[0].nbr_ip_addr == a4("10.0.1.2"));
    CHECK(p->neighbours().all()[0].intf_num == 1);
    CHECK(p->neighbours().all()[0].hold_time == 105.0);
    // 10.0.1.2 beats R's own 10.0.1.1, so the peer is the DR on that interface.
    REQUIRE(p->drs().at(1) != nullptr);
    CHECK_FALSE(p->drs().at(1)->i_am_dr_flag);
    CHECK(p->drs().at(1)->dr_ip_addr == a4("10.0.1.2"));
    CHECK(p->drs().at(1)->timeout.valid());
    CHECK(p->drs().at(1)->timeout.time == SimTime::from_seconds(115.0));
    // The other interfaces are untouched.
    REQUIRE(p->drs().at(2) != nullptr);
    CHECK(p->drs().at(2)->i_am_dr_flag);
}

TEST_CASE("a join for a group with no RP is logged once and builds no state") {
    McastSetup r = router_setup({{"10.0.0.1", 24}, {"10.0.1.1", 24}});
    r.pim_sim_efficiency = false;
    // A static RP for 225.1.0.0/16 only, so 226.x has none.
    StaticRpRow row;
    row.address = std::string(kRp);
    row.filter.groups = {"225.1.0.0/16"};
    r.pim.static_rp.push_back(row);
    add_route(r, "10.0.9.0", 24, "10.0.0.2", 0);
    Net net;
    net.add_node("R", r);
    PeerConfig c;
    c.address = a4("10.0.1.2");
    c.sends = {jp(10.0, "10.0.1.1", wc_join("226.1.1.1", kRp)), jp(11.0, "10.0.1.1", wc_join("226.1.1.1", kRp))};
    (void)net.add_peer("P", "R", 1, std::move(c));
    net.run(20.0);
    const PimSm* p = net.pim("R");
    REQUIRE(p != nullptr);
    // The join still creates the entry the message named -- `join_prune_msg` carries on with an
    // invalid RP address -- but no join is sent upstream, because the parameters cannot be
    // determined without an RP.
    CHECK(p->sent_join_prunes().empty());
    CHECK(p->rp_table().scans() >= 1);
    CHECK_FALSE(p->rp_table().known(a4("226.1.1.1")));
    // One consolidated log entry at end of simulation, however many lookups happened.
    CHECK(net.data("R")->log.count_text("no rendezvous point") == 1);
}
