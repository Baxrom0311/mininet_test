// The two process models in a real network: the FSM tables, the attribute tree, neighbour
// discovery over IP, and the statistics (sim/docs/spec-eigrp.md sections 3, 4, 6, 15, 16, 17;
// acceptance tests 21.6, 21.7, 21.9, 21.33, 21.39).
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <variant>
#include <vector>

#include "eigrpnet.hpp"

using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

TEST_CASE("the FSM tables are the ones the spec describes", "[eigrp][process]") {
    const netlab::process::FsmDef& root = Eigrp::table();
    REQUIRE(root.model == "eigrp");
    REQUIRE(root.states.size() == 4);
    for (const netlab::process::StateDef& s : root.states) REQUIRE_FALSE(s.forced);
    REQUIRE(root.initial == "INIT");
    // WAIT has three conditions and no default transition (spec 3).
    std::size_t wait_trans = 0;
    bool wait_default = false;
    for (const netlab::process::TransitionDef& t : root.transitions) {
        if (t.from != "WAIT") continue;
        ++wait_trans;
        if (t.condition == "default") wait_default = true;
    }
    REQUIRE(wait_trans == 3);
    REQUIRE_FALSE(wait_default);

    const netlab::process::FsmDef& as = EigrpAs::table();
    REQUIRE(as.model == "eigrp_as");
    REQUIRE(as.states.size() == 2);
    REQUIRE(as.initial == "INIT");
    // INIT has three conditions and no default (spec 4).
    std::size_t init_trans = 0;
    for (const netlab::process::TransitionDef& t : as.transitions) {
        if (t.from == "INIT") ++init_trans;
    }
    REQUIRE(init_trans == 3);
    // The eleven WAIT transitions of spec 4.2, plus the two optional timers and the default.
    std::vector<std::string> wait;
    for (const netlab::process::TransitionDef& t : as.transitions) {
        if (t.from == "WAIT") wait.push_back(t.condition);
    }
    REQUIRE(wait == std::vector<std::string>{"EXT_ROUTE", "NODE_FAIL", "NODE_REC", "LINK_FAIL_REC",
                                             "REPLY_RECEIVED", "QUERY_RECEIVED", "HELLO_RECEIVED",
                                             "SEND_HELLO", "HOLD_TIMEOUT", "UPDATE_RECEIVED",
                                             "SIA_TIMEOUT", "RTP_TIMEOUT", "default"});
}

TEST_CASE("the attribute tree round-trips", "[eigrp][process][config]") {
    Topology topo;
    NodeConfig cfg = no_sim_efficiency();
    AsConfig as;
    as.process_id = 7;
    as.as_id = 42;
    as.variance = 2;
    as.traffic_share = TrafficShare::Minimum;
    as.auto_summary = false;
    as.k.k1 = 2;
    as.k.k3 = 3;
    as.admin_internal = 91;
    as.admin_external = 171;
    as.router_id_text = "9.9.9.9";
    as.start_time_dist = "constant (7)";
    as.active_time = "Disabled";
    as.stub = true;
    as.stub_flags = stub_flag::connected | stub_flag::summary;
    as.passive_interfaces = {"IF1"};
    RouteFilter f;
    f.name = "acl7";
    f.rules.push_back(RouteFilterRule{Ipv4Prefix::parse("10.0.0.0/8").value(), false, false});
    as.filters.push_back(f);
    as.offsets.offsets.push_back(MetricOffset{"acl7", MetricOffsetDir::Out, 128});
    as.redist.enabled = true;
    as.redist.def_delay = 100;
    RedistSource src;
    src.protocol = "rip";
    src.enabled = true;
    src.bandwidth = 1000;
    src.route_filter = "acl7";
    as.redist.sources.push_back(src);
    cfg.processes.push_back(as);
    IfaceConfig row;
    row.name = "IF0";
    row.runs_eigrp = true;
    row.hello_interval = 2.5;
    row.hold_time = 9.0;
    row.split_horizon = false;
    row.ases = {42};
    row.summary_addresses.push_back(SummaryAddressRow{42, Ipv4Prefix::parse("10.0.0.0/8").value()});
    row.user_delay = 77;
    cfg.interfaces.push_back(row);
    cfg.deviations.sia_timer = true;
    cfg.deviations.active_time = 60;

    topo.add("R", {nif("10.0.0.1")}, 42, cfg);
    REQUIRE(topo.run(sec(1)).has_value());
    // The root read the tree back; what it read is what was written.
    ModuleMemory* mm = topo.memory("R");
    REQUIRE(mm != nullptr);
    REQUIRE(mm->cfg.sim_efficiency == SimEffMode::Disabled);
    REQUIRE(mm->cfg.processes.size() == 1);
    const AsConfig& back = mm->cfg.processes.front();
    CHECK(back.process_id == 7);
    CHECK(back.as_id == 42);
    CHECK(back.effective_as() == 42);
    CHECK(back.variance == 2);
    CHECK(back.traffic_share == TrafficShare::Minimum);
    CHECK_FALSE(back.auto_summary);
    CHECK(back.k.k1 == 2);
    CHECK(back.k.k3 == 3);
    CHECK(back.admin_internal == 91);
    CHECK(back.admin_external == 171);
    CHECK(back.router_id_text == "9.9.9.9");
    CHECK(back.stub);
    CHECK(back.stub_flags == (stub_flag::connected | stub_flag::summary));
    REQUIRE(back.passive_interfaces == std::vector<std::string>{"IF1"});
    REQUIRE(back.filters.size() == 1);
    CHECK(back.filters.front().name == "acl7");
    REQUIRE(back.filters.front().rules.size() == 1);
    CHECK_FALSE(back.filters.front().rules.front().permit);
    REQUIRE(back.offsets.offsets.size() == 1);
    CHECK(back.offsets.offsets.front().offset == 128);
    CHECK(back.offsets.offsets.front().direction == MetricOffsetDir::Out);
    CHECK(back.redist.enabled);
    CHECK(back.redist.def_delay.value_or(0) == 100);
    REQUIRE(back.redist.sources.size() == 1);
    CHECK(back.redist.sources.front().protocol == "rip");
    CHECK(back.redist.sources.front().bandwidth.value_or(0) == 1000);
    REQUIRE(mm->cfg.interfaces.size() == 1);
    CHECK(mm->cfg.interfaces.front().hello_interval == 2.5);
    CHECK(mm->cfg.interfaces.front().hold_time == 9.0);
    CHECK_FALSE(mm->cfg.interfaces.front().split_horizon);
    CHECK(mm->cfg.interfaces.front().ases == std::vector<std::int32_t>{42});
    REQUIRE(mm->cfg.interfaces.front().summary_addresses.size() == 1);
    CHECK(mm->cfg.interfaces.front().summary_addresses.front().prefix ==
          Ipv4Prefix::parse("10.0.0.0/8").value());
    CHECK(mm->cfg.interfaces.front().user_delay == 77);
    CHECK(mm->cfg.deviations.sia_timer);
    CHECK(mm->cfg.deviations.active_time == 60);
}

TEST_CASE("21.6 the first Hello, its size, its period and its ICI", "[eigrp][process][acceptance]") {
    Topology topo;
    topo.add("R", {nif("10.0.1.1"), nif("10.0.2.1")}, 100, no_sim_efficiency());
    REQUIRE(topo.run(sec(21)).has_value());
    ModuleMemory* mm = topo.memory("R");
    REQUIRE(mm != nullptr);
    CHECK(mm->gateway_status);
    CHECK(mm->ases.size() == 1);
    CHECK(mm->children.size() == 1);
    CHECK(mm->ifaces.size() == 3);
    REQUIRE(topo.engine("R") != nullptr);
    CHECK(topo.engine("R")->interfaces().num_interfaces() == 3);
    CHECK(topo.engine("R")->interfaces().at(0).eigrp_used);
    // Two interfaces, the first Hello on each at 5 s + jitter, then every 5 s: by t = 21 s each
    // interface has sent Hellos at 5, 10, 15 and 20 s.
    CHECK(mm->packets_sent == 8);
    const auto samples = topo.stat("R", stat_name::sent_bits);
    REQUIRE_FALSE(samples.empty());
    // Every Hello is exactly 160 + 96 = 256 bits.
    for (const netlab::process::Sample& s : samples) {
        if (s.value != 0.0) CHECK(s.value == 256.0);
    }
    // The first two samples (one per interface) are at the same instant, because the jitter is
    // drawn once per AS when the start interrupt is scheduled.
    std::vector<SimTime> times;
    for (const netlab::process::Sample& s : samples) {
        if (s.value != 0.0) times.push_back(s.time);
    }
    REQUIRE(times.size() == 8);
    CHECK(times[0] == times[1]);
    CHECK(times[0] >= sec(5.0));
    CHECK(times[0] < sec(5.0 + kStartTimeJitter));
    // The period is exactly 5 s on each interface.
    CHECK((times[2] - times[0]).seconds() == 5.0);
    CHECK((times[4] - times[2]).seconds() == 5.0);
}

TEST_CASE("21.7 the neighbour discovery exchange", "[eigrp][process][acceptance]") {
    Topology topo;
    topo.add("A", {nif("10.0.0.1"), nif("10.1.0.1")}, 100, no_sim_efficiency());
    topo.add("B", {nif("10.0.0.2"), nif("10.2.0.1")}, 100, no_sim_efficiency());
    topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(8)).has_value());

    AsEngine* ea = topo.engine("A");
    AsEngine* eb = topo.engine("B");
    REQUIRE(ea != nullptr);
    REQUIRE(eb != nullptr);
    // Exactly one neighbour each, with the hold time the neighbour's own Parameters TLV carried.
    REQUIRE(ea->interfaces().at(0).neighbours.size() == 1);
    REQUIRE(eb->interfaces().at(0).neighbours.size() == 1);
    CHECK(ea->interfaces().at(0).neighbours.front().address == Ipv4Address{10, 0, 0, 2});
    CHECK(ea->interfaces().at(0).neighbours.front().hold_time == 15.0);
    CHECK(eb->interfaces().at(0).neighbours.front().address == Ipv4Address{10, 0, 0, 1});
    // Each learned the other's far network, and installed it in IP's FIB at distance 90.
    const Destination* d = nullptr;
    for (const Destination& x : ea->topology().dests()) {
        if (x.prefix == Ipv4Prefix::parse("10.2.0.0/24").value()) d = &x;
    }
    REQUIRE(d != nullptr);
    CHECK(d->routes.size() == 1);
    CHECK(d->status == DestStatus::Passive);
    CHECK(d->routes.front().cost == (1000 + 200) * 256);
    const netlab::ip::ModuleData* ipd = topo.ip_data("A");
    REQUIRE(ipd != nullptr);
    const netlab::ip::RouteEntry* e = ipd->fib.find(Ipv4Prefix::parse("10.2.0.0/24").value());
    REQUIRE(e != nullptr);
    CHECK(e->proto == netlab::ip::RouteProto::Eigrp);
    CHECK(e->admin_distance == kDefaultAdminInternal);
    REQUIRE(e->hops.size() == 1);
    CHECK(e->hops.front().addr == Ipv4Address{10, 0, 0, 2});
    // One unicast Hello and one Update each, on top of the periodic multicast Hellos.
    CHECK(ea->hellos_sent() >= 2);
    CHECK(ea->updates_sent() >= 1);
}

TEST_CASE("21.9 an Update with ten TLVs is 2400 bits", "[eigrp][process][acceptance]") {
    // A router with ten advertisable destinations: nine connected networks plus the link.
    std::vector<NetIface> ifaces;
    for (int k = 0; k < 10; ++k) {
        ifaces.push_back(nif("10." + std::to_string(k) + ".0.1"));
    }
    Topology topo;
    NodeConfig cfg = no_sim_efficiency();
    AsConfig as;
    as.process_id = 100;
    as.auto_summary = false;  // keep the ten explicit entries
    cfg.processes.push_back(as);
    topo.add("A", ifaces, 100, cfg);
    NodeConfig bcfg = no_sim_efficiency();
    AsConfig bas;
    bas.process_id = 100;
    bas.auto_summary = false;
    bcfg.processes.push_back(bas);
    topo.add("B", {nif("10.0.0.2")}, 100, bcfg);
    topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(8)).has_value());

    // A's first Update to its new neighbour carries all ten destinations in one message.
    const auto samples = topo.stat("A", stat_name::sent_bits);
    bool found = false;
    for (const netlab::process::Sample& s : samples) {
        if (s.value == static_cast<double>(kPacketHeaderSize + 10 * kInternalRouteTlvSize)) found = true;
    }
    CHECK(found);
    CHECK(kPacketHeaderSize + 10 * kInternalRouteTlvSize == 2400);
}

TEST_CASE("21.33 the simulation-efficiency stop time", "[eigrp][process][acceptance]") {
    Topology topo;
    NodeConfig cfg;  // efficiency left at its default (Enabled)
    cfg.stop_time = 50.0;
    topo.add("A", {nif("10.0.0.1")}, 100, cfg);
    topo.add("B", {nif("10.0.0.2")}, 100, cfg);
    topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(200)).has_value());

    ModuleMemory* mm = topo.memory("A");
    REQUIRE(mm != nullptr);
    // The configured stop time was raised to the latest start time plus 125 s.
    REQUIRE(mm->stop_time.has_value());
    CHECK(mm->stop_time->seconds() == 5.0 + kStopTimeMinMargin);
    // Nothing is sent after it.
    for (const netlab::process::Sample& s : topo.stat("A", stat_name::sent_bits)) {
        if (s.value != 0.0) CHECK(s.time <= *mm->stop_time);
    }
    // The log says so, exactly once.
    CHECK(mm->once_written.contains(LogKind::SimEff));
}

TEST_CASE("21.39 the statistics the node and the AS write", "[eigrp][process][acceptance]") {
    Topology topo;
    topo.add("A", {nif("10.0.0.1")}, 100, no_sim_efficiency());
    topo.add("B", {nif("10.0.0.2")}, 100, no_sim_efficiency());
    topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(60)).has_value());

    ModuleMemory* mm = topo.memory("A");
    REQUIRE(mm != nullptr);
    // `EIGRP.Traffic Sent (packets/sec)` integrates to the number of packets sent, and the AS's
    // bits statistic to the sum of their sizes.
    CHECK(topo.stat_count("A", stat_name::sent_pkts) == mm->packets_sent);
    CHECK(topo.stat_sum("A", stat_name::sent_bits) == topo.stat_sum("A", stat_name::as_sent_bits, 0));
    CHECK(topo.stat_count("A", stat_name::rcvd_pkts) == mm->packets_received);
    // Every packet A received was accepted on an EIGRP interface, so the node and the AS agree.
    CHECK(topo.stat_count("A", stat_name::as_rcvd_pkts, 0) == mm->packets_received);
    // The routing-table-size statistic is written whenever a handler changes the tables.
    CHECK_FALSE(topo.stat("A", stat_name::as_table_size, 0).empty());
    // The convergence statistic was triggered, and the shared package turned the triggers into
    // cycles (finding R1). The trigger writes nothing itself; the package's idle timer writes both
    // series when a cycle closes, so the Activity series is 1-then-0 per cycle and the Duration
    // series is one sample per cycle. This used to assert a bare 1.0 per trigger and an empty
    // Duration, because this module believed the shared machinery did not exist.
    CHECK(mm->convergence_events > 0);
    const auto activity = topo.stat("A", stat_name::router_conv_activity);
    const auto duration = topo.stat("A", stat_name::router_conv_duration);
    REQUIRE(mm->convergence.cycles >= 1);
    CHECK(activity.size() == 2 * mm->convergence.cycles);
    CHECK(duration.size() == mm->convergence.cycles);
    for (std::size_t i = 0; i < activity.size(); i += 2) {
        CHECK(activity[i].value == 1.0);       // the start of a cycle
        CHECK(activity[i + 1].value == 0.0);   // its end
        CHECK(activity[i].time <= activity[i + 1].time);
    }
    for (const netlab::process::Sample& x : duration) CHECK(x.value >= 0.0);
    // The network-level pair stays unwritten: it is the aggregate the reference keeps in ONE object
    // shared by the whole network, which sim/CONTRACT.md's determinism rule does not let us copy.
    CHECK(topo.stat("A", stat_name::network_conv_duration).empty());
    CHECK(topo.stat("A", stat_name::network_conv_activity).empty());
}

TEST_CASE("an interface takes its configuration row by name, not by position",
          "[eigrp][process][config]") {
    Topology topo;
    NodeConfig cfg = no_sim_efficiency();
    AsConfig as;
    as.process_id = 100;
    cfg.processes.push_back(as);
    // The rows are given in the reverse of the interface order, and one interface has no row.
    IfaceConfig r1;
    r1.name = "IF1";
    r1.runs_eigrp = true;
    r1.hello_interval = 1.0;
    r1.hold_time = 4.0;
    r1.user_delay = 77.0;
    IfaceConfig r0;
    r0.name = "IF0";
    r0.runs_eigrp = true;
    r0.hello_interval = 3.0;
    r0.hold_time = 9.0;
    r0.user_delay = 11.0;
    cfg.interfaces = {r1, r0};
    topo.add("R", {nif("10.0.0.1"), nif("10.0.1.1"), nif("10.0.2.1")}, 100, cfg);
    REQUIRE(topo.run(sec(10)).has_value());
    AsEngine* e = topo.engine("R");
    REQUIRE(e != nullptr);
    CHECK(e->interfaces().at(0).hello_period == 3.0);
    CHECK(e->interfaces().at(0).hold_time == 9.0);
    CHECK(e->interfaces().at(0).delay == 11.0);
    CHECK(e->interfaces().at(1).hello_period == 1.0);
    CHECK(e->interfaces().at(1).hold_time == 4.0);
    CHECK(e->interfaces().at(1).delay == 77.0);
    // IF2 has no row: the defaults, and the delay comes from the table of 7.5.
    CHECK(e->interfaces().at(2).hello_period == kDefaultHelloInterval);
    CHECK(e->interfaces().at(2).hold_time == kDefaultHoldTime);
    CHECK(e->interfaces().at(2).delay == 100.0);
    // And the per-interface metric follows the configured delay.
    const Destination* d0 = nullptr;
    const Destination* d1 = nullptr;
    for (const Destination& x : e->topology().dests()) {
        if (x.prefix == Ipv4Prefix::parse("10.0.0.0/24").value()) d0 = &x;
        if (x.prefix == Ipv4Prefix::parse("10.0.1.0/24").value()) d1 = &x;
    }
    REQUIRE(d0 != nullptr);
    REQUIRE(d1 != nullptr);
    CHECK(d0->best_cost == (1000.0 + 11.0) * 256.0);
    CHECK(d1->best_cost == (1000.0 + 77.0) * 256.0);
}

TEST_CASE("a Hold Time of 0 is three hello periods, so the adjacency survives",
          "[eigrp][process][config]") {
    // "3 Hello Times" reaches the model as -1 through the symbol map and as 0.0 when the row was
    // written without naming the symbol. The reference folds the first inside the attribute read
    // (eigrp.pr.c:1392-1395) and the second in the caller (eigrp.pr.c:1557-1559); we used to fold
    // only the first. Finding E3.
    Topology topo;
    NodeConfig cfg = no_sim_efficiency();
    AsConfig as;
    as.process_id = 100;
    cfg.processes.push_back(as);
    IfaceConfig row;
    row.name = "IF0";
    row.runs_eigrp = true;
    row.hold_time = 0.0;  // NOT kHoldTimeThreeHelloTimes: the other encoding of the same symbol
    cfg.interfaces.push_back(row);
    topo.add("A", {nif("10.0.0.1")}, 100, cfg);
    topo.add("B", {nif("10.0.0.2")}, 100, no_sim_efficiency());
    topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(60)).has_value());

    AsEngine* a = topo.engine("A");
    REQUIRE(a != nullptr);
    CHECK(a->interfaces().at(0).hello_period == kDefaultHelloInterval);
    CHECK(a->interfaces().at(0).hold_time == kDefaultHoldTimeFactor * kDefaultHelloInterval);
    // The observable, and the reason this matters: with a hold time of 0 the hold timer was armed
    // at `now + 0`, so B was declared down as its first Hello was processed and A ended the run
    // holding no neighbour at all. Twelve hello periods have passed by 60 s, so an adjacency that
    // survives here is a working one and not one that has simply not been tested yet.
    REQUIRE(a->interfaces().at(0).neighbours.size() == 1);
    CHECK(a->interfaces().at(0).neighbours.front().address == Ipv4Address{10, 0, 0, 2});
    // And the side that actually loses the adjacency is B's. A's neighbour record for B carries
    // B's OWN advertised hold time, so A survives either way; what a hold time of 0 corrupts is
    // the value A puts in the Parameters TLV of every Hello it sends, and B arms its hold timer
    // from that. So B is where the flap shows.
    AsEngine* b = topo.engine("B");
    REQUIRE(b != nullptr);
    REQUIRE(b->interfaces().at(0).neighbours.size() == 1);
    CHECK(b->interfaces().at(0).neighbours.front().hold_time ==
          kDefaultHoldTimeFactor * kDefaultHelloInterval);

    // And the ordering. The reference writes the `hello >= hold` entry against the UNFIXED value,
    // because :1407-1413 precedes :1557-1559, so the entry is still written. A fix placed inside
    // `resolve_iface` would satisfy the assertions above and silently drop this entry.
    const std::vector<std::string> logs = topo.net().logs();
    CHECK(std::any_of(logs.begin(), logs.end(), [](const std::string& l) {
        return l.find(to_string(LogKind::HelloGreaterThanHold)) != std::string::npos;
    }));
}

TEST_CASE("the configuration log entries of 16.2 and 18.2 are written", "[eigrp][process]") {
    Topology topo;
    NodeConfig cfg = no_sim_efficiency();
    AsConfig as;
    as.process_id = 100;
    // A start time that samples to zero is replaced by 5 s and logged.
    as.start_time_dist = "constant (0)";
    as.passive_interfaces = {"IFnope"};  // a name no interface has
    cfg.processes.push_back(as);
    // IF0's hello interval is not smaller than its hold time; IF1 has no row at all.
    IfaceConfig row;
    row.name = "IF0";
    row.runs_eigrp = true;
    row.hello_interval = 20.0;
    row.hold_time = 15.0;
    cfg.interfaces.push_back(row);
    topo.add("R", {nif("10.0.0.1"), nif("10.0.1.1")}, 100, cfg);
    REQUIRE(topo.run(sec(20)).has_value());

    const std::vector<std::string> logs = topo.net().logs();
    auto logged = [&logs](std::string_view needle) {
        return std::any_of(logs.begin(), logs.end(),
                           [&](const std::string& l) { return l.find(needle) != std::string::npos; });
    };
    // The attribute-settings log carries all four, and the start time really was replaced.
    CHECK(logged("EIGRP/Attribute Settings"));
    CHECK(logged("is not "));  // the non-positive start time
    CHECK(logged(to_string(LogKind::IntfTableAttr)));
    CHECK(logged(to_string(LogKind::HelloGreaterThanHold)));
    CHECK(logged(to_string(LogKind::InvalidPassiveInterface)));
    ModuleMemory* mm = topo.memory("R");
    REQUIRE(mm != nullptr);
    REQUIRE(mm->cfg.processes.size() == 1);
    CHECK(mm->cfg.processes.front().start_time == kDefaultStartTime);
    CHECK(mm->deferred_log.empty());  // written once the handles existed
    // The values are reported, not corrected (spec 16.2).
    AsEngine* e = topo.engine("R");
    REQUIRE(e != nullptr);
    CHECK(e->interfaces().at(0).hello_period == 20.0);
    CHECK(e->interfaces().at(0).hold_time == 15.0);
    // IF1 has no row, so it took the defaults.
    CHECK(e->interfaces().at(1).hello_period == kDefaultHelloInterval);
    CHECK(e->interfaces().at(1).hold_time == kDefaultHoldTime);
}

TEST_CASE("the root's module interrupt settings are the reference's", "[eigrp][process]") {
    // `failure intrpts` and `recovery intrpts` are "network wide" on the root's module, which is
    // how it learns about an object failing elsewhere in the network (spec 3.4).
    CHECK(Eigrp::table().intrpts.failure == netlab::process::FailMode::NetworkWide);
    CHECK(Eigrp::table().intrpts.recovery == netlab::process::FailMode::NetworkWide);
    CHECK(Eigrp::table().intrpts.begsim);
    // The child needs no setting of its own: only a module's root process is given them.
    CHECK(EigrpAs::table().intrpts.failure == netlab::process::FailMode::Disabled);
}

TEST_CASE("a node failure reaches the children, and another node's does not",
          "[eigrp][process]") {
    Topology topo;
    topo.add("A", {nif("10.0.0.1"), nif("10.1.0.1")}, 100, no_sim_efficiency());
    topo.add("B", {nif("10.0.0.2"), nif("10.2.0.1")}, 100, no_sim_efficiency());
    topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(20), false).has_value());
    AsEngine* ea = topo.engine("A");
    REQUIRE(ea != nullptr);
    REQUIRE(ea->interfaces().at(0).neighbours.size() == 1);
    const std::size_t dests_before = ea->topology().num_destinations();
    REQUIRE(dests_before > 0);

    // B fails. A is told (the interrupt is network wide) and must ignore it, because the source
    // object is not its own node.
    REQUIRE(topo.net().fail(topo.node("B").node, sec(21)).has_value());
    REQUIRE(topo.run(sec(25), false).has_value());
    CHECK(ea->topology().num_destinations() == dests_before);
    AsEngine* eb = topo.engine("B");
    REQUIRE(eb != nullptr);
    // B itself kept nothing but (here: no) summaries, and lost every neighbour.
    CHECK(eb->interfaces().neighbour_count() == 0);
    CHECK(eb->topology().num_destinations() == 0);

    // A's own failure does reach its child.
    REQUIRE(topo.net().fail(topo.node("A").node, sec(26)).has_value());
    REQUIRE(topo.run(sec(30)).has_value());
    CHECK(ea->topology().num_destinations() == 0);
    CHECK(ea->interfaces().neighbour_count() == 0);
}

TEST_CASE("a packet for an unsupported AS is counted and logged, not processed",
          "[eigrp][process]") {
    Topology topo;
    topo.add("A", {nif("10.0.0.1")}, 100, no_sim_efficiency());
    topo.add("B", {nif("10.0.0.2")}, 200, no_sim_efficiency());  // a different AS
    topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(20)).has_value());

    ModuleMemory* ma = topo.memory("A");
    REQUIRE(ma != nullptr);
    CHECK(ma->packets_received > 0);
    CHECK(ma->packets_from_unsupported_as == ma->packets_received);
    // The node-level receive statistic counted every one of them...
    CHECK(topo.stat_count("A", stat_name::rcvd_pkts) == ma->packets_received);
    // ...while the AS-level one counted none, because none reached the child.
    CHECK(topo.stat_count("A", stat_name::as_rcvd_pkts, 0) == 0);
    // And no neighbour was formed.
    AsEngine* ea = topo.engine("A");
    REQUIRE(ea != nullptr);
    CHECK(ea->interfaces().at(0).neighbours.empty());
}

TEST_CASE("16.2 the per-AS interface tables round-trip through the attribute tree",
          "[eigrp][process]") {
    // `Hello Interval`, `Hold Time` and `Split Horizon` are per-AS tables (spec 16.2). The
    // flattened interface row carries one as a string of "<as>:<value>" rows, so a configuration
    // with two ASes on one interface survives the write/read pair the process model performs.
    Topology topo;
    NodeConfig cfg = no_sim_efficiency();
    AsConfig as;
    as.process_id = 100;
    as.auto_summary = false;
    cfg.processes.push_back(as);
    IfaceConfig row;
    row.name = "IF0";
    row.runs_eigrp = true;
    row.hello_interval_rows = {{100, 5.0}, {200, 20.0}};
    row.hold_time_rows = {{100, 15.0}};
    row.split_horizon_rows = {{100, true}, {200, false}};
    cfg.interfaces.push_back(row);
    topo.add("R", {nif("10.0.0.1")}, 100, cfg);
    REQUIRE(topo.run(sec(20)).has_value());

    ModuleMemory* mm = topo.memory("R");
    REQUIRE(mm != nullptr);
    REQUIRE(mm->cfg.interfaces.size() == 1);
    const IfaceConfig& back = mm->cfg.interfaces.front();
    CHECK(back.hello_interval_rows == row.hello_interval_rows);
    CHECK(back.hold_time_rows == row.hold_time_rows);
    CHECK(back.split_horizon_rows == row.split_horizon_rows);
    // And the running interface took AS 100's row, not AS 200's.
    AsEngine* e = topo.engine("R");
    REQUIRE(e != nullptr);
    CHECK(e->interfaces().at(0).hello_period == 5.0);
    CHECK(e->interfaces().at(0).hold_time == 15.0);
    CHECK(e->interfaces().at(0).split_hor_flag);
}

// ---- the published attribute interface (spec 16.1, 16.3) ---------------------------------------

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

TEST_CASE("the eigrp model publishes its attribute interface, and eigrp_as publishes none",
          "[eigrp][process][attributes]") {
    const netlab::process::FsmDef& root = Eigrp::table();
    REQUIRE_FALSE(root.attributes.empty());
    // The child carries no attribute of its own, exactly as `eigrp_as.pr.m` does not.
    CHECK(EigrpAs::table().attributes.empty());

    // No name is declared twice: `Network` seeds one default per name onto the module.
    std::vector<std::string> names;
    for (const netlab::process::AttrDef& a : root.attributes) names.push_back(a.name);
    std::sort(names.begin(), names.end());
    CHECK(std::adjacent_find(names.begin(), names.end()) == names.end());
    // Every attribute carries a doc string; the interface is what a user reads.
    for (const netlab::process::AttrDef& a : root.attributes) CHECK_FALSE(a.doc.empty());

    // Spot-check that the declared defaults are the reference's, as spec 16.1 and 16.3 record
    // them -- these are the values `read_config` falls back to when the attribute is absent.
    REQUIRE(find_attr(root, attr::hello_interval) != nullptr);
    CHECK(attr_d(*find_attr(root, attr::hello_interval)) == kDefaultHelloInterval);
    CHECK(attr_d(*find_attr(root, attr::hold_time)) == kHoldTimeThreeHelloTimes);
    CHECK(attr_i(*find_attr(root, attr::admin_weight_internal)) == kDefaultAdminInternal);
    CHECK(attr_i(*find_attr(root, attr::admin_weight_external)) == kDefaultAdminExternal);
    CHECK(attr_i(*find_attr(root, attr::variance)) == kDefaultVariance);
    CHECK(attr_i(*find_attr(root, attr::auto_summary)) == 1);
    CHECK(attr_s(*find_attr(root, attr::router_id)) == "Auto Assigned");
    CHECK(attr_s(*find_attr(root, attr::start_time)) == "constant (5)");
    CHECK(attr_i(*find_attr(root, attr::autonomous_system)) == kAsIdSameAsProcessId);
    CHECK(attr_d(*find_attr(root, attr::k1)) == 1);
    CHECK(attr_d(*find_attr(root, attr::k2)) == 0);
    CHECK(attr_d(*find_attr(root, attr::k5)) == 0);
    // The simulation attributes of 16.3, and the one default that changes every statistic.
    CHECK(attr_d(*find_attr(root, sim_attr::stop_time)) == kDefaultStopTime);
    CHECK(attr_i(*find_attr(root, sim_attr::sim_efficiency)) == 1);
    CHECK(attr_i(*find_attr(root, sim_attr::conf_log_limit)) == kDefaultConfLogLimit);
    CHECK(attr_s(*find_attr(root, sim_attr::metric_file)) == sim_attr::default_metric_file);
    // `Hold Time`'s only symbol is the one the reader resolves to three hello times.
    REQUIRE(find_attr(root, attr::hold_time)->symbols.size() == 1);
    CHECK(find_attr(root, attr::hold_time)->symbols.front().first == "3 Hello Times");
}

TEST_CASE("every deviation switch of spec 19 is declared with the default this port ships",
          "[eigrp][process][attributes]") {
    const netlab::process::FsmDef& root = Eigrp::table();
    const Deviations dv{};
    CHECK(attr_i(*find_attr(root, "sort after update")) == (dv.sort_after_update ? 1 : 0));
    CHECK(attr_i(*find_attr(root, "query excludes sender only")) == (dv.query_excludes_sender_only ? 1 : 0));
    CHECK(attr_i(*find_attr(root, "opnet k5 formula")) == 0);
    CHECK(attr_i(*find_attr(root, "reliable transport")) == 0);
    CHECK(attr_d(*find_attr(root, "active time seconds")) == dv.active_time);
    CHECK(attr_d(*find_attr(root, "rtp retransmit timeout")) == dv.rtp_retransmit_timeout);
    CHECK(attr_i(*find_attr(root, "rtp max retries")) == static_cast<std::int64_t>(dv.rtp_max_retries));
}

TEST_CASE("a module built from the eigrp model is seeded with the declared defaults, and the "
          "configuration it reads is unchanged", "[eigrp][process][attributes]") {
    // Spec 16.1: the declared default of every attribute is the value `read_config` falls back
    // to, so seeding them onto the module leaves the configuration the model reads untouched.
    Topology t;
    NetIface f;
    f.address = "10.0.0.1";
    const NetNode& r = t.add("R1", {f});
    for (const netlab::process::AttrDef& a : Eigrp::table().attributes) {
        INFO("attribute " << a.name);
        CHECK(t.net().attr_exists(r.eigrp, a.name));
    }
    const NodeConfig seeded = read_config(r.eigrp);
    CHECK(seeded.stop_time == kDefaultStopTime);
    CHECK(seeded.conf_log_limit == kDefaultConfLogLimit);
    CHECK(seeded.deviations.sort_after_update);
    CHECK_FALSE(seeded.deviations.reliable_transport);
    CHECK(seeded.deviations.active_time == Deviations{}.active_time);
}
