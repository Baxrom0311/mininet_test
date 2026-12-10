#pragma once
// The `isis_pdu` packet format and the `isis_pkt_rcvd` ICI format (spec-isis.md sections 9.1
// and 10.1), and the conversion between a `Pdu` and a packet.
//
// The format has the model's three fields. `Type` is a zero-bit informational field, `Header` is
// the 8-byte common header and `PDU Fields` carries the whole PDU. OPNET stores a pointer to the
// C structure there with a copy and a destroy procedure; we store the serialised bytes, so the
// packet has value semantics, `op_pk_copy` deep-copies for free and a lost packet cannot leak a
// PDU. The packet's total size is then set explicitly to `pdu_len * 8` bits, which is what the
// model's `op_pk_bulk_size_set(pdu_len*8 - 64)` plus the fixed 64-bit header comes to.
#include <optional>
#include <string_view>

#include "netlab/isis/defs.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"

namespace netlab::isis {

namespace field {
inline constexpr std::string_view kType = "Type";
inline constexpr std::string_view kHeader = "Header";
inline constexpr std::string_view kPduFields = "PDU Fields";
}  // namespace field

namespace ici_field {
inline constexpr std::string_view kInterfaceRcvd = "interface_rcvd";
}

// Registers `isis_pdu` and `isis_pkt_rcvd`. Idempotent.
void register_formats(packet::FormatRegistry& reg);

// Builds the packet for `pdu` and sets its total size to `pdu_len * 8` bits. Must run inside an
// invocation (it calls `op_pk_create_fmt`).
std::optional<packet::Packet> pdu_to_packet(const Pdu& pdu);
// Reads a PDU back out of a packet; nullopt when the packet is not an `isis_pdu` or the bytes
// cannot be decoded.
std::optional<Pdu> packet_to_pdu(const packet::Packet& pk);
bool is_isis_packet(const packet::Packet& pk);

}  // namespace netlab::isis
