// Output processing: sim/docs/spec-rip.md section 10 and acceptance tests 12, 13, 29 to 38 and
// 47 to 51.
#include <catch2/catch_test_macros.hpp>
#include <cmath>

#include <algorithm>

#include "ripnet.hpp"

using namespace netlab;
using namespace netlab::rip;
using namespace netlab::rip::testing;

namespace {
// The last message RIP sent on `iface`, or nullptr.
const SentRecord* last_on(const RipState& s, std::int32_t iface) {
    const SentRecord* out = nullptr;
    for (const SentRecord& r : s.sent) {
        if (r.iface == iface) out = &r;
    }
    return out;
}
std::size_t count_on(const RipState& s, std::int32_t iface) {
    return static_cast<std::size_t>(
        std::count_if(s.sent.begin(), s.sent.end(), [iface](const SentRecord& r) { return r.iface == iface; }));
}
}  // namespace

TEST_CASE("acceptance 29: split horizon with poison reverse advertises 0, 16, 16") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t);
    REQUIRE(t.run(sec(40)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    const SentRecord* m = last_on(*s, 1);
    REQUIRE(m != nullptr);
    REQUIRE(m->updates.size() == 3);
    CHECK(m->updates[0].dest_net_addr == a4("10.0.1.0"));
    CHECK(m->updates[1].dest_net_addr == a4("10.0.2.0"));
    CHECK(m->updates[2].dest_net_addr == a4("10.0.3.0"));
    CHECK(m->updates[0].metric == 0);
    CHECK(m->updates[1].metric == 16);
    CHECK(m->updates[2].metric == 16);
    CHECK(m->bits == 512);
}

TEST_CASE("acceptance 30: split horizon suppresses instead of poisoning") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(2);
    for (IfaceRowConfig& r : c.interfaces) r.advertisement_mode = static_cast<int>(AdvertiseMode::SplitHorizon);
    build_s1(t, c, c);
    REQUIRE(t.run(sec(40)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    const SentRecord* m = last_on(*s, 1);
    REQUIRE(m != nullptr);
    REQUIRE(m->updates.size() == 1);
    CHECK(m->updates[0].dest_net_addr == a4("10.0.1.0"));
    CHECK(m->updates[0].metric == 0);
    CHECK(m->bits == 192);
}

TEST_CASE("acceptance 31: No Filtering advertises the actual metrics") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(2);
    for (IfaceRowConfig& r : c.interfaces) r.advertisement_mode = static_cast<int>(AdvertiseMode::Actual);
    build_s1(t, c, c);
    REQUIRE(t.run(sec(40)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    const SentRecord* m = last_on(*s, 1);
    REQUIRE(m != nullptr);
    REQUIRE(m->updates.size() == 3);
    CHECK(m->updates[0].metric == 0);
    CHECK(m->updates[1].metric == 0);
    CHECK(m->updates[2].metric == 1);
}

TEST_CASE("acceptance 34: Version 1 broadcasts with mask 0.0.0.0 on ports 520/520") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t);
    REQUIRE(t.run(sec(40)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    for (const SentRecord& r : s->sent) {
        CHECK(r.dest == (r.iface == 0 ? a4("10.0.1.255") : a4("10.0.2.255")));
        for (const RteUpdate& u : r.updates) {
            CHECK(u.dest_net_smask == netaddr::Ipv4Address{});
            CHECK(u.update_version == 1);
            CHECK(u.route_tag == RIPC_INVAL_TAG);
        }
    }
    // The UDP datagram of a RIP message is 8 bytes larger than the RIP packet, and UDP recorded
    // one `length` sample of 12 + 20n bytes per message (acceptance 62).
    const auto bytes = t.net().local_stat(t.node("R1").udp, "UDP.Traffic Sent (Bytes/Sec)");
    REQUIRE(bytes != nullptr);
    const auto nonzero = std::count_if(bytes->begin(), bytes->end(), [](const process::Sample& x) {
        return x.value != 0.0;
    });
    CHECK(static_cast<std::size_t>(nonzero) == s->messages_sent);
    for (const process::Sample& x : *bytes) {
        if (x.value == 0.0) continue;
        CHECK(x.value >= 12 + 20);
        CHECK(std::fmod(x.value - 12, 20.0) == 0.0);
    }
}

TEST_CASE("acceptance 35: Version 2 sends to 224.0.0.9 with the interface index in the ICI") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(2);
    c.processes.front().version = 2;
    build_s1(t, c, c);
    REQUIRE(t.run(sec(10)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    REQUIRE_FALSE(s->sent.empty());
    for (const SentRecord& r : s->sent) {
        CHECK(r.dest == ripc_mcast_address());
        for (const RteUpdate& u : r.updates) {
            CHECK(u.update_version == 2);
            CHECK(u.route_tag == RIPC_VAL_TAG);
            CHECK(u.dest_net_smask == a4("255.255.255.0"));
        }
    }
    // One message per Active interface, each naming its own interface index (the `strm_index`
    // field of the command ICI, which is what UDP turns into the multicast port).
    CHECK(count_on(*s, 0) == 1);
    CHECK(count_on(*s, 1) == 1);
}

TEST_CASE("acceptance 36 and 37: Version1&2 and the two Send Styles") {
    SECTION("Broadcast: one message per range, carrying version-2 entries") {
        Topology t;
        disable_sim_efficiency(t.net());
        RipConfig c = rip_cfg(2);
        for (IfaceRowConfig& r : c.interfaces) r.send_version = static_cast<int>(VersionMode::RIPv1_2);
        build_s1(t, c, c);
        REQUIRE(t.run(sec(7.5)).has_value());
        const RipState* s = t.state("R1");
        REQUIRE(s != nullptr);
        CHECK(count_on(*s, 1) == 1);
        const SentRecord* m = last_on(*s, 1);
        REQUIRE(m != nullptr);
        CHECK(m->dest == a4("10.0.2.255"));
        for (const RteUpdate& u : m->updates) CHECK(u.update_version == 2);
    }
    SECTION("Broadcast & Multicast: two messages per range, both to the broadcast address") {
        Topology t;
        disable_sim_efficiency(t.net());
        RipConfig c = rip_cfg(2);
        for (IfaceRowConfig& r : c.interfaces) r.send_version = static_cast<int>(VersionMode::RIPv1_2);
        c.processes.front().send_style = static_cast<int>(Compat::Both);
        build_s1(t, c, c);
        // Up to the first regular update only: a triggered update would add two more messages.
        REQUIRE(t.run(sec(7.5)).has_value());
        const RipState* s = t.state("R1");
        REQUIRE(s != nullptr);
        REQUIRE(count_on(*s, 1) == 2);
        std::vector<const SentRecord*> on1;
        for (const SentRecord& r : s->sent) {
            if (r.iface == 1) on1.push_back(&r);
        }
        REQUIRE(on1.size() == 2);
        CHECK(on1[0]->dest == a4("10.0.2.255"));
        CHECK(on1[1]->dest == a4("10.0.2.255"));
        CHECK(on1[0]->bits == on1[1]->bits);
        REQUIRE_FALSE(on1[0]->updates.empty());
        CHECK(on1[0]->updates.front().update_version == 2);
        CHECK(on1[0]->updates.front().dest_net_smask == a4("255.255.255.0"));
        CHECK(on1[1]->updates.front().update_version == 1);
        // The compatibility copy's mask is the reference's IPC_ADDR_INVALID sentinel, not the
        // 0.0.0.0 the main RIPv1 path writes (spec 10.5, note 18.14.7).
        CHECK(on1[1]->updates.front().dest_net_smask == ipc_addr_invalid());
        CHECK(on1[1]->updates.front().route_tag == RIPC_INVAL_TAG);
    }
}

TEST_CASE("acceptance 38: Send Version None sends nothing and still receives") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(2);
    c.interfaces[1].send_version = static_cast<int>(VersionMode::None);
    build_s1(t, c, rip_cfg(2));
    REQUIRE(t.run(sec(40)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(count_on(*s, 1) == 0);
    CHECK(count_on(*s, 0) > 0);
    // It still receives: R2's updates reach it and its table holds R2's subnet.
    CHECK(s->messages_received > 0);
    CHECK(t.route("R1", "10.0.3.0/24") != nullptr);
}

TEST_CASE("acceptance 47 and 48: Silent Mode on one interface and on every interface") {
    SECTION("47: one silent interface") {
        Topology t;
        disable_sim_efficiency(t.net());
        RipConfig c = rip_cfg(2);
        c.interfaces[1].silent_mode = true;
        build_s1(t, c, rip_cfg(2));
        REQUIRE(t.run(sec(40)).has_value());
        const RipState* s = t.state("R1");
        REQUIRE(s != nullptr);
        CHECK(s->ifaces[1].operational_mode == OperationalMode::ListenOnly);
        CHECK(count_on(*s, 1) == 0);
        CHECK(count_on(*s, 0) > 0);
        CHECK(t.route("R1", "10.0.3.0/24") != nullptr);
    }
    SECTION("48: every interface silent") {
        Topology t;
        disable_sim_efficiency(t.net());
        RipConfig c = rip_cfg(2);
        for (IfaceRowConfig& r : c.interfaces) r.silent_mode = true;
        build_s1(t, c, rip_cfg(2));
        REQUIRE(t.run(sec(600)).has_value());
        const RipState* s = t.state("R1");
        REQUIRE(s != nullptr);
        CHECK(s->global().silent_process);
        CHECK(s->messages_sent == 0);
        CHECK(s->count_logs(LogSite::AttributeSettings) == 1);
        // Exactly one regular-update event is still scheduled and still fires: the first one,
        // which `rip_init_rte_table` schedules without consulting SILENT_PROCESS. Its broadcast
        // finds no Active interface and no successor is scheduled.
        CHECK(s->regular_updates_fired == 1);
        CHECK(s->triggered_updates_scheduled == 0);
    }
}

TEST_CASE("acceptance 50 and 51: a Triggered Extension interface") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig r1 = rip_cfg(2);
    r1.interfaces[1].triggered_extension = true;
    RipConfig r2 = rip_cfg(2);
    r2.interfaces[0].silent_mode = true;  // so R1 never learns anything and never triggers
    build_s1(t, r1, r2);
    REQUIRE(t.run(sec(600)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->ifaces[1].triggered_mode);
    // Exactly one message on the triggered interface - the very first update, sent because
    // FIRST_UPDATE is still true - against 20 on the ordinary one.
    CHECK(count_on(*s, 1) == 1);
    CHECK(count_on(*s, 0) == 20);
    CHECK(s->route_timeouts == 0);
    CHECK(s->count_logs(LogSite::Timeouts) == 0);
}

TEST_CASE("acceptance 51: a route learned on a triggered interface is permanent and never ages") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig r1 = rip_cfg(2);
    r1.interfaces[1].triggered_extension = true;
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), r1);
    t.add_host("H1", plain_host({"10.0.1.2/24"}));
    auto hooks = std::make_shared<PeerHooks>();
    hooks->iface = 0;
    hooks->src = "10.0.2.2";
    PeerSend p;
    p.at = 20.0;  // one single update, then the neighbour is quiet for the rest of the run
    p.dest = "10.0.2.255";
    RteUpdate u;
    u.dest_net_addr = a4("172.16.0.0");
    u.dest_net_smask = a4("255.255.0.0");
    u.metric = 1;
    p.updates = {u};
    hooks->sends.push_back(p);
    t.add_peer("P", rip_router({"10.0.2.2/24"}), hooks);
    t.connect("R1", 0, "H1", 0, SimTime{});
    t.connect("R1", 1, "P", 0, SimTime{});
    REQUIRE(t.run(sec(600)).has_value());
    const RteEntry* e = t.route("R1", "172.16.0.0/16");
    REQUIRE(e != nullptr);
    CHECK(e->permanent);
    CHECK(e->metric == 2);  // the advertised 1 plus the receiving interface's Cost of 1
    // A permanent route never gets a timer at all, so the handle was never even created.
    CHECK_FALSE(e->timer.valid());
    CHECK(e->timer_state == -1);
    CHECK(t.state("R1")->route_timeouts == 0);
    CHECK(t.state("R1")->count_logs(LogSite::Timeouts) == 0);
}

TEST_CASE("acceptance 12: 60 advertisable entries split into three messages") {
    Topology t;
    disable_sim_efficiency(t.net());
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), rip_cfg(2));
    t.add_host("H1", plain_host({"10.0.1.2/24"}));
    auto hooks = std::make_shared<PeerHooks>();
    hooks->iface = 0;
    hooks->src = "10.0.2.2";
    // 58 prefixes, so that with the two connected routes R1's table holds 60 advertisable
    // entries. Each one is in its own classful network (11.0.0.0 .. 68.0.0.0), because a RIPv1
    // update is stored under the classful mask of its destination (spec 8.8) and several /16s of
    // one major network would collapse into a single entry.
    for (int m = 0; m < 3; ++m) {
        PeerSend p;
        p.at = 20.0 + static_cast<double>(m);
        p.dest = "10.0.2.255";
        const int count = m == 2 ? 18 : 20;
        for (int k = 0; k < count; ++k) {
            const int index = 11 + m * 20 + k;
            RteUpdate u;
            u.dest_net_addr = a4(std::to_string(index) + ".0.0.0");
            u.dest_net_smask = a4("255.0.0.0");
            u.metric = 1;
            p.updates.push_back(u);
        }
        hooks->sends.push_back(p);
    }
    t.add_peer("P", rip_router({"10.0.2.2/24"}), hooks);
    t.connect("R1", 0, "H1", 0, SimTime{});
    t.connect("R1", 1, "P", 0, SimTime{});
    REQUIRE(t.run(sec(100)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->global().rip_rte_table.size() == 60);
    // The regular update at 97 s carries the whole table on interface 0: 25, 25 and 10 entries.
    std::vector<const SentRecord*> last;
    for (const SentRecord& r : s->sent) {
        if (r.iface == 0 && r.update_code == RIPC_REGULAR_ROUTE_UPDATE && r.time == sec(97.0)) last.push_back(&r);
    }
    REQUIRE(last.size() == 3);
    CHECK(last[0]->updates.size() == 25);
    CHECK(last[1]->updates.size() == 25);
    CHECK(last[2]->updates.size() == 10);
    CHECK(last[0]->bits == 4032);
    CHECK(last[1]->bits == 4032);
    CHECK(last[2]->bits == 1632);
}

TEST_CASE("acceptance 13: a triggered update with nothing to say sends no message") {
    Topology t;
    disable_sim_efficiency(t.net());
    // Split Horizon (not poison reverse) on the interface the change arrives on: the only changed
    // entry is suppressed there, so that interface sends no message at all while the other does.
    RipConfig r1 = rip_cfg(2);
    for (IfaceRowConfig& r : r1.interfaces) r.advertisement_mode = static_cast<int>(AdvertiseMode::SplitHorizon);
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), r1);
    t.add_host("H1", plain_host({"10.0.1.2/24"}));
    auto hooks = std::make_shared<PeerHooks>();
    hooks->iface = 0;
    hooks->src = "10.0.2.2";
    PeerSend p;
    p.at = 20.0;
    p.dest = "10.0.2.255";
    RteUpdate u;
    u.dest_net_addr = a4("172.16.0.0");
    u.dest_net_smask = a4("255.255.0.0");
    u.metric = 1;
    p.updates = {u};
    hooks->sends.push_back(p);
    t.add_peer("P", rip_router({"10.0.2.2/24"}), hooks);
    t.connect("R1", 0, "H1", 0, SimTime{});
    t.connect("R1", 1, "P", 0, SimTime{});
    REQUIRE(t.run(sec(30)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    REQUIRE(s->triggered_updates_fired == 1);
    const auto triggered_on = [s](std::int32_t iface) {
        return std::count_if(s->sent.begin(), s->sent.end(), [iface](const SentRecord& r) {
            return r.iface == iface && r.update_code == RIPC_TRIGGERED_UPDATE;
        });
    };
    CHECK(triggered_on(0) == 1);  // the changed route is advertised towards H1
    CHECK(triggered_on(1) == 0);  // ... and suppressed back towards the neighbour, so no message
}

TEST_CASE("acceptance 49: an unconnected interface is disabled but keeps its connected route") {
    Topology t;
    disable_sim_efficiency(t.net());
    // IF0 has no link at all, which IP reports as Unconnected (its own spec 6.3) and RIP turns
    // into a disabled interface (spec 4.8): the model's "passive interface".
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), rip_cfg(2));
    t.add("R2", rip_router({"10.0.2.2/24", "10.0.3.1/24"}), rip_cfg(2, "constant (8.0)"));
    t.add_host("H2", plain_host({"10.0.3.2/24"}));
    t.connect("R1", 1, "R2", 0, SimTime{});
    t.connect("R2", 1, "H2", 0, SimTime{});
    REQUIRE(t.run(sec(40)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->ifaces[0].operational_mode == OperationalMode::Disabled);
    CHECK_FALSE(s->ifaces[0].triggered_mode);
    CHECK(s->ifaces[1].operational_mode == OperationalMode::Active);
    CHECK(s->count_sent_on(0) == 0);
    CHECK(s->count_sent_on(1) > 0);
    // Its connected route is in the RIP table all the same, and it is advertised on the other
    // interface - where R2 duly learns it.
    const RteEntry* own = t.route("R1", "10.0.1.0/24");
    REQUIRE(own != nullptr);
    CHECK(own->metric == 0);
    CHECK(own->intf_rcvd == 0);
    const RteEntry* learned = t.route("R2", "10.0.1.0/24");
    REQUIRE(learned != nullptr);
    CHECK(learned->metric == 1);
}
