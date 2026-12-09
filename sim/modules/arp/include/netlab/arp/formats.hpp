#pragma once
// The packet format and the ICI formats of the ARP layer, and constructors that reproduce the
// field defaults of the real templates (sim/docs/spec-ethernet-arp.md sections 3.3, 4 and
// acceptance test 47). Registration is idempotent so that the modules which share these formats
// (ip, ethernet) may all call it on the same network.
#include <cstdint>
#include <string_view>

#include "netlab/arp/constants.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"

namespace netlab::arp {

// ---- format names ----------------------------------------------------------------------------
inline constexpr const char* kFmtArpV2 = "arp_v2";
inline constexpr const char* kIciIpMacReq = "ip_mac_req";
inline constexpr const char* kIciIpArpReqV4 = "ip_arp_req_v4";
inline constexpr const char* kIciIpArpIndV4 = "ip_arp_ind_v4";
inline constexpr const char* kIciEthMacInd = "eth_mac_ind";

// ---- arp_v2 field names (exactly the names the model writes) ---------------------------------
namespace fld {
inline constexpr const char* hardware_type = "hardware type";
inline constexpr const char* protocol_type = "protocol type";
inline constexpr const char* hardware_length = "hardware length";
inline constexpr const char* protocol_length = "protocol length";
inline constexpr const char* opcode = "arp opcode";
inline constexpr const char* src_hw_addr = "src hw addr";
inline constexpr const char* src_protocol_addr = "src protocol addr";
inline constexpr const char* dest_hw_addr = "dest hw addr";
inline constexpr const char* dest_protocol_addr = "dest protocol addr";
}  // namespace fld

// ---- ICI attribute names ---------------------------------------------------------------------
namespace ici_attr {
// ip_mac_req (ARP -> MAC) and eth_mac_ind (MAC -> ARP)
inline constexpr const char* dest_addr = "dest_addr";
inline constexpr const char* src_addr = "src_addr";
inline constexpr const char* protocol_type = "protocol_type";
inline constexpr const char* vlan_id = "vlan_id";
inline constexpr const char* src_mac_addr = "src_mac_addr";
inline constexpr const char* hsrp_info = "hsrp_info";
// ip_arp_req_v4 (IP -> ARP). OPNET carries the next hop as a pointer to an InetT_Address
// structure; our ICIs are typed value bags, so the address travels by value in three fields
// (adapted, documented in the spec).
inline constexpr const char* next_addr_family = "next_addr family";
inline constexpr const char* next_addr_v4 = "next_addr";
inline constexpr const char* next_addr_v6 = "next_addr v6";
inline constexpr const char* minor_port = "minor_port";
inline constexpr const char* destroy_after_arping = "destroy_after_arping";
// ip_arp_ind_v4 (ARP -> IP)
inline constexpr const char* tunnel_index = "tunnel_index";
}  // namespace ici_attr

// Address families carried in `next_addr family` (the numbers OPNET's InetT family enum uses).
inline constexpr std::int32_t kAddrFamilyV4 = 4;
inline constexpr std::int32_t kAddrFamilyV6 = 6;

// Total size of a fully written `arp_v2` packet: 16+16+8+8+16+48+32+48+32.
inline constexpr std::uint64_t kArpV2SizeBits = 224;

// Registers `arp_v2`, `ip_mac_req`, `ip_arp_req_v4`, `ip_arp_ind_v4` and `eth_mac_ind` in `reg`,
// skipping any that are already there. Safe to call more than once and from several modules.
void register_arp_formats(packet::FormatRegistry& reg);

// ---- template constructors -------------------------------------------------------------------
// Our ICI formats carry no per-field defaults, so these set the documented initial values of the
// real templates. Each returns an invalid (format-less) Ici if the format is not registered.
packet::Ici make_ip_mac_req(const packet::FormatRegistry& reg);
packet::Ici make_ip_arp_req_v4(const packet::FormatRegistry& reg);
packet::Ici make_ip_arp_ind_v4(const packet::FormatRegistry& reg);
packet::Ici make_eth_mac_ind(const packet::FormatRegistry& reg);

// Fills the two fields the `arp_v2` format itself defaults (hardware and protocol length) and
// leaves the rest at zero; the model sets them explicitly before every send.
void init_arp_v2_defaults(packet::Packet& pk);

}  // namespace netlab::arp
