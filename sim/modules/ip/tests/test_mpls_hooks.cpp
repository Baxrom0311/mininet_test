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

    // "MPLS Info" carries SimTime picoseconds, so the delay sample the egress computes does not
    // lose resolution as the absolute simulation time grows.
    REQUIRE(pk.set_int("MPLS Info", SimTime::from_seconds(1.25).ps()));
    CHECK(*pk.get_int("MPLS Info") == SimTime::from_seconds(1.25).ps());

    // The length accessor reads the shim field's size without copying it.
    CHECK(*pk.bytes_size("MPLS Shim Header") == 8u);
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

TEST_CASE("the FEC of a label mapping binds to the longest-prefix match, not to an aggregate") {
    // The two primitives topology LDP's Label Mapping handling now rests on (spec-mpls.md 11.7).
    // Its first version walked `entries()` and stopped at the first prefix that *contained* the
    // FEC's address; that list is in (network, length) order, i.e. least specific first, so an
    // aggregate swallowed the LSP of a more specific prefix -- or, when the aggregate left by
    // another interface, the bind failed, the loop broke anyway and the right prefix was never
    // tried.
    Fib fib;
    const netaddr::Ipv4Prefix aggregate = *netaddr::Ipv4Prefix::parse("10.0.0.0/8");
    const netaddr::Ipv4Prefix specific = *netaddr::Ipv4Prefix::parse("10.0.5.0/24");
    NextHop via2;
    via2.addr = netaddr::Ipv4Address{10, 1, 0, 3};
    via2.port.iface = 2;
    NextHop via1;
    via1.addr = netaddr::Ipv4Address{10, 1, 0, 2};
    via1.port.iface = 1;
    REQUIRE(fib.add(aggregate, via2, RouteProto::Ospf, 7).outcome != AddOutcome::Rejected);
    REQUIRE(fib.add(specific, via1, RouteProto::Ospf, 7).outcome != AddOutcome::Rejected);

    // The entry order is what made the walk pick the wrong prefix.
    const std::vector<RouteEntry> all = fib.entries();
    REQUIRE(all.size() >= 2);
    CHECK(all.front().prefix == aggregate);

    // The table's own lookup answers the specific route, which is the one that gets the mark.
    const netaddr::Ipv4Address fec{10, 0, 5, 0};
    const RouteEntry* m = fib.match(fec);
    REQUIRE(m != nullptr);
    CHECK(m->prefix == specific);
    REQUIRE(fib.ldp_bind_set(m->prefix, 1, "10.0.5.0"));
    REQUIRE(fib.find(specific) != nullptr);
    CHECK(fib.find(specific)->hops[0].is_ldp_bound());
    CHECK(fib.find(specific)->hops[0].ldp_bound_iface == 1);
    // And the aggregate is untouched, which is what keeps all of 10/8 on plain IP forwarding.
    REQUIRE(fib.find(aggregate) != nullptr);
    CHECK_FALSE(fib.find(aggregate)->hops[0].is_ldp_bound());

    // A mapping that came back on an interface the matched route has no hop for is refused, so
    // the caller can report it instead of silently building an LSP nothing uses.
    CHECK_FALSE(fib.ldp_bind_set(aggregate, 1, "10.0.5.0"));
}

TEST_CASE("the marker is not part of a next hop's identity") {
    NextHop a;
    a.addr = netaddr::Ipv4Address{10, 0, 2, 2};
    a.port.iface = kIfaceLdpBind;
    a.ldp_fec_name = "10.0.5.0";
    NextHop b = a;
    b.ldp_fec_name = "10.0.6.0";
    CHECK(a == b);

    // Nor is the marker itself: a marked hop and the unmarked hop it was made from are the same
    // next hop, which is what keeps an IGP refresh from appending a duplicate.
    NextHop plain;
    plain.addr = a.addr;
    plain.port.iface = 1;
    NextHop marked = plain;
    marked.port.iface = kIfaceLdpBind;
    marked.ldp_bound_iface = 1;
    CHECK(marked == plain);
    CHECK(marked.effective_iface() == 1);
}

TEST_CASE("an IGP refresh of a marked route does not append a duplicate next hop") {
    // The defect this pins: `ldp_bind_set` writes the marker into `port.iface`, so if the marker
    // were part of the hop's identity the next SPF run's re-announcement of the very same route
    // would no longer match the marked hop, `Fib::add` would dedupe nothing, and the prefix
    // would silently become multipath -- about half its traffic bypassing the LSP.
    Fib fib;
    const netaddr::Ipv4Prefix p = *netaddr::Ipv4Prefix::parse("10.0.5.0/24");
    NextHop h;
    h.addr = netaddr::Ipv4Address{10, 1, 0, 2};
    h.port.iface = 1;
    REQUIRE(fib.add(p, h, RouteProto::Ospf, 7).outcome != AddOutcome::Rejected);
    REQUIRE(fib.ldp_bind_set(p, 1, "10.0.5.0"));

    // What every SPF run does: re-announce the identical route.
    (void)fib.add(p, h, RouteProto::Ospf, 7);
    const RouteEntry* e = fib.find(p);
    REQUIRE(e != nullptr);
    CHECK(e->hops.size() == 1);
    CHECK(e->hops[0].is_ldp_bound());
    CHECK(e->hops[0].ldp_fec_name == "10.0.5.0");

    // And after the mark is taken off again, still one hop.
    REQUIRE(fib.ldp_bind_clear(p, "10.0.5.0"));
    (void)fib.add(p, h, RouteProto::Ospf, 7);
    REQUIRE(fib.find(p) != nullptr);
    CHECK(fib.find(p)->hops.size() == 1);
    CHECK(fib.find(p)->hops[0].port.iface == 1);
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
