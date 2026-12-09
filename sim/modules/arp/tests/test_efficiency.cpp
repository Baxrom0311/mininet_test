// `ARP Sim Efficiency`, the default mode: no ARP frame is ever built, resolution is a lookup in
// the network-wide lower-layer address table, and an unresolvable next hop is logged and dropped
// (spec-ethernet-arp.md section 14 and acceptance test 27).
#include <catch2/catch_test_macros.hpp>

#include <string>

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
    // With efficiency on ARP registers in the global table instead of starting the sweep, but
    // the interface record learns the lower-layer address and type in *both* modes - the
    // reference model writes them inside the registration call as well, and the `ip` module
    // reads them to tell a LAN interface from a point-to-point one.
    CHECK(a->interface()->lower_layer_addr == 1);
    CHECK(a->interface()->lower_layer_type == kLowerLayerLan);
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

TEST_CASE("a next hop nobody registered is destroyed, and the drop is logged",
          "[arp][efficiency][acceptance]") {
    EffNet n;
    n.fx.script(*n.a, {IpRequest{sec(1.0), ip("10.0.0.77"), 900}});
    REQUIRE(n.fx.run(sec(2.0)));
    IpArpV4* a = n.fx.arp_of(*n.a);
    REQUIRE(a);
    CHECK(a->counters().lookup_failures == 1);
    CHECK(a->counters().sent_to_mac == 0);
    CHECK(n.a->mac_hooks->sent.empty());
    CHECK(n.b->ip_hooks->up.empty());
    // The packet goes, but not in silence: the reference model records every unmappable next hop
    // in its address-error log, and our channel for that is the network log. The run itself is
    // unaffected: no error, no simulation end.
    CHECK(n.fx.net().errors().empty());
    CHECK(!n.fx.net().sim_ended());
    std::size_t logged = 0;
    for (const std::string& l : n.fx.net().logs())
        if (l.find("10.0.0.77") != std::string::npos && l.find("no lower-layer address") != std::string::npos)
            ++logged;
    CHECK(logged == 1);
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
    // The reference model skips the whole registration call for a group interface, so the record
    // keeps its "no lower-layer address" values too.
    CHECK(a.table->interfaces[0].lower_layer_addr == kMacInvalid);
    CHECK(a.table->interfaces[0].lower_layer_type == 0);
}

TEST_CASE("an IPv4-inactive or unnumbered sub-interface publishes no address",
          "[arp][efficiency]") {
    // The reference registration gates every (sub-)interface on "IPv4 active and not
    // unnumbered"; without the gate a sub-interface that carries no IPv4 address would publish
    // its default 0.0.0.0 as a live mapping.
    Fixture fx;
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    Subinterface v6only;  // IPv6-only: no IPv4 address at all
    v6only.vid = 10;
    v6only.ipv4_active = false;
    v6only.ipv6_active = true;
    Subinterface unnumbered;
    unnumbered.primary = IpAddressRange{ip("10.2.0.1"), 24};
    unnumbered.vid = 20;
    unnumbered.unnumbered = true;
    Subinterface normal;
    normal.primary = IpAddressRange{ip("10.3.0.1"), 24};
    normal.vid = 30;
    sa.subinterfaces = {v6only, unnumbered, normal};
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    fx.script(a, {});
    REQUIRE(fx.run(sec(1.0)));
    CHECK(fx.address_table().size() == 2);  // the physical address and the third sub-interface
    CHECK(fx.address_table().lookup(ip("10.0.0.1")) == std::optional<std::int64_t>{1});
    CHECK(fx.address_table().lookup(ip("10.3.0.1")) == std::optional<std::int64_t>{1});
    CHECK(!fx.address_table().lookup(ip("0.0.0.0")).has_value());
    CHECK(!fx.address_table().lookup(ip("10.2.0.1")).has_value());
}

TEST_CASE("a registration records the sub-interface the address belongs to", "[arp][efficiency]") {
    // The reference table carries the minor port of every registered address under a second
    // address type, which is how IP recovers the sub-interface of a resolved next hop.
    Fixture fx;
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    Subinterface s0;
    s0.primary = IpAddressRange{ip("10.1.0.1"), 24};
    s0.secondary.push_back(IpAddressRange{ip("10.1.9.9"), 24});
    s0.vid = 10;
    Subinterface s1;
    s1.primary = IpAddressRange{ip("10.2.0.1"), 24};
    s1.vid = 20;
    sa.subinterfaces = {s0, s1};
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    fx.script(a, {});
    REQUIRE(fx.run(sec(1.0)));
    auto index_of = [&](const char* s) {
        auto r = fx.address_table().record(ip(s));
        REQUIRE(r);
        return r->subintf_index;
    };
    CHECK(index_of("10.0.0.1") == kSubintfPhysIntf);
    CHECK(index_of("10.1.0.1") == 0);
    CHECK(index_of("10.1.9.9") == 0);
    CHECK(index_of("10.2.0.1") == 1);
}

TEST_CASE("without a bound table nothing can be resolved, and ARP says so once",
          "[arp][efficiency]") {
    // The table is a per-network object; a model that never binds one resolves nothing - but it
    // is told, instead of blackholing every datagram of the run in silence.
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
    std::size_t warned = 0;
    for (const std::string& l : fx.net().logs())
        if (l.find("no lower layer address table is bound") != std::string::npos) ++warned;
    CHECK(warned == 1);
}

TEST_CASE("a handle with no type tag is not dereferenced as a table", "[arp][efficiency]") {
    // The table travels as an opaque integer; a publisher of some other integer under the same
    // sim attribute must not have it cast to an AddressTable.
    Fixture fx;
    fx.net().set_sim_attr(kSimAttrAddressTableKind, AttrValue{std::string("something::else/1")});
    fx.net().set_sim_attr(kSimAttrAddressTable, AttrValue{std::int64_t{0x12345678}});
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    fx.script(a, {IpRequest{sec(1.0), ip("10.0.0.2"), 300}});
    REQUIRE(fx.run(sec(2.0)));
    CHECK(fx.arp_of(a)->counters().lookup_failures == 1);
    CHECK(fx.address_table().size() == 0);
    std::size_t warned = 0;
    for (const std::string& l : fx.net().logs())
        if (l.find("no lower layer address table is bound") != std::string::npos) ++warned;
    CHECK(warned == 1);
}

TEST_CASE("the efficiency mode refuses a non-zero end lookahead", "[arp][efficiency][determinism]") {
    // The address table is written at time 0 outside the event order, so it is only safe while
    // no partition may run ahead of another. Refusing the combination is what keeps the mode's
    // results independent of the partition and thread count.
    NetworkConfig cfg;
    cfg.partitions = 2;
    cfg.threads = 2;
    cfg.end_lookahead = us(20);
    Fixture fx(cfg);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    HostSpec sb;
    sb.name = "B";
    sb.ip = ip("10.0.0.2");
    sb.mac = 2;
    sb.partition = 1;
    Host& a = fx.add_host(sa);
    (void)fx.add_host(sb);
    fx.connect_all(us(20));
    fx.script(a, {});
    REQUIRE(fx.run(sec(1.0)));
    CHECK(fx.net().sim_ended());
    CHECK(fx.net().end_message().find("end_lookahead") != std::string::npos);
}

TEST_CASE("an address two interfaces claim is reported when it is looked up",
          "[arp][efficiency]") {
    // The reference model keeps both registrations and complains at lookup time; ours keeps the
    // lower (node, module) pair - which is order-independent - and reports the clash on the
    // first lookup of the address, whichever way round the registrations arrived.
    Fixture fx;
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
    sc.ip = ip("10.0.0.2");  // the same address as B
    sc.mac = 3;
    Host& a = fx.add_host(sa);
    (void)fx.add_host(sb);
    (void)fx.add_host(sc);
    fx.connect_all(us(20));
    fx.script(a, {IpRequest{sec(1.0), ip("10.0.0.2"), 300}, IpRequest{sec(1.5), ip("10.0.0.2"), 300}});
    REQUIRE(fx.run(sec(2.0)));
    CHECK(fx.address_table().conflicts() == 1);
    auto rec = fx.address_table().record(ip("10.0.0.2"));
    REQUIRE(rec);
    CHECK(rec->contested);
    std::size_t warned = 0;
    for (const std::string& l : fx.net().logs())
        if (l.find("claimed by more than one interface") != std::string::npos) ++warned;
    CHECK(warned == 1);  // once per ARP module, not once per packet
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
    CHECK(rec->contested);  // set whichever way round the two registrations arrived
    // Registering exactly the same record again is idempotent and is not a clash.
    CHECK(t.register_address(ip("10.0.0.1"), 3, 4, 40));
    CHECK(t.conflicts() == 2);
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
