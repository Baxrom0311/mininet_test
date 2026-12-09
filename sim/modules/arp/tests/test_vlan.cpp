// VLAN sub-interfaces: the VID <-> sub-interface tables, the VID stamped on an outgoing frame,
// the sub-interface reported upwards, and the drop of a tagged frame that maps to nothing
// (spec-ethernet-arp.md 13.4 step 2 and acceptance test 34).
#include <catch2/catch_test_macros.hpp>

#include "arpnet.hpp"

using namespace netlab;
using namespace netlab::arp;
using namespace netlab::arp::testing;

namespace {

netaddr::Ipv4Address ip(const char* s) { return *netaddr::Ipv4Address::parse(s); }

Subinterface sub(const char* addr, std::int32_t vid, unsigned len = 24) {
    Subinterface s;
    s.primary = IpAddressRange{ip(addr), len};
    s.vid = vid;
    return s;
}

// Host A with three sub-interfaces, deliberately out of VID order so that the sorted lookup
// table is exercised, and host B with a plain interface.
struct VlanNet {
    Fixture fx;
    Host* a = nullptr;
    Host* b = nullptr;

    VlanNet() {
        fx.set_sim_efficiency(false);
        HostSpec sa;
        sa.name = "A";
        sa.ip = ip("10.0.0.1");
        sa.mac = 1;
        sa.subinterfaces = {sub("10.1.0.1", 30), sub("10.2.0.1", 10), sub("10.3.0.1", 20)};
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

TEST_CASE("the sub-interface tables are built and the VID lookup is sorted", "[arp][vlan]") {
    VlanNet n;
    n.fx.script(*n.a, {});
    REQUIRE(n.fx.run(sec(1.0)));
    IpArpV4* a = n.fx.arp_of(*n.a);
    REQUIRE(a);
    REQUIRE(a->operational());
    CHECK(a->supported_vlan_count() == 3);
    // Index -> VID keeps the configuration order.
    CHECK(a->vid_of_subinterface(0) == 30);
    CHECK(a->vid_of_subinterface(1) == 10);
    CHECK(a->vid_of_subinterface(2) == 20);
    // VID -> index is a sorted binary search over the three entries.
    CHECK(a->subinterface_of_vid(10) == 1);
    CHECK(a->subinterface_of_vid(20) == 2);
    CHECK(a->subinterface_of_vid(30) == 0);
    CHECK(a->subinterface_of_vid(1) == kSubintfUndefined);
    CHECK(a->subinterface_of_vid(40) == kSubintfUndefined);
    // The physical interface and an undefined index both answer with the physical record.
    REQUIRE(a->interface());
    CHECK(a->interface()->subinterface(kSubintfPhysIntf) == &a->interface()->physical);
    CHECK(a->interface()->subinterface(kSubintfUndefined) == &a->interface()->physical);
    CHECK(a->interface()->subinterface(3) == nullptr);
}

TEST_CASE("a sub-interface without a VLAN identifier is counted out and logged", "[arp][vlan]") {
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    sa.subinterfaces = {sub("10.1.0.1", 10), sub("10.2.0.1", kVlanNullVid)};
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    fx.script(a, {});
    REQUIRE(fx.run(sec(1.0)));
    IpArpV4* arp = fx.arp_of(a);
    REQUIRE(arp);
    CHECK(arp->supported_vlan_count() == 1);
    CHECK(arp->subinterface_of_vid(10) == 0);
    CHECK(arp->vid_of_subinterface(1) == kVlanNullVid);
    bool logged = false;
    for (const auto& line : fx.net().logs())
        if (line.find("no VLAN identifier") != std::string::npos) logged = true;
    CHECK(logged);
}

TEST_CASE("the frame of a sub-interface carries that sub-interface's VID",
          "[arp][vlan][acceptance]") {
    // Acceptance test 34: an IP packet with minor_port = k leaves with vlan_id = VID(k), and so
    // does the ARP request issued for it.
    VlanNet n;
    n.fx.script(*n.a, {IpRequest{sec(1.0), ip("10.0.0.2"), 700, /*minor_port=*/1}});
    REQUIRE(n.fx.run(sec(2.0)));
    CHECK(n.fx.net().errors().empty());
    REQUIRE(n.a->mac_hooks->sent.size() == 2);
    // The request for the pending entry.
    CHECK(n.a->mac_hooks->sent[0].format == kFmtArpV2);
    CHECK(n.a->mac_hooks->sent[0].vlan_id == 10);
    // The data packet, released once the reply arrived, on the same sub-interface.
    CHECK(n.a->mac_hooks->sent[1].format.empty());
    CHECK(n.a->mac_hooks->sent[1].vlan_id == 10);
    CHECK(n.a->mac_hooks->sent[1].dest_addr == 2);
}

TEST_CASE("the physical interface sends untagged", "[arp][vlan]") {
    VlanNet n;
    n.fx.script(*n.a, {IpRequest{sec(1.0), ip("10.0.0.2"), 700, kSubintfPhysIntf}});
    REQUIRE(n.fx.run(sec(2.0)));
    REQUIRE(!n.a->mac_hooks->sent.empty());
    for (const auto& f : n.a->mac_hooks->sent) CHECK(f.vlan_id == kVlanNullVid);
}

TEST_CASE("an untagged frame arriving on a VLAN interface is treated as VLAN 1",
          "[arp][vlan][acceptance]") {
    // Acceptance test 34: untagged means VLAN 1; with no sub-interface for VLAN 1 the frame is
    // not dropped but passed up for IP to deal with, and the indication carries no minor port.
    VlanNet n;
    n.fx.script(*n.b, {IpRequest{sec(1.0), ip("10.0.0.1"), 700}});  // B sends untagged to A
    n.fx.script(*n.a, {});
    REQUIRE(n.fx.run(sec(2.0)));
    CHECK(n.fx.net().errors().empty());
    IpArpV4* a = n.fx.arp_of(*n.a);
    REQUIRE(a);
    // B's untagged ARP request reached A, was accepted (A owns 10.0.0.1) and answered.
    CHECK(a->counters().requests_received == 1);
    CHECK(a->counters().replies_sent == 1);
    CHECK(a->counters().vlan_drops == 0);
    // The data packet that followed went up to IP without a sub-interface index.
    REQUIRE(a->counters().to_ip == 1);
    REQUIRE(n.a->ip_hooks->up.size() == 1);
    CHECK(!n.a->ip_hooks->up[0].had_ici);
}

TEST_CASE("a tagged frame whose VLAN maps to nothing is dropped and logged",
          "[arp][vlan][acceptance]") {
    VlanNet n;
    // B's MAC stamps VLAN 99 on everything it delivers upwards, which A's ARP cannot map.
    n.a->mac_hooks->use_rx_vlan_override = true;
    n.a->mac_hooks->rx_vlan_id = 99;
    n.fx.script(*n.b, {IpRequest{sec(1.0), ip("10.0.0.1"), 700}});
    n.fx.script(*n.a, {});
    REQUIRE(n.fx.run(sec(2.0)));
    IpArpV4* a = n.fx.arp_of(*n.a);
    REQUIRE(a);
    CHECK(a->counters().vlan_drops == 1);
    CHECK(a->counters().requests_received == 0);
    CHECK(a->counters().replies_sent == 0);
    CHECK(a->counters().to_ip == 0);
    bool logged = false;
    for (const auto& line : n.fx.net().logs())
        if (line.find("tagged with VLAN 99") != std::string::npos) logged = true;
    CHECK(logged);
}

TEST_CASE("a mapped tag reports its sub-interface to IP", "[arp][vlan][acceptance]") {
    VlanNet n;
    // Everything B delivers to A arrives tagged with VLAN 20, which is A's sub-interface 2.
    n.a->mac_hooks->use_rx_vlan_override = true;
    n.a->mac_hooks->rx_vlan_id = 20;
    n.fx.script(*n.b, {IpRequest{sec(1.0), ip("10.3.0.1"), 700}});  // the VLAN-20 address of A
    n.fx.script(*n.a, {});
    REQUIRE(n.fx.run(sec(2.0)));
    CHECK(n.fx.net().errors().empty());
    IpArpV4* a = n.fx.arp_of(*n.a);
    REQUIRE(a);
    CHECK(a->counters().vlan_drops == 0);
    CHECK(a->counters().requests_received == 1);
    CHECK(a->counters().replies_sent == 1);
    // A answered for a sub-interface address, so the reply left on that sub-interface.
    REQUIRE(n.a->mac_hooks->sent.size() == 1);
    CHECK(n.a->mac_hooks->sent[0].vlan_id == 20);
    // The data packet that followed went up with minor_port = 2.
    REQUIRE(n.a->ip_hooks->up.size() == 1);
    CHECK(n.a->ip_hooks->up[0].had_ici);
    CHECK(n.a->ip_hooks->up[0].minor_port == 2);
}

TEST_CASE("an address of any sub-interface counts as ours", "[arp][vlan]") {
    VlanNet n;
    IpArpV4* a = nullptr;
    n.fx.script(*n.a, {});
    n.fx.script(*n.b, {});
    REQUIRE(n.fx.run(sec(0.5)));
    a = n.fx.arp_of(*n.a);
    REQUIRE(a);
    REQUIRE(a->interface());
    CHECK(a->interface()->is_local_address(ip("10.0.0.1")));
    CHECK(a->interface()->is_local_address(ip("10.1.0.1")));
    CHECK(a->interface()->is_local_address(ip("10.2.0.1")));
    CHECK(a->interface()->is_local_address(ip("10.3.0.1")));
    CHECK(!a->interface()->is_local_address(ip("10.4.0.1")));
}

TEST_CASE("a secondary address also counts as ours", "[arp][vlan]") {
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    Host& a = fx.add_host(sa);
    a.table->interfaces[0].physical.secondary.push_back(IpAddressRange{ip("10.0.9.9"), 24});
    HostSpec sb;
    sb.name = "B";
    sb.ip = ip("10.0.0.2");
    sb.mac = 2;
    Host& b = fx.add_host(sb);
    fx.connect_all(us(20));
    fx.script(b, {IpRequest{sec(1.0), ip("10.0.9.9"), 700}});
    fx.script(a, {});
    REQUIRE(fx.run(sec(2.0)));
    IpArpV4* aa = fx.arp_of(a);
    REQUIRE(aa);
    CHECK(aa->interface()->is_local_address(ip("10.0.9.9")));
    CHECK(aa->counters().replies_sent == 1);
    IpArpV4* bb = fx.arp_of(b);
    REQUIRE(bb);
    CHECK(bb->counters().resolutions == 1);
    REQUIRE(bb->cache().size() == 1);
    // The reply's sender address is the address that was asked for, not the primary one.
    CHECK(bb->cache().at(0).ip_addr == ip("10.0.9.9"));
    CHECK(bb->cache().at(0).phys_addr == 1);
}
