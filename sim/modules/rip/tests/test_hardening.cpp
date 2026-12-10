// Regression tests for the defects the three independent reviews of this module found. Each
// case fails on the code as it stood before the fix named in its comment; the numbered notes
// are the notes of sim/docs/spec-rip.md sections 18.12 and 18.14.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "ripnet.hpp"

using namespace netlab;
using namespace netlab::rip;
using namespace netlab::rip::testing;

namespace {

// How many regular updates the node fired, and the times it sent on.
std::vector<double> regular_update_times(const RipState& s) {
    std::vector<double> out;
    for (const SentRecord& r : s.sent) {
        if (r.update_code != RIPC_REGULAR_ROUTE_UPDATE) continue;
        const double at = r.time.seconds();
        if (out.empty() || out.back() != at) out.push_back(at);
    }
    return out;
}

// A one-router topology with a scripted neighbour on IF0 and a host on IF1, so both of R1's
// interfaces are connected and the test owns everything that arrives.
struct PeerFixture {
    Topology t{};
    std::shared_ptr<PeerHooks> peer = std::make_shared<PeerHooks>();

    explicit PeerFixture(RipConfig cfg = rip_cfg(2)) {
        disable_sim_efficiency(t.net());
        t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24"}), cfg);
        peer->iface = 0;
        peer->src = "10.0.1.2";
    }
    // Call once, after the sends have been pushed: the peer process reads its script in init.
    void finish(const SimTime delay = SimTime{}) {
        t.add_peer("P", rip_router({"10.0.1.2/24"}), peer);
        t.add_host("H2", plain_host({"10.0.2.2/24"}));
        t.connect("R1", 0, "P", 0, delay);
        t.connect("R1", 1, "H2", 0, delay);
    }
    void advertise(double at, std::string_view dest, std::string_view mask, int metric, int version = 2) {
        PeerSend p;
        p.at = at;
        p.dest = "10.0.1.255";
        p.version = version;
        RteUpdate u;
        u.dest_net_addr = a4(dest);
        u.dest_net_smask = a4(mask);
        u.metric = metric;
        p.updates = {u};
        peer->sends.push_back(p);
    }
};

}  // namespace

// ---- note 18.12n: the on-wire metric cannot overflow the arithmetic --------------------------

TEST_CASE("18.12n: rip_metric_add saturates instead of overflowing") {
    CHECK(rip_metric_add(std::numeric_limits<int>::max(), 1) == RIPC_METRIC_INFINITY);
    CHECK(rip_metric_add(std::numeric_limits<int>::max(), std::numeric_limits<int>::max()) ==
          RIPC_METRIC_INFINITY);
    CHECK(rip_metric_add(std::numeric_limits<int>::min(), -1) == 0);
    CHECK(rip_metric_add(-5, 1) == 0);
    // Everything the protocol can carry is unchanged: min(advertised + cost, 16).
    CHECK(rip_metric_add(0, 1) == 1);
    CHECK(rip_metric_add(0, 3) == 3);
    CHECK(rip_metric_add(15, 1) == 16);
    CHECK(rip_metric_add(16, 1) == RIPC_METRIC_INFINITY);
}

TEST_CASE("18.12n: a decoded metric outside 0..16 drops the entry") {
    const auto encoded_with = [](std::int64_t metric) {
        RteUpdate u;
        u.dest_net_addr = a4("172.17.0.0");
        u.dest_net_smask = a4("255.255.0.0");
        u.metric = static_cast<int>(metric);
        u.update_version = 2;
        return encode_updates({u});
    };
    // 0x7FFFFFFF, 0xFFFFFFFF (-1) and 17 are not RIP metrics: the entry never reaches the model.
    for (const std::int64_t bad : {std::int64_t{2147483647}, std::int64_t{-1}, std::int64_t{17},
                                   std::int64_t{std::numeric_limits<int>::min()}}) {
        const packet::Bytes blob = encoded_with(bad);
        REQUIRE(blob.size() == 20);
        CHECK(decode_updates(blob, 1, 2).empty());
    }
    // 0 and 16 are both carried: the reference advertises 0 for a connected route.
    for (const std::int64_t good : {std::int64_t{0}, std::int64_t{1}, std::int64_t{16}}) {
        const RteUpdateSet back = decode_updates(encoded_with(good), 1, 2);
        REQUIRE(back.size() == 1);
        CHECK(back.front().metric == static_cast<int>(good));
    }
}

TEST_CASE("18.12n: a hostile metric off the wire installs no route and no negative metric") {
    for (const int bad : {2147483647, -1, 17}) {
        PeerFixture f;
        f.advertise(20.0, "172.17.0.0", "255.255.0.0", bad);
        f.finish();
        REQUIRE(f.t.run(sec(60)).has_value());
        const RteEntry* e = f.t.route("R1", "172.17.0.0/16");
        CHECK(e == nullptr);  // the entry was dropped in the codec
        // and nothing R1 ever sent carries a metric outside the protocol's range
        const RipState* s = f.t.state("R1");
        REQUIRE(s != nullptr);
        for (const SentRecord& r : s->sent) {
            for (const RteUpdate& u : r.updates) {
                CHECK(u.metric >= 0);
                CHECK(u.metric <= RIPC_METRIC_INFINITY);
            }
        }
    }
}

// ---- note 18.12o: a learned route is never a connected one ------------------------------------

TEST_CASE("18.12o: an interface Cost of 0 still gives a learned route metric 1") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig r1 = rip_cfg(2);
    r1.interfaces[1].cost = 0;
    build_s1(t, r1, rip_cfg(2));
    // A non-final run leaves the pending events in place, so the route-invalid timer can be
    // inspected.
    REQUIRE(t.run(sec(40), false).has_value());
    const RteEntry* e = t.route("R1", "10.0.3.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 1);
    CHECK(e->next_addr == a4("10.0.2.2"));
    CHECK_FALSE(rte_entry_is_directly_connected(*e));
    // A normal ageable route: it has a route-invalid timer in the future, unlike a connected
    // route, whose timer is killed on the spot.
    CHECK(e->timer.valid());
    CHECK(process::kp::op_ev_time(e->timer) > sec(40));
    CHECK(process::kp::op_ev_code(e->timer) == RIPC_RTE_TIMEOUT);
    // R1 never announces someone else's subnet at metric 0.
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    for (const SentRecord& r : s->sent) {
        for (const RteUpdate& u : r.updates) {
            if (u.dest_net_addr == a4("10.0.3.0")) CHECK(u.metric >= 1);
        }
    }
    // R1's own subnets are still metric 0.
    const RteEntry* own = t.route("R1", "10.0.2.0/24");
    REQUIRE(own != nullptr);
    CHECK(own->metric == 0);
    CHECK(rte_entry_is_directly_connected(*own));
    CHECK_FALSE(own->timer.valid());  // a connected route never ages
    REQUIRE(t.run(sec(45)).has_value());
}

TEST_CASE("18.12o: an advertised metric of 0 with a Cost of 0 is an ageable route, not connected") {
    RipConfig c = rip_cfg(2);
    c.interfaces[0].cost = 0;
    PeerFixture f{c};
    f.advertise(20.0, "172.16.0.0", "255.255.0.0", 0);
    f.finish();
    REQUIRE(f.t.run(sec(60), false).has_value());
    const RteEntry* e = f.t.route("R1", "172.16.0.0/16");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 1);
    CHECK_FALSE(rte_entry_is_directly_connected(*e));
    CHECK(e->timer.valid());
    CHECK(process::kp::op_ev_time(e->timer) == sec(20.0 + kRouteInvalidDefault));
    const RipState* s = f.t.state("R1");
    REQUIRE(s != nullptr);
    for (const SentRecord& r : s->sent) {
        for (const RteUpdate& u : r.updates) {
            if (u.dest_net_addr == a4("172.16.0.0")) CHECK(u.metric != 0);
        }
    }
    REQUIRE(f.t.run(sec(65)).has_value());
}

// ---- note 18.12q: a non-positive Update Interval ----------------------------------------------

TEST_CASE("18.12q: an Update Interval of 0 falls back to 30 seconds with one log entry") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(2);
    c.processes.front().timers.update_interval = 0.0;
    build_s1(t, c, c);
    REQUIRE(t.run(sec(100)).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->global().update_interval == 30.0);
    CHECK(s->count_logs(LogSite::AttributeSettings) == 1);
    const auto it = std::find_if(s->logs.begin(), s->logs.end(), [](const LogRecord& l) {
        return l.text.find("Update Interval") != std::string::npos;
    });
    REQUIRE(it != s->logs.end());
    // The regular updates are 30 seconds apart from the pinned start time, not all at t = 7.
    CHECK(regular_update_times(*s) == std::vector<double>{7.0, 37.0, 67.0, 97.0});
}

TEST_CASE("18.12q: a negative Update Interval is replaced too") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(2);
    c.processes.front().timers.update_interval = -5.0;
    build_s1(t, c, c);
    REQUIRE(t.run(sec(40)).has_value());
    CHECK(t.state("R1")->global().update_interval == 30.0);
}

// ---- note 18.12r: the regular-update chain is single -----------------------------------------

TEST_CASE("18.12r: a recovery posted to a healthy node does not multiply the update rate") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t);
    REQUIRE(t.run(sec(100), false).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    // 7, 37, 67, 97.
    const std::uint64_t before = s->regular_updates_fired;
    CHECK(before == 4);
    // A recovery of a node that never failed. IP relays it to RIP whether or not the node was
    // down, and `node_recover` schedules a regular update: it must REPLACE the pending one, not
    // start a second chain beside it.
    REQUIRE(t.net().recover(t.node("R1").node, sec(100)).has_value());
    REQUIRE(t.run(sec(220)).has_value());
    // One chain, rephased on the recovery: 130, 160, 190, 220. Two chains would give eight more
    // (127 and 130, 157 and 160, ...).
    CHECK(s->regular_updates_fired == before + 4);
    const std::vector<double> times = regular_update_times(*s);
    CHECK(times == std::vector<double>{7.0, 37.0, 67.0, 97.0, 130.0, 160.0, 190.0, 220.0});
}

TEST_CASE("18.12r: every extra recovery still leaves exactly one regular-update chain") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t);
    REQUIRE(t.run(sec(100), false).has_value());
    const RipState* s = t.state("R1");
    REQUIRE(s != nullptr);
    for (const double at : {100.0, 101.0, 102.0, 103.0}) {
        REQUIRE(t.net().recover(t.node("R1").node, sec(at)).has_value());
    }
    REQUIRE(t.run(sec(230)).has_value());
    // The last recovery wins: 133, 163, 193, 223.
    CHECK(s->regular_updates_fired == 8);
    CHECK(regular_update_times(*s) ==
          std::vector<double>{7.0, 37.0, 67.0, 97.0, 133.0, 163.0, 193.0, 223.0});
}

// ---- note 18.12s: a replacing insert owns the timer it destroys -------------------------------

TEST_CASE("18.12s: a stale route-invalid timer never poisons the connected route that replaced it") {
    // R1 IF1 carries 10.0.2.0/24. The scripted neighbour on IF0 advertises that very prefix,
    // which is what a second router of a redundant topology sends back. The sequence is: the
    // link fails (the connected route is poisoned), the prefix is learned through the peer (a
    // route-invalid timer is armed), the link comes back (the connected route replaces the
    // learned one) - and the armed timer must not survive that.
    RipConfig c = rip_cfg(2);
    c.processes.front().timers.route_invalid = 180.0;
    c.processes.front().timers.flush = 240.0;
    PeerFixture f{c};
    f.advertise(65.0, "10.0.2.0", "255.255.255.0", 1);
    f.finish();
    REQUIRE(f.t.run(sec(50), false).has_value());
    {
        const RteEntry* e = f.t.route("R1", "10.0.2.0/24");
        REQUIRE(e != nullptr);
        CHECK(e->metric == 0);
    }
    REQUIRE(ip::post_iface_event(f.t.net(), f.t.node("R1").ip, 1, true, sec(60)).has_value());
    REQUIRE(ip::post_iface_event(f.t.net(), f.t.node("R1").ip, 1, false, sec(75)).has_value());
    REQUIRE(f.t.run(sec(70), false).has_value());
    {
        const RteEntry* e = f.t.route("R1", "10.0.2.0/24");
        REQUIRE(e != nullptr);
        CHECK(e->metric == 2);  // learned through the peer, with a timer armed for t = 245
        CHECK(e->intf_rcvd == 0);
    }
    REQUIRE(f.t.run(sec(80), false).has_value());
    {
        const RteEntry* e = f.t.route("R1", "10.0.2.0/24");
        REQUIRE(e != nullptr);
        CHECK(e->metric == 0);  // the connected route is back
        CHECK(e->intf_rcvd == 1);
        CHECK_FALSE(e->timer.valid());  // the connected route carries no timer at all
    }
    // Past both the route-invalid and the flush deadline the stale timer would have fired on.
    REQUIRE(f.t.run(sec(400)).has_value());
    const RteEntry* e = f.t.route("R1", "10.0.2.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 0);
    CHECK(e->next_addr == a4("10.0.2.1"));
    CHECK(e->intf_rcvd == 1);
    const RipState* s = f.t.state("R1");
    REQUIRE(s != nullptr);
    CHECK(s->route_timeouts == 0);
    CHECK(s->route_flushes == 0);
    // and R1 never advertised its own healthy subnet as unreachable
    for (const SentRecord& r : s->sent) {
        if (r.time < sec(80)) continue;
        for (const RteUpdate& u : r.updates) {
            if (u.dest_net_addr != a4("10.0.2.0")) continue;
            // Only poison reverse on the interface the subnet itself is on may carry 16.
            if (r.iface != 1) CHECK(u.metric == 0);
        }
    }
}

// ---- note 18.14.1: a poisoned entry keeps the gateway it learned the route from ----------------

TEST_CASE("18.14.1: a RIPv2 poison-reverse advertisement of a timed-out route carries the gateway") {
    RipConfig c = rip_cfg(2);
    c.processes.front().version = static_cast<int>(VersionMode::RIPv2);
    c.processes.front().timers.route_invalid = 40.0;
    c.processes.front().timers.flush = 300.0;
    c.interfaces[0].advertisement_mode = static_cast<int>(AdvertiseMode::SplitHorizonWithPoisonReverse);
    PeerFixture f{c};
    // A prefix inside the peer's own range, so the stored next hop travels in a RIPv2 update
    // (spec 10.3), learned once and then never refreshed.
    f.advertise(20.0, "10.0.1.128", "255.255.255.128", 1, 2);
    f.finish();
    REQUIRE(f.t.run(sec(30), false).has_value());
    const RteEntry* e = f.t.route("R1", "10.0.1.128/25");
    REQUIRE(e != nullptr);
    CHECK(e->next_addr == a4("10.0.1.2"));
    // Past the route-invalid timer the entry is poisoned, and the ENTRY keeps the gateway.
    REQUIRE(f.t.run(sec(80), false).has_value());
    const RteEntry* p = f.t.route("R1", "10.0.1.128/25");
    REQUIRE(p != nullptr);
    CHECK(p->metric == RIPC_METRIC_INFINITY);
    CHECK(p->garbage_collection_started);
    CHECK(p->next_addr == a4("10.0.1.2"));
    // IP's own entry is the one that holds the invalid next hop.
    const ip::ModuleData* md = f.t.ip_data("R1");
    REQUIRE(md != nullptr);
    const ip::RouteEntry* r = md->fib.find(*netaddr::Ipv4Prefix::parse("10.0.1.128/25"));
    REQUIRE(r != nullptr);
    REQUIRE(r->hops.size() == 1);
    CHECK(r->hops.front().addr == ipc_addr_invalid());
    // The poison-reverse advertisement on IF0 carries the learned gateway, not the sentinel.
    REQUIRE(f.t.run(sec(140)).has_value());
    const RipState* s = f.t.state("R1");
    REQUIRE(s != nullptr);
    std::size_t seen = 0;
    for (const SentRecord& rec : s->sent) {
        if (rec.iface != 0 || rec.time < sec(80)) continue;
        for (const RteUpdate& u : rec.updates) {
            if (u.dest_net_addr != a4("10.0.1.128")) continue;
            ++seen;
            CHECK(u.metric == RIPC_METRIC_INFINITY);
            CHECK(u.next_hop == a4("10.0.1.2"));
        }
    }
    CHECK(seen >= 1);
}

// ---- note 18.14.6: a Disabled interface's recovery is still a status change --------------------

TEST_CASE("18.14.6: a link recovery on a Disabled interface still schedules a triggered update") {
    // A quiet topology: the scripted neighbour on IF0 sends nothing, so the only triggered
    // updates in the run are the ones the two interface events on IF1 cause.
    PeerFixture f;
    f.finish();
    // The link fails first, which poisons the connected route of IF1 without a flush timer.
    REQUIRE(ip::post_iface_event(f.t.net(), f.t.node("R1").ip, 1, true, sec(40)).has_value());
    REQUIRE(f.t.run(sec(50), false).has_value());
    RipState* s = f.t.state("R1");
    REQUIRE(s != nullptr);
    {
        const RteEntry* e = f.t.route("R1", "10.0.2.0/24");
        REQUIRE(e != nullptr);
        CHECK(e->metric == RIPC_METRIC_INFINITY);
    }
    // Force the interface Disabled the way the unconnected-interface override of spec 4.8 does.
    s->ifaces[1].operational_mode = OperationalMode::Disabled;
    const std::uint64_t before = s->triggered_updates_scheduled;
    CHECK(before == 1);  // the failure's own
    REQUIRE(ip::post_iface_event(f.t.net(), f.t.node("R1").ip, 1, false, sec(55)).has_value());
    REQUIRE(f.t.run(sec(70)).has_value());
    // The reference skips a Disabled subinterface inside its loop and reports the recovery as a
    // status change anyway, so the triggered update is still scheduled.
    CHECK(s->triggered_updates_scheduled == before + 1);
    // and the connected route is NOT restored on a Disabled interface
    const RteEntry* e = f.t.route("R1", "10.0.2.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->metric == RIPC_METRIC_INFINITY);
}

// ---- note 18.14.8: the Triggered Extension flag reaches a restored connected route ------------

TEST_CASE("18.14.8: a connected route restored on a Triggered Extension interface is permanent") {
    Topology t;
    disable_sim_efficiency(t.net());
    RipConfig c = rip_cfg(2);
    c.interfaces[1].triggered_extension = true;
    build_s1(t, c, rip_cfg(2));
    REQUIRE(t.run(sec(40), false).has_value());
    // The INITIAL load is not permanent: the reference passes OPC_FALSE there.
    const RteEntry* first = t.route("R1", "10.0.2.0/24");
    REQUIRE(first != nullptr);
    CHECK_FALSE(first->permanent);
    REQUIRE(ip::post_iface_event(t.net(), t.node("R1").ip, 1, true, sec(50)).has_value());
    REQUIRE(ip::post_iface_event(t.net(), t.node("R1").ip, 1, false, sec(60)).has_value());
    REQUIRE(t.run(sec(80)).has_value());
    const RteEntry* e = t.route("R1", "10.0.2.0/24");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 0);
    CHECK(e->permanent);  // the interface's Triggered Extension flag, as the reference passes it
}

// ---- note 18.14.3: the should_add probe is administrative-distance aware ----------------------

TEST_CASE("18.14.3: a prefix another protocol owns is re-added under RIP's own proto") {
    // R1 learns 172.20.0.0/16 from the peer, the link fails (RIP's entry stays, poisoned, and
    // IP's goes), a static route of distance 1 then takes the prefix, and the peer re-advertises
    // it. The distance-aware `should_add` probe of spec 8.7 then sends the update down the
    // delete-and-re-add arm instead of the in-place one. Both arms end with a RIP-owned entry
    // behind the static route here, so this case pins the OUTCOME rather than the arm; the arms
    // diverge observably only where the stored and advertised masks differ.
    RipConfig c = rip_cfg(2);
    c.processes.front().timers.route_invalid = 180.0;
    c.processes.front().timers.flush = 300.0;
    PeerFixture f{c};
    f.advertise(20.0, "172.20.0.0", "255.255.0.0", 1);
    f.advertise(90.0, "172.20.0.0", "255.255.0.0", 1);
    auto inj = std::make_shared<InjectorHooks>();
    Injection add;
    add.at = 70.0;
    add.prefix = "172.20.0.0/16";
    add.next_hop = "10.0.2.2";
    add.proto = ip::RouteProto::Static;
    inj->injections.push_back(add);
    f.finish();
    (void)f.t.add_injector("R1", inj);
    REQUIRE(f.t.run(sec(60), false).has_value());
    REQUIRE(f.t.route("R1", "172.20.0.0/16") != nullptr);
    // The link the route was learned on fails: RIP keeps the entry poisoned, IP drops its own.
    REQUIRE(ip::post_iface_event(f.t.net(), f.t.node("R1").ip, 0, true, sec(65)).has_value());
    REQUIRE(ip::post_iface_event(f.t.net(), f.t.node("R1").ip, 0, false, sec(80)).has_value());
    REQUIRE(f.t.run(sec(85), false).has_value());
    {
        const ip::ModuleData* md = f.t.ip_data("R1");
        REQUIRE(md != nullptr);
        const ip::RouteEntry* r = md->fib.find(*netaddr::Ipv4Prefix::parse("172.20.0.0/16"));
        REQUIRE(r != nullptr);
        CHECK(r->proto == ip::RouteProto::Static);  // another protocol owns it now
    }
    REQUIRE(f.t.run(sec(140)).has_value());
    const RteEntry* e = f.t.route("R1", "172.20.0.0/16");
    REQUIRE(e != nullptr);
    CHECK(e->metric == 2);
    CHECK_FALSE(e->garbage_collection_started);
    // RIP's own entry exists in the FIB again, as a backup behind the static route.
    const ip::ModuleData* md = f.t.ip_data("R1");
    REQUIRE(md != nullptr);
    const ip::RouteEntry* r = md->fib.find(*netaddr::Ipv4Prefix::parse("172.20.0.0/16"));
    REQUIRE(r != nullptr);
    const bool rip_present =
        r->proto == ip::RouteProto::Rip ||
        std::any_of(r->backups.begin(), r->backups.end(),
                    [](const ip::Backup& b) { return b.proto == ip::RouteProto::Rip; });
    CHECK(rip_present);
}

// ---- note 18.12n: the codec's RFC conventions -------------------------------------------------

TEST_CASE("the Next Hop slot carries RFC 2453's 0.0.0.0 sentinel and round-trips") {
    RteUpdate u;
    u.dest_net_addr = a4("10.0.3.0");
    u.dest_net_smask = a4("255.255.255.0");
    u.next_hop = ipc_addr_invalid();
    u.metric = 1;
    u.update_version = 2;
    const packet::Bytes blob = encode_updates({u});
    REQUIRE(blob.size() == 20);
    for (std::size_t k = 12; k < 16; ++k) CHECK(static_cast<unsigned>(blob[k]) == 0);
    const RteUpdateSet back = decode_updates(blob, 1, 2);
    REQUIRE(back.size() == 1);
    CHECK(back.front().next_hop == ipc_addr_invalid());
    CHECK(back.front() == u);
    // A real gateway travels as itself.
    u.next_hop = a4("10.0.1.2");
    const packet::Bytes blob2 = encode_updates({u});
    CHECK(static_cast<unsigned>(blob2[12]) == 10);
    const RteUpdateSet back2 = decode_updates(blob2, 1, 2);
    REQUIRE(back2.size() == 1);
    CHECK(back2.front().next_hop == a4("10.0.1.2"));
}

// ---- the test-only histories are off by default ----------------------------------------------

TEST_CASE("the message and log histories are test-only and off unless a hook asks for them") {
    CHECK_FALSE(RipHooks{}.record_history);
    CHECK_FALSE(RipState{}.record_history);
}

// ---- the mutable route-table view ------------------------------------------------------------

TEST_CASE("RipRouteTable::entries hands out the stored entries in prefix order") {
    RipRouteTable tbl;
    for (const std::string_view cidr : {"10.0.3.0/24", "10.0.1.0/24", "10.0.2.0/24", "10.0.0.0/8"}) {
        const auto p = netaddr::Ipv4Prefix::parse(cidr);
        REQUIRE(p.has_value());
        RteEntry e;
        e.dest_net_addr = p->network();
        e.dest_net_smask = p->mask();
        e.metric = 1;
        REQUIRE(tbl.insert(std::move(e)) != nullptr);
    }
    const std::vector<RteEntry*> all = tbl.entries();
    REQUIRE(all.size() == 4);
    std::vector<std::string> order;
    for (RteEntry* e : all) order.push_back(e->prefix().to_string());
    CHECK(order == std::vector<std::string>{"10.0.0.0/8", "10.0.1.0/24", "10.0.2.0/24", "10.0.3.0/24"});
    // The pointers address the stored entries, not copies.
    all.front()->metric = 7;
    CHECK(tbl.find(*netaddr::Ipv4Prefix::parse("10.0.0.0/8"))->metric == 7);
    // and the const overload agrees, entry by entry
    const RipRouteTable& ctbl = tbl;
    const std::vector<const RteEntry*> call = ctbl.entries();
    REQUIRE(call.size() == all.size());
    for (std::size_t k = 0; k < all.size(); ++k) CHECK(call[k] == all[k]);
}
