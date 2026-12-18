#pragma once
// The RIP packet format and the route-update set it carries (sim/docs/spec-rip.md section 6).
//
// `rip_message2` has the reference model's three fields — `command` (8 bits), `header`
// (24 bits, never written by any RIP code) and `routing information` — plus one zero-size
// pseudo field, `update version`, which is where the per-entry `update_version` of the model's
// C structure lives (spec 6.2: the version is NOT on the wire, it travels inside the structure,
// and our packets have no C structure to hide it in). The pseudo field adds nothing to the
// packet's size, so the sizes of spec 6.1 hold exactly:
//
//     RIP packet      32 + 160 n bits        (4 + 20 n bytes)
//     UDP datagram    96 + 160 n bits        (12 + 20 n bytes, the `length` field)
//
// `routing information` is a variable-width Bytes field holding n route-table entries in the
// RFC 2453 section 4 layout — AFI (2) + route tag (2) + address (4) + mask (4) + next hop (4) +
// metric (4) = 20 bytes — which is the byte-exact encoding spec 6.2 derives for us. The model
// charges the same 160 bits per entry, so the observable sizes are identical and ours is
// additionally decodable. The charge rides the structural size, not the bulk size: since finding
// K4 the bulk adds to the declared fields rather than replacing them, and the `routing
// information` field already carries those bits.
//
// Two slots need the RFC's own conventions rather than the reference's in-memory ones, because
// the reference has no wire format at all (its entries live in a C structure):
//
//   * Next Hop carries RFC 2453's 0.0.0.0 sentinel ("route via the originator of this
//     advertisement") where the reference's structure holds IPC_ADDR_INVALID. The codec
//     translates in both directions, so `RteUpdate::next_hop` keeps the reference's sentinel
//     everywhere inside the model and the round trip is exact.
//   * Metric is range-checked on decode: 0..16, dropping an entry outside it. A real RIP
//     advertises 1..16, and the reference additionally advertises 0 for a directly connected
//     route, so 0 is accepted too.
#include <cstdint>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/rip/constants.hpp"

namespace netlab::rip {

inline constexpr std::string_view kFormatRipMessage2 = "rip_message2";
inline constexpr std::string_view fd_command = "command";
inline constexpr std::string_view fd_header = "header";
inline constexpr std::string_view fd_routing_information = "routing information";
inline constexpr std::string_view fd_update_version = "update version";

// Address Family Identifier of an IPv4 entry (RFC 2453 4.1). The model carries no AFI at all
// (spec 18.4); we write 2 so the bytes are RFC-shaped.
inline constexpr std::uint16_t kAfiIpv4 = 2;
inline constexpr std::uint64_t kEntryBytes = 20;

// ---- spec 2.4 / 6.2: one route entry of a message ---------------------------------------------
struct RteUpdate {
    netaddr::Ipv4Address dest_net_addr{};
    netaddr::Ipv4Address dest_net_smask{};
    netaddr::Ipv4Address next_hop = ipc_addr_invalid();
    int metric = 0;
    int route_tag = 0;
    // 1 or 2; not an RFC field (spec 6.2). All entries of a message always share it.
    int update_version = static_cast<int>(VersionMode::RIPv1);
    bool operator==(const RteUpdate&) const = default;
};

using RteUpdateSet = std::vector<RteUpdate>;

// ---- the codec --------------------------------------------------------------------------------
packet::Bytes encode_updates(const RteUpdateSet& set);
// Decodes `count` entries; stops early when the blob is shorter. `version` is written into every
// entry's `update_version`.
RteUpdateSet decode_updates(const packet::Bytes& blob, std::size_t count, int version);

// ---- packet helpers ---------------------------------------------------------------------------
packet::FormatDef rip_message2();
packet::Status register_formats(packet::FormatRegistry& reg);

// Creates a `rip_message2` with `command` = Response and the entries attached.
process::KpResult<packet::Packet> make_response(const RteUpdateSet& set);
// The entry count a received message carries: (total bytes - 4) / 20, integer division, exactly
// as the model's receive path inverts its own size arithmetic (spec 6.1).
std::size_t updates_in_packet(std::uint64_t total_bits);
// Reads the entry set back out of a packet.
RteUpdateSet read_updates(const packet::Packet& pk);

}  // namespace netlab::rip
