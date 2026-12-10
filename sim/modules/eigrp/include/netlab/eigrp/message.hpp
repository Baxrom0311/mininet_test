#pragma once
// The EIGRP message of sim/docs/spec-eigrp.md section 14: the `eigrp_message` packet format, the
// two TLVs, their declared sizes and the encoding our `packet` module needs.
//
// The declared field sizes are the reference's: Opcode 8, AS 32, header 120, and the two
// structure fields 0, so the header is 160 bits = 20 bytes. The real payload size is carried by
// the packet's own (bulk) size, which is set to `kPacketHeaderSize + tlv_bits` -- our `packet`
// module's abstract own size replaces the field sum instead of adding to it, which is the one
// mechanical difference from `op_pk_bulk_size_set` (spec 20.6).
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/eigrp/constants.hpp"
#include "netlab/eigrp/metric.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/value.hpp"

namespace netlab::eigrp {

using netaddr::Ipv4Address;
using netaddr::Ipv4Prefix;

inline constexpr std::string_view kMessageFormat = "eigrp_message";
inline constexpr std::string_view kFieldOpcode = "Opcode";
inline constexpr std::string_view kFieldAs = "AS";
inline constexpr std::string_view kFieldHeader = "header";
inline constexpr std::string_view kFieldParametersTlv = "Parameters TLV";
inline constexpr std::string_view kFieldRouteTlvs = "Route TLVs";

// `EigrpT_Parameters_Tlv` (spec 14.2): type 0x0001, length 96 bits, value = the sending
// interface's hold time in seconds. K1..K5 are NOT carried (19.19).
struct ParametersTlv {
    std::int32_t type = kTypeParameters;
    std::int32_t length = static_cast<std::int32_t>(kParametersTlvSize);
    double value = kDefaultHoldTime;
    // Only in `stub_routing` mode: the Stub TLV's flags travel with the Hello (19.25).
    std::uint32_t stub_flags = 0;
    bool has_stub = false;
    bool operator==(const ParametersTlv&) const = default;
};

// `EigrpT_External_Data` (spec 12.2). The three reference fields plus the ones RFC 7868's
// external TLV carries, which only `rfc_external_tlv` mode puts on the wire.
struct ExternalData {
    Ipv4Address orig_router{};
    double ext_prot_metric = 0;
    ExtProtocolId ext_prot_id = ExtProtocolId::Undef;
    std::uint32_t orig_as = 0;
    std::uint32_t arbitrary_tag = 0;
    std::uint32_t flags = 0;
    bool operator==(const ExternalData&) const = default;
};

// `EigrpT_Route_Tlv` (spec 14.2). `cost` and `ext` are modelling shortcuts that contribute
// nothing to the declared size.
struct RouteTlv {
    std::int32_t type = kTypeIpInternalRoute;
    std::int32_t length = static_cast<std::int32_t>(kInternalRouteTlvSize);
    int hopcount = 0;
    unsigned prefix_length = 0;
    MetricComponents m{};
    Ipv4Address next_hop{};
    Ipv4Address destination{};
    double cost = 0;
    std::optional<ExternalData> ext;

    Ipv4Prefix prefix() const { return Ipv4Prefix{destination, prefix_length}; }
    bool external() const { return ext.has_value(); }
    bool operator==(const RouteTlv&) const = default;
};

// The bits one TLV contributes to a message (spec 14.2, 19.16).
std::uint64_t tlv_bits(const RouteTlv& t, bool rfc_external_tlv);

// One message the engine wants sent. The host turns it into a packet and an `ip_encap_req_v4`
// ICI; nothing about the decision is left to the host (spec 14.4, 14.5).
struct OutMessage {
    Opcode opcode = Opcode::Hello;
    std::int32_t as = 0;
    Ipv4Address dest_addr{};        // 224.0.0.10 for a Hello, the neighbour's address otherwise
    std::int32_t out_intf = -1;     // the outgoing interface index
    bool multicast = false;         // true => the ICI carries multicast_major_port
    std::optional<ParametersTlv> params;  // Hello only
    std::vector<RouteTlv> tlvs;     // Update / Query / Reply
    // The sequence and acknowledgement numbers of the 120-bit header field (spec 14.1), written
    // only in `reliable_transport` mode (19.22). They cost no extra bits: the header already
    // reserves 32 for each.
    std::uint32_t sequence = 0;
    std::uint32_t ack = 0;
    std::uint64_t total_bits = 0;   // what the packet's total size must be
};

// The 120-bit `header` field, as the reference lays it out: flags 32, sequence 32, ack 32,
// version 8, checksum 16. Only the sequence and ack are modelled.
packet::Bytes encode_header(std::uint32_t sequence, std::uint32_t ack);
void decode_header(const packet::Bytes& b, std::uint32_t& sequence, std::uint32_t& ack);

// Total size of a message in bits (spec 14.1): 160 + 96 for a Hello, 160 + sum(tlv) otherwise.
std::uint64_t message_bits(const OutMessage& m, bool rfc_external_tlv);

// The `eigrp_message` format definition and its registration (idempotent).
packet::FormatDef message_format_def();
void register_formats(packet::FormatRegistry& reg);

// ---- the TLV list carried in the `Route TLVs` field ------------------------------------------
// Our `packet` module has no "structure field holding a list with a copy constructor", so the
// TLVs are encoded into a variable-length Bytes field (spec 20.6 shape 2). The encoding is ours
// and is not the wire format: the wire size is the declared 224 bits per TLV, carried by the
// packet's own size.
packet::Bytes encode_tlvs(const std::vector<RouteTlv>& tlvs);
std::optional<std::vector<RouteTlv>> decode_tlvs(const packet::Bytes& b);
packet::Bytes encode_parameters(const ParametersTlv& p);
std::optional<ParametersTlv> decode_parameters(const packet::Bytes& b);

// `eigrp_pkt_print_debug` (spec 18.3): the `eigrp_msg` trace's rendering of a message.
std::string print_message(Opcode op, const std::vector<RouteTlv>& tlvs);
std::string print_parameters(const ParametersTlv& p);

}  // namespace netlab::eigrp
