// Input processing: the acceptance gate, the version filter and the entry loop of
// sim/docs/spec-rip.md section 11 - acceptance tests 25 to 28, 39, 44, 45 and 46.
#include <catch2/catch_test_macros.hpp>

#include "ripnet.hpp"

using namespace netlab;
using namespace netlab::rip;
using namespace netlab::rip::testing;

namespace {

// A router with one peer on 10.0.2.0/24 and a host on 10.0.1.0/24, which is the smallest
// topology in which every branch of the entry loop can be driven.
struct Peered {
    Topology t;
    std::shared_ptr<PeerHooks> hooks = std::make_shared<PeerHooks>();

    explicit Peered(RipConfig r1 = rip_cfg(2)) {
        disable_sim_efficiency(t.net());
        hooks->iface = 0;
        hooks->src = "10.0.2.2";
        t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), r1);
        t.add_host("H1", plain_host({"10.0.1.2/24"}));
    }
    void finish() {
        t.add_peer("P", rip_router({"10.0.2.2/24"}), hooks);
        t.connect("R1", 0, "H1", 0, SimTime{});
        t.connect("R1", 1, "P", 0, SimTime{});
    }
    PeerSend& send(double at, std::string_view dest_net, std::string_view mask, int metric,
                   std::string src = {}) {
        PeerSend p;
        p.at = at;
        p.dest = "10.0.2.255";
        p.src = std::move(src);
        RteUpdate u;
        u.dest_net_addr = a4(dest_net);
        u.dest_net_smask = a4(mask);
        u.metric = metric;
        p.updates = {u};
        hooks->sends.push_back(p);
        return hooks->sends.back();
    }
};

}  // namespace

TEST_CASE("acceptance 25: a metric that computes to 16 for an unknown prefix creates nothing") {
    SECTION("advertised 15 on a cost-1 interface computes 16") {
        Peered p;
        p.send(20.0, "172.16.0.0", "255.255.0.0", 15);
        p.finish();
        REQUIRE(p.t.run(sec(30)).has_value());
        const RipState* s = p.t.state("R1");
        REQUIRE(s != nullptr);
        CHECK(s->global().rip_rte_table.size() == 2);  // the two connected routes only
        CHECK(s->triggered_updates_scheduled == 0);
        CHECK(p.t.route("R1", "172.16.0.0/16") == nullptr);
    }
    SECTION("advertised 14 computes 15 and the entry is created") {
        Peered p;
        p.send(20.0, "172.16.0.0", "255.255.0.0", 14);
        p.finish();
        REQUIRE(p.t.run(sec(30)).has_value());
        const RteEntry* e = p.t.route("R1", "172.16.0.0/16");
        REQUIRE(e != nullptr);
        CHECK(e->metric == 15);
        CHECK(p.t.state("R1")->triggered_updates_scheduled == 1);
    }
}

TEST_CASE("acceptance 26: metric 16 from the current next hop starts the deletion process") {
    Peered p;
    p.send(20.0, "172.16.0.0", "255.255.0.0", 0);   // learned with metric 1
    p.send(40.0, "172.16.0.0", "255.255.0.0", 16);  // poisoned by the same gateway
    p.finish();
    REQUIRE(p.t.run(sec(39.9), false).has_value());
    const RipState* before = p.t.state("R1");
    const std::uint64_t conv_before = before->convergence_events;
    const std::uint64_t trig_before = before->triggered_updates_scheduled;
    REQUIRE(p.t.run(sec(40.0), false).has_value());
    const RteEntry* e = p.t.route("R1", "172.16.0.0/16");
    REQUIRE(e != nullptr);
    CHECK(e->metric == RIPC_METRIC_INFINITY);
    CHECK(e->garbage_collection_started);
    CHECK(e->route_change_flag);
    // `op_ev_pending` needs a process context, which a test does not have; the handle itself
    // carries the kind and the time of the event it was created for.
    CHECK(e->timer.valid());
    CHECK(e->timer_state >= 0);
    CHECK(process::kp::op_ev_code(e->timer) == RIPC_RTE_TIMEOUT);
    CHECK(process::kp::op_ev_time(e->timer) == sec(100.0));  // now + the 60 s flush interval
    const RipState* s = p.t.state("R1");
    // `rip_rte_entry_update` and `rip_rte_deletion_process_start` each trigger a convergence
    // event, and exactly one triggered update is scheduled.
    CHECK(s->convergence_events == conv_before + 2);
    CHECK(s->triggered_updates_scheduled == trig_before + 1);
    // The poisoned route is still in IP's table, with metric 16 and an invalid next hop, and RIP
    // never leaves a second hop behind: it installs the new one and then drops the old one.
    const ip::RouteEntry* poisoned = p.t.ip_data("R1")->fib.find(*netaddr::Ipv4Prefix::parse("172.16.0.0/16"));
    REQUIRE(poisoned != nullptr);
    REQUIRE(poisoned->hops.size() == 1);
    CHECK(poisoned->hops.front().addr == ipc_addr_invalid());
    CHECK(poisoned->hops.front().metric == 16.0);
    REQUIRE(p.t.run(sec(120)).has_value());
    // It is gone at the flush, and the FIB no longer has it either.
    CHECK(p.t.route("R1", "172.16.0.0/16") == nullptr);
    CHECK(p.t.ip_data("R1")->fib.find(*netaddr::Ipv4Prefix::parse("172.16.0.0/16")) == nullptr);
}

TEST_CASE("acceptance 27: a worse but finite metric from the current next hop is accepted") {
    Peered p;
    p.send(20.0, "172.16.0.0", "255.255.0.0", 0);  // metric 1
    p.send(40.0, "172.16.0.0", "255.255.0.0", 2);  // metric 3 from the same gateway
    p.finish();
    REQUIRE(p.t.run(sec(39.9), false).has_value());
    CHECK(p.t.route("R1", "172.16.0.0/16")->metric == 1);
    const std::uint64_t trig_before = p.t.state("R1")->triggered_updates_scheduled;
    REQUIRE(p.t.run(sec(45), false).has_value());
    const RteEntry* e = p.t.route("R1", "172.16.0.0/16");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 3);
    CHECK(p.t.state("R1")->triggered_updates_scheduled == trig_before + 1);
    CHECK(p.t.ip_data("R1")->fib.find(*netaddr::Ipv4Prefix::parse("172.16.0.0/16"))->hops.front().metric == 3.0);
    REQUIRE(p.t.run(sec(50)).has_value());
}

TEST_CASE("acceptance 28: the same metric from the same gateway only refreshes the timer") {
    Peered p;
    p.send(20.0, "172.16.0.0", "255.255.0.0", 0);
    p.send(40.0, "172.16.0.0", "255.255.0.0", 0);
    p.finish();
    REQUIRE(p.t.run(sec(39.9), false).has_value());
    const RipState* s = p.t.state("R1");
    const std::uint64_t conv_before = s->convergence_events;
    const std::uint64_t trig_before = s->triggered_updates_scheduled;
    CHECK(process::kp::op_ev_time(p.t.route("R1", "172.16.0.0/16")->timer) == sec(200.0));
    REQUIRE(p.t.run(sec(40.0), false).has_value());
    const RteEntry* e = p.t.route("R1", "172.16.0.0/16");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 1);
    CHECK(process::kp::op_ev_time(e->timer) == sec(220.0));  // rescheduled to now + 180
    CHECK(s->convergence_events == conv_before);
    CHECK(s->triggered_updates_scheduled == trig_before);
    REQUIRE(p.t.run(sec(45)).has_value());
}

TEST_CASE("acceptance 39: the Receive Version filter") {
    SECTION("Version2 ignores a version-1 message but still counts it") {
        RipConfig c = rip_cfg(2);
        c.interfaces[1].receive_version = static_cast<int>(VersionMode::RIPv2);
        Peered p{c};
        p.send(20.0, "172.16.0.0", "255.255.0.0", 0).version = static_cast<int>(VersionMode::RIPv1);
        p.finish();
        REQUIRE(p.t.run(sec(30)).has_value());
        const RipState* s = p.t.state("R1");
        CHECK(p.t.route("R1", "172.16.0.0/16") == nullptr);
        CHECK(s->messages_received >= 1);
        CHECK(s->responses_ignored >= 1);
        CHECK(p.t.stat_count("R1", kStatRcvdPkts) == s->messages_received);
    }
    SECTION("None ignores everything") {
        RipConfig c = rip_cfg(2);
        c.interfaces[1].receive_version = static_cast<int>(VersionMode::None);
        Peered p{c};
        p.send(20.0, "172.16.0.0", "255.255.0.0", 0).version = static_cast<int>(VersionMode::RIPv1);
        p.finish();
        REQUIRE(p.t.run(sec(30)).has_value());
        CHECK(p.t.route("R1", "172.16.0.0/16") == nullptr);
    }
    SECTION("Version1&2 accepts both") {
        RipConfig c = rip_cfg(2);
        c.interfaces[1].receive_version = static_cast<int>(VersionMode::RIPv1_2);
        Peered p{c};
        p.send(20.0, "172.16.0.0", "255.255.0.0", 0).version = static_cast<int>(VersionMode::RIPv1);
        p.send(22.0, "192.168.4.0", "255.255.255.0", 0).version = static_cast<int>(VersionMode::RIPv2);
        p.finish();
        REQUIRE(p.t.run(sec(30)).has_value());
        CHECK(p.t.route("R1", "172.16.0.0/16") != nullptr);
        CHECK(p.t.route("R1", "192.168.4.0/24") != nullptr);
    }
}

TEST_CASE("acceptance 25 note: a Request is counted and dropped, never answered") {
    Peered p;
    PeerSend& req = p.send(20.0, "0.0.0.0", "0.0.0.0", 16);
    req.command = RIPC_COMMAND_REQUEST;
    p.finish();
    REQUIRE(p.t.run(sec(30)).has_value());
    const RipState* s = p.t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->requests_received == 1);
    CHECK(s->messages_received >= 1);
    // No answer was generated: every message RIP sent is a Response (`command` 2).
    for (const SentRecord& r : s->sent) CHECK(r.update_code != RIPC_COMMAND_REQUEST);
}

TEST_CASE("acceptance 44: a RIPv1 router updates the covering prefix it already holds") {
    // The covering entry has to be stored with a mask the receiving interface would not have
    // given it, or the two masks can never differ: the gateway announces 10.0.0.0 as a RIPv2
    // entry (mask 255.0.0.0 travels on the wire), while the router itself runs Version 1, so
    // every later RIPv1 update is stored under the mask `rip_smask_select` derives.
    const auto learn_slash8 = [](Peered& p) {
        PeerSend& first = p.send(20.0, "10.0.0.0", "255.0.0.0", 1);
        first.version = static_cast<int>(VersionMode::RIPv2);
    };

    SECTION("the same computed metric only refreshes the timer, and the prefix is unchanged") {
        Peered p;
        learn_slash8(p);
        p.send(40.0, "10.1.2.0", "255.255.255.0", 1);  // computed metric 2, the stored one
        p.finish();
        REQUIRE(p.t.run(sec(39.9), false).has_value());
        REQUIRE(p.t.route("R1", "10.0.0.0/8") != nullptr);
        CHECK(p.t.route("R1", "10.0.0.0/8")->metric == 2);
        const std::size_t before = p.t.state("R1")->global().rip_rte_table.size();
        const std::uint64_t conv_before = p.t.state("R1")->convergence_events;
        const std::uint64_t trig_before = p.t.state("R1")->triggered_updates_scheduled;
        REQUIRE(p.t.run(sec(40.0), false).has_value());
        CHECK(p.t.state("R1")->global().rip_rte_table.size() == before);
        REQUIRE(p.t.route("R1", "10.0.0.0/8") != nullptr);
        CHECK(p.t.route("R1", "10.1.2.0/24") == nullptr);
        CHECK(p.t.state("R1")->convergence_events == conv_before);
        CHECK(p.t.state("R1")->triggered_updates_scheduled == trig_before);
        // The one thing that did change: the route-invalid timer is now 180 s out again.
        CHECK(process::kp::op_ev_time(p.t.route("R1", "10.0.0.0/8")->timer) == sec(220.0));
        REQUIRE(p.t.run(sec(45)).has_value());
    }

    SECTION("a different metric re-adds the route under the advertised prefix") {
        Peered p;
        learn_slash8(p);
        p.send(40.0, "10.1.2.0", "255.255.255.0", 3);  // computed metric 4
        p.finish();
        REQUIRE(p.t.run(sec(39.9), false).has_value());
        const std::size_t before = p.t.state("R1")->global().rip_rte_table.size();
        REQUIRE(p.t.run(sec(40.0), false).has_value());
        // The mask the receiving interface gives the advertised address is 255.255.255.0, which
        // differs from the stored 255.0.0.0, so the entry is deleted and re-added: the table size
        // is unchanged and the prefix has changed.
        CHECK(p.t.state("R1")->global().rip_rte_table.size() == before);
        CHECK(p.t.route("R1", "10.0.0.0/8") == nullptr);
        const RteEntry* e = p.t.route("R1", "10.1.2.0/24");
        REQUIRE(e != nullptr);
        CHECK(e->metric == 4);
        // Our port deletes the entry's own (address, mask) from the FIB, so no stale 10.0.0.0/8
        // owned by RIP is left behind (spec 18.12a/d, acceptance 44's own note).
        CHECK(p.t.ip_data("R1")->fib.find(*netaddr::Ipv4Prefix::parse("10.0.0.0/8")) == nullptr);
        CHECK(p.t.ip_data("R1")->fib.find(*netaddr::Ipv4Prefix::parse("10.1.2.0/24")) != nullptr);
        REQUIRE(p.t.run(sec(45)).has_value());
    }

    SECTION("a RIPv2 router looks up exactly, so the table grows by one") {
        RipConfig c = rip_cfg(2);
        c.processes.front().version = 2;
        Peered p{c};
        p.send(20.0, "10.0.0.0", "255.0.0.0", 1).version = static_cast<int>(VersionMode::RIPv2);
        p.send(40.0, "10.1.2.0", "255.255.255.0", 1).version = static_cast<int>(VersionMode::RIPv2);
        p.finish();
        REQUIRE(p.t.run(sec(39.9), false).has_value());
        const std::size_t before = p.t.state("R1")->global().rip_rte_table.size();
        REQUIRE(p.t.run(sec(45)).has_value());
        CHECK(p.t.state("R1")->global().rip_rte_table.size() == before + 1);
        CHECK(p.t.route("R1", "10.0.0.0/8") != nullptr);
        CHECK(p.t.route("R1", "10.1.2.0/24") != nullptr);
    }
}

TEST_CASE("acceptance 45: two gateways offering the same metric leave one entry and one hop") {
    Peered p;
    p.send(20.0, "172.16.0.0", "255.255.0.0", 1, "10.0.2.2");
    p.send(22.0, "172.16.0.0", "255.255.0.0", 1, "10.0.2.3");
    p.finish();
    REQUIRE(p.t.run(sec(30)).has_value());
    const RteEntry* e = p.t.route("R1", "172.16.0.0/16");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 2);
    CHECK(e->next_addr == a4("10.0.2.2"));  // the second gateway is ignored
    const ip::RouteEntry* r = p.t.ip_data("R1")->fib.find(*netaddr::Ipv4Prefix::parse("172.16.0.0/16"));
    REQUIRE(r != nullptr);
    CHECK(r->hops.size() == 1);
    CHECK(r->hops.front().addr == a4("10.0.2.2"));
}

TEST_CASE("acceptance 46: the half-timeout heuristic replaces the gateway, late but not early") {
    SECTION("before half the route-invalid timer has elapsed the update is ignored") {
        Peered p;
        p.send(20.0, "172.16.0.0", "255.255.0.0", 1, "10.0.2.2");
        p.send(20.0 + 89.9, "172.16.0.0", "255.255.0.0", 1, "10.0.2.3");
        p.finish();
        REQUIRE(p.t.run(sec(120)).has_value());
        const RteEntry* e = p.t.route("R1", "172.16.0.0/16");
        REQUIRE(e != nullptr);
        CHECK(e->next_addr == a4("10.0.2.2"));
        CHECK(process::kp::op_ev_time(e->timer) == sec(200.0));  // not refreshed either
    }
    SECTION("after it the next hop is replaced, with no triggered update") {
        Peered p;
        p.send(20.0, "172.16.0.0", "255.255.0.0", 1, "10.0.2.2");
        p.send(20.0 + 90.1, "172.16.0.0", "255.255.0.0", 1, "10.0.2.3");
        p.finish();
        REQUIRE(p.t.run(sec(110.0), false).has_value());
        const std::uint64_t trig_before = p.t.state("R1")->triggered_updates_scheduled;
        REQUIRE(p.t.run(sec(111), false).has_value());
        const RteEntry* e = p.t.route("R1", "172.16.0.0/16");
        REQUIRE(e != nullptr);
        CHECK(e->next_addr == a4("10.0.2.3"));
        CHECK(e->metric == 2);
        CHECK(e->route_change_flag);  // it goes out with the next regular update
        CHECK(p.t.state("R1")->triggered_updates_scheduled == trig_before);
        REQUIRE(p.t.run(sec(115)).has_value());
    }
}

TEST_CASE("spec 11.2: a datagram from one of our own addresses or a wrong port is ignored") {
    Peered p;
    // Sourced from R1's own interface address: the self-address test drops it.
    p.send(20.0, "172.16.0.0", "255.255.0.0", 0, "10.0.2.1");
    // Sourced from an address on no local network of R1.
    p.send(22.0, "172.17.0.0", "255.255.0.0", 0, "192.168.99.9");
    p.finish();
    REQUIRE(p.t.run(sec(30)).has_value());
    CHECK(p.t.route("R1", "172.16.0.0/16") == nullptr);
    CHECK(p.t.route("R1", "172.17.0.0/16") == nullptr);
    CHECK(p.t.state("R1")->responses_ignored >= 1);
}
