// The packet format and the ICI templates: field widths, the 224-bit packet and the exact
// initial values of every template (spec-ethernet-arp.md sections 3.3 / 4, acceptance test 47).
#include <catch2/catch_test_macros.hpp>

#include "netlab/arp/formats.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"

using namespace netlab;
using namespace netlab::arp;

namespace {
packet::FormatRegistry registry() {
    packet::FormatRegistry r;
    register_arp_formats(r);
    return r;
}
}  // namespace

TEST_CASE("arp_v2 has the nine fields of RFC 826 and measures 224 bits", "[arp][formats]") {
    auto reg = registry();
    auto fmt = reg.find(kFmtArpV2);
    REQUIRE(fmt);
    REQUIRE(fmt->fields().size() == 9);
    const std::vector<std::pair<const char*, unsigned>> want = {
        {fld::hardware_type, 16}, {fld::protocol_type, 16},     {fld::hardware_length, 8},
        {fld::protocol_length, 8}, {fld::opcode, 16},           {fld::src_hw_addr, 48},
        {fld::src_protocol_addr, 32}, {fld::dest_hw_addr, 48},  {fld::dest_protocol_addr, 32},
    };
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < want.size(); ++i) {
        CHECK(fmt->fields()[i].name == want[i].first);
        CHECK(fmt->fields()[i].bits == want[i].second);
        total += want[i].second;
    }
    CHECK(total == kArpV2SizeBits);
    CHECK(fmt->fixed_bits().has_value());
    CHECK(*fmt->fixed_bits() == kArpV2SizeBits);

    packet::PacketIdGenerator ids(0);
    packet::Packet pk = packet::Packet::create(ids, SimTime{}, fmt);
    CHECK(pk.size_bits() == kArpV2SizeBits);
    init_arp_v2_defaults(pk);
    CHECK(pk.get_int(fld::hardware_length).value() == 6);
    CHECK(pk.get_int(fld::protocol_length).value() == 4);
    // The broadcast sentinel must fit the signed 48-bit hardware-address fields.
    CHECK(pk.set_int(fld::dest_hw_addr, kMacBroadcast).has_value());
    CHECK(pk.get_int(fld::dest_hw_addr).value() == -1);
}

TEST_CASE("registration is idempotent", "[arp][formats]") {
    packet::FormatRegistry r;
    register_arp_formats(r);
    const std::size_t n = r.all().size();
    register_arp_formats(r);
    CHECK(r.all().size() == n);
    CHECK(n == 5);
}

TEST_CASE("ip_mac_req starts with the template's values", "[arp][formats]") {
    auto reg = registry();
    packet::Ici ici = make_ip_mac_req(reg);
    REQUIRE(ici.format());
    CHECK(ici.get_int(ici_attr::dest_addr).value() == -1);
    CHECK(ici.get_int(ici_attr::protocol_type).value() == 0);
    CHECK(ici.get_int(ici_attr::vlan_id).value() == 0);
    CHECK(ici.get_int(ici_attr::src_mac_addr).value() == -1);
    CHECK(ici.get_uint(ici_attr::hsrp_info).value() == 0);
}

TEST_CASE("ip_arp_ind_v4 starts with minor_port -1 and tunnel_index -50", "[arp][formats]") {
    auto reg = registry();
    packet::Ici ici = make_ip_arp_ind_v4(reg);
    REQUIRE(ici.format());
    CHECK(ici.get_int(ici_attr::minor_port).value() == kMinorPortNone);
    CHECK(ici.get_int(ici_attr::tunnel_index).value() == kTunnelIndexNone);
}

TEST_CASE("ip_arp_req_v4 and eth_mac_ind start with their template values", "[arp][formats]") {
    auto reg = registry();
    packet::Ici req = make_ip_arp_req_v4(reg);
    REQUIRE(req.format());
    CHECK(req.get_int(ici_attr::next_addr_family).value() == kAddrFamilyV4);
    CHECK(req.get_int(ici_attr::minor_port).value() == 0);
    CHECK(req.get_int(ici_attr::src_mac_addr).value() == -1);
    CHECK(req.get_int(ici_attr::destroy_after_arping).value() == 0);

    packet::Ici ind = make_eth_mac_ind(reg);
    REQUIRE(ind.format());
    CHECK(ind.get_int(ici_attr::dest_addr).value() == -1);
    CHECK(ind.get_int(ici_attr::src_addr).value() == -1);
    CHECK(ind.get_int(ici_attr::protocol_type).value() == 0);
    CHECK(ind.get_int(ici_attr::vlan_id).value() == 0);
}

TEST_CASE("an unregistered format yields an invalid template", "[arp][formats]") {
    packet::FormatRegistry empty;
    CHECK(make_ip_mac_req(empty).format() == nullptr);
    CHECK(make_ip_arp_req_v4(empty).format() == nullptr);
    CHECK(make_ip_arp_ind_v4(empty).format() == nullptr);
    CHECK(make_eth_mac_ind(empty).format() == nullptr);
}
