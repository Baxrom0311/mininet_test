#pragma once
// spec-bgp.md section 7: the four packet formats, field by field, and the helpers that build and
// consume them.
//
// Two adaptations to our packet module, both recorded in sim/docs/bgp.md:
//
//  * `Marker` and the NOTIFICATION `Data` field are `information`/wide-integer fields in the
//    reference model -- they occupy bits and are never read or written. We declare them as
//    fixed-width `Bytes` fields of the same width, which is the only kind our format layer has
//    that can be 128 or 152 bits wide.
//  * the three UPDATE `structure` fields carry C data, not bits. `Withdrawn Routes` and
//    `Path Attributes` are 0-bit pseudo fields; `NLR Information` is a VARIABLE-LENGTH `Bytes`
//    field holding the whole `UpdatePayload` encoded, and the packet owns it. The reference hands
//    its three C structures over with a copy and a destroy procedure registered on the field, so
//    OPNET's own `op_pk_destroy` frees them; our packet module has no such hook for a pointer
//    field, and an owning pointer would leak every time a message is destroyed by something that
//    is not BGP -- a dropped datagram, a reset transport. Encoding it into a field the packet
//    owns reproduces the reference's ownership exactly: copying the packet copies the payload,
//    destroying the packet frees it. The encoding is internal to this module and costs no
//    modelled bits, because the UPDATE's size is installed with `op_pk_total_size_set` (7.4.2).
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "netlab/bgp/attrs.hpp"
#include "netlab/bgp/constants.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/types.hpp"

namespace netlab::bgp::fields {

// 7.1 the three header fields every message starts with.
inline constexpr std::string_view kMarker = "Marker";
inline constexpr std::string_view kLength = "Length";
inline constexpr std::string_view kType = "Type";
// 7.3 OPEN. The reference spells the first optional-parameter field with that typo; we keep it
// so a trace reads the same.
inline constexpr std::string_view kVersion = "Version";
inline constexpr std::string_view kMyAutonomousSystem = "My Autonomous System";
inline constexpr std::string_view kHoldTime = "Hold Time";
inline constexpr std::string_view kBgpIdentifier = "BGP Identifier";
inline constexpr std::string_view kOptionalPrameterLength = "Optional Prameter Length";
inline constexpr std::string_view kOptionalParameters = "Optional Parameters";
// 7.4 UPDATE.
inline constexpr std::string_view kWithdrawnRteLength = "Withdrawn Rte Length";
inline constexpr std::string_view kWithdrawnRoutes = "Withdrawn Routes";
inline constexpr std::string_view kPathAttrsLength = "Path Attrs Length";
inline constexpr std::string_view kPathAttributes = "Path Attributes";
inline constexpr std::string_view kNlrInformation = "NLR Information";
// 7.5 NOTIFICATION.
inline constexpr std::string_view kErrorCode = "Error Code";
inline constexpr std::string_view kErrorSubcode = "Error Subcode";
inline constexpr std::string_view kData = "Data";

}  // namespace netlab::bgp::fields

namespace netlab::bgp {

// 7.1-7.5: the charged sizes, in bits, which the acceptance tests of 20.2 assert.
inline constexpr std::uint64_t kHeaderBits = 152;        // 128 + 16 + 8
inline constexpr std::uint64_t kKeepaliveBits = 152;
inline constexpr std::uint64_t kOpenBits = 232;
inline constexpr std::uint64_t kNotificationBits = 320;
inline constexpr std::uint64_t kUpdateFixedBits = 184;

// The four format definitions, as data, so a test can inspect them without a network.
std::vector<packet::FormatDef> format_defs();
// Registers all four. Fails with the packet module's error when a name is already taken.
packet::Status register_formats(packet::FormatRegistry& reg);

// ---- the UPDATE payload -----------------------------------------------------------------------
// The C data the three `structure` fields of 7.4 carry.
struct UpdatePayload {
    std::vector<MpPrefix> withdrawn_routes;
    std::vector<MpPrefix> nlr_information;
    std::optional<PathAttrsInPkt> path_attributes;

    bool operator==(const UpdatePayload&) const = default;
};

// The payload's own encoding, exposed so a round-trip test can drive it directly. It is a
// module-internal format with no wire meaning: the modelled size of an UPDATE comes from 7.4.2,
// never from the length of this blob.
packet::Bytes update_payload_encode(const UpdatePayload& p);
std::optional<UpdatePayload> update_payload_decode(std::span<const std::byte> blob);

// Stores `p` encoded in the packet's `NLR Information` field, which the packet owns.
process::KpStatus update_payload_attach(packet::Packet& pk, const UpdatePayload& p);
// The payload of an UPDATE, decoded, or nullopt when the packet is not an UPDATE or carries no
// payload.
std::optional<UpdatePayload> update_payload_of(const packet::Packet& pk);

// ---- message builders -------------------------------------------------------------------------
// Each one must run inside a process invocation (they go through op_pk_create_fmt).

// 7.3: only `My Autonomous System`, `Hold Time` and `BGP Identifier` are ever written; `Version`
// and the two optional-parameter fields keep the format's initial value.
process::KpResult<packet::Packet> open_packet_create(AsNumber my_as, double hold_time,
                                                     netaddr::Ipv4Address bgp_id);
// The three OPEN fields read back, which is exactly what `OPEN_SENT`'s exit executives need
// (4.11).
struct OpenFields {
    AsNumber my_as = 0;
    double hold_time = 0;
    netaddr::Ipv4Address bgp_id{};
};
process::KpResult<OpenFields> open_fields_of(const packet::Packet& pk);
process::KpResult<packet::Packet> keepalive_packet_create();
// 7.5: only `Error Code` is written. `Error Subcode` and `Data` keep their initial values.
process::KpResult<packet::Packet> notification_packet_create(ErrorCode code);
process::KpResult<ErrorCode> notification_error_of(const packet::Packet& pk);
// 7.4: builds the UPDATE, attaches the payload and sets the total size to
// `kUpdateFixedBits + update_size_bits(...)`.
//
// The size is installed with `op_pk_total_size_set`, not `op_pk_bulk_size_set`: our format
// declares real field widths where the reference's declares pseudo fields, so the bulk size --
// which since finding K4 adds to the fields rather than replacing them -- would double-count
// them. The number is the same either way (sim/docs/bgp.md).
process::KpResult<packet::Packet> update_packet_create(std::vector<MpPrefix> withdrawn, std::vector<MpPrefix> nlri,
                                                       std::optional<PathAttrs> attrs, const Deviations& dev);

// Destroys a BGP message. Kept as the one entry point every site that drops a received or unsent
// message goes through; an UPDATE's payload goes with the packet, because the packet owns it.
void message_destroy(packet::Packet& pk);
// A deep copy of an UPDATE, payload included (the reference's copy procedure).
process::KpResult<packet::Packet> update_packet_copy(const packet::Packet& pk);

// The wire type code of a message, read out of the 8-bit `Type` field (3.3).
process::KpResult<PacketType> packet_type_of(const packet::Packet& pk);

}  // namespace netlab::bgp
