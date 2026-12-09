// Attributes, their defaults and the way the interface rows resolve: sim/docs/spec-rip.md 14 and
// 4.7/4.8, acceptance tests 0 to 6, 9, 68 and 69.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>

#include "netlab/process/json.hpp"
#include "netlab/udp/udp.hpp"
#include "ripnet.hpp"

using namespace netlab;
using namespace netlab::rip;
using namespace netlab::rip::testing;

namespace {

// The network-log lines of the once-per-simulation small-flush entry (spec 16.2). It is written
// straight through `op_prg_log_entry_write`, so it is in the network's log, not in any
// `RipState::logs`.
std::vector<std::string> small_flush_log_lines(Topology& t) {
    std::vector<std::string> out;
    for (const std::string& l : t.net().logs()) {
        if (l.find("garbage-collection interval") != std::string::npos) out.push_back(l);
    }
    return out;
}
std::size_t regular_sent(const RipState& s, std::int32_t iface) {
    return static_cast<std::size_t>(std::count_if(s.sent.begin(), s.sent.end(), [iface](const SentRecord& r) {
        return r.iface == iface && r.update_code == RIPC_REGULAR_ROUTE_UPDATE;
    }));
}
}  // namespace

TEST_CASE("acceptance 1: an unconfigured RIP process reads the documented defaults") {
    const RipConfig c;
    REQUIRE(c.processes.size() == 1);
    const ProcessConfig& p = c.processes.front();
    CHECK(p.timers.update_interval == 30.0);
    CHECK(p.timers.route_invalid == 180.0);
    CHECK(p.timers.flush == 240.0);
    CHECK(p.timers.flush - p.timers.route_invalid == 60.0);  // the derived garbage-collection interval
    CHECK(p.timers.holddown == 180.0);
    CHECK(p.version == 1);
    CHECK(p.auto_summary);
    CHECK(p.send_style == 1);
    CHECK_FALSE(p.failure_impact_clear);
    CHECK(p.admin_weight == 120);
    CHECK(p.redistribution.default_metric == -1);
    CHECK(p.start_time == "uniform (5, 10)");
    CHECK(p.vrf_name == "Global");
    // The symbol maps are per attribute, never global.
    CHECK(symbols_version().front() == std::pair<std::string, double>{"Version 1", 1.0});
    CHECK(symbols_flush().size() == 3);
    CHECK(symbols_flush().front().second == RIPC_TIMER_INFINITY);
    CHECK(symbols_route_invalid().front().first == "NOT_USED");
    CHECK(symbols_interface_version().size() == 5);
}

TEST_CASE("acceptance 0: the shipped simulation attributes and what they do to a run") {
    Topology t;  // apply_sim_attr_defaults ran in the constructor
    CHECK(std::get<std::int64_t>(*t.net().sim_attr(kSimAttrSimEfficiency)) == 1);
    CHECK(std::get<double>(*t.net().sim_attr(kSimAttrStopTime)) == 65.0);
    // Nothing else configured: the default Start Time uniform (5, 10) and Update Interval 30 give
    // exactly two regular updates per interface, no route timer at all, and one Results log entry
    // for the efficiency warning. The third update would fall at 65 to 70 seconds, and 65 is not
    // strictly below the stop time.
    build_s1(t, rip_cfg(2, "uniform (5, 10)"), rip_cfg(2, "uniform (5, 10)"));
    REQUIRE(t.run(sec(200)).has_value());
    for (const std::string& name : {std::string("R1"), std::string("R2")}) {
        RipState* s = t.state(name);
        REQUIRE(s != nullptr);
        CHECK(s->sim_eff_mode == SimEffMode::Enabled);
        CHECK(s->update_stop_time == 65.0);
        CHECK(s->regular_updates_fired == 2);
        CHECK(regular_sent(*s, 0) == 2);
        CHECK(regular_sent(*s, 1) == 2);
        CHECK(s->route_timeouts == 0);
        CHECK(s->route_flushes == 0);
        CHECK(s->count_logs(LogSite::Performance) == 1);
        // Both route timers are 1e100, so nothing is ever scheduled for a route.
        CHECK(s->global().timeout_val == RIPC_TIMER_INFINITY);
        CHECK(s->global().gar_coll_val == RIPC_TIMER_INFINITY);
        CHECK(s->start_time_draws.size() == 1);
        CHECK(s->start_time_draws.front() >= 5.0);
        CHECK(s->start_time_draws.front() <= 10.0);
    }
}

TEST_CASE("acceptance 2 and 3: a default interface row resolves by the router Version") {
    SECTION("router Version 1") {
        Topology t;
        disable_sim_efficiency(t.net());
        build_s1(t);
        REQUIRE(t.run(sec(8)).has_value());
        RipState* s = t.state("R1");
        REQUIRE(s != nullptr);
        for (std::size_t k = 0; k < 2; ++k) {
            CHECK(s->ifaces[k].cost == 1);
            CHECK(s->ifaces[k].advertise_mode == AdvertiseMode::SplitHorizonWithPoisonReverse);
            CHECK(s->ifaces[k].operational_mode == OperationalMode::Active);
            CHECK(s->ifaces[k].send_version == VersionMode::RIPv1);
            CHECK(s->ifaces[k].rec_version == VersionMode::RIPv1_2);
            CHECK_FALSE(s->ifaces[k].triggered_mode);
        }
        CHECK_FALSE(s->global().silent_process);
    }
    SECTION("router Version 2") {
        Topology t;
        disable_sim_efficiency(t.net());
        RipConfig c = rip_cfg(2);
        c.processes.front().version = 2;
        build_s1(t, c, c);
        REQUIRE(t.run(sec(8)).has_value());
        RipState* s = t.state("R1");
        REQUIRE(s != nullptr);
        CHECK(s->ifaces[0].send_version == VersionMode::RIPv2);
        CHECK(s->ifaces[0].rec_version == VersionMode::RIPv2);
    }
}

TEST_CASE("acceptance 4: a missing interface row gives the same values and one log entry per node") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig none = rip_cfg(0);  // no Interface Information rows at all
    build_s1(t, none, none);
    REQUIRE(t.run(sec(8)).has_value());
    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    for (std::size_t k = 0; k < 2; ++k) {
        CHECK(s->ifaces[k].cost == 1);
        CHECK(s->ifaces[k].advertise_mode == AdvertiseMode::SplitHorizonWithPoisonReverse);
        CHECK(s->ifaces[k].operational_mode == OperationalMode::Active);
        CHECK(s->ifaces[k].send_version == VersionMode::RIPv1);
        CHECK(s->ifaces[k].rec_version == VersionMode::RIPv1_2);
    }
    // Two rows are missing, one entry is written: the flag is per node.
    CHECK(s->count_logs(LogSite::AttributeSettings) == 1);
    CHECK(s->messages_sent == 2);
}

TEST_CASE("acceptance 5: Flush below Route Invalid gives a zero interval and one entry per run") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(2);
    c.processes.front().timers.flush = 100.0;
    build_s1(t, c, c);
    REQUIRE(t.run(sec(8)).has_value());
    CHECK(t.state("R1")->global().gar_coll_val == 0.0);
    CHECK(t.state("R2")->global().gar_coll_val == 0.0);
    // One entry for the whole simulation, however many nodes are misconfigured: the accumulator
    // is per network (spec 16.2), so it is not in either node's own log.
    CHECK(globals_of(t.net()).small_flush_entries == 1);
    CHECK(globals_of(t.net()).small_flush_modules.size() == 2);
    CHECK(t.state("R1")->count_logs(LogSite::Timeouts) == 0);
    // The entry itself: exactly one line in the network log, from the lowest-numbered offender,
    // naming every offending process (spec 16.2, note 18.12p).
    const std::vector<std::string> lines = small_flush_log_lines(t);
    REQUIRE(lines.size() == 1);
    CHECK(lines.front().starts_with("R1.rip [Protocol/RIP/Timeouts] "));
    CHECK(lines.front().find("R1.rip\n") != std::string::npos);
    CHECK(lines.front().find("R2.rip") != std::string::npos);
}

TEST_CASE("18.12p: the small-flush entry does not depend on the partition or thread count") {
    const auto run = [](std::uint32_t partitions, std::uint32_t threads) {
        process::NetworkConfig cfg;
        cfg.seed = 20261210;
        cfg.partitions = partitions;
        cfg.threads = threads;
        Topology t{cfg};
        disable_sim_efficiency(t.net());
        RipConfig c = rip_cfg(2);
        c.processes.front().timers.flush = 100.0;  // below the default Route Invalid of 180
        const auto part = [partitions](std::uint32_t k) {
            return static_cast<kernel::PartitionId>(k % (partitions == 0 ? 1 : partitions));
        };
        const SimTime delay = SimTime::from_ms(1);
        t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), c, part(0));
        t.add("R2", rip_router({"10.0.2.2/24", "10.0.3.1/24"}), c, part(1));
        t.add_host("H1", plain_host({"10.0.1.2/24"}), part(2));
        t.add_host("H2", plain_host({"10.0.3.2/24"}), part(3));
        t.connect("R1", 1, "R2", 0, delay);
        t.connect("R1", 0, "H1", 0, delay);
        t.connect("R2", 1, "H2", 0, delay);
        REQUIRE(t.run(sec(40)).has_value());
        CHECK(globals_of(t.net()).small_flush_entries == 1);
        CHECK(globals_of(t.net()).small_flush_modules.size() == 2);
        const std::vector<std::string> lines = small_flush_log_lines(t);
        REQUIRE(lines.size() == 1);  // never two, however the race would have gone
        return lines.front();
    };
    const std::string base = run(1, 1);
    CHECK(base.starts_with("R1.rip "));
    for (const std::uint32_t partitions : {1u, 2u, 4u}) {
        for (const std::uint32_t threads : {1u, 2u, 4u, 8u}) {
            if (threads > partitions) continue;
            CHECK(run(partitions, threads) == base);
        }
    }
}

TEST_CASE("acceptance 6: a non-positive Start Time outcome becomes 5.0 with one log entry") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(2, "constant (-3.0)");
    build_s1(t, c, c);
    REQUIRE(t.run(sec(8)).has_value());
    RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->global().start_time == 5.0);
    CHECK(s->count_logs(LogSite::AttributeSettings) == 1);
    REQUIRE_FALSE(s->sent.empty());
    CHECK(s->sent.front().time == sec(5.0));
}

TEST_CASE("the Version 1 / Auto Summary disabled combination is reported") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(2);
    c.processes.front().auto_summary = false;  // Version is 1 by default
    build_s1(t, c, c);
    REQUIRE(t.run(sec(8)).has_value());
    CHECK(t.state("R1")->count_logs(LogSite::AttributeSettings) == 1);
}

TEST_CASE("acceptance 9: a passive-RIP host keeps its connected routes and does send updates") {
    Topology t;
    disable_sim_efficiency(t.net());
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), rip_cfg(2));
    ip::NodeIpConfig h = plain_host({"10.0.1.2/24"});
    h.passive_rip = true;
    // A passive-RIP host has no RIP attribute tree at all, so every row takes the missing-row
    // path - which marks the interface Active and clears SILENT_PROCESS (spec 4.8).
    t.add("H1", h, RipConfig{}, 0, RipHooks{});
    t.add_host("H2", plain_host({"10.0.2.2/24"}));
    t.connect("R1", 0, "H1", 0, SimTime{});
    t.connect("R1", 1, "H2", 0, SimTime{});
    REQUIRE(t.run(sec(40)).has_value());
    RipState* s = t.state("H1");
    REQUIRE(s != nullptr);
    CHECK(s->passive_rip);
    CHECK(s->gateway_status);
    CHECK(s->global().rip_rte_table.size() >= 1);
    CHECK(s->messages_sent >= 1);
    // Only the log messages are suppressed on this path.
    CHECK(s->count_logs(LogSite::AttributeSettings) == 0);
    // And it learns R1's other subnet.
    CHECK(t.route("H1", "10.0.2.0/24") != nullptr);
}

TEST_CASE("acceptance 68: the FSM table has 12 states and 21 transitions in the spec's order") {
    const process::FsmDef& d = RipV3::table();
    REQUIRE(d.states.size() == 12);
    const std::vector<std::pair<std::string, bool>> expected = {
        {"init", false},       {"output", true},           {"request", true},  {"init_rte_table", true},
        {"delete", true},      {"wait", false},            {"ExtRoute", true}, {"import_rte_table", false},
        {"node_fail_rec", true}, {"link_fail_rec", true},  {"response", true}, {"idle", false}};
    for (std::size_t k = 0; k < expected.size(); ++k) {
        CHECK(d.states[k].name == expected[k].first);
        CHECK(d.states[k].forced == expected[k].second);
    }
    REQUIRE(d.transitions.size() == 21);
    const auto out_of = [&d](std::string_view from) {
        return static_cast<std::size_t>(std::count_if(d.transitions.begin(), d.transitions.end(),
                                                      [from](const process::TransitionDef& tr) {
                                                          return tr.from == from;
                                                      }));
    };
    CHECK(out_of("init") == 3);
    CHECK(out_of("init_rte_table") == 2);
    CHECK(out_of("wait") == 8);
    CHECK(out_of("import_rte_table") == 0);  // generated with no transition at all
    for (const std::string& s : {std::string("output"), std::string("request"), std::string("delete"),
                                 std::string("ExtRoute"), std::string("node_fail_rec"),
                                 std::string("link_fail_rec"), std::string("response"), std::string("idle")}) {
        CHECK(out_of(s) == 1);
    }
    // OUTPUT_PROCESSING is tested before RESPONSE and ROUTE_TIMERS before EXT_ROUTE.
    const auto order = [&d](std::string_view cond) {
        for (std::size_t k = 0; k < d.transitions.size(); ++k) {
            if (d.transitions[k].condition == cond) return k;
        }
        return d.transitions.size();
    };
    CHECK(order("OUTPUT_PROCESSING") < order("RESPONSE"));
    CHECK(order("ROUTE_TIMERS") < order("EXT_ROUTE"));
    CHECK(d.transitions[3].name == "tr_22");

    // `rip_udp_v3` has 5 states and 7 transitions (spec 5).
    const process::FsmDef& u = udp::UdpProcess::table();
    CHECK(u.states.size() == 5);
    CHECK(u.transitions.size() == 7);

    // The table exports as JSON with the same names.
    process::Network net{process::NetworkConfig{}};
    rip::register_models(net);
    auto json = net.model_json(kModelRipV3);
    REQUIRE(json.has_value());
    CHECK(json->find("import_rte_table") != std::string::npos);
    CHECK(json->find("ExtRoute") != std::string::npos);
}

TEST_CASE("acceptance 69: every statistic exists even where RIP is never enabled") {
    Topology t;
    disable_sim_efficiency(t.net());
    // A node whose interfaces do not run RIP at all: the statistics are registered at
    // begin-simulation, before any attribute is read.
    ip::NodeIpConfig r = rip_router({"10.0.1.1/24"});
    r.interfaces.front().routing_protocols = 0;
    t.add("R1", r, rip_cfg(1));
    t.add_host("H1", plain_host({"10.0.1.2/24"}));
    t.connect("R1", 0, "H1", 0, SimTime{});
    REQUIRE(t.run(sec(40)).has_value());
    for (std::string_view name : {kStatSentBits, kStatSentPkts, kStatRcvdBits, kStatRcvdPkts, kStatConvDuration,
                                  kStatConvActivity}) {
        const auto* s = t.net().local_stat(t.node("R1").rip, name);
        CHECK(s != nullptr);
    }
    // ... and nothing was sent, because no interface runs RIP.
    CHECK(t.state("R1")->messages_sent == 0);
    CHECK(t.state("R1")->global().rip_rte_table.size() == 0);
}
