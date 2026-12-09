#pragma once
// Packet and ICI formats of the Ethernet layer.
//
// Field *values* are modelled with the natural C++ widths (an address is an int64 because the
// reserved values are negative and a bridge identifier is 64 bits wide), while the *size* of a
// frame or BPDU is set explicitly to the number of bits the studied model charges for it
// (`eth_header_bits`, `kBpduSize`, ...). sim/docs/spec-ethernet-arp.md section 3 lists those
// numbers; section 15 records that this is how we reproduce them.
#include <cstdint>
#include <optional>
#include <string_view>

#include "netlab/netaddr/headers.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"

namespace netlab::ethernet {

namespace fmt_name {
inline constexpr std::string_view kEthernetV2 = "ethernet_v2";
inline constexpr std::string_view kBpdu = "bpdu_format";
inline constexpr std::string_view kTcnBpdu = "tcn_bpdu";
inline constexpr std::string_view kMacRequest = "mac_request";
inline constexpr std::string_view kIpMacReq = "ip_mac_req";
inline constexpr std::string_view kEthMacInd = "eth_mac_ind";
inline constexpr std::string_view kBridgeIndication = "bridge_indication";
}  // namespace fmt_name

// ethernet_v2 field names.
namespace eth_fd {
inline constexpr std::string_view kPreamble = "preamble";
inline constexpr std::string_view kDstAddr = "dst_addr";
inline constexpr std::string_view kSrcAddr = "src_addr";
inline constexpr std::string_view kType = "type";
inline constexpr std::string_view kFcs = "fcs";
inline constexpr std::string_view kLastSentMacId = "last_sent_mac_id";
inline constexpr std::string_view kSubmitTime = "submit_time";
inline constexpr std::string_view kFieldsSet = "fields_set";
inline constexpr std::string_view kTagged = "tagged";
inline constexpr std::string_view kTagPriority = "tag_priority";
inline constexpr std::string_view kTagCfi = "tag_cfi";
inline constexpr std::string_view kTagVid = "tag_vid";
inline constexpr std::string_view kData = "data";
}  // namespace eth_fd

// Registers ethernet_v2, bpdu_format, tcn_bpdu and the four ICI formats. Idempotent.
void register_formats(packet::FormatRegistry& reg);

// Creates an ICI of `format` with the template values of the studied `.ic.m` files
// (sim/docs/spec-ethernet-arp.md section 4), not with the zero-initialised record a bare
// op_ici_create gives: `mac_request.src_mac_addr` is -1, `mac_request.protocol_type` is -1,
// `eth_mac_ind.dest_addr`/`src_addr` are -1, `ip_mac_req.dest_addr` is -1 and
// `ip_mac_req.src_mac_addr` is -1. A model that reads a field nobody set must see those values.
std::optional<packet::Ici> create_ici(std::string_view format);

// Header bits charged for a frame: 208 untagged, 240 tagged.
std::uint64_t eth_header_bits(bool tagged);

// Convenience builders used by the MAC, the bridge and the tests.
struct FrameFields {
    std::int64_t dst = 0;
    std::int64_t src = 0;
    int type = 0;
    std::int64_t last_sent_mac_id = -1;
    double submit_time = 0;
};

// Keeps the frame's own size in step with its tag state and recomputes the padded total.
void refresh_frame_size(packet::Packet& frame);
// Pads the total frame size to the 576-bit minimum (no-op when it is already larger).
void pad_to_minimum(packet::Packet& frame);

// 802.1Q tag helpers (netaddr::VlanTag is the wire form shared with the IP/ARP modules).
void set_vlan_tag(packet::Packet& frame, const netaddr::VlanTag& tag);
void clear_vlan_tag(packet::Packet& frame);
bool has_vlan_tag(const packet::Packet& frame);
netaddr::VlanTag get_vlan_tag(const packet::Packet& frame);

}  // namespace netlab::ethernet
