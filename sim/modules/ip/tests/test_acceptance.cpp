// The remaining acceptance tests of spec section 21: the QoS output process in a live network,
// failure and recovery (37), the routing interface of wave 4, the statistics semantics (33, 34)
// and the configuration round trip.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "ipnet.hpp"
#include "netlab/ip/routing_api.hpp"
#include "netlab/ip/formats.hpp"
#include "netlab/ip/stats.hpp"

using namespace netlab::ip;
using namespace netlab::ip::testing;
using Catch::Approx;

namespace {

// A --- R --- B where R's outgoing interface runs the given queuing scheme.
void build_queued(Topology& topo, QueueScheme scheme, const std::string& profile, double rate,
                  std::uint64_t buffer_bytes = 1000000) {
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    r.interfaces[1].qos_scheme = scheme;
    r.interfaces[1].qos_profile = profile;
    r.interfaces[1].reserved_bandwidth_type = BandwidthType::Absolute;
    r.interfaces[1].max_reserved_bandwidth = rate;
    r.interfaces[1].buffer_size = buffer_bytes;
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("A", a);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
}

}  // namespace

TEST_CASE("a FIFO output queue paces departures and reports the queuing delay") {
    // Acceptance test 24 through the live output process: three 1000-byte datagrams arriving
    // together at a 1 Mbps interface leave at 0, 8 and 16 ms after the service starts.
    Topology topo;
    build_queued(topo, QueueScheme::Fifo, "FIFO Profile", 1e6);
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = (1000 - 20) * 8;  // so the datagram is exactly 1000 bytes
    s.count = 3;
    s.interval = 0;
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());

    const AppHooks& rx = *topo.node("B").hooks;
    REQUIRE(rx.rx.size() == 3);
    // A packet is sent at the start of its service, so the departures are 8 ms apart.
    CHECK(rx.rx[1].time - rx.rx[0].time == SimTime::from_ms(8));
    CHECK(rx.rx[2].time - rx.rx[1].time == SimTime::from_ms(8));

    const auto delays = topo.stat("R", std::string(stat_name::queue_group) + "Queuing Delay", 0);
    REQUIRE(delays.size() == 3);
    CHECK(delays[0].value == Approx(0.0));
    CHECK(delays[1].value == Approx(0.008));
    CHECK(delays[2].value == Approx(0.016));
}

TEST_CASE("an output buffer that cannot hold the third datagram drops it") {
    // Acceptance test 24, second half: the byte capacity is the interface's `Buffer Size`
    // (spec correction 20.30, which replaces the earlier claim that it is the hold queue).
    Topology topo;
    build_queued(topo, QueueScheme::Fifo, "FIFO Profile", 1e6, /*buffer_bytes=*/1500);
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = (1000 - 20) * 8;
    s.count = 3;
    s.interval = 0;
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());
    CHECK(topo.node("B").hooks->rx.size() == 2);
    const ModuleData* r = topo.data("R");
    REQUIRE(r != nullptr);
    CHECK(r->drops_by_reason.at(DropReason::QueueOverflow) == 1);
    CHECK(topo.stat_count("R", stat_name::traffic_dropped) == 1);
}

TEST_CASE("a priority-queuing interface serves the high-priority datagram first") {
    // Acceptance test 25 in a live network: the ToS Based profile maps precedence to queues.
    Topology topo;
    build_queued(topo, QueueScheme::PriorityQueuing, "ToS Based", 1e6);
    SendSpec low;
    low.at = 1.0;
    low.dest = "10.0.2.2";
    low.payload_bits = (1000 - 20) * 8;
    low.tos = 0;  // precedence 0 -> queue 0
    low.count = 3;
    SendSpec high = low;
    high.tos = 7 * 32;  // precedence 7 -> queue 7, the highest priority
    high.count = 1;
    topo.node("A").hooks->sends = {low, high};
    REQUIRE(topo.run(sec(3)).has_value());
    const AppHooks& rx = *topo.node("B").hooks;
    REQUIRE(rx.rx.size() == 4);
    // The first departure is the one already in service when the high-priority packet arrived;
    // the high-priority packet is served next, ahead of the two remaining low ones.
    CHECK(rx.rx[0].tos == 0);
    CHECK(rx.rx[1].tos == 7 * 32);
    CHECK(rx.rx[2].tos == 0);
    CHECK(rx.rx[3].tos == 0);
}

TEST_CASE("link failure removes the connected routes inside the failure event and recovery restores them") {
    // Acceptance test 37.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("A", a);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));

    SendSpec before;
    before.at = 5.0;
    before.dest = "10.0.2.2";
    SendSpec during = before;
    during.at = 15.0;
    SendSpec after = before;
    after.at = 25.0;
    topo.node("A").hooks->sends = {before, during, after};
    REQUIRE(post_iface_event(topo.net(), topo.node("R").ip, 1, true, sec(10)).has_value());
    REQUIRE(post_iface_event(topo.net(), topo.node("R").ip, 1, false, sec(20)).has_value());
    REQUIRE(topo.run(sec(30)).has_value());

    const ModuleData* rd = topo.data("R");
    REQUIRE(rd != nullptr);
    CHECK(rd->last_fail_rec.code == kCodeLinkRecover);
    CHECK(rd->last_fail_rec.iface_index == 1);
    CHECK(rd->last_fail_rec.time == sec(20));
    // The packet that crossed while the link was down found no route.
    CHECK(rd->drops_by_reason.at(DropReason::NoRouteToDestination) == 1);
    // The two others got through.
    CHECK(topo.node("B").hooks->rx.size() == 2);
    CHECK(topo.node("B").hooks->rx[0].time == sec(5) + SimTime::from_ms(2));
    CHECK(topo.node("B").hooks->rx[1].time == sec(25) + SimTime::from_ms(2));
    // The connected and local routes are back after the recovery.
    CHECK(rd->fib.find(netaddr::Ipv4Prefix::parse("10.0.2.0/24").value()) != nullptr);
    CHECK(rd->fib.find(netaddr::Ipv4Prefix::parse("10.0.2.1/32").value()) != nullptr);

    SECTION("a failure of an interface the router does not have produces no callback") {
        Topology other;
        NodeIpConfig rr = router({iface("10.0.1.1", "255.255.255.0")});
        other.add("R", rr);
        REQUIRE(post_iface_event(other.net(), other.node("R").ip, 5, true, sec(10)).has_value());
        REQUIRE(other.run(sec(20)).has_value());
        const ModuleData* d = other.data("R");
        REQUIRE(d != nullptr);
        // The event was delivered but named no interface of this node, so nothing changed.
        CHECK(d->ifaces.at(0).link_up);
    }
}

TEST_CASE("IP publishes `routing information` so that a backup's owner can be found") {
    // spec-ip-routing-core.md 3.1 and 11.4: the record naming the static table and its install
    // procedure is published on IP's own registry record, under the name the route table's
    // backup-promotion path looks it up by.
    Topology topo;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0")});
    StaticRouteConfig row;
    row.destination = "192.0.2.0";
    row.subnet_mask = "255.255.255.0";
    row.next_hop = "10.0.1.2";
    row.admin_weight = 1;
    r.static_routes.push_back(row);
    topo.add("R", r);
    REQUIRE(topo.run(sec(1), false).has_value());
    const auto handles = topo.net().registry().discover(topo.node("R").node, "ip",
                                                        {{"protocol", AttrValue{std::string("ip")}}});
    REQUIRE(handles.size() == 1);
    const auto entry = topo.net().registry().entry(handles.front());
    REQUIRE(entry.has_value());
    CHECK(entry->attrs.contains("routing information"));
    CHECK(entry->attrs.contains("ip route table"));
    CHECK(entry->attrs.contains("gateway node"));
    // The record it names is the FIB's install hook for `Static`, which re-installs the
    // configured row at metric 1 when the prefix's owner vanishes.
    const netlab::process::ProcessorModule* m = topo.net().module(topo.node("R").ip);
    REQUIRE(m != nullptr);
    auto* md = static_cast<ModuleData*>(const_cast<netlab::process::ProcessorModule*>(m)->modmem());
    REQUIRE(md != nullptr);
    const auto prefix = netaddr::Ipv4Prefix::parse("192.0.2.0/24").value();
    const RouteEntry* installed = md->fib.find(prefix);
    REQUIRE(installed != nullptr);
    CHECK(installed->proto == RouteProto::Static);
    CHECK(installed->hops.front().metric == 0);
    // A better protocol takes the prefix, the static route becomes the backup, and withdrawing
    // the better route promotes it back at metric 1.
    // The static row's administrative weight is 1, so only a directly connected route beats it.
    NextHop hop;
    hop.addr = netaddr::Ipv4Address::parse("10.0.1.2").value();
    hop.metric = 0;
    CHECK(md->fib.add(prefix, hop, RouteProto::DirectlyConnected, 0, 0).outcome == AddOutcome::Replaced);
    CHECK(md->fib.find(prefix)->backups.size() == 1);
    CHECK(md->fib.route_delete(prefix, RouteProto::DirectlyConnected, 0));
    const RouteEntry* promoted = md->fib.find(prefix);
    REQUIRE(promoted != nullptr);
    CHECK(promoted->proto == RouteProto::Static);
    CHECK(promoted->hops.front().metric == 1);
}

TEST_CASE("ip_encap accepts an encapsulation request whose addresses are text") {
    // The transport layer fills the "inet" form of the request, whose addresses are canonical
    // text rather than int32, because it may carry either address family. Both forms must reach
    // the same datagram, or a transport and IP of one node cannot talk at all.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.src = "10.0.1.2";
    s.payload_bits = 800;
    s.inet_addresses = true;
    a.interfaces.front().routing_protocols = 0;
    Node& na = topo.add("A", a);
    na.hooks->sends.push_back(s);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(3)).has_value());
    const AppHooks& dest = *topo.node("B").hooks;
    REQUIRE(dest.rx.size() == 1);
    CHECK(dest.rx.front().src == netaddr::Ipv4Address::parse("10.0.1.2").value());
    CHECK(dest.rx.front().dest == netaddr::Ipv4Address::parse("10.0.2.2").value());
    CHECK(dest.rx.front().bits == 800);
}

TEST_CASE("the routing interface reports Passive RIP Routing") {
    // A routing protocol needs it because IP wakes its process on such a host too, and RIP's own
    // gateway test is "gateway or passive RIP" (sim/docs/spec-rip.md 4.6).
    Topology topo;
    NodeIpConfig h = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    h.passive_rip = true;
    topo.add("H", h);
    REQUIRE(topo.run(sec(1), false).has_value());
    const netlab::process::ProcessorModule* m = topo.net().module(topo.node("H").ip);
    REQUIRE(m != nullptr);
    auto* md = static_cast<ModuleData*>(const_cast<netlab::process::ProcessorModule*>(m)->modmem());
    REQUIRE(md != nullptr);
    RouteApi api(md);
    REQUIRE(api.attached());
    CHECK_FALSE(api.is_gateway());
    CHECK(api.passive_rip());
}

TEST_CASE("the routing interface installs, withdraws and learns link events") {
    // The contract the wave-4 protocols rely on, exercised from a process of the same node.
    Topology topo;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    topo.add("R", r);
    topo.add("A", a);
    topo.connect("R", 0, "A", 0, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(1), false).has_value());

    // The module data is reachable the way RouteApi::attach reaches it.
    const netlab::process::ProcessorModule* m = topo.net().module(topo.node("R").ip);
    REQUIRE(m != nullptr);
    auto* md = static_cast<ModuleData*>(const_cast<netlab::process::ProcessorModule*>(m)->modmem());
    REQUIRE(md != nullptr);
    RouteApi api(md);
    REQUIRE(api.attached());
    CHECK(api.is_gateway());
    CHECK_FALSE(api.passive_rip());
    CHECK(api.interfaces().size() == 3);

    RouteSpec spec;
    spec.prefix = netaddr::Ipv4Prefix::parse("172.16.0.0/16").value();
    spec.next_hop = netaddr::Ipv4Address::parse("10.0.1.2").value();
    spec.metric = 7;
    spec.proto = RouteProto::Ospf;
    spec.source_id = 1;
    CHECK(api.install(spec).outcome == AddOutcome::Created);
    const RouteEntry* e = api.fib().find(spec.prefix);
    REQUIRE(e != nullptr);
    CHECK(e->proto == RouteProto::Ospf);
    CHECK(e->admin_distance == default_admin_distance(RouteProto::Ospf));
    CHECK(e->hops.front().port.iface == 0);  // resolved from the next hop

    // A RIP route for the same prefix becomes a backup and is promoted on withdrawal.
    RouteSpec rip = spec;
    rip.proto = RouteProto::Rip;
    rip.source_id = 0;
    CHECK(api.install(rip).outcome == AddOutcome::Backed);
    api.set_install_hook(RouteProto::Rip, 0, [&api, rip](netaddr::Ipv4Prefix) {
        return api.install(rip).outcome != AddOutcome::Rejected;
    });
    CHECK(api.withdraw(spec.prefix, RouteProto::Ospf, 1));
    e = api.fib().find(spec.prefix);
    REQUIRE(e != nullptr);
    CHECK(e->proto == RouteProto::Rip);

    // Link events: taking the interface down removes the connected routes at once.
    api.set_link_state(0, false);
    CHECK(api.fib().find(netaddr::Ipv4Prefix::parse("10.0.1.0/24").value()) == nullptr);
    api.set_link_state(0, true);
    CHECK(api.fib().find(netaddr::Ipv4Prefix::parse("10.0.1.0/24").value()) != nullptr);

    // Event subscription is kept in registration order.
    api.subscribe_events(topo.node("A").ip);
    api.subscribe_events(topo.node("A").ip);  // idempotent
    CHECK(md->fail_rec_clients.size() == 1);
    api.unsubscribe_events(topo.node("A").ip);
    CHECK(md->fail_rec_clients.empty());

    // Redistribution is delivered to every registered routing process as its own interrupt
    // carrying an `ip_ext_route` ICI (spec-ip-routing-core.md 13.6). The numbering is the
    // model's: 0 ADD, 1 WITHDRAW, 2 UPDATE, 4 UPDATE_DIRECT, with 3 unused.
    CHECK(static_cast<int>(RedistAction::Add) == 0);
    CHECK(static_cast<int>(RedistAction::Withdraw) == 1);
    CHECK(static_cast<int>(RedistAction::Update) == 2);
    CHECK(static_cast<int>(RedistAction::UpdateDirect) == 4);
    struct Seen {
        RouteProto proto;
        std::int64_t source_id;
        RedistAction action;
        std::string prefix;
    };
    std::vector<Seen> seen;
    // A unit test installs a recorder in place of the interrupt delivery; the IP root installs
    // the one that schedules the process interrupt.
    api.fib().set_redist_delivery([&seen](const RoutingProcess& target, std::unique_ptr<RedistInfo> info) {
        seen.push_back(Seen{target.proto, target.source_id, info->redist_type,
                            info->rte_table_entry.prefix.to_string()});
        Fib::redist_info_destroy(info.release());
    });
    // Registered out of order: the walk is in ascending (protocol, source_id) order. Each one
    // names the source protocols it redistributes FROM; a process that names none is never
    // interrupted at all.
    const std::vector<RouteProto> both = {RouteProto::Ospf, RouteProto::Rip, RouteProto::DirectlyConnected};
    api.fib().register_routing_process(RouteProto::Rip, 0, netlab::process::ProHandle{0, 0, 1}, both);
    api.fib().register_routing_process(RouteProto::Ospf, 1, netlab::process::ProHandle{0, 1, 1}, both);
    REQUIRE(api.fib().routing_processes().size() == 2);
    CHECK(api.fib().routing_processes()[0].proto == RouteProto::Ospf);
    CHECK(api.fib().routing_processes()[1].proto == RouteProto::Rip);
    RouteSpec more = spec;
    more.prefix = netaddr::Ipv4Prefix::parse("192.0.2.0/24").value();
    (void)api.install(more);
    REQUIRE(seen.size() == 2);
    CHECK(seen[0].proto == RouteProto::Ospf);
    CHECK(seen[0].action == RedistAction::Add);
    CHECK(seen[0].prefix == "192.0.2.0/24");
    CHECK(seen[1].proto == RouteProto::Rip);
    CHECK(seen[1].action == RedistAction::Add);
    seen.clear();
    CHECK(api.withdraw(more.prefix, RouteProto::Ospf, 1));
    REQUIRE(seen.size() == 2);
    CHECK(seen[0].action == RedistAction::Withdraw);
    CHECK(seen[1].action == RedistAction::Withdraw);
    // A connected prefix is announced as UPDATE_DIRECT, which is what tells the target that the
    // offers sit in the entry's backup list.
    seen.clear();
    RouteSpec over_connected = spec;
    over_connected.prefix = netaddr::Ipv4Prefix::parse("10.0.1.0/24").value();
    over_connected.proto = RouteProto::Rip;
    over_connected.source_id = 0;
    over_connected.admin_distance = 120;
    CHECK(api.install(over_connected).outcome == AddOutcome::Backed);
    REQUIRE(seen.size() == 2);
    CHECK(seen[0].action == RedistAction::UpdateDirect);
    CHECK(seen[1].action == RedistAction::UpdateDirect);
    // Unregistering one process leaves the other one alone.
    seen.clear();
    api.fib().unregister_routing_process(RouteProto::Rip, 0);
    (void)api.install(more);
    REQUIRE(seen.size() == 1);
    CHECK(seen[0].proto == RouteProto::Ospf);
    // A process registered without any redistribution source receives nothing: no payload is
    // built, so no ICI is created and no interrupt is scheduled for it.
    seen.clear();
    api.fib().register_routing_process(RouteProto::Isis, 0, netlab::process::ProHandle{0, 2, 1});
    CHECK(api.fib().routing_processes().size() == 2);
    RouteSpec third = spec;
    third.prefix = netaddr::Ipv4Prefix::parse("198.51.100.0/24").value();
    (void)api.install(third);
    REQUIRE(seen.size() == 1);
    CHECK(seen[0].proto == RouteProto::Ospf);
    // And a process that redistributes only from Static is not told about an OSPF route.
    seen.clear();
    api.fib().register_routing_process(RouteProto::Isis, 0, netlab::process::ProHandle{0, 2, 1},
                                       {RouteProto::Static});
    RouteSpec fourth = spec;
    fourth.prefix = netaddr::Ipv4Prefix::parse("203.0.113.0/24").value();
    (void)api.install(fourth);
    REQUIRE(seen.size() == 1);
    CHECK(seen[0].proto == RouteProto::Ospf);
}

TEST_CASE("Traffic Received counts only packets that passed every pre-routing check") {
    // Acceptance test 33: an inbound CAR drop is counted as dropped, never as received.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    // An inbound CAR profile that drops everything: rate 0, bursts 0, exceed = drop.
    CarProfile car;
    CarClass c;
    c.match = {MatchRule{MatchKind::Any, 0, {}}};
    c.average_rate = 0;
    c.conform_burst = 0;
    c.excess_burst = 0;
    c.conform_action = CarAction::Transmit;
    c.exceed_action = CarAction::Drop;
    car.name = "DropAll";
    car.classes = {c};
    r.car_profiles = {car};
    r.interfaces[0].car_inbound = "DropAll";
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("A", a);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());
    const ModuleData* rd = topo.data("R");
    REQUIRE(rd != nullptr);
    CHECK(rd->drops_by_reason.at(DropReason::CarPolicyViolation) == 1);
    CHECK(topo.stat_count("R", stat_name::traffic_received) == 0);
    CHECK(topo.stat_count("R", stat_name::traffic_dropped) == 1);
    CHECK(topo.stat_count("R", stat_name::car_in_pkts) == 1);
    CHECK(topo.node("B").hooks->rx.empty());
}

TEST_CASE("the end-to-end delay variation is the deviation from the running mean of the flow") {
    // Acceptance test 34.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")}, 50000);
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("A", a);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.count = 3;
    s.interval = 0;  // all three at once, so the CPU queues them and the delays differ
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());

    const auto delay = topo.stat("B", stat_name::ete_delay, 1);
    const auto variation = topo.stat("B", stat_name::ete_variation, 1);
    REQUIRE(delay.size() == 3);
    REQUIRE(variation.size() == 3);
    // 2 ms of link delay plus 20, 40 and 60 us of forwarding service.
    CHECK(delay[0].value == Approx(0.002 + 20e-6));
    CHECK(delay[1].value == Approx(0.002 + 40e-6));
    CHECK(delay[2].value == Approx(0.002 + 60e-6));
    // The reference adds the sample to the accumulator and only then measures the deviation
    // against a mean that INCLUDES it (finding U2), so sample k is (k-1)/k of the deviation from
    // the previous mean. The first sample is still 0, because there x_1 - m_1 = 0.
    CHECK(variation[0].value == Approx(0.0));
    CHECK(variation[1].value == Approx(std::abs(delay[1].value - delay[0].value) / 2.0));
    const double mean_after_three = (delay[0].value + delay[1].value + delay[2].value) / 3.0;
    CHECK(variation[2].value == Approx(std::abs(delay[2].value - mean_after_three)));
}

TEST_CASE("the configuration round-trips through the attribute store the model reads") {
    Topology topo;
    NodeIpConfig cfg = router({iface("10.0.1.1", "255.255.255.0", 4470), iface("10.0.2.1", "255.255.0.0", 576)});
    cfg.interfaces[1].status = "Shutdown";
    cfg.interfaces[0].lower = LowerLayer::Ppp;
    cfg.interfaces[0].type = IfaceType::Smart;
    cfg.interfaces[0].qos_scheme = QueueScheme::Wfq;
    cfg.interfaces[0].qos_profile = "ToS Based";
    cfg.static_routes = {StaticRouteConfig{"172.16.0.0", "255.255.0.0", "10.0.1.9", 5},
                         StaticRouteConfig{"192.168.0.0", "Class Based", "Null0", 1}};
    cfg.processing.forwarding_rate = 50000;
    cfg.processing.rate_in_packets = false;
    cfg.processing.memory_size = 8388608;
    cfg.multipath_threshold = 4;
    QueueProfile profile;
    profile.name = "Custom";
    profile.scheme = QueueScheme::Wfq;
    profile.aggregate_limit = 123;
    QueueConfig q;
    q.label = 1;
    q.weight = 42;
    q.queue_limit = 17;
    q.match = {MatchRule{MatchKind::AnyPort, 8080, {}}};
    q.red = RedMode::Wred;
    q.red_params.rows = {RedParams::Row{2, 11, 22, 33}};
    profile.queues = {q};
    cfg.qos_profiles = {profile};
    topo.add("R", cfg);
    REQUIRE(topo.run(sec(1), false).has_value());

    const ModuleData* md = topo.data("R");
    REQUIRE(md != nullptr);
    CHECK(md->ifaces.at(0).mtu == 4470);
    CHECK(md->ifaces.at(0).lower == LowerLayer::Ppp);
    CHECK(md->ifaces.at(0).type == IfaceType::Smart);
    CHECK(md->ifaces.at(0).qos.scheme == QueueScheme::Wfq);
    CHECK(md->ifaces.at(1).status == IfaceStatus::Shutdown);
    CHECK(md->ifaces.at(1).primary.prefix == netaddr::Ipv4Prefix::parse("10.0.0.0/16").value());
    CHECK(md->processing.forwarding_rate == 50000.0);
    CHECK_FALSE(md->processing.rate_in_packets);
    CHECK(md->processing.memory_size == 8388608u);
    CHECK(md->fib.usage_threshold() == 4);
    // The static route with a classful mask became 192.168.0.0/24 (192.168.0.0 is class C) and
    // points at the Null0 pseudo-interface.
    const RouteEntry* null0 = md->fib.find(netaddr::Ipv4Prefix::parse("192.168.0.0/24").value());
    REQUIRE(null0 != nullptr);
    CHECK(null0->hops.front().port.iface == kIfaceNull0);
    // The next hop 10.0.1.9 is on the first interface's network, so the route resolved.
    const RouteEntry* via = md->fib.find(netaddr::Ipv4Prefix::parse("172.16.0.0/16").value());
    REQUIRE(via != nullptr);
    CHECK(via->admin_distance == 5);
    CHECK(via->hops.front().port.iface == 0);
    // The custom QoS profile survived the round trip.
    REQUIRE(md->qos_profiles.size() == 1);
    CHECK(md->qos_profiles[0].name == "Custom");
    CHECK(md->qos_profiles[0].aggregate_limit == 123);
    REQUIRE(md->qos_profiles[0].queues.size() == 1);
    CHECK(md->qos_profiles[0].queues[0].weight == 42.0);
    CHECK(md->qos_profiles[0].queues[0].queue_limit == 17);
    CHECK(md->qos_profiles[0].queues[0].red == RedMode::Wred);
    REQUIRE(md->qos_profiles[0].queues[0].red_params.rows.size() == 1);
    CHECK(md->qos_profiles[0].queues[0].red_params.rows[0].match_value == 2);
    REQUIRE(md->qos_profiles[0].queues[0].match.size() == 1);
    CHECK(md->qos_profiles[0].queues[0].match[0].kind == MatchKind::AnyPort);
    CHECK(md->qos_profiles[0].queues[0].match[0].value == 8080);
}

TEST_CASE("a Null0 static route drops the traffic that matches it") {
    // Acceptance test 21, second half.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0")});
    r.static_routes = {StaticRouteConfig{"172.16.0.0", "255.255.0.0", "Null0", 1}};
    topo.add("A", a);
    topo.add("R", r);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "172.16.1.1";
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());
    const ModuleData* rd = topo.data("R");
    REQUIRE(rd != nullptr);
    CHECK(rd->drops_by_reason.at(DropReason::Null0NextHop) == 1);
}

TEST_CASE("the forwarding memory drops what does not fit and records the overflow") {
    // Acceptance test 17, last clause.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")}, 10);
    r.processing.memory_size = 2500;  // two 1000-byte datagrams fit, the third does not
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("A", a);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = (1000 - 20) * 8;
    s.count = 4;
    s.interval = 0;
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());
    const ModuleData* rd = topo.data("R");
    REQUIRE(rd != nullptr);
    // The head packet goes straight into service, so three remain for a 2500-byte buffer: two
    // fit and the fourth overflows.
    CHECK(rd->drops_by_reason.at(DropReason::BufferOverflow) >= 1);
    CHECK(topo.stat("R", stat_name::cpu_overflows).size() >= 1);
}

TEST_CASE("Efficiency Mode forwards with no delay and records no processor statistics") {
    // Acceptance test 17, Efficiency Mode clause.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")}, -1);
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("A", a);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());
    const AppHooks& rx = *topo.node("B").hooks;
    REQUIRE(rx.rx.size() == 1);
    CHECK(rx.rx[0].time == sec(1) + SimTime::from_ms(2));
    CHECK(topo.stat("R", stat_name::cpu_queue_pkts).empty());
    const auto pd = topo.stat("R", stat_name::processing_delay);
    REQUIRE(pd.size() == 1);
    CHECK(pd[0].value == Approx(0.0));
}

TEST_CASE("bits-per-second forwarding takes size/rate per datagram") {
    // Acceptance test 17: 1 Gbps and a 1500-byte packet is 12 us.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    r.processing.forwarding_rate = 1e9;
    r.processing.rate_in_packets = false;
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("A", a);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = (1500 - 20) * 8;
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());
    const auto pd = topo.stat("R", stat_name::processing_delay);
    REQUIRE(pd.size() == 1);
    CHECK(pd[0].value == Approx(12e-6));
    CHECK(topo.node("B").hooks->rx[0].time == sec(1) + SimTime::from_ms(2) + SimTime::from_us(12));
}

TEST_CASE("the statistic names are exactly the ones the real model registers") {
    Topology topo;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0")});
    topo.add("R", r);
    REQUIRE(topo.run(sec(1), false).has_value());
    const netlab::process::ProcessorModule* m = topo.net().module(topo.node("R").ip);
    REQUIRE(m != nullptr);
    for (std::string_view name : {stat_name::traffic_sent, stat_name::mcast_sent, stat_name::bcast_sent,
                                  stat_name::traffic_received, stat_name::mcast_received, stat_name::bcast_received,
                                  stat_name::traffic_dropped, stat_name::mcast_dropped_pkts,
                                  stat_name::mcast_dropped_bits, stat_name::processing_delay, stat_name::hops_dest,
                                  stat_name::hops_src, stat_name::car_in_pkts, stat_name::car_in_bits,
                                  stat_name::car_out_pkts, stat_name::car_out_bits, stat_name::rt_additions,
                                  stat_name::rt_deletions, stat_name::rt_hop_updates, stat_name::rt_total_updates,
                                  stat_name::rt_size, stat_name::rt_between}) {
        CHECK(m->find_stat(name, netlab::process::kStatIndexNone, netlab::process::StatScope::Local) != nullptr);
    }
    // The global ones.
    CHECK(m->find_stat(stat_name::traffic_dropped, netlab::process::kStatIndexNone,
                       netlab::process::StatScope::Global) != nullptr);
    CHECK(m->find_stat(stat_name::hops_global, netlab::process::kStatIndexNone,
                       netlab::process::StatScope::Global) != nullptr);
    // Dimension 0 of the end-to-end statistics is the presence probe.
    CHECK(m->find_stat(stat_name::ete_delay, 0, netlab::process::StatScope::Local) != nullptr);
    CHECK(m->find_stat(stat_name::ete_variation, 0, netlab::process::StatScope::Local) != nullptr);
}

TEST_CASE("the process models expose the FSM tables the specification describes") {
    Topology topo;
    for (std::string_view model : {kModelDispatch, kModelCentralCpu, kModelOutputIface, kModelIcmp, kModelEncap}) {
        auto json = topo.net().model_json(model);
        REQUIRE(json.has_value());
        CHECK(json->find(std::string(model)) != std::string::npos);
    }
    // The dispatch table has the eight states of spec 6.1.
    const auto& def = IpDispatch::table();
    CHECK(def.states.size() == 8);
    CHECK(def.states[0].name == "init");
    CHECK(def.states[6].name == "idle");
    CHECK(def.states[7].name == "inactive");
    CHECK(def.intrpts.begsim);
    CHECK(def.intrpts.failure == netlab::process::FailMode::LocalOnly);
    CHECK(def.intrpts.recovery == netlab::process::FailMode::LocalOnly);
    // The central CPU has the five states of spec 12.1.
    CHECK(IpRteCentralCpu::table().states.size() == 5);
    // ip_encap has the five states of spec 7.1.
    CHECK(IpEncap::table().states.size() == 5);
    // ICMP has the five states of spec 15.1 plus our reply hand-over state.
    CHECK(IpIcmp::table().states.size() == 6);
}

TEST_CASE("node failure withdraws every connected route and recovery restores them") {
    // Acceptance test 37, node half: the engine's own FAIL/RECOVER interrupts become the
    // observer codes -9003 and -9004.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("A", a);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
    SendSpec before;
    before.at = 5.0;
    before.dest = "10.0.2.2";
    SendSpec during = before;
    during.at = 15.0;
    SendSpec after = before;
    after.at = 25.0;
    topo.node("A").hooks->sends = {before, during, after};
    REQUIRE(topo.net().fail(topo.node("R").node, sec(10)).has_value());
    REQUIRE(topo.net().recover(topo.node("R").node, sec(20)).has_value());
    REQUIRE(topo.run(sec(30)).has_value());

    const ModuleData* rd = topo.data("R");
    REQUIRE(rd != nullptr);
    CHECK(rd->last_fail_rec.code == kCodeNodeRecover);
    CHECK(rd->last_fail_rec.time == sec(20));
    // The loopback keeps its state; the physical interfaces went down and came back.
    CHECK(rd->ifaces.at(0).link_up);
    CHECK(rd->ifaces.at(1).link_up);
    CHECK(rd->fib.find(netaddr::Ipv4Prefix::parse("10.0.1.0/24").value()) != nullptr);
    CHECK(rd->fib.find(netaddr::Ipv4Prefix::parse("10.0.2.0/24").value()) != nullptr);
    // Only the two datagrams outside the outage window arrived.
    CHECK(topo.node("B").hooks->rx.size() == 2);
}

TEST_CASE("a node with no interface row goes inactive and destroys what arrives") {
    // Spec 6.1: the `inactive` state.
    Topology topo;
    NodeIpConfig empty;
    empty.gateway = true;
    empty.loopbacks.clear();  // not even a loopback, so the interface table is empty
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    topo.add("X", empty);
    topo.add("A", a);
    topo.connect("A", 0, "X", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.1.1";
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());
    const ModuleData* md = topo.data("X");
    REQUIRE(md != nullptr);
    CHECK(md->ifaces.empty());
    CHECK(md->delivered_packets == 0);
    CHECK(md->forwarded_packets == 0);
    // The trace is printed on every entry into `inactive`, which the state's own self
    // transition causes once per interrupt, exactly as the model's table says.
    const auto logs = topo.net().logs();
    CHECK(std::count_if(logs.begin(), logs.end(), [](const std::string& line) {
              return line.find("no active interfaces") != std::string::npos;
          }) >= 1);
    // Nothing came back to the sender: the datagram was destroyed in `inactive`.
    CHECK(topo.node("A").hooks->rx.empty());
}

TEST_CASE("the outbound hold queue capacity caps the aggregate packet limit") {
    // Spec correction 20.30: `Hold Queue Capacity`.`Outbound` is a limit in PACKETS, and the
    // effective aggregate limit is the smaller of it and the profile's `Aggregate Queue Limit`.
    // With a hold queue of one packet, one datagram is in service, one is queued and the third
    // is refused although the byte capacity is nowhere near full.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    r.interfaces[1].qos_scheme = QueueScheme::Fifo;
    r.interfaces[1].qos_profile = "FIFO Profile";
    r.interfaces[1].reserved_bandwidth_type = BandwidthType::Absolute;
    r.interfaces[1].max_reserved_bandwidth = 1e6;
    r.interfaces[1].buffer_size = 1000000;  // plenty of bytes
    r.interfaces[1].hold_queue_capacity = 1;
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("A", a);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = (1000 - 20) * 8;
    s.count = 3;
    s.interval = 0;
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());
    const ModuleData* md = topo.data("R");
    REQUIRE(md != nullptr);
    CHECK(md->ifaces.at(1).qos.hold_queue_capacity == 1);
    CHECK(topo.node("B").hooks->rx.size() == 2);
    CHECK(md->drops_by_reason.at(DropReason::QueueOverflow) == 1);
}

namespace {

// What a stub routing process saw when IP woke it (spec 6.5).
struct RoutingStubHooks {
    int wakes = 0;
    int code = -1;
    SimTime at{};
    std::size_t interfaces = 0;
    std::size_t routes = 0;
    bool connected_route = false;
};

// The wave-4 contract from the protocol's side: register under the protocol name, wait for the
// remote interrupt, then read the interface table and the route table.
class RoutingStub final : public netlab::process::Process {
public:
    RoutingStub(std::shared_ptr<RoutingStubHooks> h, std::string name)
        : hooks_(std::move(h)), name_(std::move(name)) {
        def_.model = "ip_routing_stub";
        def_.initial = "init";
        def_.states = {{"init", true, "", "init", ""}, {"wait", false, "", "wake", ""}};
        def_.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const netlab::process::FsmDef& fsm() const override { return def_; }
    void bind(netlab::process::Binder& b) override {
        b.exec("init", &RoutingStub::init_exit);
        b.exec("wake", &RoutingStub::wake_exit);
    }

private:
    void init_exit() {
        using namespace netlab::process::kp;
        const ObjId module = op_id_self().value_or(netlab::process::kInvalidObjId);
        const ObjId node = op_id_parent(module).value_or(netlab::process::kInvalidObjId);
        (void)netlab::process::oms::oms_pr_process_register(node, module, self(), name_);
        (void)netlab::process::oms::oms_pr_attr_set(self(), "protocol", AttrValue{name_});
        (void)netlab::process::oms::oms_pr_attr_set(self(), "module objid",
                                                    AttrValue{static_cast<std::int64_t>(module)});
    }
    void wake_exit() {
        using namespace netlab::process::kp;
        if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Remote) return;
        ++hooks_->wakes;
        hooks_->code = op_intrpt_code().value_or(-1);
        hooks_->at = op_sim_time().value_or(SimTime{});
        const ObjId module = op_id_self().value_or(netlab::process::kInvalidObjId);
        const ObjId node = op_id_parent(module).value_or(netlab::process::kInvalidObjId);
        RouteApi api = RouteApi::attach(node);
        if (!api.attached()) return;
        hooks_->interfaces = api.interfaces().size();
        hooks_->routes = api.routes().size();
        hooks_->connected_route =
            api.fib().find(netaddr::Ipv4Prefix::parse("10.0.1.0/24").value()) != nullptr;
    }

    std::shared_ptr<RoutingStubHooks> hooks_;
    std::string name_;
    netlab::process::FsmDef def_;
};

// Puts a stub for `protocol` into `node` of `topo`.
std::shared_ptr<RoutingStubHooks> add_routing_stub(Topology& topo, const std::string& node,
                                                   const std::string& protocol) {
    auto hooks = std::make_shared<RoutingStubHooks>();
    const std::string model = "ip_routing_stub_" + node + "_" + protocol;
    (void)topo.net().models().add(model, [hooks, protocol] {
        return std::unique_ptr<netlab::process::Process>(std::make_unique<RoutingStub>(hooks, protocol));
    });
    netlab::process::ModuleAttrs attrs;
    attrs.process_model = model;
    (void)topo.net().add_module(topo.node(node).node, protocol, netlab::process::ModuleKind::Processor, attrs);
    return hooks;
}

}  // namespace

TEST_CASE("IP wakes the routing protocols its interfaces name, once, with the table ready") {
    // Spec 6.5. The contract routing_api.hpp documents used to be unimplemented: nothing ever
    // sent the wake-up interrupt, so a wave-4 protocol had no defined moment at which the
    // interface table and the connected routes existed.
    Topology topo;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    r.interfaces[0].routing_protocols = rte_proto_bit::ospf | rte_proto_bit::rip;
    // EIGRP is named too but has no process registered, which must not stop the others.
    r.interfaces[1].routing_protocols = rte_proto_bit::isis | rte_proto_bit::eigrp;
    topo.add("R", r);
    auto ospf = add_routing_stub(topo, "R", "ospf");
    auto rip = add_routing_stub(topo, "R", "rip");
    auto isis = add_routing_stub(topo, "R", "isis");
    REQUIRE(topo.run(sec(2)).has_value());

    for (const auto& h : {ospf, rip, isis}) {
        CHECK(h->wakes == 1);
        CHECK(h->code == kCodeRoutingWakeOperate);
        CHECK(h->at == SimTime{});                 // during initialisation, at time 0
        CHECK(h->interfaces == 3);                 // two physical plus the loopback
        CHECK(h->connected_route);                 // the connected routes are already there
        CHECK(h->routes >= 4);                     // two connected plus two Local /32
    }
    // The wake-up order is the bit order of spec 6.5: IS-IS, EIGRP, BGP, OSPF, IGRP, RIP.
    const ModuleData* rd = topo.data("R");
    REQUIRE(rd != nullptr);
    CHECK(rd->woken_routing_protocols == std::vector<std::string>{"isis", "ospf", "rip"});
}

TEST_CASE("a node that imports its forwarding table stalls the routing protocols instead") {
    Topology topo;
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0")});
    r.interfaces[0].routing_protocols = rte_proto_bit::ospf;
    r.import_routing_table = true;
    topo.add("R", r);
    auto ospf = add_routing_stub(topo, "R", "ospf");
    REQUIRE(topo.run(sec(2)).has_value());
    CHECK(ospf->wakes == 1);
    CHECK(ospf->code == kCodeRoutingWakeImport);
}

TEST_CASE("a host runs no routing protocol even when an interface names one") {
    Topology topo;
    NodeIpConfig h = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    h.interfaces[0].routing_protocols = rte_proto_bit::ospf;
    topo.add("H", h);
    auto ospf = add_routing_stub(topo, "H", "ospf");
    REQUIRE(topo.run(sec(2)).has_value());
    CHECK(ospf->wakes == 0);
    CHECK(topo.data("H")->woken_routing_protocols.empty());
}

TEST_CASE("CAR profiles follow the configuration row, not the interface-table index") {
    // Regression: an interface row whose address does not parse contributes no table entry, and
    // the CAR loop indexed the configuration with the TABLE index, so every policer after such a
    // row landed on the wrong interface and the last one was lost altogether.
    Topology topo;
    CarProfile drop_all;
    drop_all.name = "DropAll";
    CarClass c;
    c.match = {MatchRule{MatchKind::Any, 0, {}}};
    c.average_rate = 0;
    c.conform_burst = 0;
    c.excess_burst = 0;
    c.conform_action = CarAction::Transmit;
    c.exceed_action = CarAction::Drop;
    drop_all.classes = {c};

    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("not an address", "255.255.255.0"),
                             iface("10.0.3.1", "255.255.255.0")});
    r.car_profiles = {drop_all};
    r.interfaces[2].car_inbound = "DropAll";  // the third ROW, which is the second table entry
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig b = host({iface("10.0.3.2", "255.255.255.0")}, "10.0.3.1");
    topo.add("R", r);
    topo.add("A", a);
    topo.add("B", b);
    topo.connect("R", 0, "A", 0, SimTime::from_ms(1));
    topo.connect("R", 2, "B", 0, SimTime::from_ms(1));

    SendSpec from_a;  // arrives on the row-0 interface, which has no policer
    from_a.at = 1.0;
    from_a.dest = "10.0.3.2";
    SendSpec from_b;  // arrives on the row-2 interface, whose policer drops everything
    from_b.at = 2.0;
    from_b.dest = "10.0.1.2";
    topo.node("A").hooks->sends = {from_a};
    topo.node("B").hooks->sends = {from_b};
    REQUIRE(topo.run(sec(5)).has_value());

    const ModuleData* rd = topo.data("R");
    REQUIRE(rd != nullptr);
    // The invalid row contributed no interface, so the table is IF0, IF2 and the loopback, and
    // the policer sits on the row-2 interface (table index 1).
    REQUIRE(rd->ifaces.size() == 3);
    CHECK(rd->ifaces.at(1).config_row == 2);
    CHECK(rd->car_in.count(1) == 1);
    CHECK(rd->car_in.count(0) == 0);
    // A's datagram crossed; B's was policed away on arrival.
    CHECK(topo.node("B").hooks->rx.size() == 1);
    CHECK(topo.node("A").hooks->rx.empty());
    CHECK(rd->drops_by_reason.at(DropReason::CarPolicyViolation) == 1);
}

TEST_CASE("Maximum Reserved Bandwidth is a percentage of the link rate, not a fraction") {
    // Spec 16.5. The attributes used to be called `Bandwidth Type`/`Bandwidth Value` and the
    // value was read as a fraction, so a node configured the OPNET way with 75 got a service
    // rate 75 times the link rate instead of three quarters of it.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    r.interfaces[1].qos_scheme = QueueScheme::Fifo;
    r.interfaces[1].qos_profile = "FIFO Profile";
    r.interfaces[1].speed = 1e6;  // link rate
    r.interfaces[1].reserved_bandwidth_type = BandwidthType::Relative;
    r.interfaces[1].max_reserved_bandwidth = 75;  // per cent
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("A", a);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = (1000 - 20) * 8;  // a 1000-byte datagram = 8000 bits
    s.count = 2;
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());

    const AppHooks& rx = *topo.node("B").hooks;
    REQUIRE(rx.rx.size() == 2);
    // 75 per cent of 1 Mbps is 750 kbps, so an 8000-bit datagram takes 10.6667 ms.
    CHECK(rx.rx[1].time - rx.rx[0].time == SimTime::from_seconds(8000.0 / 750000.0));

    SECTION("\"N/A\" means the whole link bandwidth") {
        Topology other;
        NodeIpConfig oa = a;
        NodeIpConfig orr = r;
        orr.interfaces[1].max_reserved_bandwidth = -1;  // the attribute's N/A
        NodeIpConfig ob = b;
        other.add("A", oa);
        other.add("R", orr);
        other.add("B", ob);
        other.connect("A", 0, "R", 0, SimTime::from_ms(1));
        other.connect("R", 1, "B", 0, SimTime::from_ms(1));
        other.node("A").hooks->sends = {s};
        REQUIRE(other.run(sec(3)).has_value());
        REQUIRE(other.node("B").hooks->rx.size() == 2);
        CHECK(other.node("B").hooks->rx[1].time - other.node("B").hooks->rx[0].time ==
              SimTime::from_ms(8));
    }
}

TEST_CASE("every per-queue IP Interface statistic of the specification is written") {
    // Spec 14.5 names eleven statistics per queue; six of them used to be registered nowhere,
    // although the queue manager already kept the data.
    Topology topo;
    NodeIpConfig a = host({iface("10.0.1.2", "255.255.255.0")}, "10.0.1.1");
    NodeIpConfig r = router({iface("10.0.1.1", "255.255.255.0"), iface("10.0.2.1", "255.255.255.0")});
    r.interfaces[1].qos_scheme = QueueScheme::Fifo;
    r.interfaces[1].qos_profile = "FIFO Profile";
    r.interfaces[1].reserved_bandwidth_type = BandwidthType::Absolute;
    r.interfaces[1].max_reserved_bandwidth = 1e6;
    r.interfaces[1].buffer_size = 1500;  // only one datagram fits, so the third is dropped
    NodeIpConfig b = host({iface("10.0.2.2", "255.255.255.0")}, "10.0.2.1");
    topo.add("A", a);
    topo.add("R", r);
    topo.add("B", b);
    topo.connect("A", 0, "R", 0, SimTime::from_ms(1));
    topo.connect("R", 1, "B", 0, SimTime::from_ms(1));
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.2.2";
    s.payload_bits = (1000 - 20) * 8;
    s.count = 3;
    topo.node("A").hooks->sends = {s};
    REQUIRE(topo.run(sec(3)).has_value());

    const std::string g(stat_name::queue_group);
    auto samples = [&](const std::string& name) { return topo.stat("R", g + name, 0); };
    // Everything offered to the queue is counted as received, accepted or not.
    CHECK(topo.stat_count("R", g + "Traffic Received (packets/sec)", 0) == 3);
    CHECK(samples("Traffic Received (bits/sec)").front().value == 8000.0);
    CHECK(topo.stat_count("R", g + "Traffic Sent (packets/sec)", 0) == 2);
    CHECK(topo.stat_count("R", g + "Traffic Dropped (packets/sec)", 0) == 1);
    CHECK(samples("Traffic Dropped (bits/sec)").front().value == 8000.0);
    CHECK_FALSE(samples("Buffer Usage (bytes)").empty());
    CHECK(samples("Buffer Usage (bytes)").front().value == 1000.0);
    CHECK_FALSE(samples("Buffer Usage (packets)").empty());
    CHECK_FALSE(samples("Queuing Delay").empty());
    // The deviation of the first delay from its own running mean is 0; the second one is not.
    const auto deviation = samples("Queuing Delay Deviation (sec)");
    REQUIRE(deviation.size() == 2);
    CHECK(deviation[0].value == 0.0);
    CHECK(deviation[1].value == Approx(0.008));
    // RED is off on this queue, so its average queue size is not registered at all.
    CHECK(samples("RED Average Queue Size").empty());

    SECTION("a RED queue also reports its average queue size") {
        Topology red;
        NodeIpConfig rr = r;
        rr.interfaces[1].buffer_size = 1000000;
        QueueProfile profile = default_profile_fifo();
        profile.name = "RedFifo";
        profile.aggregate_limit = 100000;
        profile.queues[0].queue_limit = 100000;
        profile.queues[0].red = RedMode::Red;
        profile.queues[0].red_params.rows = {RedParams::Row{0, 20, 40, 10}};
        rr.qos_profiles = {profile};
        rr.interfaces[1].qos_profile = "RedFifo";
        red.add("A", a);
        red.add("R", rr);
        red.add("B", b);
        red.connect("A", 0, "R", 0, SimTime::from_ms(1));
        red.connect("R", 1, "B", 0, SimTime::from_ms(1));
        red.node("A").hooks->sends = {s};
        REQUIRE(red.run(sec(3)).has_value());
        CHECK_FALSE(red.stat("R", g + "RED Average Queue Size", 0).empty());
    }
}

// The `ip_rte_req_v4` ICI carries the attribute that tells `ip_dispatch` which of the two IGMP
// requests an application is making (spec-ip-multicast.md 7.1, 25.2 item 5).
TEST_CASE("ip_rte_req_v4 carries mcast_type beside the other multicast attributes") {
    netlab::packet::FormatRegistry reg;
    register_formats(reg);
    const auto fmt = reg.find(fmt_name::rte_req_v4);
    REQUIRE(fmt != nullptr);
    const std::vector<std::string_view> names = {"type",
                                                 "mcast_type",
                                                 "multicast_group_address",
                                                 "multicast_major_port",
                                                 "multicast_minor_port",
                                                 "multicast_application_port"};
    for (const std::string_view name : names) CHECK(fmt->index_of(name).has_value());
    netlab::packet::Ici ici(fmt);
    CHECK(ici.set_int("mcast_type", 1).has_value());
    CHECK(ici.get_int("mcast_type").value_or(-1) == 1);
    // A join is 0 and a leave is 1; a model must set the attribute explicitly, because the
    // record's own default is 0 and the real ICI's default is "undefined".
    CHECK(ici.set_int("mcast_type", 0).has_value());
    CHECK(ici.get_int("mcast_type").value_or(-1) == 0);
}
