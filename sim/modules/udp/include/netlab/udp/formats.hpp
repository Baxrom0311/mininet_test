#pragma once
// Packet format and ICI formats of the UDP / TPAL layers, with the field names and defaults of
// the reference model files. See sim/docs/spec-udp-apps.md sections 4.6, 4.7, 5.1.
//
// Representation choices (documented in the spec so other modules can code against them):
//   * an address field of an "inet" ICI (`rem_addr`, `src_addr`, `dest_addr`,
//     `interface received`, `interface_received`) is a variable-width String field holding the
//     canonical text form of the address; "" is the invalid address / NIL.
//   * an address field of a v4 ICI is a signed 32-bit Int field; -16843010 is invalid.
//   * a field that the reference model fills with a pointer (`Transport ID`, `Session ID`,
//     `Application ID`, `RSVP Parameters`) is a 64-bit Int field holding a dense id; 0 is NIL.
//     Results must never depend on a pointer value, so these ids are counters, not addresses.
#include <string_view>
#include <vector>

#include "netlab/packet/error.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::udp::formats {

// ---- names -------------------------------------------------------------------------------------
inline constexpr std::string_view udp_dgram_v2_name = "udp_dgram_v2";
inline constexpr std::string_view udp_command_v3_name = "udp_command_v3";
inline constexpr std::string_view udp_command_inet_name = "udp_command_inet";
inline constexpr std::string_view inet_encap_req_name = "inet_encap_req";
inline constexpr std::string_view inet_encap_ind_name = "inet_encap_ind";
inline constexpr std::string_view ip_encap_req_v4_name = "ip_encap_req_v4";
inline constexpr std::string_view ip_encap_ind_v4_name = "ip_encap_ind_v4";
inline constexpr std::string_view tpal_req_name = "tpal_req";
inline constexpr std::string_view tpal_ind_name = "tpal_ind";
inline constexpr std::string_view tpal_serv_reg_name = "tpal_serv_reg";
inline constexpr std::string_view tpal_wrapper_name = "tpal_wrapper";

// ---- the datagram ------------------------------------------------------------------------------
// `fields` is the 8-byte wire header as one 64-bit structure field, exactly as the reference
// packet format declares it; the five numbers inside it (`src_port`, `src_minor_port`,
// `dest_port`, `length`, `checksum`) are modelled as separate 0-bit pseudo fields so a model can
// read and write them by name without changing the packet's size. `data` is a Packet field whose
// size is inherited from the payload.
packet::FormatDef udp_dgram_v2();

// Pseudo-field names inside `fields`.
inline constexpr std::string_view fd_src_port = "src_port";
inline constexpr std::string_view fd_src_minor_port = "src_minor_port";
inline constexpr std::string_view fd_dest_port = "dest_port";
inline constexpr std::string_view fd_length = "length";
inline constexpr std::string_view fd_checksum = "checksum";
inline constexpr std::string_view fd_fields = "fields";
inline constexpr std::string_view fd_data = "data";

// ---- ICIs --------------------------------------------------------------------------------------
packet::FormatDef udp_command_v3();    // application <-> udp, IPv4 ints
packet::FormatDef udp_command_inet();  // application <-> udp, text addresses
packet::FormatDef inet_encap_req();    // udp -> ip_encap
packet::FormatDef inet_encap_ind();    // ip_encap -> udp
packet::FormatDef ip_encap_req_v4();   // udp -> ip_encap, IPv4 ints
packet::FormatDef ip_encap_ind_v4();   // ip_encap -> udp, IPv4 ints
packet::FormatDef tpal_req();          // application -> tpal (and the per-session request ICI)
packet::FormatDef tpal_ind();          // tpal -> application
packet::FormatDef tpal_serv_reg();     // server -> tpal
// The zero-size envelope TPAL puts an application packet into before handing it to the
// transport, so that the session delay is measured from TPAL to TPAL. One `payload` field and
// no own size, which is what a zero-size packet with the application packet in field 0 is.
packet::FormatDef tpal_wrapper();

// Creates an ICI of `name` and fills every field the reference model file gives a default
// with that default. `packet::FieldDef` carries no default value and a fresh record
// zero-initialises every field, so an ICI created with a bare `op_ici_create` and only partly
// filled would reach the layer below with 0 where the reference has -1 (`src_mac_addr`,
// `routing instance`, `rem_port`, `local_port`), -50 (`incoming_intf_index`, `out_intf_index`),
// -16843010 (`src_addr` of a v4 ICI), 32 (`TTL`), 6 or 4 (`version`), 1 (`inet_support` of the
// inet form) or 5 (`AAL Type`). Every module that creates one of these ICIs - udp, tpal, ip and
// the application layer - must create it this way; the defaults are listed in section 4.7 of
// sim/docs/spec-udp-apps.md. An unknown format name is created without defaults.
process::KpResult<packet::Ici> create_ici(std::string_view name);

// All of the above, in a fixed order.
std::vector<packet::FormatDef> all();
// Registers every format that is not present yet (so several modules may call it).
packet::Status register_all(packet::FormatRegistry& reg);

}  // namespace netlab::udp::formats
