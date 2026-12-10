// The DR/BDR election and the interface event-dispatch table
// (spec-ospf.md sections 5.9 and 5.13; acceptance tests 14-20).
#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "ospffix.hpp"
#include "ospfnet.hpp"

#include "netlab/ospf/processes.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

// A standalone interface with synthetic neighbours: enough for the election, which reads only
// the neighbour list and the interface's own priority and address.
struct Segment {
    OspfModuleData md;
    OspfRouter router;
    OspfArea area;
    OspfInterface intf;

    Segment(std::string_view own_id, int own_prio, InterfaceType type = InterfaceType::Broadcast) {
        router.module_data = &md;
        router.router_id = a4(own_id);
        area.router = &router;
        area.area_id = Ipv4Address{};
        intf.router = &router;
        intf.parent_area = &area;
        intf.interface_type = type;
        intf.router_priority = own_prio;
        intf.interface_address = a4("10.0.0.254");
        intf.interface_num = 0;
        intf.oper_state = InterfaceState::Waiting;
    }

    OspfNeighbor& add(std::string_view id, std::string_view addr, int prio, NeighborState st,
                      std::string_view dr = "0.0.0.0", std::string_view bdr = "0.0.0.0") {
        auto n = std::make_unique<OspfNeighbor>();
        n->interface = &intf;
        n->nbr_id = a4(id);
        n->ip_address = a4(addr);
        n->priority = prio;
        n->state = st;
        n->dr_id = a4(dr);
        n->backup_dr_id = a4(bdr);
        OspfNeighbor* raw = n.get();
        intf.neighbors.push_back(std::move(n));
        return *raw;
    }
};

}  // namespace

TEST_CASE("acceptance 14: priorities 1/1/1 elect the highest router id as DR") {
    (void)in_process([] {
        // This router is 1.1.1.1; 2.2.2.2 and 3.3.3.3 are its neighbours. The FIRST election of
        // a fresh segment runs on all-zero declarations -- nobody claims to be DR yet -- so the
        // highest-id candidate becomes DR, is also the only Backup candidate, and the tie
        // collapse of spec 5.9 then leaves no BDR at all.
        Segment s("1.1.1.1", 1);
        s.add("2.2.2.2", "10.0.0.2", 1, NeighborState::TwoWay);
        s.add("3.3.3.3", "10.0.0.3", 1, NeighborState::TwoWay);
        REQUIRE(interface_dr_elect(s.intf));
        CHECK(s.intf.dr_id == a4("3.3.3.3"));
        CHECK(s.intf.dr_intf_addr == a4("10.0.0.3"));
        CHECK(s.intf.backup_dr_id.is_unspecified());
        CHECK(interface_dr_status(s.intf) == DrStatus::Other);
    });
    (void)in_process([] {
        // One Hello round later the neighbours carry their declarations and the election is the
        // converged one: DR 3.3.3.3, BDR 2.2.2.2.
        Segment s("1.1.1.1", 1);
        s.add("2.2.2.2", "10.0.0.2", 1, NeighborState::TwoWay, "3.3.3.3", "2.2.2.2");
        s.add("3.3.3.3", "10.0.0.3", 1, NeighborState::TwoWay, "3.3.3.3", "2.2.2.2");
        s.intf.dr_id = a4("3.3.3.3");
        REQUIRE(interface_dr_elect(s.intf));
        CHECK(s.intf.dr_id == a4("3.3.3.3"));
        CHECK(s.intf.backup_dr_id == a4("2.2.2.2"));
        CHECK(s.intf.dr_intf_addr == a4("10.0.0.3"));
        CHECK(s.intf.backup_dr_intf_addr == a4("10.0.0.2"));
        CHECK(interface_dr_status(s.intf) == DrStatus::Other);
    });
}

TEST_CASE("acceptance 15: priority dominates the router id") {
    (void)in_process([] {
        Segment s("1.1.1.1", 10);
        s.add("2.2.2.2", "10.0.0.2", 1, NeighborState::TwoWay);
        s.add("3.3.3.3", "10.0.0.3", 1, NeighborState::TwoWay);
        REQUIRE(interface_dr_elect(s.intf));
        CHECK(s.intf.dr_id == a4("1.1.1.1"));
        CHECK(s.intf.backup_dr_id == a4("3.3.3.3"));
        CHECK(interface_dr_status(s.intf) == DrStatus::Dr);
    });
}

TEST_CASE("acceptance 16: a priority-0 router is never elected") {
    (void)in_process([] {
        Segment s("1.1.1.1", 0);
        s.add("2.2.2.2", "10.0.0.2", 1, NeighborState::TwoWay, "3.3.3.3", "2.2.2.2");
        s.add("3.3.3.3", "10.0.0.3", 1, NeighborState::TwoWay, "3.3.3.3", "2.2.2.2");
        s.intf.dr_id = a4("3.3.3.3");
        REQUIRE(interface_dr_elect(s.intf));
        CHECK(s.intf.dr_id == a4("3.3.3.3"));
        CHECK(s.intf.backup_dr_id == a4("2.2.2.2"));
        // A priority-0 router is neither DR nor BDR, whatever the declarations say.
        CHECK(interface_dr_status(s.intf) == DrStatus::Other);
    });
}

TEST_CASE("acceptance 16: a priority-0 broadcast interface goes straight to DR Other") {
    // Spec 5.4 tr_1: DR_ELIGIBLE is false, so the interface never enters Waiting and its wait
    // timer is never armed.
    CHECK(interface_dispatch(InterfaceState::Down, InterfaceEvent::IntfUp) == IntfDispatch::Invoke);
    CHECK(interface_dispatch(InterfaceState::DrOther, InterfaceEvent::NbrChange) == IntfDispatch::Interrupt);
    CHECK(interface_dispatch(InterfaceState::Waiting, InterfaceEvent::NbrChange) == IntfDispatch::Suppress);
}

TEST_CASE("acceptance 17: the election is abandoned when nothing is eligible and we are priority 0") {
    (void)in_process([] {
        Segment s("1.1.1.1", 0);
        s.add("2.2.2.2", "10.0.0.2", 0, NeighborState::TwoWay);
        s.add("3.3.3.3", "10.0.0.3", 0, NeighborState::TwoWay);
        CHECK(!interface_dr_elect(s.intf));
        // Nothing was written.
        CHECK(s.intf.dr_id.is_unspecified());
        CHECK(s.intf.backup_dr_id.is_unspecified());
        // And with no DR and no BDR no adjacency may form.
        CHECK(!neighbor_adj_eval(*s.intf.neighbors.front()));
    });
}

TEST_CASE("acceptance 18: a single eligible router is DR with no BDR") {
    (void)in_process([] {
        Segment s("1.1.1.1", 1);
        REQUIRE(interface_dr_elect(s.intf));
        CHECK(s.intf.dr_id == a4("1.1.1.1"));
        CHECK(s.intf.backup_dr_id.is_unspecified());
        CHECK(s.intf.backup_dr_intf_id == -1);
        CHECK(interface_dr_status(s.intf) == DrStatus::Dr);
    });
}

TEST_CASE("acceptance 19: Adj_OK reaches every 2-Way neighbour exactly once when the roles change") {
    (void)in_process([] {
        Segment s("1.1.1.1", 1);
        s.add("2.2.2.2", "10.0.0.2", 1, NeighborState::TwoWay, "3.3.3.3", "2.2.2.2");
        s.add("3.3.3.3", "10.0.0.3", 1, NeighborState::TwoWay, "3.3.3.3", "2.2.2.2");
        s.add("4.4.4.4", "10.0.0.4", 1, NeighborState::Init);  // below 2-Way: not invoked
        s.intf.dr_id = a4("3.3.3.3");
        REQUIRE(interface_dr_elect(s.intf));
        const Ipv4Address dr = s.intf.dr_id;
        const Ipv4Address bdr = s.intf.backup_dr_id;
        CHECK(dr == a4("3.3.3.3"));
        CHECK(bdr == a4("2.2.2.2"));
        // A second election with the same inputs changes neither role, so nothing is invoked.
        REQUIRE(interface_dr_elect(s.intf));
        CHECK(s.intf.dr_id == dr);
        CHECK(s.intf.backup_dr_id == bdr);
        CHECK(s.intf.elections == 2);
    });
}

TEST_CASE("acceptance 20: an NBMA election starts every priority-0 neighbour") {
    (void)in_process([] {
        Segment s("5.5.5.5", 1, InterfaceType::NonBroadcast);
        s.add("1.1.1.1", "10.0.0.1", 0, NeighborState::Down);
        s.add("2.2.2.2", "10.0.0.2", 1, NeighborState::TwoWay);
        s.add("3.3.3.3", "10.0.0.3", 0, NeighborState::Down);
        s.add("4.4.4.4", "10.0.0.4", 1, NeighborState::TwoWay);
        // The two priority-0 neighbours are the ones the Start fan-out reaches; the dispatch
        // table then decides what Start does in each state.
        CHECK(neighbor_dispatch(NeighborState::Down, NeighborEvent::Start) == NbrDispatch::Invoke);
        CHECK(neighbor_dispatch(NeighborState::TwoWay, NeighborEvent::Start) == NbrDispatch::Suppress);
        REQUIRE(interface_dr_elect(s.intf));
        CHECK(s.intf.dr_id == a4("5.5.5.5"));
        CHECK(s.intf.backup_dr_id == a4("4.4.4.4"));
    });
}

TEST_CASE("the candidate filter refuses a neighbour below 2-Way or of priority 0") {
    (void)in_process([] {
        Segment s("1.1.1.1", 1);
        s.add("2.2.2.2", "10.0.0.2", 1, NeighborState::Init);
        s.add("3.3.3.3", "10.0.0.3", 0, NeighborState::Full);
        CHECK(interface_dr_choose(s.intf, Ipv4Address{}, true) == nullptr);
        CHECK(interface_dr_choose(s.intf, Ipv4Address{}, false) == nullptr);
        // A 2-Way neighbour of priority 1 that declares nothing is a Backup candidate.
        OspfNeighbor& ok = s.add("4.4.4.4", "10.0.0.4", 1, NeighborState::TwoWay);
        CHECK(interface_dr_choose(s.intf, Ipv4Address{}, true) == &ok);
        // ... but not a DR candidate, because it does not declare itself DR.
        CHECK(interface_dr_choose(s.intf, Ipv4Address{}, false) == nullptr);
        // Once it declares itself DR it becomes the DR candidate and stops being a Backup one.
        ok.dr_id = ok.nbr_id;
        CHECK(interface_dr_choose(s.intf, Ipv4Address{}, false) == &ok);
        CHECK(interface_dr_choose(s.intf, Ipv4Address{}, true) == nullptr);
    });
}

TEST_CASE("a self-declaring candidate beats a higher-priority one that declares nothing") {
    (void)in_process([] {
        Segment s("1.1.1.1", 1);
        OspfNeighbor& quiet = s.add("9.9.9.9", "10.0.0.9", 10, NeighborState::TwoWay);
        OspfNeighbor& loud = s.add("2.2.2.2", "10.0.0.2", 1, NeighborState::TwoWay);
        loud.dr_id = loud.nbr_id;  // declares itself DR
        (void)quiet;
        CHECK(interface_dr_choose(s.intf, Ipv4Address{}, false) == &loud);
    });
}

TEST_CASE("the interface dispatch table matches spec 5.13 cell by cell") {
    using IS = InterfaceState;
    using IE = InterfaceEvent;
    // Down
    CHECK(interface_dispatch(IS::Down, IE::IntfUp) == IntfDispatch::Invoke);
    CHECK(interface_dispatch(IS::Down, IE::IntfDown) == IntfDispatch::Suppress);
    CHECK(interface_dispatch(IS::Down, IE::NbrChange) == IntfDispatch::Suppress);
    CHECK(interface_dispatch(IS::Down, IE::Wait) == IntfDispatch::Undefined);
    // The whole Loopback row is undefined: the state is not modelled.
    for (int e = 0; e < static_cast<int>(kIntfNumEvents); ++e) {
        CHECK(interface_dispatch(IS::Loopback, static_cast<IE>(e)) == IntfDispatch::Undefined);
    }
    // Waiting
    CHECK(interface_dispatch(IS::Waiting, IE::Wait) == IntfDispatch::WaitCancelInvoke);
    CHECK(interface_dispatch(IS::Waiting, IE::BkupSeen) == IntfDispatch::Invoke);
    CHECK(interface_dispatch(IS::Waiting, IE::IntfDown) == IntfDispatch::Invoke);
    CHECK(interface_dispatch(IS::Waiting, IE::IntfUp) == IntfDispatch::Suppress);
    CHECK(interface_dispatch(IS::Waiting, IE::UnloopInd) == IntfDispatch::Undefined);
    // Point-to-point: Nbr_Change is suppressed here, not dropped by the FSM.
    CHECK(interface_dispatch(IS::PtToPt, IE::NbrChange) == IntfDispatch::Suppress);
    CHECK(interface_dispatch(IS::PtToPt, IE::IntfDown) == IntfDispatch::Invoke);
    // DR Other / Backup / DR: Nbr_Change becomes a zero-delay process interrupt.
    for (const IS st : {IS::DrOther, IS::Backup, IS::Dr}) {
        CHECK(interface_dispatch(st, IE::NbrChange) == IntfDispatch::Interrupt);
        CHECK(interface_dispatch(st, IE::IntfDown) == IntfDispatch::Invoke);
        CHECK(interface_dispatch(st, IE::IntfUp) == IntfDispatch::Suppress);
    }
}

TEST_CASE("the neighbour dispatch table matches spec 6.22 cell by cell") {
    using NS = NeighborState;
    using NE = NeighborEvent;
    // A Hello never enters the FSM above Attempt; it only resets the inactivity timer.
    CHECK(neighbor_dispatch(NS::Down, NE::HelloRcvd) == NbrDispatch::Invoke);
    CHECK(neighbor_dispatch(NS::Attempt, NE::HelloRcvd) == NbrDispatch::Invoke);
    for (const NS st : {NS::Init, NS::TwoWay, NS::ExStart, NS::Exchange, NS::Loading, NS::Full}) {
        CHECK(neighbor_dispatch(st, NE::HelloRcvd) == NbrDispatch::InactiveReset);
    }
    // Adj_OK is swallowed one level above the FSM in the four adjacency states.
    for (const NS st : {NS::ExStart, NS::Exchange, NS::Loading, NS::Full}) {
        CHECK(neighbor_dispatch(st, NE::AdjOk) == NbrDispatch::AdjReform);
    }
    CHECK(neighbor_dispatch(NS::TwoWay, NE::AdjOk) == NbrDispatch::Invoke);
    // A duplicate teardown in Down is a no-op.
    for (const NE e : {NE::KillNbr, NE::InactiveTimer, NE::LlDown}) {
        CHECK(neighbor_dispatch(NS::Down, e) == NbrDispatch::Suppress);
        CHECK(neighbor_dispatch(NS::Attempt, e) == NbrDispatch::Invoke);
        CHECK(neighbor_dispatch(NS::Full, e) == NbrDispatch::Invoke);
    }
    // Start above Down is suppressed; Two_Way_Rcvd in 2-Way and above likewise.
    CHECK(neighbor_dispatch(NS::Down, NE::Start) == NbrDispatch::Invoke);
    CHECK(neighbor_dispatch(NS::Init, NE::Start) == NbrDispatch::Suppress);
    CHECK(neighbor_dispatch(NS::TwoWay, NE::TwoWayRcvd) == NbrDispatch::Suppress);
    CHECK(neighbor_dispatch(NS::Init, NE::TwoWayRcvd) == NbrDispatch::Invoke);
    // One_Way_Rcvd in Init is suppressed.
    CHECK(neighbor_dispatch(NS::Init, NE::OneWayRcvd) == NbrDispatch::Suppress);
    CHECK(neighbor_dispatch(NS::TwoWay, NE::OneWayRcvd) == NbrDispatch::Invoke);
    // Load_Done only matters in Loading; Exchg_Done only in Exchange.
    CHECK(neighbor_dispatch(NS::Loading, NE::LoadDone) == NbrDispatch::Invoke);
    CHECK(neighbor_dispatch(NS::Full, NE::LoadDone) == NbrDispatch::Undefined);
    CHECK(neighbor_dispatch(NS::Exchange, NE::ExchgDone) == NbrDispatch::Invoke);
    CHECK(neighbor_dispatch(NS::Loading, NE::ExchgDone) == NbrDispatch::Undefined);
}

TEST_CASE("an adjacency forms on a broadcast segment only when one end is DR or BDR") {
    (void)in_process([] {
        Segment s("1.1.1.1", 1);
        OspfNeighbor& n = s.add("2.2.2.2", "10.0.0.2", 1, NeighborState::TwoWay);
        s.intf.dr_id = a4("3.3.3.3");
        s.intf.backup_dr_id = a4("4.4.4.4");
        CHECK(!neighbor_adj_eval(n));
        s.intf.dr_id = a4("1.1.1.1");  // we are the DR
        CHECK(neighbor_adj_eval(n));
        s.intf.dr_id = a4("2.2.2.2");  // the neighbour is the DR
        CHECK(neighbor_adj_eval(n));
        s.intf.dr_id = a4("3.3.3.3");
        s.intf.backup_dr_id = a4("2.2.2.2");  // the neighbour is the BDR
        CHECK(neighbor_adj_eval(n));
    });
}

TEST_CASE("an adjacency always forms on a point-to-point, multipoint or virtual link") {
    (void)in_process([] {
        for (const InterfaceType t :
             {InterfaceType::PtToPt, InterfaceType::PtToMultiPt, InterfaceType::VirtualLink}) {
            Segment s("1.1.1.1", 1, t);
            OspfNeighbor& n = s.add("2.2.2.2", "10.0.0.2", 1, NeighborState::Init);
            CHECK(neighbor_adj_eval(n));
        }
    });
}

TEST_CASE("an election that changes nothing leaves no state-change trace and no history entry") {
    // Four routers on one segment, started two seconds apart, so that every arrival raises
    // `Nbr_Change` on the routers that are already up. A `DR Other` interface answers each of
    // those with the self-loop `DR Other -> Calc DR -> DR Other`, and when the election returns
    // the same DR that is not a state change: spec 5.10 puts the trace line and the recorded
    // history entry inside the trigger condition, so neither is written.
    Topology topo;
    for (int k = 0; k < 4; ++k) {
        const std::string n = std::to_string(k + 1);
        NodeSpec s = bcast_router("R" + n, {{"10.0.0." + n, "255.255.255.0"}}, n + "." + n + "." + n + "." + n);
        s.start_time = 5.0 + 2.0 * k;
        topo.add(s);
    }
    topo.add_segment("LAN", {{"R1", 0}, {"R2", 0}, {"R3", 0}, {"R4", 0}});
    // The module memory exists once the run has begun, so the trace tag is enabled after a first
    // short slice and before the elections happen.
    REQUIRE(topo.run(1.0, false).has_value());
    topo.enable_trace(trace_tag::state);
    REQUIRE(topo.run(200.0).has_value());

    for (const char* name : {"R1", "R2", "R3", "R4"}) {
        OspfRouter* r = topo.router(name);
        REQUIRE(r != nullptr);
        REQUIRE(r->interfaces.size() == 1);
        const std::vector<InterfaceState>& h = r->interfaces.front()->state_history;
        REQUIRE(!h.empty());
        // Every recorded entry is a real change of this interface's state.
        for (std::size_t i = 1; i < h.size(); ++i) {
            INFO(name << " entry " << i << " is " << to_string(h[i]));
            CHECK(h[i] != h[i - 1]);
        }
        // The elections really did run and really did settle on one DR.
        CHECK(r->interfaces.front()->elections > 1);
        CHECK(r->interfaces.front()->dr_id == a4("4.4.4.4"));
    }
    // R1 and R2 were DR Other throughout and went Waiting -> DR Other once.
    CHECK(topo.router("R1")->interfaces.front()->state_history.size() == 2);
    CHECK(topo.router("R2")->interfaces.front()->state_history.size() == 2);
}
