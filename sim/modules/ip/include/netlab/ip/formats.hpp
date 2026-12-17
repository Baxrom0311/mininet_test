#pragma once
// Packet and ICI formats of the IP layer (spec 4 and 5) plus a typed view of the IPv4 header.
//
// Mapping note (deviation from OPNET, recorded in sim/docs/spec-ip-icmp.md section 20.23):
// OPNET's `ip_dgram_v4` keeps the modelled header in ONE structure field of 160 bits and the
// payload in a `data` packet field. Our packet module has no structure fields, so the header
// fields are named fields of the format and the payload is the *encapsulated* packet. The
// observable size is the same, because the datagram's own (bulk) size is set explicitly to
// 160 bits (+320 when the record-route option is present), so
//     total size = 160 [+320] + payload size
// which is what the spec's acceptance tests 1, 13 and 30 require.
#include <cstdint>
#include <optional>
#include <string_view>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/ip/types.hpp"

namespace netlab::ip {

namespace fmt_name {
inline constexpr std::string_view dgram_v4 = "ip_dgram_v4";
inline constexpr std::string_view icmp = "ip_icmp";
inline constexpr std::string_view icmp_echo = "ip_icmp_echo";
inline constexpr std::string_view encap_req_v4 = "ip_encap_req_v4";
inline constexpr std::string_view encap_ind_v4 = "ip_encap_ind_v4";
inline constexpr std::string_view rte_req_v4 = "ip_rte_req_v4";
inline constexpr std::string_view rte_ind_v4 = "ip_rte_ind_v4";
inline constexpr std::string_view arp_req_v4 = "ip_arp_req_v4";
inline constexpr std::string_view arp_ind_v4 = "ip_arp_ind_v4";
inline constexpr std::string_view qos_info = "ip_qos_info";
inline constexpr std::string_view ext_route = "ip_ext_route";
}  // namespace fmt_name

// The attributes of `ip_arp_req_v4` that carry the next hop. The reference declares one
// `structure` attribute, `next_addr`, a *pointer* to an `InetT_Address`
// (`include/ip_addr_v4.h`: a family byte plus a union of an IPv4 address or a pointer to an IPv6
// one), read with `op_ici_attr_get_ptr`. An ICI here is a typed value bag and a pointer value must
// not influence results (sim/CONTRACT.md), so the next hop travels by value in three attributes
// instead; `sim/docs/spec-ethernet-arp.md` section 13.8 records that deviation, and the `arp`
// module has always declared them. This module declared a single integer `next_addr` until
// 2026-12-17, which carried no family and no IPv6 address and disagreed with `arp` on the kind of
// the one name they shared, so neither module could read what the other wrote. The two
// declarations must stay identical; `netlab_format_agreement_tests` is the gate.
namespace arp_attr {
inline constexpr std::string_view next_addr_family = "next_addr family";
inline constexpr std::string_view next_addr_v4 = "next_addr";
inline constexpr std::string_view next_addr_v6 = "next_addr v6";
// 4 and 6, not the reference's enum (`InetC_Addr_Family_v4` = 0, `_v6` = 1, `_Invalid` = 2,
// `_Unknown` = 3): the value never leaves memory, and spec-ethernet-arp.md 13.8 chose the
// mnemonic pair deliberately. `arp` uses the same two.
inline constexpr std::int32_t addr_family_v4 = 4;
inline constexpr std::int32_t addr_family_v6 = 6;
}  // namespace arp_attr

// Registers every format of section 4 and 5 in `reg`. Idempotent: formats already present are
// kept (the registry refuses duplicates, which is not an error here).
void register_formats(packet::FormatRegistry& reg);

// ---- typed view of the modelled IPv4 header (spec 4.1) ---------------------------------------
// Only the fields the model carries; there is no checksum, IHL or total-length field (spec 20.3).
struct Dgram {
    std::uint32_t orig_len = 0;   // bytes of the whole payload as created
    std::uint32_t frag_len = 0;   // bytes of payload in this fragment
    std::uint32_t ident = 0;
    std::int32_t ttl = kTtlUnset;
    netaddr::Ipv4Address src{};
    netaddr::Ipv4Address dest{};
    netaddr::Ipv4Address next_addr{};  // chosen next hop, written before handing the packet down
    std::int32_t protocol = proto::unspecified;
    std::uint32_t tos = 0;        // the whole ToS/DSCP byte
    std::uint32_t offset = 0;     // fragment offset in BYTES (spec 20.4)
    bool ce = false;              // ECN congestion experienced
    bool ect = false;             // ECN capable transport
    bool df = false;
    bool frag = false;            // this datagram is a fragment
    std::uint32_t connection_class = 0;
    std::uint64_t original_size = 0;  // bits, as created (before compression)
    bool options_set = false;         // record-route option present
    std::int32_t icmp_type = 0;
    std::uint32_t encap_count = 0;
    // Simulation-only: the source node's `IP.Number of Hops -->` statistic, carried so the
    // destination can write it (spec 11 step 3). kInvalidObjId = not a measured data packet.
    std::uint32_t src_hops_module = 0xFFFFFFFFu;
    // Number of MPLS label-stack entries the datagram carries. Derived from the shim-header
    // field by `dgram_get` and never written by `dgram_set`: the MPLS module owns the field, and
    // this member only exists so that `dgram_own_bits` keeps counting the 32 bits per label
    // after any IP code path has rewritten the header (sim/docs/spec-mpls.md 4.4).
    std::uint32_t shim_entries = 0;

    bool is_fragment_of_larger() const { return frag_len != orig_len; }
};

// Reads/writes the header fields of an `ip_dgram_v4` packet.
std::optional<Dgram> dgram_get(const packet::Packet& pk);
bool dgram_set(packet::Packet& pk, const Dgram& d);
// Own (bulk) size a datagram must carry: 160 bits, plus 320 when the options structure is set,
// plus 32 per MPLS label-stack entry.
std::uint64_t dgram_own_bits(const Dgram& d);
// True when `pk` carries the ip_dgram_v4 format.
bool is_dgram(const packet::Packet& pk);

// ---- ICMP ------------------------------------------------------------------------------------
struct IcmpEcho {
    std::int32_t type = icmp::echo_type_request;
    std::int32_t code = 0;
    std::uint32_t checksum = 0;
    std::uint32_t identifier = 0;
    std::uint32_t sequence = 0;
    std::int64_t source_module = -1;  // -1 = unknown (SITL)
};
std::optional<IcmpEcho> echo_get(const packet::Packet& pk);
bool echo_set(packet::Packet& pk, const IcmpEcho& e);

// `ip_icmp`: message type plus (for the RFC-mode error messages) the quoted datagram's
// identification. OPNET's own `fields` structure is a union of message bodies (spec 4.2).
struct IcmpMessage {
    std::int32_t message_type = icmp::msg_echo_request;
    std::int32_t code = 0;
    std::uint32_t pointer = 0;        // parameter problem
    std::uint32_t next_hop_mtu = 0;   // fragmentation needed
    netaddr::Ipv4Address gateway{};   // redirect
    // The quoted datagram's header, which an RFC-mode error carries instead of OPNET's unused
    // 288-bit placeholder body.
    netaddr::Ipv4Address orig_src{};
    netaddr::Ipv4Address orig_dest{};
    std::int32_t orig_protocol = proto::unspecified;
    std::uint32_t orig_ident = 0;
};
std::optional<IcmpMessage> icmp_get(const packet::Packet& pk);
bool icmp_set(packet::Packet& pk, const IcmpMessage& m);
// Own size of an `ip_icmp` packet: 0 for echo request/reply, 288 bits for the error messages.
std::uint64_t icmp_own_bits(std::int32_t message_type);

}  // namespace netlab::ip
