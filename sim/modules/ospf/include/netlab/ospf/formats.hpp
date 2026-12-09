#pragma once
// The five OSPFv2 packet formats, their typed views, builders and parsers, and the modelled
// sizes (spec-ospf.md section 7).
//
// Mapping note (deviation recorded in sim/docs/ospf.md): the reference model keeps the data it
// reads in ONE structure field named `fields` and accounts for the on-the-wire bytes with a
// fixed-size `header info` field. Our packet module has no structure fields, so each member of
// `fields` is a named field of the format, the LSA and LSA-header lists travel as one
// variable-length byte field holding the encoding of lsa.hpp, and the *modelled* size is set
// explicitly with the layer's abstract-size override. The observable total size is therefore
// exactly the reference model's, which is what the sizing acceptance tests require, and the
// runtime field-width override the reference model needs (`op_pk_nfd_size_set`) is not needed.
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/ospf/constants.hpp"
#include "netlab/ospf/lsa.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"

namespace netlab::ospf {

namespace fmt_name {
inline constexpr std::string_view hello = "ospf_hello_v2";
inline constexpr std::string_view dbase_desc = "ospf_dbase_desc_v2";
inline constexpr std::string_view ls_request = "ospf_ls_request_v2";
inline constexpr std::string_view ls_update = "ospf_ls_update_v2";
inline constexpr std::string_view ls_ack = "ospf_ls_ack_v2";
}  // namespace fmt_name

// Registers all five formats. Idempotent.
void register_formats(packet::FormatRegistry& reg);

// ---- modelled sizes (spec 7.1) ----------------------------------------------------------------
// `type` (8) + `header info` (184) = the 24-byte RFC header.
inline constexpr std::uint64_t kHeaderInfoBits = 184;
inline constexpr std::uint64_t kTypeBits = 8;
// The four "header size" quantities the model uses for MTU arithmetic. They are deliberately
// inconsistent: the DD one includes the 64-bit `fields`, the LS-Request one includes the 8-bit
// `type`, the LS-Ack one does not (spec 7.1).
inline constexpr std::uint64_t kDdHeaderBits = 256;
inline constexpr std::uint64_t kLsrHeaderBits = 192;
inline constexpr std::uint64_t kLsAckHeaderBits = 184;
inline constexpr std::uint64_t kLsaHeaderSizeBits = kLsaHeaderBits;  // 160

// Base (empty) packet sizes.
inline constexpr std::uint64_t kHelloBaseBits = kTypeBits + 160 + kHeaderInfoBits;      // 352
inline constexpr std::uint64_t kDdBaseBits = kTypeBits + 64 + kHeaderInfoBits;          // 256
inline constexpr std::uint64_t kLsrBaseBits = kTypeBits + 0 + kHeaderInfoBits;          // 192
inline constexpr std::uint64_t kLsUpdateBaseBits = kTypeBits + 32 + kHeaderInfoBits;    // 224
inline constexpr std::uint64_t kLsAckBaseBits = kTypeBits + 0 + kHeaderInfoBits;        // 192

// How many LS-Request entries / LS-Ack headers / DD headers fit in one MTU (spec 6.7, 8.16,
// 6.18). Integer division, exactly as the model does it.
std::size_t max_lsr_headers(std::uint32_t mtu_bytes);
std::size_t max_lsack_headers(std::uint32_t mtu_bytes);
std::size_t max_dd_headers(std::uint32_t mtu_bytes);

// ---- common header (spec 6.16) ----------------------------------------------------------------
struct PktHeader {
    Ipv4Address router_id{};
    Ipv4Address area_id{};
    int ospf_version = 2;
    std::uint8_t instance_id = 0;
};

// ---- Hello (spec 7.2) -------------------------------------------------------------------------
struct HelloFields {
    PktHeader hdr{};
    Ipv4Address network_mask{};
    double hello_interval = 10.0;
    int router_priority = 1;
    double dead_interval = 40.0;
    Ipv4Address designated_router{};         // v2: the DR's INTERFACE address
    Ipv4Address backup_designated_router{};  // v2: the BDR's interface address
    int options = 0;
    std::vector<Ipv4Address> neighbors;  // one 32-bit router id per listed neighbour
};

// ---- Database Description (spec 7.3) ----------------------------------------------------------
struct DbaseDescFields {
    PktHeader hdr{};
    int options = 0;
    int ims_bits = 0;
    std::int32_t sequence_number = 0;
    std::vector<LsaHeader> headers;
};

// ---- LS Request (spec 7.4) --------------------------------------------------------------------
struct LsRequestFields {
    PktHeader hdr{};
    std::vector<LsaHeader> headers;  // whole headers travel; 96 bits each are billed
};

// ---- LS Update (spec 7.5) ---------------------------------------------------------------------
struct LsUpdateFields {
    PktHeader hdr{};
    std::int32_t num_advertisements = 0;
    std::vector<Lsa> lsas;
};

// ---- LS Ack (spec 7.6) ------------------------------------------------------------------------
struct LsAckFields {
    PktHeader hdr{};
    std::vector<LsaHeader> headers;
};

// ---- builders -------------------------------------------------------------------------------
// Each builder creates the packet, writes the fields and sets the modelled size. They need a
// process context (op_pk_create_fmt), so they are only callable from inside an invocation.
std::optional<packet::Packet> build_hello(const HelloFields& f);
std::optional<packet::Packet> build_dbase_desc(const DbaseDescFields& f);
std::optional<packet::Packet> build_ls_request(const LsRequestFields& f);
std::optional<packet::Packet> build_ls_update(const LsUpdateFields& f);
std::optional<packet::Packet> build_ls_ack(const LsAckFields& f);

// ---- parsers --------------------------------------------------------------------------------
std::optional<MsgType> packet_type(const packet::Packet& pk);
std::optional<PktHeader> packet_header(const packet::Packet& pk);
std::optional<HelloFields> parse_hello(const packet::Packet& pk);
std::optional<DbaseDescFields> parse_dbase_desc(const packet::Packet& pk);
std::optional<LsRequestFields> parse_ls_request(const packet::Packet& pk);
std::optional<LsUpdateFields> parse_ls_update(const packet::Packet& pk);
std::optional<LsAckFields> parse_ls_ack(const packet::Packet& pk);

// ---- size helpers (used by the MTU-fit rules) -------------------------------------------------
std::uint64_t hello_size_bits(std::size_t neighbors);
std::uint64_t dd_size_bits(std::size_t headers);
std::uint64_t lsr_size_bits(std::size_t entries);
std::uint64_t ls_ack_size_bits(std::size_t headers);
std::uint64_t ls_update_size_bits(const std::vector<Lsa>& lsas);

}  // namespace netlab::ospf
