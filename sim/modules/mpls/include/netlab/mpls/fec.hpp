#pragma once
// FEC classification and the traffic-engineering FEC attributes (spec-mpls.md section 5).
//
// A FEC is identified by a *string*: the seven-tuple below rendered as
//   "<tos>#<protocol>#<src_address>#<dest_address>#<src_port>#<dest_port>#<in_iface>"
// with the integers as signed decimals and the two addresses as unsigned 32-bit decimals of the
// host-order address value, most significant octet first. FEC identity is exact string equality
// in the FTN; there is no longest-prefix match and no mask (spec 23 item 1).
//
// Topology-driven LDP uses a *second* producer: the destination address of the route rendered as
// a plain string (spec 11.3). Both land in the same FTN, keyed by whatever string either
// produced, which is why the key type is a string and not a tuple.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/mpls/types.hpp"

namespace netlab::mpls {

// A configured address range. The configuration accepts a range, but `fec_compute` uses only the
// range's base address (spec 5.1, open item 26.9).
struct AddressRange {
    netaddr::Ipv4Address address{};
    unsigned length = 32;
};

// The configured form of the seven-tuple (`MplsT_Fec_Info`).
struct FecInfo {
    std::int32_t tos = MplsC_Default_Tos;
    std::int32_t protocol = MplsC_Default_Protocol;
    std::optional<AddressRange> src_range;
    std::optional<AddressRange> dest_range;
    std::int32_t src_port = MplsC_Default_Src_Port;
    std::int32_t dest_port = MplsC_Default_Dest_Port;
    std::int32_t in_iface = Unspecified_Int;
    std::string fec_name;  // filled by fec_info_create, then used as the key
};

// The seven-field name. A null source or destination range becomes 0.0.0.0 first, i.e. the
// literal `0`.
std::string fec_compute(std::int32_t tos, std::int32_t protocol, const std::optional<AddressRange>& src,
                        const std::optional<AddressRange>& dest, std::int32_t src_port, std::int32_t dest_port,
                        std::int32_t in_iface);
std::string fec_compute(const FecInfo& f);

// `mpls_support_fec_info_create`: builds the record and fills `fec_name` at once, so the name is
// derived exactly once at configuration time.
FecInfo fec_info_create(std::int32_t tos, std::int32_t protocol, const std::optional<AddressRange>& src,
                        const std::optional<AddressRange>& dest, std::int32_t src_port, std::int32_t dest_port,
                        std::int32_t in_iface = Unspecified_Int);

// The topology-LDP producer: the FEC name of an IP route is its destination address as a string
// (`ip_rte_from_ip_dest_fec_get`).
std::string fec_from_ip_dest(netaddr::Ipv4Address dest);

// ---- 5.2 traffic trunks and conformance ------------------------------------------------------

struct TrafficProfile {
    double max_bit_rate = MplsC_Default_MBR;    // bit/s, fills the peak bucket
    double avg_bit_rate = MplsC_Default_ABR;    // bit/s, fills the committed bucket
    double max_burst_size = MplsC_Default_MBS;  // bits, caps the committed bucket
    double peak_burst_size = MplsC_Default_MBS;  // bits, caps the peak bucket
};

struct PolicyAction {
    TcAction action = TcAction::MplsC_TC_Action_Transmit;
    std::int32_t remark_value = MplsC_Default_Remark_Value;
};

struct TrafficTrunk {
    std::string trunk_name;
    std::int32_t traffic_class = MplsC_Default_Traffic_Class;
    TrafficProfile profile{};
    PolicyAction policy{};
};

// A running instance of one trunk definition (`MplsT_TT_Instance`). `last_update_time` advances
// on every packet, conforming or not; `last_packet_time` only on a conforming one and is never
// read by the check itself (spec 5.2).
struct TrunkInstance {
    TrafficTrunk trunk{};
    SimTime last_packet_time{};
    SimTime last_update_time{};
    double bucket_size = 0;       // committed bucket, bits
    double peak_bucket_size = 0;  // peak bucket, bits
    std::int32_t pkt_traffic_class = MplsC_Default_Traffic_Class;
};

TrafficTrunk traffic_trunk_info_create(std::string trunk_name, std::int32_t traffic_class, double mbr, double abr,
                                       double mbs, TcAction action,
                                       std::int32_t remark_value = MplsC_Default_Remark_Value);
// Turns a definition into a running instance with both buckets full, as the reference model's
// `mpls_support_traffic_trunk_activate` does.
TrunkInstance traffic_trunk_activate(const TrafficTrunk& trunk, SimTime now);

// The dual token bucket of spec 5.2. `size_bits` is the packet's total size.
// Both buckets must have room for the whole packet; a non-conforming packet consumes nothing.
TcAction traffic_conformance_check(TrunkInstance& inst, std::uint64_t size_bits, SimTime now);

}  // namespace netlab::mpls
