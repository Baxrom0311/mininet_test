// The arp_v2 <-> netaddr bridge: the MAC sentinel mapping, round trips through the simulator
// fields and the RFC 826 byte layout, and known-answer vectors taken from the RFC's example.
#include <catch2/catch_test_macros.hpp>

#include <array>

#include "netlab/arp/codec.hpp"
#include "netlab/netaddr/headers.hpp"

using namespace netlab;
using namespace netlab::arp;

namespace {

packet::FormatRegistry registry() {
    packet::FormatRegistry r;
    register_arp_formats(r);
    return r;
}

packet::Packet make_pk(packet::FormatRegistry& reg, packet::PacketIdGenerator& ids) {
    return packet::Packet::create(ids, SimTime{}, reg.find(kFmtArpV2));
}

std::string hex(const netaddr::Bytes& b) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (auto x : b) {
        s += d[static_cast<unsigned>(x) >> 4];
        s += d[static_cast<unsigned>(x) & 0xF];
    }
    return s;
}

}  // namespace

TEST_CASE("the MAC sentinel maps onto the broadcast address and back", "[arp][codec]") {
    CHECK(mac_to_netaddr(kMacBroadcast) == netaddr::MacAddress::broadcast());
    CHECK(mac_from_netaddr(netaddr::MacAddress::broadcast()) == -1);
    CHECK(mac_to_netaddr(0) == netaddr::MacAddress::zero());
    CHECK(mac_from_netaddr(netaddr::MacAddress::zero()) == 0);
    // Small integers, which is what an OPNET MAC address is, pass through unchanged.
    for (std::int64_t v : {std::int64_t{0}, std::int64_t{1}, std::int64_t{7}, std::int64_t{0xFFFFFFFF}})
        CHECK(mac_from_netaddr(mac_to_netaddr(v)) == v);
    // The mapping is a bijection over the whole 48-bit space, including the top half.
    for (std::uint64_t u : {std::uint64_t{0x800000000000ull}, std::uint64_t{0xFFFFFFFFFFFEull},
                            std::uint64_t{0x001A2B3C4D5Eull}}) {
        const auto m = netaddr::MacAddress::from_uint64(u);
        const std::int64_t v = mac_from_netaddr(m);
        CHECK(mac_field_fits(v));
        CHECK(mac_to_netaddr(v) == m);
    }
}

TEST_CASE("an arp_v2 packet round trips through the wire struct", "[arp][codec]") {
    auto reg = registry();
    packet::PacketIdGenerator ids(0);
    packet::Packet pk = make_pk(reg, ids);

    netaddr::ArpPacket w;
    w.opcode = netaddr::arp::op_request;
    w.sender_mac = *netaddr::MacAddress::parse("00:1a:2b:3c:4d:5e");
    w.sender_ip = *netaddr::Ipv4Address::parse("10.0.0.1");
    w.target_mac = netaddr::MacAddress::broadcast();
    w.target_ip = *netaddr::Ipv4Address::parse("10.0.0.2");
    REQUIRE(from_wire(pk, w));

    CHECK(pk.get_int(fld::hardware_type).value() == 1);
    CHECK(pk.get_int(fld::protocol_type).value() == 0x0800);
    CHECK(pk.get_int(fld::hardware_length).value() == 6);
    CHECK(pk.get_int(fld::protocol_length).value() == 4);
    CHECK(pk.get_int(fld::opcode).value() == 1);
    CHECK(pk.get_int(fld::dest_hw_addr).value() == -1);
    CHECK(pk.get_uint(fld::src_protocol_addr).value() == 0x0A000001u);

    auto back = to_wire(pk);
    REQUIRE(back);
    CHECK(*back == w);
}

TEST_CASE("the encoded bytes are the 28 octets of RFC 826", "[arp][codec][rfc]") {
    auto reg = registry();
    packet::PacketIdGenerator ids(0);
    packet::Packet pk = make_pk(reg, ids);
    netaddr::ArpPacket w;
    w.opcode = netaddr::arp::op_request;
    w.sender_mac = *netaddr::MacAddress::parse("00:00:00:00:00:07");
    w.sender_ip = *netaddr::Ipv4Address::parse("192.168.1.7");
    w.target_mac = netaddr::MacAddress::broadcast();
    w.target_ip = *netaddr::Ipv4Address::parse("192.168.1.9");
    REQUIRE(from_wire(pk, w));
    auto wire = to_wire(pk);
    REQUIRE(wire);
    auto bytes = wire->encode();
    REQUIRE(bytes);
    REQUIRE(bytes->size() == netaddr::arp::packet_size);
    REQUIRE(bytes->size() * 8 == kArpV2SizeBits);
    // htype 0001, ptype 0800, hlen 06, plen 04, op 0001, sha, spa, tha, tpa.
    CHECK(hex(*bytes) == "00010800060400010000000000" "07" "c0a80107" "ffffffffffff" "c0a80109");

    auto decoded = netaddr::ArpPacket::decode(*bytes);
    REQUIRE(decoded);
    CHECK(*decoded == *wire);
}

TEST_CASE("a reply round trips too, with the requester's MAC as the target", "[arp][codec][rfc]") {
    auto reg = registry();
    packet::PacketIdGenerator ids(0);
    packet::Packet pk = make_pk(reg, ids);
    netaddr::ArpPacket w;
    w.opcode = netaddr::arp::op_reply;
    w.sender_mac = *netaddr::MacAddress::parse("00:00:00:00:00:09");
    w.sender_ip = *netaddr::Ipv4Address::parse("192.168.1.9");
    w.target_mac = *netaddr::MacAddress::parse("00:00:00:00:00:07");
    w.target_ip = *netaddr::Ipv4Address::parse("192.168.1.7");
    REQUIRE(from_wire(pk, w));
    auto bytes = to_wire(pk)->encode();
    REQUIRE(bytes);
    CHECK(hex(*bytes) == "00010800060400020000000000" "09" "c0a80109" "000000000007" "c0a80107");
    auto back = netaddr::ArpPacket::decode(*bytes);
    REQUIRE(back);
    CHECK(*back == w);
}

TEST_CASE("a packet of another format is refused", "[arp][codec]") {
    packet::FormatRegistry reg;
    (void)reg.add(packet::FormatDef{"other", {packet::FieldDef::uint_("x", 8)}});
    packet::PacketIdGenerator ids(0);
    packet::Packet other = packet::Packet::create(ids, SimTime{}, reg.find("other"));
    CHECK(!to_wire(other).has_value());
    CHECK(!from_wire(other, netaddr::ArpPacket{}));
    packet::Packet none;
    CHECK(!to_wire(none).has_value());
}
