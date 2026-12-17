#include "netlab/arp/formats.hpp"

#include <utility>

namespace netlab::arp {
namespace {

using packet::FieldDef;
using packet::FormatDef;

void add_if_missing(packet::FormatRegistry& reg, FormatDef def) {
    if (reg.find(def.name)) return;
    (void)reg.add(std::move(def));
}

packet::Ici make(const packet::FormatRegistry& reg, std::string_view name) {
    auto fmt = reg.find(name);
    if (!fmt) return packet::Ici{};
    return packet::Ici{std::move(fmt)};
}

}  // namespace

void register_arp_formats(packet::FormatRegistry& reg) {
    // arp_v2: RFC 826 over Ethernet/IPv4. The two address fields are signed because the model
    // writes the broadcast sentinel -1 into them.
    add_if_missing(reg, FormatDef{kFmtArpV2,
                                  {
                                      FieldDef::int_(fld::hardware_type, 16),
                                      FieldDef::int_(fld::protocol_type, 16),
                                      FieldDef::int_(fld::hardware_length, 8),
                                      FieldDef::int_(fld::protocol_length, 8),
                                      FieldDef::int_(fld::opcode, 16),
                                      FieldDef::int_(fld::src_hw_addr, 48),
                                      FieldDef::uint_(fld::src_protocol_addr, 32),
                                      FieldDef::int_(fld::dest_hw_addr, 48),
                                      FieldDef::uint_(fld::dest_protocol_addr, 32),
                                  }});
    // ip_mac_req: ARP -> MAC. Five attributes, as in ip/ip_mac_req.ic.m; `hsrp_info` is the file's
    // one structure attribute, carried here as an opaque handle rather than a pointer value
    // (sim/CONTRACT.md). `ethernet` declares the same name and must declare it identically;
    // `netlab_format_agreement_tests` is the gate. The four plain integers carry no declared
    // width, like the attributes of every other ICI of the reference: an ICI is never transmitted,
    // so a width describes nothing and only adds a range check that can refuse a legitimate value
    // (sim/docs/validation.md section 24).
    add_if_missing(reg, FormatDef{kIciIpMacReq,
                                  {
                                      FieldDef::int_(ici_attr::dest_addr, 0),
                                      FieldDef::int_(ici_attr::protocol_type, 0),
                                      FieldDef::int_(ici_attr::vlan_id, 0),
                                      FieldDef::int_(ici_attr::src_mac_addr, 0),
                                      FieldDef::uint_(ici_attr::hsrp_info, 64),
                                  }});
    // ip_arp_req_v4: IP -> ARP.
    add_if_missing(reg, FormatDef{kIciIpArpReqV4,
                                  {
                                      FieldDef::int_(ici_attr::next_addr_family, 32),
                                      FieldDef::uint_(ici_attr::next_addr_v4, 32),
                                      FieldDef::bytes(ici_attr::next_addr_v6, 128),
                                      FieldDef::int_(ici_attr::minor_port, 32),
                                      FieldDef::int_(ici_attr::src_mac_addr, 64),
                                      FieldDef::int_(ici_attr::destroy_after_arping, 32),
                                  }});
    // ip_arp_ind_v4: ARP -> IP.
    add_if_missing(reg, FormatDef{kIciIpArpIndV4,
                                  {
                                      FieldDef::int_(ici_attr::minor_port, 32),
                                      FieldDef::int_(ici_attr::tunnel_index, 32),
                                  }});
    // eth_mac_ind: MAC -> ARP (owned by the MAC; registered here so ARP can be tested alone).
    add_if_missing(reg, FormatDef{kIciEthMacInd,
                                  {
                                      FieldDef::int_(ici_attr::dest_addr, 64),
                                      FieldDef::int_(ici_attr::src_addr, 64),
                                      FieldDef::int_(ici_attr::protocol_type, 32),
                                      FieldDef::int_(ici_attr::vlan_id, 32),
                                  }});
}

packet::Ici make_ip_mac_req(const packet::FormatRegistry& reg) {
    packet::Ici ici = make(reg, kIciIpMacReq);
    if (!ici.format()) return ici;
    (void)ici.set_int(ici_attr::dest_addr, kMacBroadcast);
    (void)ici.set_int(ici_attr::protocol_type, 0);
    (void)ici.set_int(ici_attr::vlan_id, kVlanNullVid);
    (void)ici.set_int(ici_attr::src_mac_addr, kMacBroadcast);
    (void)ici.set_uint(ici_attr::hsrp_info, 0);
    return ici;
}

packet::Ici make_ip_arp_req_v4(const packet::FormatRegistry& reg) {
    packet::Ici ici = make(reg, kIciIpArpReqV4);
    if (!ici.format()) return ici;
    (void)ici.set_int(ici_attr::next_addr_family, kAddrFamilyV4);
    (void)ici.set_uint(ici_attr::next_addr_v4, 0);
    (void)ici.set_bytes(ici_attr::next_addr_v6, packet::Bytes(16, std::byte{0}));
    (void)ici.set_int(ici_attr::minor_port, 0);
    (void)ici.set_int(ici_attr::src_mac_addr, kMacBroadcast);
    (void)ici.set_int(ici_attr::destroy_after_arping, 0);
    return ici;
}

packet::Ici make_ip_arp_ind_v4(const packet::FormatRegistry& reg) {
    packet::Ici ici = make(reg, kIciIpArpIndV4);
    if (!ici.format()) return ici;
    (void)ici.set_int(ici_attr::minor_port, kMinorPortNone);
    (void)ici.set_int(ici_attr::tunnel_index, kTunnelIndexNone);
    return ici;
}

packet::Ici make_eth_mac_ind(const packet::FormatRegistry& reg) {
    packet::Ici ici = make(reg, kIciEthMacInd);
    if (!ici.format()) return ici;
    (void)ici.set_int(ici_attr::dest_addr, kMacBroadcast);
    (void)ici.set_int(ici_attr::src_addr, kMacBroadcast);
    (void)ici.set_int(ici_attr::protocol_type, 0);
    (void)ici.set_int(ici_attr::vlan_id, kVlanNullVid);
    return ici;
}

void init_arp_v2_defaults(packet::Packet& pk) {
    (void)pk.set_int(fld::hardware_length, kHardwareLength);
    (void)pk.set_int(fld::protocol_length, kProtocolLength);
}

}  // namespace netlab::arp
