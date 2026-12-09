// The three places the MPLS module reaches into IP (sim/docs/spec-mpls.md 4.4, 11.7, 21.1):
// the two shim fields on the datagram format, the FEC and VRF names in the routing record, and
// the LDP-bind marker on a FIB next hop. The MPLS module writes and reads them; what IP has to
// guarantee is that they exist, that they cost nothing when nothing uses them, that the
// datagram's own size counts 32 bits per label after any header rewrite, and that the marker is
// reversible.
#include <catch2/catch_test_macros.hpp>

#include "netlab/ip/fib.hpp"
#include "netlab/ip/formats.hpp"
#include "netlab/ip/module_data.hpp"

using namespace netlab;
using namespace netlab::ip;

TEST_CASE("the datagram format carries the two MPLS fields and counts 32 bits per label") {
    packet::FormatRegistry reg;
    register_formats(reg);
    auto fmt = reg.find(fmt_name::dgram_v4);
    REQUIRE(fmt != nullptr);
    CHECK(fmt->index_of("MPLS Shim Header").has_value());
    CHECK(fmt->index_of("MPLS Info").has_value());

    Dgram d;
    CHECK(d.shim_entries == 0);
    CHECK(dgram_own_bits(d) == kIpv4HeaderBits);
    d.shim_entries = 1;
    CHECK(dgram_own_bits(d) == kIpv4HeaderBits + 32);
    d.shim_entries = 3;
    CHECK(dgram_own_bits(d) == kIpv4HeaderBits + 96);
    d.options_set = true;
    CHECK(dgram_own_bits(d) == kIpv4HeaderBits + kOptionsBits + 96);
}

TEST_CASE("dgram_get derives the label count from the shim field and dgram_set leaves it alone") {
    packet::FormatRegistry reg;
    register_formats(reg);
    packet::PacketIdGenerator ids(0);
    packet::Packet pk = packet::Packet::create(ids, SimTime{}, reg.find(fmt_name::dgram_v4));
    Dgram d;
    d.ttl = 64;
    d.dest = netaddr::Ipv4Address{10, 0, 0, 1};
    REQUIRE(dgram_set(pk, d));
    REQUIRE(dgram_get(pk).has_value());
    CHECK(dgram_get(pk)->shim_entries == 0);

    REQUIRE(pk.set_bytes("MPLS Shim Header", packet::Bytes(8, std::byte{0})));  // two labels
    REQUIRE(dgram_get(pk)->shim_entries == 2);

    // A header rewrite does not disturb the field, so the size accounting survives it.
    Dgram again = *dgram_get(pk);
    again.ttl = 63;
    REQUIRE(dgram_set(pk, again));
    CHECK(dgram_get(pk)->shim_entries == 2);
    CHECK(dgram_own_bits(*dgram_get(pk)) == kIpv4HeaderBits + 64);

    // "MPLS Info" is an ordinary double field, which is what the egress reads back.
    REQUIRE(pk.set_double("MPLS Info", 1.25));
    CHECK(*pk.get_double("MPLS Info") == 1.25);
}

TEST_CASE("the LDP-bind marker replaces the interface index and is reversible") {
    Fib fib;
    const netaddr::Ipv4Prefix p = *netaddr::Ipv4Prefix::parse("10.0.5.0/24");
    NextHop h;
    h.addr = netaddr::Ipv4Address{10, 0, 2, 2};
    h.port.iface = 1;
    REQUIRE(fib.add(p, h, RouteProto::Static, 1).outcome != AddOutcome::Rejected);

    CHECK(fib.ldp_bind_set(p, 1, "10.0.5.0"));
    const RouteEntry* e = fib.find(p);
    REQUIRE(e != nullptr);
    REQUIRE(e->hops.size() == 1);
    CHECK(e->hops[0].port.iface == kIfaceLdpBind);
    CHECK(e->hops[0].ldp_bound_iface == 1);
    CHECK(e->hops[0].ldp_fec_name == "10.0.5.0");

    // Marking the same hop again only refreshes the FEC name.
    CHECK(fib.ldp_bind_set(p, 1, "10.0.5.0"));
    CHECK(fib.find(p)->hops[0].ldp_bound_iface == 1);

    CHECK(fib.ldp_bind_clear(p, "10.0.5.0"));
    CHECK(fib.find(p)->hops[0].port.iface == 1);
    CHECK(fib.find(p)->hops[0].ldp_fec_name.empty());
    CHECK_FALSE(fib.ldp_bind_clear(p, "10.0.5.0"));

    // A hop that does not leave through the named interface is not marked, and an unknown
    // prefix is refused.
    CHECK_FALSE(fib.ldp_bind_set(p, 7, "10.0.5.0"));
    CHECK_FALSE(fib.ldp_bind_set(*netaddr::Ipv4Prefix::parse("10.9.9.0/24"), 1, "x"));
}

TEST_CASE("the marker is not part of a next hop's identity") {
    NextHop a;
    a.addr = netaddr::Ipv4Address{10, 0, 2, 2};
    a.port.iface = kIfaceLdpBind;
    a.ldp_fec_name = "10.0.5.0";
    NextHop b = a;
    b.ldp_fec_name = "10.0.6.0";
    CHECK(a == b);
}

TEST_CASE("the routing record carries the FEC and VRF names MPLS reads") {
    RteInfoPool pool;
    const std::int64_t h = pool.create();
    RteInfo* r = pool.get(h);
    REQUIRE(r != nullptr);
    CHECK(r->mpls_fec_name.empty());
    CHECK(r->pe_vrf_name.empty());
    r->mpls_fec_name = "-1#6#167772161#167772417#-1#80#2";
    r->pe_vrf_name = "red";
    CHECK(pool.get(h)->mpls_fec_name == "-1#6#167772161#167772417#-1#80#2");
    CHECK(pool.get(h)->pe_vrf_name == "red");
    pool.destroy(h);
}
