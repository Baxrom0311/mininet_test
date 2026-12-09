// `ARP Sim Efficiency`, the default mode: no ARP frame is ever built, resolution is a lookup in
// the network-wide lower-layer address table, and an unresolvable next hop is dropped without a
// word (spec-ethernet-arp.md section 14 and acceptance test 27).
#include <catch2/catch_test_macros.hpp>

#include "arpnet.hpp"

using namespace netlab;
using namespace netlab::arp;
using namespace netlab::arp::testing;

namespace {

netaddr::Ipv4Address ip(const char* s) { return *netaddr::Ipv4Address::parse(s); }

struct EffNet {
    Fixture fx;
    Host* a = nullptr;
    Host* b = nullptr;

    EffNet() {
        HostSpec sa;
        sa.name = "A";
        sa.ip = ip("10.0.0.1");
        sa.mac = 1;
        a = &fx.add_host(sa);
        HostSpec sb;
        sb.name = "B";
        sb.ip = ip("10.0.0.2");
        sb.mac = 2;
        b = &fx.add_host(sb);
        fx.connect_all(us(20));
    }
};

}  // namespace

TEST_CASE("the efficiency switch defaults to enabled", "[arp][efficiency][acceptance]") {
    EffNet n;
    n.fx.script(*n.a, {});
    REQUIRE(n.fx.run(sec(1.0)));
    IpArpV4* a = n.fx.arp_of(*n.a);
    REQUIRE(a);
    CHECK(a->sim_efficiency());
    // With efficiency on ARP registers in the global table instead of writing the interface
    // record and starting the sweep.
    CHECK(a->interface()->lower_layer_addr == kMacInvalid);
    CHECK(a->interface()->lower_layer_type == 0);
    CHECK(a->counters().sweeps == 0);
    // Both hosts registered their one address.
    CHECK(n.fx.address_table().size() == 2);
    CHECK(n.fx.address_table().lookup(ip("10.0.0.1")) == std::optional<std::int64_t>{1});
    CHECK(n.fx.address_table().lookup(ip("10.0.0.2")) == std::optional<std::int64_t>{2});
    CHECK(n.fx.address_table().conflicts() == 0);
}

TEST_CASE("an IP packet is sent at once with no ARP traffic at all",
          "[arp][efficiency][acceptance]") {
    // Acceptance test 27.
    EffNet n;
    n.fx.script(*n.a, {IpRequest{sec(1.0), ip("10.0.0.2"), 900}});
    REQUIRE(n.fx.run(sec(2.0)));
    CHECK(n.fx.net().errors().empty());
    IpArpV4* a = n.fx.arp_of(*n.a);
    REQUIRE(a);
    CHECK(a->cache().empty());
    CHECK(a->counters().requests_sent == 0);
    CHECK(a->counters().replies_sent == 0);
    REQUIRE(n.a->mac_hooks->sent.size() == 1);
    const MacFrame& f = n.a->mac_hooks->sent[0];
    CHECK(f.format.empty());
    CHECK(f.dest_addr == 2);
    CHECK(f.protocol_type == kNetProtIp);
    CHECK(f.at == sec(1.0));  // no resolution delay whatsoever
    // It arrived at B's IP one link delay later.
    REQUIRE(n.b->ip_hooks->up.size() == 1);
    CHECK(n.b->ip_hooks->up[0].at == sec(1.0) + us(20));
    CHECK(n.b->ip_hooks->up[0].size_bits == 900);
}

TEST_CASE("a next hop nobody registered is destroyed silently", "[arp][efficiency][acceptance]") {
    EffNet n;
    n.fx.script(*n.a, {IpRequest{sec(1.0), ip("10.0.0.77"), 900}});
    REQUIRE(n.fx.run(sec(2.0)));
    IpArpV4* a = n.fx.arp_of(*n.a);
    REQUIRE(a);
    CHECK(a->counters().lookup_failures == 1);
    CHECK(a->counters().sent_to_mac == 0);
    CHECK(n.a->mac_hooks->sent.empty());
    CHECK(n.b->ip_hooks->up.empty());
    // Silently: no error, no simulation end, no log line about it.
    CHECK(n.fx.net().errors().empty());
    CHECK(!n.fx.net().sim_ended());
}

TEST_CASE("broadcast and multicast still go out in efficiency mode", "[arp][efficiency]") {
    EffNet n;
    n.fx.script(*n.a, {IpRequest{sec(1.0), ip("224.0.0.5"), 300},
                       IpRequest{sec(2.0), ip("255.255.255.255"), 300}});
    REQUIRE(n.fx.run(sec(3.0)));
    CHECK(n.fx.arp_of(*n.a)->counters().broadcast_sends == 2);
    REQUIRE(n.a->mac_hooks->sent.size() == 2);
    for (const auto& f : n.a->mac_hooks->sent) CHECK(f.dest_addr == kMacBroadcast);
}

TEST_CASE("an incoming frame still reaches IP in efficiency mode", "[arp][efficiency]") {
    EffNet n;
    n.fx.script(*n.b, {IpRequest{sec(1.0), ip("10.0.0.1"), 650}});
    n.fx.script(*n.a, {});
    REQUIRE(n.fx.run(sec(2.0)));
    IpArpV4* a = n.fx.arp_of(*n.a);
    REQUIRE(a);
    CHECK(a->counters().to_ip == 1);
    REQUIRE(n.a->ip_hooks->up.size() == 1);
    CHECK(n.a->ip_hooks->up[0].size_bits == 650);
}

TEST_CASE("every address of every sub-interface is registered", "[arp][efficiency]") {
    Fixture fx;
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    Subinterface s1;
    s1.primary = IpAddressRange{ip("10.1.0.1"), 24};
    s1.vid = 10;
    s1.secondary.push_back(IpAddressRange{ip("10.1.9.9"), 24});
    sa.subinterfaces = {s1};
    Host& a = fx.add_host(sa);
    a.table->interfaces[0].physical.secondary.push_back(IpAddressRange{ip("10.0.9.9"), 24});
    fx.connect_all(us(20));
    fx.script(a, {});
    REQUIRE(fx.run(sec(1.0)));
    CHECK(fx.address_table().size() == 4);
    for (const char* s : {"10.0.0.1", "10.0.9.9", "10.1.0.1", "10.1.9.9"})
        CHECK(fx.address_table().lookup(ip(s)) == std::optional<std::int64_t>{1});
}

TEST_CASE("an aggregate interface is left to the link-aggregation protocol", "[arp][efficiency]") {
    Fixture fx;
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    Host& a = fx.add_host(sa);
    a.table->interfaces[0].group = true;
    fx.connect_all(us(20));
    fx.script(a, {});
    REQUIRE(fx.run(sec(1.0)));
    CHECK(fx.arp_of(a)->operational());
    CHECK(fx.address_table().size() == 0);
}

TEST_CASE("without a bound table nothing can be resolved", "[arp][efficiency]") {
    // The table is a per-network object; a model that never binds one simply resolves nothing.
    Fixture fx;
    fx.net().set_sim_attr(kSimAttrAddressTable, AttrValue{std::int64_t{0}});
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    fx.script(a, {IpRequest{sec(1.0), ip("10.0.0.2"), 300}});
    REQUIRE(fx.run(sec(2.0)));
    CHECK(fx.arp_of(a)->counters().lookup_failures == 1);
    CHECK(a.mac_hooks->sent.empty());
}

TEST_CASE("a conflicting registration is resolved by the lower module, not by arrival order",
          "[arp][efficiency][determinism]") {
    AddressTable t;
    // Deliberately registered out of order; the lower (node, module) pair must win either way.
    CHECK(t.register_address(ip("10.0.0.1"), 7, 9, 90));
    CHECK(t.register_address(ip("10.0.0.1"), 3, 4, 40));
    CHECK(t.lookup(ip("10.0.0.1")) == std::optional<std::int64_t>{3});
    CHECK(!t.register_address(ip("10.0.0.1"), 5, 6, 60));
    CHECK(t.lookup(ip("10.0.0.1")) == std::optional<std::int64_t>{3});
    CHECK(t.conflicts() == 2);
    auto rec = t.record(ip("10.0.0.1"));
    REQUIRE(rec);
    CHECK(rec->node == 4);
    CHECK(rec->module == 40);
    CHECK(rec->type == kLowerLayerLan);
    t.clear();
    CHECK(t.size() == 0);
    CHECK(t.conflicts() == 0);
    CHECK(!t.lookup(ip("10.0.0.1")).has_value());
}

TEST_CASE("the efficiency switch accepts the toggle spellings", "[arp][efficiency]") {
    for (const char* v : {"Disabled", "disabled", "FALSE"}) {
        Fixture fx;
        fx.net().set_sim_attr(kSimAttrSimEfficiency, AttrValue{std::string(v)});
        HostSpec sa;
        sa.name = "A";
        sa.ip = ip("10.0.0.1");
        sa.mac = 1;
        Host& a = fx.add_host(sa);
        fx.connect_all(us(20));
        fx.script(a, {});
        REQUIRE(fx.run(sec(1.0)));
        INFO("value " << v);
        CHECK(!fx.arp_of(a)->sim_efficiency());
    }
    for (const char* v : {"Enabled", "enabled", "TRUE", "nonsense"}) {
        Fixture fx;
        fx.net().set_sim_attr(kSimAttrSimEfficiency, AttrValue{std::string(v)});
        HostSpec sa;
        sa.name = "A";
        sa.ip = ip("10.0.0.1");
        sa.mac = 1;
        Host& a = fx.add_host(sa);
        fx.connect_all(us(20));
        fx.script(a, {});
        REQUIRE(fx.run(sec(1.0)));
        INFO("value " << v);
        CHECK(fx.arp_of(a)->sim_efficiency());
    }
}
