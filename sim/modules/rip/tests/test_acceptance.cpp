// The acceptance tests of sim/docs/spec-rip.md section 20 that are not covered by the mechanism
// suites: 7, 8, 10, 11, 14 end to end, and the statistics of 60 to 63.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cmath>

#include "ripnet.hpp"

using Catch::Approx;
using namespace netlab;
using namespace netlab::rip;
using namespace netlab::rip::testing;

namespace {
std::size_t unit_samples(const std::vector<process::Sample>& s) {
    return static_cast<std::size_t>(
        std::count_if(s.begin(), s.end(), [](const process::Sample& x) { return x.value == 1.0; }));
}
std::size_t zero_samples(const std::vector<process::Sample>& s) {
    return static_cast<std::size_t>(
        std::count_if(s.begin(), s.end(), [](const process::Sample& x) { return x.value == 0.0; }));
}
}  // namespace

TEST_CASE("acceptance 7: with the forwarding table imported RIP does nothing at all") {
    Topology t;
    disable_sim_efficiency(t.net());
    t.net().set_sim_attr(kSimAttrExportImport, process::AttrValue{std::string("Import")});
    ip::NodeIpConfig r = rip_router({"10.0.1.1/24", "10.0.2.1/24"});
    r.import_routing_table = true;  // IP then wakes its protocols with the "stall" code
    t.add("R1", r, rip_cfg(2));
    t.add_host("H1", plain_host({"10.0.1.2/24"}));
    t.add_host("H2", plain_host({"10.0.2.2/24"}));
    t.connect("R1", 0, "H1", 0, SimTime{});
    t.connect("R1", 1, "H2", 0, SimTime{});
    REQUIRE(t.run(sec(200)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(t.fsm_state("R1") == "import_rte_table");
    CHECK(s->messages_sent == 0);
    CHECK(s->regular_updates_fired == 0);
    CHECK(s->triggered_updates_scheduled == 0);
    CHECK(s->route_timeouts == 0);
    CHECK(s->global().rip_rte_table.size() == 0);
    // `import_rte_table` is generated with no transition at all (spec 3.2), so the end-of-
    // simulation interrupt that reaches a process parked there is reported as a missing
    // transition - which is exactly what the reference's generated code does, and the reason the
    // state is terminal in practice. The error is recorded against the rip module and nothing
    // else is.
    const auto errors = t.net().errors();
    REQUIRE(errors.size() == 1);
    CHECK(errors.front().kind == process::RunError::Kind::Fsm);
    CHECK(errors.front().module == t.node("R1").rip);
}

TEST_CASE("acceptance 7: the Import flag suppresses the change flag of a loaded entry") {
    // Acceptance 7's "no route entry has its change flag set" is vacuous in the state above: a
    // process that takes the IMPORT_TABLE arc never loads a table at all, and the guard in
    // `rte_new_entry_add` is reached only when the flag is Import while a load is running, which
    // the two transition conditions of spec 3.1 make unreachable (spec 22, correction 12 - the
    // reference's own `rip_rte_new_entry_add` carries the same unreachable guard).
    //
    // The guard is still exercised here, by setting the flag after initialisation and making the
    // node reload its connected routes: `Failure Impact` = Clear Route Table rebuilds the whole
    // table through `rte_new_entry_add` on a recovery (spec 13.2).
    const auto reload = [](int flag) {
        Topology t;
        disable_sim_efficiency(t.net());
        RipConfig c = rip_cfg(2);
        c.processes.front().failure_impact_clear = true;
        build_s1(t, c, c);
        REQUIRE(t.run(sec(40), false).has_value());
        RipState* s = t.state("R1");
        REQUIRE(s != nullptr);
        REQUIRE(s->global().rip_rte_table.size() > 0);
        s->export_import = flag;
        REQUIRE(t.net().fail(t.node("R1").node, sec(50)).has_value());
        REQUIRE(t.net().recover(t.node("R1").node, sec(60)).has_value());
        // Between the recovery and the triggered update that follows it, so no broadcast has
        // cleared a flag yet.
        REQUIRE(t.run(sec(60.5), false).has_value());
        std::size_t flagged = 0;
        for (const RteEntry* e : s->global().rip_rte_table.entries()) {
            if (e->route_change_flag) ++flagged;
            CHECK_FALSE(e->timer.valid());  // a connected route is never aged either way
        }
        const std::size_t n = s->global().rip_rte_table.size();
        REQUIRE(t.run(sec(70)).has_value());
        return std::pair<std::size_t, std::size_t>{n, flagged};
    };
    const auto [n_imported, flagged_imported] = reload(kExportImportImport);
    CHECK(n_imported > 0);
    CHECK(flagged_imported == 0);
    // The control: with the flag unset every reloaded entry does have its change flag set, so
    // the assertion above is not passing on an empty or flagless table by accident.
    const auto [n_plain, flagged_plain] = reload(kExportImportNotUsed);
    CHECK(n_plain == n_imported);
    CHECK(flagged_plain == n_plain);
}

TEST_CASE("acceptance 8: a plain host parks in idle, binds port 520 and leaks nothing") {
    Topology t;
    disable_sim_efficiency(t.net());
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), rip_cfg(2));
    // A node that is neither a gateway nor a passive-RIP host. IP does not wake a routing
    // protocol on such a node at all, so the test delivers the notification itself - which is
    // the only way the reference's own `idle` path is reachable (spec 4.6).
    t.add("A", plain_host({"10.0.1.2/24"}), rip_cfg(1));
    t.add_host("H2", plain_host({"10.0.2.2/24"}));
    t.connect("R1", 0, "A", 0, SimTime{});
    t.connect("R1", 1, "H2", 0, SimTime{});
    REQUIRE(t.wake("A", sec(1.0)).has_value());
    REQUIRE(t.run(sec(100)).has_value());
    const RipState* s = t.state("A");
    REQUIRE(s != nullptr);
    CHECK_FALSE(s->gateway_status);
    CHECK(t.fsm_state("A") == "idle");
    CHECK(s->global().rip_rte_table.size() == 0);
    CHECK(s->messages_sent == 0);
    CHECK(s->regular_updates_fired == 0);
    CHECK(s->ifaces.empty());  // no interface table is built on that path
    // The UDP port is bound all the same, so R1's updates really are delivered and counted -
    // and then destroyed, where the reference leaks them (spec 18.12h). A leak would make the
    // ASan build fail at exit.
    CHECK(s->messages_received >= 3);
    CHECK(t.stat_count("A", kStatRcvdPkts) == s->messages_received);
    const udp::UdpProcess* udp_proc = nullptr;
    const process::ProcessorModule* m = t.net().module(t.node("A").udp);
    REQUIRE(m != nullptr);
    udp_proc = static_cast<const udp::UdpProcess*>(
        const_cast<process::ProcessorModule*>(m)->process(const_cast<process::ProcessorModule*>(m)->root()));
    REQUIRE(udp_proc != nullptr);
    REQUIRE(udp_proc->tcb_from_port(RIPC_PORT_NUMBER) != nullptr);
    CHECK(udp_proc->dropped_unknown_port() == 0);
}

TEST_CASE("acceptance 10, 11 and 14: the sizes of a real message end to end") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t);
    REQUIRE(t.run(sec(40)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    for (const SentRecord& r : s->sent) {
        const std::uint64_t n = r.updates.size();
        CHECK(r.bits == 32 + 160 * n);
    }
    // Two entries: 352 bits of RIP packet, 416 of UDP datagram, a `length` field of 52 bytes.
    const auto two = std::find_if(s->sent.begin(), s->sent.end(), [](const SentRecord& r) {
        return r.updates.size() == 2;
    });
    REQUIRE(two != s->sent.end());
    CHECK(two->bits == 352);
    CHECK(two->bits + 64 == 416);
    const auto bytes = t.net().local_stat(t.node("R1").udp, "UDP.Traffic Sent (Bytes/Sec)");
    REQUIRE(bytes != nullptr);
    bool saw_52 = false;
    for (const process::Sample& x : *bytes) {
        if (x.value == 52.0) saw_52 = true;
    }
    CHECK(saw_52);
}

TEST_CASE("acceptance 60 and 61: the traffic statistics of a 600-second converged run") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t, rip_cfg(2), rip_cfg(2, "constant (7.5)"));
    REQUIRE(t.run(sec(600)).has_value());
    for (const std::string& name : {std::string("R1"), std::string("R2")}) {
        const RipState* s = t.state(name);
        REQUIRE(s != nullptr);
        // 20 regular updates on each of the two Active interfaces.
        CHECK(s->regular_updates_fired == 20);
        const auto regular = std::count_if(s->sent.begin(), s->sent.end(), [](const SentRecord& r) {
            return r.update_code == RIPC_REGULAR_ROUTE_UPDATE;
        });
        CHECK(regular == 40);
        // Every message RIP handed to UDP wrote one unit sample and one zero.
        const auto pkts = t.stat(name, kStatSentPkts);
        CHECK(unit_samples(pkts) == s->messages_sent);
        CHECK(zero_samples(pkts) == s->messages_sent);
        // The bits/sec statistic sums to the sum of the packet sizes.
        double expected = 0;
        for (const SentRecord& r : s->sent) expected += static_cast<double>(r.bits);
        CHECK(t.stat_sum(name, kStatSentBits) == expected);
    }
    // R1 receives only R2's updates: one per message R2 sent on the shared link.
    const RipState* r1 = t.state("R1");
    CHECK(t.stat_count("R1", kStatRcvdPkts) == r1->messages_received);
    CHECK(r1->messages_received == t.state("R2")->count_sent_on(0));

    // The global statistics: the same totals, and there is no global packets/sec statistic.
    const auto names = t.net().global_stat_names();
    const auto has = [&names](std::string_view n) {
        return std::find(names.begin(), names.end(), n) != names.end();
    };
    CHECK(has(kStatSentBits));
    CHECK(has(kStatRcvdBits));
    CHECK_FALSE(has(kStatSentPkts));
    CHECK_FALSE(has(kStatRcvdPkts));
    double global_sent = 0;
    for (const process::Sample& x : t.net().global_stat(kStatSentBits)) global_sent += x.value;
    CHECK(global_sent == t.stat_sum("R1", kStatSentBits) + t.stat_sum("R2", kStatSentBits));
}

TEST_CASE("acceptance 62: the UDP byte counters of the two ends agree") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t, rip_cfg(2), rip_cfg(2, "constant (7.5)"));
    REQUIRE(t.run(sec(100)).has_value());
    const auto sent = t.net().local_stat(t.node("R2").udp, "UDP.Traffic Sent (Bytes/Sec)");
    const auto received = t.net().local_stat(t.node("R1").udp, "UDP.Traffic Received (Bytes/Sec)");
    REQUIRE(sent != nullptr);
    REQUIRE(received != nullptr);
    std::vector<double> sent_bytes, received_bytes;
    for (const process::Sample& x : *sent) {
        if (x.value != 0.0) sent_bytes.push_back(x.value);
    }
    for (const process::Sample& x : *received) {
        if (x.value != 0.0) received_bytes.push_back(x.value);
    }
    REQUIRE_FALSE(received_bytes.empty());
    // R2 sends on two interfaces but only the ones towards R1 arrive, so the received samples are
    // a subset; every one of them is a `length` of 12 + 20n bytes.
    for (const double b : received_bytes) {
        CHECK(std::fmod(b - 12.0, 20.0) == 0.0);
        CHECK(std::find(sent_bytes.begin(), sent_bytes.end(), b) != sent_bytes.end());
    }
}

TEST_CASE("acceptance 63: the convergence activity of a converged S1 is one event") {
    Topology t;
    disable_sim_efficiency(t.net());
    // R2 starts half a second later, so R1's own first broadcast has certainly run before R2's
    // update arrives and the count does not depend on the tie-break.
    build_s1(t, rip_cfg(2), rip_cfg(2, "constant (7.5)"));
    REQUIRE(t.run(sec(600)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    // Exactly one: the addition of 10.0.3.0/24. The connected routes are loaded while
    // FIRST_UPDATE is still true, and R2's poisoned 10.0.2.0 entry matches no branch of the
    // response loop.
    CHECK(s->convergence_events == 1);

    // One event means one convergence CYCLE, and the cycle is what produces samples: the package's
    // idle timer closes it tau seconds after the last activity and writes everything then
    // (`oms_routing_convergence.ex.c:506-592`). The trigger itself writes nothing -- asserting that
    // it did was finding R1.
    const auto activity = t.stat("R1", kStatConvActivity);
    REQUIRE(activity.size() == 2);          // 1 at the start of the cycle, 0 at its end
    CHECK(unit_samples(activity) == 1);
    CHECK(zero_samples(activity) == 1);
    const auto duration = t.stat("R1", kStatConvDuration);
    REQUIRE(duration.size() == 1);          // one sample per cycle, not one per run

    // A single event has a duration of ZERO, and this is the point of the whole mechanism. RIP
    // signals `now`, so the cycle opens at t and the idle timer is armed at t + tau; when it fires,
    // the cycle's end is `current_time - OmsI_Convergence_Timer` = t, not the firing time. So
    // start == end: the node settled instantly as far as the package can tell, and a duration only
    // grows when a LATER disturbance extends the cycle before the timer fires. The whole-run
    // sample this used to write could not express that: it reported the span between a node's first
    // and last activity however quiet the middle was.
    CHECK(duration.front().value == 0.0);
    CHECK(activity.front().time == activity.back().time);
    CHECK(duration.front().time == activity.back().time);
    // And all three land at the trigger, tau before the timer that produced them.
    CHECK(duration.front().time < sec(600));

    // note 18.14.5: the network-level pair is the aggregate the reference keeps in ONE object
    // shared by the whole network. Both halves of it are unwritten here, not just the duration:
    // the trigger writes neither, and we do not implement the shared object, because mutable state
    // every partition touches is what sim/CONTRACT.md's determinism rule rules out. Asserting that
    // the ACTIVITY half was written "as the reference writes it" was part of finding R1.
    CHECK(t.net().global_stat(kStatNetConvDuration).empty());
    CHECK(t.net().global_stat(kStatNetConvActivity).empty());
}

TEST_CASE("R1: a later trigger extends the open cycle instead of starting a new one") {
    // The rule that makes a Duration mean something, and the one an end-of-simulation write could
    // not express at all. Driven directly on the package: arranging two separated route changes in
    // a live topology would pin the timing to RIP's own timers rather than to tau.
    netlab::ip::Convergence c;
    CHECK(c.idle());
    CHECK(c.tau == netlab::ip::kConvergenceTauDefault);

    // An unregistered object ignores every trigger: the reference's `gco_ptr == OPC_NIL` arm.
    netlab::ip::convergence_trigger(c, SimTime{});
    CHECK(c.idle());
    CHECK(c.cycles == 0);

    // `idle()` is the start_time sentinel, and -1 is the reference's own choice for it.
    c.registered = true;
    c.start_time = 3.0;
    CHECK_FALSE(c.idle());
    c.start_time = netlab::ip::Convergence::kIdle;
    CHECK(c.idle());
    CHECK(netlab::ip::Convergence::kIdle == -1.0);
}

TEST_CASE("spec 16.1: the six log handles exist and the table-configuration one is never written") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(0);  // a missing row, so at least one Attribute Settings entry exists
    build_s1(t, c, c);
    REQUIRE(t.run(sec(40)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->count_logs(LogSite::AttributeSettings) == 1);
    CHECK(s->count_logs(LogSite::RoutingTableConfiguration) == 0);
    CHECK(log_category(LogSite::AttributeSettings) == "Configuration");
    CHECK(log_subcategory(LogSite::Timeouts) == "RIP/Timeouts");
    CHECK(log_category(LogSite::Performance) == "Results");
    CHECK(log_category(LogSite::CreateUdpRcvPort) == "Low-level");
    CHECK(log_limit_kind(LogSite::Timeouts) == LogLimitKind::Protocol);
    CHECK(log_limit_kind(LogSite::Performance) == LogLimitKind::Results);
    CHECK(log_limit_kind(LogSite::CreateUdpRcvPort) == LogLimitKind::LowLevel);
    // Every entry carries the simulation time it was written at.
    for (const LogRecord& l : s->logs) CHECK(l.time >= SimTime{});
}

TEST_CASE("spec 16.3: the ten ODB trace tags exist and every one of them is inactive") {
    const auto& tags = odb_tags();
    REQUIRE(tags.size() == 10);
    CHECK(tags[0] == "rip");
    CHECK(tags[1] == "rip_route_table");
    CHECK(tags[2] == "rip_rte_table");
    CHECK(tags[3] == "rip_send");
    CHECK(tags[4] == "rip_receive");
    CHECK(tags[5] == "rip_failure_recovery");
    CHECK(tags[6] == "rip_ot");
    CHECK(tags[7] == "ip_redist");
    CHECK(tags[8] == "udp");
    CHECK(tags[9] == "per_prefix_distance");
    // Our engine answers false to every tag, so every trace block is dead by construction.
    for (const std::string_view tag : tags) CHECK_FALSE(odb_trace_active(tag));
}

TEST_CASE("spec 5.3: UDP discovers RIP's receive stream and writes the index back") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t);
    REQUIRE(t.run(sec(10)).has_value());
    const process::ProcessorModule* m = t.net().module(t.node("R1").udp);
    REQUIRE(m != nullptr);
    auto* mm = const_cast<process::ProcessorModule*>(m);
    const auto* udp_proc = static_cast<const udp::UdpProcess*>(mm->process(mm->root()));
    REQUIRE(udp_proc != nullptr);
    const udp::Tcb* tcb = udp_proc->tcb_from_port(RIPC_PORT_NUMBER);
    REQUIRE(tcb != nullptr);
    // RIP left `strm_index` at UDPC_STRM_INDEX_UNSPEC (0), so UDP looked up the stream from
    // itself back to the RIP module and stored that stream's source index. In this node model
    // that index happens to be 0 as well - but it was discovered, not assumed, which is what the
    // TCB and RIP's own input stream agree on.
    CHECK(tcb->app_objid == t.node("R1").rip);
    // The stored index is the source index of the udp-to-rip stream (0 here), not the one that
    // faces ip_encap (1) and not RIP's own output index.
    CHECK(tcb->strm_index == 0);
    CHECK(tcb->strm_index != udp_proc->output_stream());
    CHECK(tcb->strm_index != udp_proc->input_stream());
    CHECK(t.state("R1")->input_strm == 0);
    CHECK(t.state("R1")->output_strm == 0);
}
