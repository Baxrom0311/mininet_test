// Attributes, the FSM tables, the logs, the statistics and the simulation-efficiency guard
// (spec-isis.md sections 3.2, 4, 5, 6, 16, 18, 20; acceptance tests T-28, T-29, T-33).
#include <algorithm>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "isisnet.hpp"

using namespace netlab::isis;
using namespace netlab::isis::testing;

namespace {

// Everything a run of the T-4 LAN produced that a reference capture would show: the PDU trace
// and the route table of every router.
std::string digest(IsisNet& t, const std::vector<const char*>& names) {
    std::ostringstream out;
    for (const char* name : names) {
        out << "[" << name << "]\n";
        for (const PduTraceEntry& e : t.trace(name)) {
            out << (e.sent ? "tx " : "rx ") << e.time.ps() << ' ' << to_string(e.type) << " if" << e.iface << ' '
                << e.bits << " seq" << e.sequence_num << '\n';
        }
        const System* sys = t.system(name);
        if (sys == nullptr) continue;
        for (const auto& r : sys->rte_table.entries) {
            out << "route " << r->dest.to_string() << ' ' << static_cast<int>(r->rte_type) << ' ' << r->cost;
            for (const RteNextHop& h : r->next_hops) out << " via " << h.address.to_string() << '/' << h.intf_index;
            out << '\n';
        }
        for (const Level l : {Level::L1, Level::L2}) {
            const AreaLspDb* db = lsp_dbase_find(*sys, l);
            if (db == nullptr) continue;
            for (const auto& lsp : db->lsps) {
                out << "lsp " << to_string(l) << ' ' << lsp->lsp_id.hex() << " seq" << lsp->sequence_num << " bits"
                    << lsp->lsp_bit_fields << " len" << lsp->pdu_len << '\n';
            }
        }
    }
    return out.str();
}

// The LAN of T-4, with a hook that can change one process attribute of every router.
std::string run_lan(const std::function<void(RouterSpec&)>& tweak = {}) {
    static std::unique_ptr<IsisNet> keep;
    keep = std::make_unique<IsisNet>();
    IsisNet& t = *keep;
    const char* ids[] = {"1111.1111.1111", "2222.2222.2222", "3333.3333.3333"};
    const char* addrs[] = {"10.0.0.1", "10.0.0.2", "10.0.0.3"};
    const char* names[] = {"A", "B", "C"};
    for (int i = 0; i < 3; ++i) {
        RouterSpec r = router(ids[i], {bcast(addrs[i])}, Level::L1);
        if (tweak) tweak(r);
        t.add(names[i], r);
    }
    t.lan({{"A", 0}, {"B", 0}, {"C", 0}});
    (void)t.run(sec(40.0));
    return digest(t, {"A", "B", "C"});
}

}  // namespace

TEST_CASE("the three FSM tables have exactly the states and transitions the spec lists") {
    SECTION("the root process (spec 4)") {
        const auto& def = Isis::table();
        REQUIRE(def.states.size() == 6);
        CHECK(def.states[0].name == "Init");
        CHECK(def.states[1].name == "Wait");
        CHECK(def.states[2].name == "Idle");
        CHECK(def.states[3].name == "import_rte_table");
        CHECK(def.states[4].name == "NET_check");
        CHECK(def.states[5].name == "Stop");
        CHECK(def.states[4].forced);  // NET_check is the only forced state
        for (const std::size_t i : {0u, 1u, 2u, 3u, 5u}) CHECK(!def.states[i].forced);
        // The six transitions out of Idle are self loops, one per condition.
        std::size_t idle = 0;
        for (const auto& tr : def.transitions) {
            if (tr.from != "Idle") continue;
            CHECK(tr.to == "Idle");
            ++idle;
        }
        CHECK(idle == 6);
    }
    SECTION("the interface FSM (spec 5)") {
        const auto& def = IsisInterfaceFsm::table();
        REQUIRE(def.states.size() == 7);
        CHECK(def.states[0].name == "Init");
        CHECK(def.states[1].name == "Down");
        CHECK(def.states[2].name == "Waiting");
        CHECK(def.states[3].name == "Calc DIS");
        CHECK(def.states[4].name == "Point-to-Point");
        CHECK(def.states[5].name == "DIS");
        CHECK(def.states[6].name == "DIS-Other");
        CHECK(def.states[0].forced);
        CHECK(def.states[3].forced);
        CHECK(!def.states[5].forced);
        // Only `Down` and `Waiting` have a default transition; the other four would be a
        // missing-transition error (spec 5).
        std::size_t defaults = 0;
        for (const auto& tr : def.transitions) {
            if (tr.condition != "default") continue;
            CHECK((tr.from == "Down" || tr.from == "Waiting"));
            ++defaults;
        }
        CHECK(defaults == 2);
        // Every INTERFACE_DOWN arc carries the same action.
        for (const auto& tr : def.transitions) {
            if (tr.condition != "INTERFACE_DOWN") continue;
            CHECK(tr.to == "Down");
            CHECK(tr.executive == "fsm_down");
        }
    }
    SECTION("the neighbour FSM (spec 6)") {
        const auto& def = IsisNeighborFsm::table();
        REQUIRE(def.states.size() == 4);
        CHECK(def.states[0].name == "Init");
        CHECK(def.states[1].name == "Down");
        CHECK(def.states[2].name == "Initializing");
        CHECK(def.states[3].name == "Up");
        CHECK(def.states[0].forced);
        // Nothing leaves `Down`: it is only ever entered to die.
        for (const auto& tr : def.transitions) CHECK(tr.from != "Down");
        // And neither `Initializing` nor `Up` has a default transition.
        for (const auto& tr : def.transitions) CHECK(tr.condition != "default");
    }
}

TEST_CASE("the attribute tree round-trips into the system") {
    IsisNet t;
    IfaceSpec f = bcast("10.0.0.1");
    f.priority_l1 = 100;
    f.metric_l1 = 42;
    f.hello_l1 = 4.0;
    f.multiplier_l1 = 5;
    f.csnp_l1 = 7.0;
    f.retransmit = 3.0;
    RouterSpec a = router("1111.1111.1111", {f}, Level::L1L2, "49.0001");
    a.extra_nets.push_back("49.0002.1111.1111.1111.00");
    a.metric_style_l1 = kMetricStyleNarrow;
    a.admin_weight = 90;
    a.spf_min_interval = 2.5;
    t.add("A", a);
    REQUIRE(t.run(sec(11.0)));
    const System* sys = t.system("A");
    REQUIRE(sys != nullptr);
    CHECK(sys->areas.size() == 2);
    CHECK(sys->system_type == Level::L1L2);
    CHECK(!sys->wide_metrics(Level::L1));
    CHECK(sys->wide_metrics(Level::L2));
    CHECK(sys->rte_table.admin_weight == 90);
    CHECK_THAT(sys->control(Level::L1).rt_calc_time[0], Catch::Matchers::WithinAbs(2.5, 1e-12));
    const IntfFsm* fsm = sys->interface(0)->fsm_of(Level::L1);
    REQUIRE(fsm != nullptr);
    CHECK(fsm->priority == 100);
    CHECK(fsm->metric == 42);  // 42 <= 63, so Narrow does not clamp it
    CHECK(fsm->hello_multiplier == 5);
    CHECK_THAT(fsm->lan_iih_interval, Catch::Matchers::WithinAbs(4.0, 1e-12));
    CHECK_THAT(fsm->wait_interval, Catch::Matchers::WithinAbs(6.0, 1e-12));
    CHECK_THAT(fsm->lan_dis_iih_interval, Catch::Matchers::WithinAbs(0.8, 1e-12));
    CHECK_THAT(fsm->csnp_interval, Catch::Matchers::WithinAbs(7.0, 1e-12));
    CHECK_THAT(fsm->retrans_interval, Catch::Matchers::WithinAbs(3.0, 1e-12));
    CHECK(t.errors().empty());
}

TEST_CASE("the NET rules of spec 3.2 decide whether IS-IS runs at all") {
    SECTION("no NET at all is a configuration error and IS-IS never starts") {
        IsisNet t;
        RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1")}, Level::L1);
        a.system_id.clear();  // no NET row is written at all
        t.add("A", a);
        REQUIRE(t.run(sec(20.0)));
        CHECK(!t.system("A")->isis_active);
        CHECK(t.system("A")->log.count(LogKind::NoNetConfigured) == 1);
        CHECK(t.counters("A").pdus_sent == 0);
        CHECK(t.errors().empty());
    }
    SECTION("an unparsable NET is logged and that row is ignored, but IS-IS still runs") {
        IsisNet t;
        RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1")}, Level::L1);
        a.extra_nets.push_back("49.0001.1111.1111.1111.01");  // the selector is not 00
        t.add("A", a);
        REQUIRE(t.run(sec(20.0)));
        CHECK(t.system("A")->log.count(LogKind::InvalidNet) == 1);
        // One valid NET is enough to run: only zero rows, or no valid row at all, stop IS-IS.
        CHECK(t.system("A")->isis_active);
        CHECK(t.system("A")->areas.size() == 1);
        CHECK(t.errors().empty());
    }
    SECTION("no valid NET at all leaves IS-IS dead on the node") {
        IsisNet t;
        RouterSpec a = router("", {p2p("10.0.0.1")}, Level::L1);
        a.extra_nets = {"49.0001.1111.1111.1111.01", "nonsense"};
        t.add("A", a);
        REQUIRE(t.run(sec(20.0)));
        CHECK(t.system("A")->log.count(LogKind::InvalidNet) == 2);
        CHECK(t.system("A")->log.count(LogKind::NoNetConfigured) == 1);
        CHECK(!t.system("A")->isis_active);
        CHECK(t.errors().empty());
    }
    SECTION("more NETs than Maximum Area Addresses is a warning and the first three are used") {
        IsisNet t;
        RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1")}, Level::L1);
        a.extra_nets = {"49.0002.1111.1111.1111.00", "49.0003.1111.1111.1111.00",
                        "49.0004.1111.1111.1111.00"};
        t.add("A", a);
        REQUIRE(t.run(sec(20.0)));
        CHECK(t.system("A")->log.count(LogKind::TooManyNets) == 1);
        CHECK(t.system("A")->areas.size() == 3);
        CHECK(t.system("A")->isis_active);  // a warning, so IS-IS runs
        CHECK(t.errors().empty());
    }
    SECTION("two NETs with different system ids: the first id wins and the other row is dropped") {
        IsisNet t;
        RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1")}, Level::L1);
        a.extra_nets.push_back("49.0002.2222.2222.2222.00");
        t.add("A", a);
        REQUIRE(t.run(sec(20.0)));
        CHECK(t.system("A")->log.count(LogKind::NetsWithDifferentSystemId) == 1);
        CHECK(t.system("A")->system_id.hex() == "111111111111");
        CHECK(t.system("A")->isis_active);
        // The rejected row's area is not added either.
        REQUIRE(t.system("A")->areas.size() == 1);
        CHECK(t.system("A")->areas.front().hex() == "490001");
        CHECK(t.errors().empty());
    }
    SECTION("an unset row is skipped silently") {
        IsisNet t;
        RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1")}, Level::L1);
        a.extra_nets.push_back("Specify...");
        t.add("A", a);
        REQUIRE(t.run(sec(20.0)));
        CHECK(t.system("A")->log.entries().empty());
        CHECK(t.system("A")->isis_active);
    }
}

TEST_CASE("T-28: the attributes the simulation does not read change nothing") {
    const std::string baseline = run_lan();
    REQUIRE(!baseline.empty());
    SECTION("Overload Bit") {
        CHECK(run_lan([](RouterSpec& r) { r.overload_bit = "Enabled"; }) == baseline);
    }
    SECTION("the area and domain passwords") {
        CHECK(run_lan([](RouterSpec& r) {
                  r.area_password = "secret";
                  r.domain_password = "secret";
              }) == baseline);
    }
    SECTION("Hello Padding") {
        CHECK(run_lan([](RouterSpec& r) { r.hello_padding = false; }) == baseline);
    }
    SECTION("Sticky DR") {
        CHECK(run_lan([](RouterSpec& r) { r.sticky_dr = true; }) == baseline);
    }
    SECTION("Max Lifetime, Refresh Interval, Zero Age Lifetime and Max Size") {
        CHECK(run_lan([](RouterSpec& r) {
                  r.max_lifetime = 60;
                  r.refresh_interval = 30;
                  r.zero_age_lifetime = 5;
                  r.max_size = 512;
              }) == baseline);
    }
    SECTION("Min Generation Interval, which is parsed and then never used") {
        CHECK(run_lan([](RouterSpec& r) { r.min_generation_interval = 60; }) == baseline);
    }
    SECTION("Multipath Routes Threshold") {
        CHECK(run_lan([](RouterSpec& r) { r.multipath_threshold = 1; }) == baseline);
    }
    SECTION("Mesh Group, LSP Interval and the throttle") {
        CHECK(run_lan([](RouterSpec& r) {
                  r.mesh_group = "Blocked";
                  r.lsp_interval = 1;
                  r.retransmit_throttle = 1;
              }) == baseline);
    }
    SECTION("Partition Handling, Adjacency Check, ISPF and Routes Propagation") {
        CHECK(run_lan([](RouterSpec& r) {
                  r.partition_handling = "Repair Partitioned Areas";
                  r.adjacency_check = false;
                  r.ispf = true;
                  r.routes_propagation = "Level 2 to 1";
              }) == baseline);
    }
}

TEST_CASE("T-28: the LSP bit field is 1, 10 or 11 by system type") {
    const auto bits_of = [](Level system_type) {
        IsisNet t;
        t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1L2)}, system_type));
        t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1L2)}, system_type));
        t.connect("A", 0, "B", 0);
        (void)t.run(sec(12.0));
        const Level level = system_type == Level::L2 ? Level::L2 : Level::L1;
        const Pdu* lsp = t.lsp("A", level, Id::lsp_id(sysid("111111111111"), 0, 0));
        return lsp == nullptr ? 0 : lsp->lsp_bit_fields;
    };
    CHECK(bits_of(Level::L1) == 1);
    CHECK(bits_of(Level::L2) == 10);
    CHECK(bits_of(Level::L1L2) == 11);
}

TEST_CASE("T-29: the traffic statistics have no samples unless they are switched on") {
    SECTION("the default run writes none, which is what a reference capture shows") {
        IsisNet t;
        t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1));
        t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
        t.connect("A", 0, "B", 0);
        REQUIRE(t.run(sec(40.0)));
        CHECK(t.stat("A", stat_name::traffic_sent).empty());
        CHECK(t.stat("A", stat_name::traffic_received).empty());
        CHECK(t.stat("A", stat_name::proc_traffic_sent).empty());
        CHECK(t.stat("A", stat_name::proc_traffic_received).empty());
        // The statistics are registered even so, so they appear in the results with no samples.
        CHECK(t.counters("A").pdus_sent > 0);
    }
    SECTION("switched on, the sent bits are exactly the sizes of the PDUs on the wire") {
        IsisNet t;
        RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1);
        a.write_traffic_stats = true;
        t.add("A", a);
        t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
        t.connect("A", 0, "B", 0);
        REQUIRE(t.run(sec(40.0)));
        std::uint64_t traced = 0;
        for (const PduTraceEntry& e : t.trace("A")) {
            if (e.sent) traced += e.bits;
        }
        double written = 0;
        for (const auto& sample : t.stat("A", stat_name::traffic_sent)) written += sample.value;
        CHECK(written == static_cast<double>(traced));
        CHECK(t.system("A")->stats.bits_sent == traced);
        // The same values go to the `ISIS Process` variant.
        double proc = 0;
        for (const auto& sample : t.stat("A", stat_name::proc_traffic_sent)) proc += sample.value;
        CHECK(proc == written);
        // And to the network-wide total, which the process model declares under the same name in
        // global scope (sim/docs/spec-isis.md 18.1). Only A writes traffic here, so the global
        // series carries exactly A's bits.
        double global = 0;
        for (const auto& sample : t.global(stat_name::traffic_sent)) global += sample.value;
        CHECK(global == written);
    }
    SECTION("the network-wide total is the sum over every router that writes") {
        IsisNet t;
        RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1);
        RouterSpec b = router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1);
        a.write_traffic_stats = true;
        b.write_traffic_stats = true;
        t.add("A", a);
        t.add("B", b);
        t.connect("A", 0, "B", 0);
        REQUIRE(t.run(sec(40.0)));
        double per_router = 0;
        for (const char* who : {"A", "B"})
            for (const auto& sample : t.stat(who, stat_name::traffic_sent)) per_router += sample.value;
        double global = 0;
        for (const auto& sample : t.global(stat_name::traffic_sent)) global += sample.value;
        CHECK(per_router > 0);
        CHECK(global == per_router);
    }
}

TEST_CASE("T-29: the convergence statistics are a square wave plus a duration sample") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1));
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(40.0)));
    const auto activity = t.stat("A", stat_name::router_convergence_activity);
    REQUIRE(activity.size() >= 2);
    CHECK(activity.front().value == 1.0);
    CHECK(activity.back().value == 0.0);
    // The wave goes up at the first LSP install and down after the last route calculation.
    CHECK(secs(activity.front().time) >= 10.0);
    CHECK(secs(activity.back().time) <= 20.0);
    const auto duration = t.stat("A", stat_name::router_convergence_duration);
    REQUIRE(!duration.empty());
    CHECK(duration.front().value >= 0.0);
    CHECK(t.system("A")->stats.cycles_closed >= 1);
    CHECK(t.errors().empty());
}

TEST_CASE("T-33: the simulation-efficiency guard stops the periodic timers before the stop time") {
    SECTION("on a point-to-point link the chains run 10, 20, ... 90 and stop") {
        IsisNet t;
        t.net().set_sim_attr("Isis_Sim_Efficiency", netlab::process::AttrValue{std::int64_t{1}});
        t.net().set_sim_attr("Isis_Stop_Time", netlab::process::AttrValue{100.0});
        t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1));
        t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
        t.connect("A", 0, "B", 0);
        REQUIRE(t.run(sec(120.0)));
        CHECK(t.system("A")->sim.sim_efficiency);
        CHECK(t.system("A")->sim.stop_time == 100.0);
        // The last ISH and the last point-to-point IIH go out at 80.000, not at 90.000: the
        // check gates the send as well as the re-arming, so the chain stops one interval before
        // the stop time (correction 24.13).
        const auto ishs = t.sent_times("A", PduType::P2PIsh);
        REQUIRE(!ishs.empty());
        CHECK_THAT(ishs.back(), Catch::Matchers::WithinAbs(80.0, 1e-9));
        const auto iihs = t.sent_times("A", PduType::P2PIih);
        REQUIRE(!iihs.empty());
        CHECK_THAT(iihs.back(), Catch::Matchers::WithinAbs(80.0, 1e-9));
        // The CSNP chain started at 10.000 with the first adjacency, so it stops the same way.
        const auto csnps = t.sent_times("A", PduType::L1Csnp);
        REQUIRE(!csnps.empty());
        CHECK_THAT(csnps.back(), Catch::Matchers::WithinAbs(80.0, 1e-9));
        // The PSNP tick has no guard at all, so it is still armed at the end of the run.
        CHECK(netlab::process::kp::op_ev_valid(t.fsm("A", 0, Level::L1)->psnp_timer));
        CHECK(t.errors().empty());
    }
    SECTION("on a LAN the chain is re-armed by the election, so the phase is 25 + k x 10") {
        IsisNet t;
        t.net().set_sim_attr("Isis_Sim_Efficiency", netlab::process::AttrValue{std::int64_t{1}});
        t.net().set_sim_attr("Isis_Stop_Time", netlab::process::AttrValue{100.0});
        t.add("A", router("1111.1111.1111", {bcast("10.0.0.1")}, Level::L1));
        t.add("B", router("2222.2222.2222", {bcast("10.0.0.2")}, Level::L1));
        t.lan({{"A", 0}, {"B", 0}});
        REQUIRE(t.run(sec(120.0)));
        // T-33 predicts a last IIH at 90.000, which is right for neither circuit type.
        // Entering DIS or DIS-Other cancels and re-arms the LAN IIH timer (spec 5.6), so the
        // DIS-Other router's chain is 10, 20, 25, 35, ... 85, and the check -- which gates the
        // send too -- stops it there, because at 95.000 `now + 10` is past the stop time.
        // sim/docs/spec-isis.md records both corrections.
        CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::DisOther);
        const auto iihs = t.sent_times("A", PduType::L1LanIih);
        REQUIRE(!iihs.empty());
        CHECK_THAT(iihs.back(), Catch::Matchers::WithinAbs(85.0, 1e-9));
        // Whatever the phase, no PDU goes out at or after the stop time.
        for (const double at : iihs) CHECK(at < 100.0);
        for (const double at : t.sent_times("A", PduType::L1Csnp)) CHECK(at < 100.0);
        CHECK(netlab::process::kp::op_ev_valid(t.fsm("A", 0, Level::L1)->psnp_timer));
        CHECK(t.errors().empty());
    }
}

TEST_CASE("the log limits of spec 16.3 cap the entries per category") {
    IsisNet t;
    t.net().set_sim_attr("ISISC_CONF_LOG_LIMIT", netlab::process::AttrValue{std::int64_t{2}});
    t.net().set_sim_attr("ISISC_RESULTS_LOG_LIMIT", netlab::process::AttrValue{std::int64_t{99}});
    RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1")}, Level::L1);
    // Five NET rows, four of which fail to parse. `Maximum Area Addresses` is 3, so only the
    // first three rows are read at all: that is one `too many NETs` warning plus two
    // `invalid NET` errors, three configuration entries in all, of which the limit of two keeps
    // two and suppresses one.
    a.extra_nets = {"49.0001.1111.1111.1111.01", "49.0001.1111.1111.1111.02",
                    "49.0001.1111.1111.1111.03", "49.0001.1111.1111.1111.04"};
    t.add("A", a);
    REQUIRE(t.run(sec(12.0)));
    CHECK(t.system("A")->sim.conf_log_limit == 2);
    // The results limit takes the CONFIGURATION limit's value whenever its own attribute is
    // present, which is the copy-paste defect of spec 16.3.
    CHECK(t.system("A")->sim.results_log_limit == 2);
    CHECK(t.system("A")->log.entries().size() == 2);
    CHECK(t.system("A")->log.count(LogKind::TooManyNets) == 1);
    CHECK(t.system("A")->log.count(LogKind::InvalidNet) == 1);
    CHECK(t.system("A")->log.suppressed() == 1);
    // And the node still runs, on the one valid NET.
    CHECK(t.system("A")->isis_active);
    CHECK(t.errors().empty());
}

TEST_CASE("the packet-discard limit counts every suppressed discard, formatted or not") {
    // `isisnl_discard_packet` tests the limit before building its ~200-character message, which
    // is the only writer with a per-packet caller. The accounting must be exactly what it was
    // when the message was always built and then thrown away: `entries()` keeps the limit, and
    // `suppressed()` counts every discard past it.
    IsisNet t;
    t.net().set_sim_attr("ISISC_CONF_LOG_LIMIT", netlab::process::AttrValue{std::int64_t{3}});
    t.net().set_sim_attr("ISISC_RESULTS_LOG_LIMIT", netlab::process::AttrValue{std::int64_t{3}});
    RouterSpec a = router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}, Level::L1);
    a.node_up = false;  // IS-IS never starts, so every PDU B sends arrives on a Down interface
    t.add("A", a);
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(200.0)));
    CHECK(t.system("A")->sim.results_log_limit == 3);
    // Three kept of each category, and far more than three discards happened: B sends an ISH
    // every 10 s for the whole run.
    CHECK(t.system("A")->log.count(LogKind::DiscardPacket) == 3);
    CHECK(t.counters("B").ish_sent > 10);
    CHECK(t.system("A")->log.suppressed() > 10);
    CHECK(t.errors().empty());
}

TEST_CASE("T-40: a Retransmit Interval beyond the tick counter's reach is clamped") {
    // `psnp_timer_set` counts one tick a second and compares the count against the interval, so
    // an interval the counter can never reach disables LSP retransmission for the whole run --
    // and the signed 16-bit counter the model keeps overflowed on the way there, which is
    // undefined behaviour (spec 5.8, 24.21).
    IsisNet t;
    IfaceSpec f = p2p("10.0.0.1", "255.255.255.252", Level::L1);
    f.retransmit = 1e9;
    t.add("A", router("1111.1111.1111", {f}, Level::L1));
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}, Level::L1));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(40.0)));
    const Interface* intf = t.system("A")->interface(0);
    REQUIRE(intf != nullptr);
    CHECK(intf->retrans_interval == kMaxRetransmitInterval);
    const IntfFsm* fsm = t.fsm("A", 0, Level::L1);
    REQUIRE(fsm != nullptr);
    // Thirty ticks have been counted, with no overflow and no reset.
    CHECK(fsm->retrans_count > 0);
    CHECK(fsm->retrans_count < static_cast<std::uint32_t>(kMaxRetransmitInterval));
    CHECK(t.errors().empty());
}

// ---- the published attribute interface (spec 16) -----------------------------------------------

namespace {

const netlab::process::AttrDef* find_attr(const netlab::process::FsmDef& d, std::string_view name) {
    for (const netlab::process::AttrDef& a : d.attributes)
        if (a.name == name) return &a;
    return nullptr;
}
std::int64_t attr_i(const netlab::process::AttrDef& a) { return std::get<std::int64_t>(a.default_value); }
double attr_d(const netlab::process::AttrDef& a) { return std::get<double>(a.default_value); }
const std::string& attr_s(const netlab::process::AttrDef& a) { return std::get<std::string>(a.default_value); }

}  // namespace

TEST_CASE("the isis model publishes its attribute interface and the two children publish none") {
    const netlab::process::FsmDef& root = Isis::table();
    REQUIRE_FALSE(root.attributes.empty());
    // The two children carry no attribute of their own, exactly as their `.pr.m` files do not.
    CHECK(IsisInterfaceFsm::table().attributes.empty());
    CHECK(IsisNeighborFsm::table().attributes.empty());

    std::vector<std::string> names;
    for (const netlab::process::AttrDef& a : root.attributes) names.push_back(a.name);
    std::sort(names.begin(), names.end());
    CHECK(std::adjacent_find(names.begin(), names.end()) == names.end());
    for (const netlab::process::AttrDef& a : root.attributes) CHECK_FALSE(a.doc.empty());

    // The defaults `read_config` falls back to (spec 16.1), level by level where the tree is.
    CHECK(attr_s(*find_attr(root, "System Type")) == "Level-1-2");
    CHECK(attr_i(*find_attr(root, "Administrative Weight")) == kDefaultAdminWeight);
    CHECK(attr_i(*find_attr(root, "System ID Length")) == static_cast<std::int64_t>(kDefaultSystemIdLen));
    CHECK(attr_i(*find_attr(root, "Maximum Area Addresses")) == static_cast<std::int64_t>(kDefaultMaxAreaAddrs));
    CHECK(attr_s(*find_attr(root, "Circuit Type")) == "Level-1-2");
    CHECK(attr_s(*find_attr(root, "Interface Type")) == "Point-to-Point");
    CHECK(attr_d(*find_attr(root, "Timers.Retransmit Interval")) == kDefaultRetransmitInterval);
    for (std::size_t k = 1; k <= kIntfLevelMax; ++k) {
        const std::string sfx = ".Level-" + std::to_string(k);
        INFO("level " << k);
        REQUIRE(find_attr(root, "Priority" + sfx) != nullptr);
        CHECK(attr_i(*find_attr(root, "Priority" + sfx)) == kDefaultPriority);
        CHECK(attr_i(*find_attr(root, "Metrics" + sfx)) == kDefaultMetric);
        CHECK(attr_d(*find_attr(root, "Timers.Hello Interval" + sfx)) == kDefaultHelloInterval);
        CHECK(attr_d(*find_attr(root, "Timers.CSNP Interval" + sfx)) == kDefaultCsnpInterval);
        CHECK(attr_i(*find_attr(root, "Timers.Hello Multiplier" + sfx)) ==
              static_cast<std::int64_t>(kDefaultHelloMultiplier));
        CHECK(attr_s(*find_attr(root, "Metric Style" + sfx)) == "Wide");
        CHECK(attr_d(*find_attr(root, "SPF Calculation Parameters.Minimum Interval" + sfx)) ==
              kDefaultSpfMinInterval);
    }
    // The six simulation attributes of 16.3 and this port's own two (18.3).
    CHECK(attr_i(*find_attr(root, "Isis_Sim_Efficiency")) == 0);
    CHECK(attr_i(*find_attr(root, "ISISC_CONF_LOG_LIMIT")) == kLogLimitDefault);
    CHECK(attr_i(*find_attr(root, "ISISC_LOW_LEV_LOG_LIMIT")) == kLogLimitDefault);
    CHECK(attr_i(*find_attr(root, "write isis traffic stats")) == 0);
    CHECK(attr_i(*find_attr(root, "isis record history")) == 0);
}

TEST_CASE("seeding the declared defaults onto an isis module leaves the configuration unchanged") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1")}, Level::L1L2, "49.0001"));
    for (const netlab::process::AttrDef& a : Isis::table().attributes) {
        INFO("attribute " << a.name);
        CHECK(t.net().attr_exists(t.router("A").isis, a.name));
    }
    REQUIRE(t.run(sec(11.0)));
    const System* sys = t.system("A");
    REQUIRE(sys != nullptr);
    CHECK(sys->rte_table.admin_weight == kDefaultAdminWeight);
    CHECK(sys->system_type == Level::L1L2);
    CHECK(t.errors().empty());
}
