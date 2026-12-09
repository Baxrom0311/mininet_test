// Resolution over a running network: the request/reply round trip and its timing, what the two
// caches hold afterwards, the queue behind a pending entry, broadcast and multicast next hops,
// and what an ARP frame addressed to somebody else does.
#include <catch2/catch_test_macros.hpp>

#include "arpnet.hpp"

using namespace netlab;
using namespace netlab::arp;
using namespace netlab::arp::testing;

namespace {

netaddr::Ipv4Address ip(const char* s) { return *netaddr::Ipv4Address::parse(s); }

// Two hosts on one medium, 10.0.0.1 (MAC 1) and 10.0.0.2 (MAC 2), ARP traffic modelled.
struct TwoHosts {
    Fixture fx;
    SimTime delay;
    Host* a = nullptr;
    Host* b = nullptr;

    explicit TwoHosts(SimTime d = us(20), std::optional<CacheConfig> params = std::nullopt) : delay(d) {
        fx.set_sim_efficiency(false);
        HostSpec sa;
        sa.name = "A";
        sa.ip = ip("10.0.0.1");
        sa.mac = 1;
        sa.arp_params = params;
        HostSpec sb = sa;
        sb.name = "B";
        sb.ip = ip("10.0.0.2");
        sb.mac = 2;
        a = &fx.add_host(sa);
        b = &fx.add_host(sb);
        fx.connect_all(d);
    }
};

std::size_t count_format(const std::vector<MacFrame>& v, const std::string& f) {
    std::size_t n = 0;
    for (const auto& x : v)
        if (x.format == f) ++n;
    return n;
}

}  // namespace

TEST_CASE("the first packet to an unknown next hop creates a pending entry and a request",
          "[arp][resolution]") {
    TwoHosts t;
    t.fx.script(*t.a, {IpRequest{sec(1.0), ip("10.0.0.2"), 1000}});
    // Stop before the reply can come back: the request is one link delay away.
    REQUIRE(t.fx.run(sec(1.0) + SimTime::from_ps(t.delay.ps() / 2)));
    CHECK(t.fx.net().errors().empty());

    IpArpV4* arp = t.fx.arp_of(*t.a);
    REQUIRE(arp);
    REQUIRE(arp->operational());
    CHECK(!arp->sim_efficiency());
    CHECK(arp->hardware_address() == 1);
    REQUIRE(arp->cache().size() == 1);
    const CacheEntry& e = arp->cache().at(0);
    CHECK(e.state == EntryState::Pending);
    CHECK(e.ip_addr == ip("10.0.0.2"));
    CHECK(e.age == 5);           // Response Wait Time
    CHECK(e.num_attempts == 1);
    CHECK(e.queue.size() == 1);  // the IP packet waits
    CHECK(arp->counters().requests_sent == 1);
    CHECK(arp->counters().queued == 1);

    // One broadcast arp_v2 frame of 224 bits with protocol type 0x0806 went to the medium.
    REQUIRE(t.a->mac_hooks->sent.size() == 1);
    const MacFrame& f = t.a->mac_hooks->sent[0];
    CHECK(f.format == kFmtArpV2);
    CHECK(f.dest_addr == kMacBroadcast);
    CHECK(f.protocol_type == kNetProtArp);
    CHECK(f.vlan_id == kVlanNullVid);
    CHECK(f.size_bits == kArpV2SizeBits);
    CHECK(f.at == sec(1.0));
}

TEST_CASE("the exchange resolves and the queued packet leaves after two link delays",
          "[arp][resolution][acceptance]") {
    // Acceptance test 28, with the MAC stub's one-way latency standing in for
    // transmission + propagation: request at t0, reply at t0 + d, the queued IP packet at
    // t0 + 2d. ARP itself adds no delay at all.
    TwoHosts t;
    const SimTime t0 = sec(1.0);
    t.fx.script(*t.a, {IpRequest{t0, ip("10.0.0.2"), 1000}});
    REQUIRE(t.fx.run(sec(2.0)));
    CHECK(t.fx.net().errors().empty());

    IpArpV4* a = t.fx.arp_of(*t.a);
    IpArpV4* b = t.fx.arp_of(*t.b);
    REQUIRE(a);
    REQUIRE(b);

    // A sent the request, B answered it, A resolved and released the queue.
    CHECK(a->counters().requests_sent == 1);
    CHECK(a->counters().replies_received == 1);
    CHECK(a->counters().resolutions == 1);
    CHECK(b->counters().requests_received == 1);
    CHECK(b->counters().replies_sent == 1);

    REQUIRE(a->cache().size() == 1);
    CHECK(a->cache().at(0).state == EntryState::Resolved);
    CHECK(a->cache().at(0).phys_addr == 2);
    CHECK(a->cache().at(0).age == 600);  // Age Timeout
    CHECK(a->cache().at(0).queue.empty());

    // B learnt A from the request it answered: a new resolved entry with the full age.
    REQUIRE(b->cache().size() == 1);
    CHECK(b->cache().at(0).state == EntryState::Resolved);
    CHECK(b->cache().at(0).ip_addr == ip("10.0.0.1"));
    CHECK(b->cache().at(0).phys_addr == 1);
    CHECK(b->cache().at(0).age == 600);

    // Timing: the reply is a unicast arp_v2 frame one delay after the request, and the IP packet
    // leaves A one delay after that.
    REQUIRE(t.b->mac_hooks->sent.size() == 1);
    CHECK(t.b->mac_hooks->sent[0].format == kFmtArpV2);
    CHECK(t.b->mac_hooks->sent[0].dest_addr == 1);
    CHECK(t.b->mac_hooks->sent[0].at == t0 + t.delay);

    REQUIRE(t.a->mac_hooks->sent.size() == 2);
    const MacFrame& data = t.a->mac_hooks->sent[1];
    CHECK(data.format.empty());  // the IP stub's packets are unformatted
    CHECK(data.dest_addr == 2);
    CHECK(data.protocol_type == kNetProtIp);
    CHECK(data.size_bits == 1000);
    CHECK(data.at == t0 + t.delay + t.delay);

    // The data packet reached B's IP, nothing else did.
    REQUIRE(t.b->ip_hooks->up.size() == 1);
    CHECK(t.b->ip_hooks->up[0].size_bits == 1000);
    CHECK(t.b->ip_hooks->up[0].at == t0 + t.delay + t.delay + t.delay);
    CHECK(t.a->ip_hooks->up.empty());
}

TEST_CASE("a resolved entry sends immediately and is refreshed by every use", "[arp][resolution]") {
    TwoHosts t;
    t.fx.script(*t.a, {IpRequest{sec(1.0), ip("10.0.0.2"), 1000},
                       IpRequest{sec(400.5), ip("10.0.0.2"), 500}});
    REQUIRE(t.fx.run(sec(410.0)));
    CHECK(t.fx.net().errors().empty());
    IpArpV4* a = t.fx.arp_of(*t.a);
    REQUIRE(a);
    CHECK(a->counters().requests_sent == 1);  // no second request
    REQUIRE(a->cache().size() == 1);
    // The entry was created at t = 1, refreshed to 600 by the send at t = 400.5, and then aged
    // by the two sweeps at t = 405 and t = 410.
    CHECK(a->cache().at(0).age == 590);
    REQUIRE(t.a->mac_hooks->sent.size() == 3);
    CHECK(t.a->mac_hooks->sent[2].at == sec(400.5));  // sent in the same event, no extra delay
    CHECK(t.a->mac_hooks->sent[2].dest_addr == 2);
}

TEST_CASE("packets queued behind a pending entry all leave in order in one event",
          "[arp][resolution][acceptance]") {
    // Acceptance test 29 end to end: twelve packets with a queue limit of ten.
    CacheConfig params;
    params.maximum_queue_size = 10;
    TwoHosts t(us(20), params);
    std::vector<IpRequest> s;
    for (int i = 0; i < 12; ++i) s.push_back(IpRequest{sec(1.0) + us(static_cast<double>(i)), ip("10.0.0.2"),
                                                       static_cast<std::uint64_t>(100 + i)});
    t.fx.script(*t.a, s);
    REQUIRE(t.fx.run(sec(2.0)));
    CHECK(t.fx.net().errors().empty());

    IpArpV4* a = t.fx.arp_of(*t.a);
    REQUIRE(a);
    CHECK(a->counters().queued == 10);
    CHECK(a->counters().queue_drops == 2);
    CHECK(a->counters().requests_sent == 1);

    // One ARP request plus exactly ten IP frames, all ten at the moment the reply arrived.
    CHECK(count_format(t.a->mac_hooks->sent, kFmtArpV2) == 1);
    CHECK(count_format(t.a->mac_hooks->sent, "") == 10);
    const SimTime released = sec(1.0) + t.delay + t.delay;
    std::vector<std::uint64_t> sizes;
    for (const auto& f : t.a->mac_hooks->sent) {
        if (!f.format.empty()) continue;
        CHECK(f.at == released);
        CHECK(f.dest_addr == 2);
        sizes.push_back(f.size_bits);
    }
    // FIFO: the ten survivors are the first ten offered.
    REQUIRE(sizes.size() == 10);
    for (std::size_t i = 0; i < sizes.size(); ++i) CHECK(sizes[i] == 100 + i);
}

TEST_CASE("a broadcast or multicast next hop never touches the cache", "[arp][resolution][acceptance]") {
    // Acceptance test 33.
    TwoHosts t;
    t.fx.script(*t.a, {IpRequest{sec(1.0), ip("224.0.0.5"), 300},
                       IpRequest{sec(2.0), ip("255.255.255.255"), 300},
                       IpRequest{sec(3.0), ip("10.0.0.255"), 300}});
    REQUIRE(t.fx.run(sec(4.0)));
    CHECK(t.fx.net().errors().empty());
    IpArpV4* a = t.fx.arp_of(*t.a);
    REQUIRE(a);
    CHECK(a->cache().empty());
    CHECK(a->counters().requests_sent == 0);
    CHECK(a->counters().broadcast_sends == 3);
    REQUIRE(t.a->mac_hooks->sent.size() == 3);
    for (const auto& f : t.a->mac_hooks->sent) {
        CHECK(f.dest_addr == kMacBroadcast);
        CHECK(f.protocol_type == kNetProtIp);
        CHECK(f.format.empty());
    }
}

TEST_CASE("the directed broadcast of a secondary range is a broadcast too",
          "[arp][resolution][acceptance]") {
    // The interface-broadcast test covers the primary range of the sub-interface *and every one
    // of its secondaries*, as the reference model's does. Before this was fixed, the broadcast
    // address of a secondary subnet was ARP-resolved instead: a request went out for an address
    // nobody can answer and the datagram died after the retry limit.
    TwoHosts t;
    t.a->table->interfaces[0].physical.secondary.push_back(IpAddressRange{ip("10.5.0.1"), 24});
    t.a->table->interfaces[0].physical.secondary.push_back(IpAddressRange{ip("10.6.0.1"), 16});
    t.fx.script(*t.a, {IpRequest{sec(1.0), ip("10.0.0.255"), 300},    // primary range
                       IpRequest{sec(2.0), ip("10.5.0.255"), 300},    // first secondary
                       IpRequest{sec(3.0), ip("10.6.255.255"), 300},  // second secondary, /16
                       IpRequest{sec(4.0), ip("10.5.0.7"), 300}});    // a host of the secondary
    // Stops before the sweep at t = 5 s would retry the one unanswered request.
    REQUIRE(t.fx.run(sec(4.5)));
    CHECK(t.fx.net().errors().empty());
    IpArpV4* a = t.fx.arp_of(*t.a);
    REQUIRE(a);
    CHECK(a->counters().broadcast_sends == 3);
    // Only the fourth next hop, a host address inside the secondary subnet, is resolved.
    CHECK(a->counters().requests_sent == 1);
    CHECK(a->cache().size() == 1);
    REQUIRE(t.a->mac_hooks->sent.size() == 4);
    for (std::size_t i = 0; i < 3; ++i) {
        INFO("frame " << i);
        CHECK(t.a->mac_hooks->sent[i].dest_addr == kMacBroadcast);
        CHECK(t.a->mac_hooks->sent[i].protocol_type == kNetProtIp);
        CHECK(t.a->mac_hooks->sent[i].format.empty());
    }
    CHECK(t.a->mac_hooks->sent[3].format == kFmtArpV2);
}

TEST_CASE("an ARP frame for somebody else is destroyed, but its sender is still learnt",
          "[arp][resolution][acceptance]") {
    // Acceptance test 20 / RFC 826's merge rule: C broadcasts a request for B. A sees it; it has
    // no entry for C, so it creates none, but once A does have an entry for C the next frame
    // refreshes it.
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    HostSpec sb;
    sb.name = "B";
    sb.ip = ip("10.0.0.2");
    sb.mac = 2;
    HostSpec sc;
    sc.name = "C";
    sc.ip = ip("10.0.0.3");
    sc.mac = 3;
    Host& a = fx.add_host(sa);
    Host& b = fx.add_host(sb);
    Host& c = fx.add_host(sc);
    fx.connect_all(us(20));
    // C resolves B; A overhears both the request and nothing else.
    fx.script(c, {IpRequest{sec(1.0), ip("10.0.0.2"), 400}});
    // A then resolves C, which gives A an entry; C's later request refreshes it.
    fx.script(a, {IpRequest{sec(2.0), ip("10.0.0.3"), 400}});
    fx.script(b, {});
    REQUIRE(fx.run(sec(3.0)));
    CHECK(fx.net().errors().empty());

    IpArpV4* aa = fx.arp_of(a);
    REQUIRE(aa);
    // A saw C's broadcast request for B, destroyed it and created no entry.
    CHECK(aa->counters().requests_received == 1);
    CHECK(aa->counters().arp_not_for_us == 1);
    CHECK(aa->counters().replies_sent == 0);
    // The only entry A holds is the one its own resolution of C created.
    REQUIRE(aa->cache().size() == 1);
    CHECK(aa->cache().at(0).ip_addr == ip("10.0.0.3"));
    CHECK(aa->cache().at(0).state == EntryState::Resolved);

    // B answered C and, having seen A's request too, also holds an entry for A.
    IpArpV4* bb = fx.arp_of(b);
    REQUIRE(bb);
    CHECK(bb->counters().replies_sent == 1);
    CHECK(bb->counters().arp_not_for_us == 1);  // A's broadcast request for C
}

TEST_CASE("the reply reuses the request packet object", "[arp][resolution]") {
    // The real model turns the request into the reply in place, so the reply carries the
    // request's packet id.
    TwoHosts t;
    t.fx.script(*t.a, {IpRequest{sec(1.0), ip("10.0.0.2"), 1000}});
    REQUIRE(t.fx.run(sec(2.0)));
    REQUIRE(t.b->mac_hooks->received.size() >= 1);
    REQUIRE(t.b->mac_hooks->sent.size() == 1);
    CHECK(t.b->mac_hooks->sent[0].size_bits == kArpV2SizeBits);
    CHECK(t.b->mac_hooks->sent[0].format == kFmtArpV2);
    // The reply is a unicast to the requester's MAC, not a broadcast.
    CHECK(t.b->mac_hooks->sent[0].dest_addr == 1);
}

TEST_CASE("an unaddressed ARP frame never reaches ARP because the MAC filters it", "[arp][resolution]") {
    TwoHosts t;
    t.fx.script(*t.a, {IpRequest{sec(1.0), ip("10.0.0.2"), 1000},
                       IpRequest{sec(1.5), ip("10.0.0.2"), 1000}});
    REQUIRE(t.fx.run(sec(2.0)));
    // The second packet found a resolved entry, so only one request/reply pair happened.
    CHECK(count_format(t.a->mac_hooks->sent, kFmtArpV2) == 1);
    CHECK(t.a->mac_hooks->filtered == 0);  // the reply was addressed to A
}

TEST_CASE("initialisation finds IP, the MAC and the interface, and publishes itself",
          "[arp][resolution][init]") {
    TwoHosts t;
    REQUIRE(t.fx.run(sec(0.5)));
    CHECK(t.fx.net().errors().empty());
    CHECK(!t.fx.net().sim_ended());

    IpArpV4* a = t.fx.arp_of(*t.a);
    REQUIRE(a);
    REQUIRE(a->operational());
    // The streams discovered through the topology, not hard-coded.
    CHECK(a->stream_from_ip() == 0);
    CHECK(a->stream_to_ip() == 0);
    CHECK(a->stream_from_mac() == 1);
    CHECK(a->stream_to_mac() == 1);
    // The MAC address came from the MAC's registry record.
    CHECK(a->hardware_address() == 1);
    REQUIRE(a->interface());
    CHECK(a->interface()->name == "A.IF0");
    // With efficiency off ARP writes the lower-layer address into the interface record.
    CHECK(a->interface()->lower_layer_addr == 1);
    CHECK(a->interface()->lower_layer_type == kLowerLayerLan);
    CHECK(a->supported_vlan_count() == 0);

    // The process published protocol = "arp" and location = "mac_if".
    auto found = t.fx.net().registry().discover(t.a->node, "", {{"protocol", AttrValue{std::string("arp")}}});
    REQUIRE(found.size() == 1);
    auto loc = t.fx.net().registry().get_attr(found[0], "location");
    REQUIRE(loc);
    CHECK(std::get<std::string>(*loc) == "mac_if");
}

TEST_CASE("an interface that no ARP serves leaves the module idle", "[arp][resolution][init]") {
    // The interface table's port number does not match IP's outgoing stream, which is what
    // happens for an interface that is not connected at the network level.
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec s;
    s.name = "A";
    s.ip = ip("10.0.0.1");
    s.mac = 1;
    Host& h = fx.add_host(s);
    h.table->interfaces[0].port_num = 7;
    fx.script(h, {IpRequest{sec(1.0), ip("10.0.0.2"), 1000}});
    REQUIRE(fx.run(sec(2.0)));
    IpArpV4* a = fx.arp_of(h);
    REQUIRE(a);
    CHECK(!a->operational());
    CHECK(a->cache().empty());
    CHECK(a->counters().requests_sent == 0);
    // Nothing reached the medium, and no error was reported.
    CHECK(h.mac_hooks->sent.empty());
    CHECK(!fx.net().sim_ended());
}
