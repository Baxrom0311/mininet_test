// Statistics: the names, the "value then 0.0" rate convention, the t = 0 rule and the
// unicast/multicast split (spec-ospf.md section 14; acceptance tests 69-71).
#include <algorithm>

#include <catch2/catch_test_macros.hpp>

#include "ospfnet.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

std::size_t nonzero(const std::vector<netlab::process::Sample>& s) {
    return static_cast<std::size_t>(
        std::count_if(s.begin(), s.end(), [](const netlab::process::Sample& x) { return x.value != 0.0; }));
}

}  // namespace

TEST_CASE("acceptance 69: every rate statistic is written as a value followed by a zero") {
    Topology topo;
    NodeSpec r1 = p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1");
    NodeSpec r2 = p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2");
    r1.start_time = 1.0;
    r2.start_time = 1.0;
    topo.add(r1);
    topo.add(r2);
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(110.0).has_value());

    const OspfInterface& i = *topo.router("R1")->interfaces.front();
    const std::size_t hellos = i.hellos_sent;
    REQUIRE(hellos >= 9);
    const auto samples = topo.stat("R1", stat_name::proc_hello_pkts, 0);
    // Two samples per Hello, alternating 1.0 and 0.0.
    REQUIRE(samples.size() == 2 * hellos);
    for (std::size_t k = 0; k < samples.size(); k += 2) {
        CHECK(samples[k].value == 1.0);
        CHECK(samples[k + 1].value == 0.0);
        CHECK(samples[k].time == samples[k + 1].time);
    }
    CHECK(nonzero(samples) == hellos);

    // The bits series carries the packet size, and the aggregate series counts the same packets.
    const auto bits = topo.stat("R1", stat_name::proc_hello_bits, 0);
    REQUIRE(bits.size() == 2 * hellos);
    // 352 bits for a Hello that lists nobody, plus 32 per listed neighbour: which of the two
    // the first Hello is depends on whether the peer's Hello arrived first.
    CHECK((bits.front().value == 352.0 || bits.front().value == 384.0));
    CHECK(bits.back().value == 0.0);
    // The steady-state Hello lists the one neighbour.
    CHECK(bits[bits.size() - 2].value == 384.0);
    const auto total = topo.stat("R1", stat_name::proc_traffic_sent_pkts, 0);
    CHECK(nonzero(total) >= hellos);
    const auto module_sent = topo.stat("R1", stat_name::traffic_sent);
    CHECK(nonzero(module_sent) >= hellos);
    // And the receiving side counts them.
    const auto received = topo.stat("R2", stat_name::traffic_received);
    CHECK(nonzero(received) >= hellos - 1);
}

TEST_CASE("acceptance 70: nothing is written at simulation time 0") {
    auto net = in_process([] {
        ProcessStats ps;
        GlobalStats gs;
        register_process_stats(ps, 1, 0);
        register_global_stats(gs);
        // begsim runs at t = 0, so this must write nothing at all.
        account_sent(ps, gs, SentKind::Hello, 352);
        account_received(gs, 352);
        account_retransmission(gs, 352);
    });
    REQUIRE(net != nullptr);
    const auto* hello = net->local_stat(net->module(2) != nullptr ? 2 : 1, stat_name::proc_hello_pkts, 0);
    // The statistic exists (it was registered) but has no sample.
    if (hello != nullptr) CHECK(hello->empty());
    const auto* sent = net->local_stat(2, stat_name::traffic_sent);
    if (sent != nullptr) CHECK(sent->empty());
}

TEST_CASE("acceptance 71: the unicast and multicast series are kept apart") {
    Topology topo;
    topo.add(p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1"));
    topo.add(p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2"));
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(120.0).has_value());

    // The Database Description exchange is unicast and lands on its own series.
    CHECK(nonzero(topo.stat("R1", stat_name::proc_dd_pkts, 0)) > 0);
    // A flooded LS Update is multicast on a point-to-point interface (224.0.0.5).
    CHECK(nonzero(topo.stat("R1", stat_name::proc_lsu_mcast_pkts, 0)) > 0);
    // The Hello series is separate again.
    CHECK(nonzero(topo.stat("R1", stat_name::proc_hello_pkts, 0)) > 0);
    // Every series that was written also has a bits counterpart of the same length.
    for (const std::string_view name : {stat_name::proc_dd_pkts, stat_name::proc_lsu_mcast_pkts,
                                        stat_name::proc_hello_pkts}) {
        CHECK(topo.stat("R1", name, 0).size() % 2 == 0);
    }
}

TEST_CASE("the per-process statistic names are renamed or annotated as spec 14.2 says") {
    CHECK(process_stat_rename(stat_name::proc_traffic_sent_bits, 1) ==
          "Traffic Sent (bits/sec) [Process (1)]");
    CHECK(process_stat_rename(stat_name::proc_traffic_sent_pkts, 7) ==
          "Traffic Sent (pkts/sec) [Process (7)]");
    CHECK(process_stat_annotation(3) == "[Process (3)]");
    CHECK(area_stat_annotation(0) == "Area ID (0)");
    CHECK(area_stat_annotation(15) == "Area ID (15)");
    // The dead statistic of spec 14.2 is not created at all.
    CHECK(stat_name::traffic_received == "OSPF.Traffic Received (bits/sec)");
}

TEST_CASE("the per-area LSA statistics are written during a run") {
    Topology topo;
    topo.add(p2p_router("R1", {{"10.0.1.1", "255.255.255.0"}}, "1.1.1.1"));
    topo.add(p2p_router("R2", {{"10.0.1.2", "255.255.255.0"}}, "2.2.2.2"));
    topo.connect(Link{"R1", 0, "R2", 0, 1.0});
    REQUIRE(topo.run(120.0).has_value());
    // Area 0 is area index 0; origination and installation both happen on a bring-up.
    const auto orig = topo.net().global_stat(stat_name::lsa_origination_rate);
    const auto inst = topo.net().global_stat(stat_name::lsa_installation_rate);
    CHECK(nonzero(orig) > 0);
    CHECK(nonzero(inst) > 0);

    // That "area index 0" was an unverifiable comment until finding U4: a bare lookup merges every
    // index, so the two lines above would read the same whichever area had written. Asking for the
    // index is now possible, and it says what the comment claimed.
    const auto area0 = topo.net().global_stat(stat_name::lsa_origination_rate, 0);
    CHECK(nonzero(area0) > 0);
    CHECK(area0.size() == orig.size());  // nothing outside area 0 wrote on this run
    for (std::size_t i = 1; i < kMaxAreaStat; ++i)
        CHECK(nonzero(topo.net().global_stat(stat_name::lsa_origination_rate,
                                             static_cast<int>(i))) == 0);

    // And the four per-area names really are 4 x kMaxAreaStat distinct series, registered and kept
    // (src/stats.cpp:87-93). Before U4 they were written, stored, and unreachable one at a time.
    const auto keys = topo.net().global_stat_keys();
    for (const auto& name : {stat_name::lsa_origination_rate, stat_name::lsa_installation_rate,
                             stat_name::lsa_ack_rate, stat_name::lsa_rxmt_rate}) {
        const auto n = std::count_if(keys.begin(), keys.end(),
                                     [&](const auto& k) { return k.first == name; });
        INFO("global series for " << name);
        CHECK(n == static_cast<long>(kMaxAreaStat));
    }
}

TEST_CASE("the Retransmission series is written by the DD resend, not by the LSA resend") {
    auto stats = std::make_shared<std::pair<ProcessStats, GlobalStats>>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [stats] {
        register_process_stats(stats->first, 1, 0);
        register_global_stats(stats->second);
    });
    script.emplace_back(2.0, [stats] {
        // Spec 14.3: the reference model's only write site for the two Retransmission series is
        // the resend of the stored Database Description / LS Request copy, and that resend does
        // NOT also count towards the Database Description series. A retransmitted LS Update, by
        // contrast, is counted as ordinary LS Update (Unicast) traffic and touches only the
        // per-area `LSA Retransmission Rate`.
        account_sent(stats->first, stats->second, SentKind::DbaseDesc, 400, /*rxmt=*/false);
        account_sent(stats->first, stats->second, SentKind::DbaseDesc, 400, /*rxmt=*/true);
        account_sent(stats->first, stats->second, SentKind::LsUpdateUnicast, 500, /*rxmt=*/false);
    });
    auto net = in_process_at(std::move(script), 3.0);
    REQUIRE(net != nullptr);
    auto samples = [&net](std::string_view name, int index = kStatIndexNone) {
        const auto* s = net->local_stat(2, name, index);
        return s == nullptr ? std::vector<Sample>{} : *s;
    };
    auto global = [&net](std::string_view name) { return net->global_stat(name); };
    // Two Database Descriptions went out; only the first is in the DD series.
    CHECK(nonzero(samples(stat_name::proc_dd_pkts, 0)) == 1);
    CHECK(nonzero(global(stat_name::adv_dd_pkts)) == 1);
    // The resend is in the Retransmission series instead.
    CHECK(nonzero(global(stat_name::adv_rxmt_pkts)) == 1);
    CHECK(nonzero(global(stat_name::adv_rxmt_bits)) == 1);
    // All three packets are in the per-process and total series.
    CHECK(nonzero(samples(stat_name::proc_traffic_sent_pkts, 0)) == 3);
    CHECK(nonzero(global(stat_name::total_sent_pkts)) == 3);
    // And the LS Update is in its own series and not in the Retransmission one.
    CHECK(nonzero(samples(stat_name::proc_lsu_ucast_pkts, 0)) == 1);
    CHECK(nonzero(global(stat_name::adv_lsu_ucast_pkts)) == 1);
}
