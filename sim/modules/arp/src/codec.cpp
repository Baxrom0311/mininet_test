#include "netlab/arp/codec.hpp"

namespace netlab::arp {

std::optional<netaddr::ArpPacket> to_wire(const packet::Packet& pk) {
    if (!pk.valid() || !pk.format() || pk.format()->name() != kFmtArpV2) return std::nullopt;
    const auto hw = pk.get_int(fld::hardware_type);
    const auto pr = pk.get_int(fld::protocol_type);
    const auto op = pk.get_int(fld::opcode);
    const auto shw = pk.get_int(fld::src_hw_addr);
    const auto sip = pk.get_uint(fld::src_protocol_addr);
    const auto dhw = pk.get_int(fld::dest_hw_addr);
    const auto dip = pk.get_uint(fld::dest_protocol_addr);
    if (!hw || !pr || !op || !shw || !sip || !dhw || !dip) return std::nullopt;
    netaddr::ArpPacket w;
    w.hardware_type = static_cast<std::uint16_t>(*hw);
    w.protocol_type = static_cast<std::uint16_t>(*pr);
    w.opcode = static_cast<std::uint16_t>(*op);
    w.sender_mac = mac_to_netaddr(*shw);
    w.sender_ip = ip_to_netaddr(static_cast<std::uint32_t>(*sip));
    w.target_mac = mac_to_netaddr(*dhw);
    w.target_ip = ip_to_netaddr(static_cast<std::uint32_t>(*dip));
    return w;
}

bool from_wire(packet::Packet& pk, const netaddr::ArpPacket& w) {
    if (!pk.valid() || !pk.format() || pk.format()->name() != kFmtArpV2) return false;
    const bool ok = pk.set_int(fld::hardware_type, static_cast<std::int64_t>(w.hardware_type)) &&
                    pk.set_int(fld::protocol_type, static_cast<std::int64_t>(w.protocol_type)) &&
                    pk.set_int(fld::hardware_length, kHardwareLength) &&
                    pk.set_int(fld::protocol_length, kProtocolLength) &&
                    pk.set_int(fld::opcode, static_cast<std::int64_t>(w.opcode)) &&
                    pk.set_int(fld::src_hw_addr, mac_from_netaddr(w.sender_mac)) &&
                    pk.set_uint(fld::src_protocol_addr, ip_from_netaddr(w.sender_ip)) &&
                    pk.set_int(fld::dest_hw_addr, mac_from_netaddr(w.target_mac)) &&
                    pk.set_uint(fld::dest_protocol_addr, ip_from_netaddr(w.target_ip));
    return ok;
}

}  // namespace netlab::arp
