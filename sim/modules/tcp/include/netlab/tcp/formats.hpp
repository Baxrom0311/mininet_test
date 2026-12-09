#pragma once
// Packet format `tcp_seg_v2`, the ICI formats of sections 9.1-9.3 and the segment accessors.
//
// The segment carries the 20-byte header as the individual fields of OPNET's `fields` structure
// (our packet module has no structure field kind) plus the option fields. Two additions are ours
// and are documented in sim/docs/spec-tcp.md section 8.1:
//   * `set_options` - a bitmask of the option fields that are *set*, because our packet module
//     sizes a packet from its format rather than from which fields were written;
//   * the payload: a chain of `tcp_data_v1` records that carries the application packets whose
//     last byte is in this segment, so the receiver can hand the original packet to its
//     application. The segment's own size is set explicitly to (header + data) bytes, so the
//     chain costs nothing.
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "netlab/netaddr/headers.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/types.hpp"
#include "netlab/tcp/constants.hpp"
#include "netlab/tcp/seq.hpp"

namespace netlab::tcp {

inline constexpr std::string_view kSegFormat = "tcp_seg_v2";
inline constexpr std::string_view kDataFormat = "tcp_data_v1";
inline constexpr std::string_view kCommandIci = "tcp_command_v3";
inline constexpr std::string_view kStatusIci = "tcp_status_ind";
inline constexpr std::string_view kOpenIndIci = "tcp_open_ind";
inline constexpr std::string_view kOpenIndInetIci = "tcp_open_ind_inet";
inline constexpr std::string_view kEncapReqIci = "inet_encap_req";
inline constexpr std::string_view kEncapIndIci = "inet_encap_ind";

// Registers the formats above (idempotent: a format another module already registered is kept).
void register_tcp_formats(process::Network& net);

struct SackBlock {
    Seq left = 0;
    Seq right = 0;
    bool operator==(const SackBlock&) const = default;
};

struct SegFields {
    int src_port = 0;
    int dest_port = 0;
    Seq seq = 0;
    Seq ack = 0;
    std::uint32_t data_len = 0;  // sequence-space length: payload bytes + SYN + FIN
    std::uint32_t flags = 0;
    std::uint32_t rcv_win = 0;  // already shifted down by the window scale
    std::uint32_t urgent_pointer = 0;
    std::int32_t local_key = kInvalidKey;
    std::int32_t remote_key = kInvalidKey;
    std::uint32_t set_options = 0;
    std::uint32_t mss = 0;
    std::uint32_t window_scale = 0;
    std::uint32_t ts_value = 0;
    std::uint32_t ts_echo = 0;
    std::vector<SackBlock> sack;

    bool has(std::uint32_t f) const { return (flags & f) != 0; }
    bool option(std::uint32_t o) const { return (set_options & o) != 0; }
    void set_option(std::uint32_t o) { set_options |= o; }
    // Payload bytes: the sequence-space length without the SYN and FIN sequence numbers.
    std::uint32_t data_bytes() const {
        std::uint32_t n = data_len;
        if (has(flag::syn) && n > 0) --n;
        if (has(flag::fin) && n > 0) --n;
        return n;
    }
};

// An application packet whose last byte is carried by this segment; `end_seq` is the sequence
// number just past that byte.
struct DataPiece {
    Seq end_seq = 0;
    packet::Packet pk;
};

// 20 + the option bytes this segment's set options cost (section 8.1).
std::uint32_t segment_header_bytes(const SegFields& f);

// The same header as an RFC 793/1323/2018 header, for wire encoding through netaddr's codec.
netaddr::TcpHeader rfc_header(const SegFields& f);
// Inverse of rfc_header (options and flags; data_len is not an RFC field and is set to the
// payload length the caller passes).
SegFields seg_from_rfc(const netaddr::TcpHeader& h, std::uint32_t data_bytes);

// Creates a `tcp_seg_v2` packet from `f`, attaches `data` and sets the total size to
// (header + data_bytes) bytes. Needs a process context (it calls the packet KPs).
process::KpResult<packet::Packet> create_segment(const SegFields& f, std::vector<DataPiece> data = {});
SegFields read_segment(const packet::Packet& pk);
// Removes and returns the carried application packets (in increasing sequence order).
std::vector<DataPiece> take_segment_data(packet::Packet& pk);

}  // namespace netlab::tcp
