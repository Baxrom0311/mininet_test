#pragma once
#include <cstdint>
#include <optional>

#include "netlab/netaddr/codec.hpp"
#include "netlab/netaddr/ids.hpp"
#include "netlab/netaddr/mac.hpp"

namespace netlab::netaddr {

namespace ethertype {
inline constexpr std::uint16_t ipv4 = 0x0800, arp = 0x0806, vlan = 0x8100, ipv6 = 0x86DD, mpls = 0x8847,
                               mpls_multicast = 0x8848, qinq = 0x88A8, lldp = 0x88CC, pppoe_discovery = 0x8863,
                               pppoe_session = 0x8864;
// Values below this in the type/length field are an 802.3 length, not an EtherType.
inline constexpr std::uint16_t min_ethertype = 0x0600;
}  // namespace ethertype

// 802.1Q tag control information (the 16 bits after TPID 0x8100).
struct VlanTag {
    std::uint8_t pcp = 0;  // priority code point, 3 bits
    bool dei = false;      // drop eligible indicator (was CFI), 1 bit
    VlanId vid{};          // 12 bits
    constexpr std::uint16_t tci() const {
        return static_cast<std::uint16_t>((static_cast<unsigned>(pcp & 7u) << 13) | (dei ? 0x1000u : 0u) | vid.value());
    }
    static constexpr VlanTag from_tci(std::uint16_t t) {
        return VlanTag{static_cast<std::uint8_t>(t >> 13), (t & 0x1000u) != 0, VlanId{static_cast<std::uint16_t>(t & 0x0fffu)}};
    }
    constexpr bool operator==(const VlanTag&) const = default;
};

// Ethernet II header, optionally with one 802.1Q tag. The preamble/SFD and the FCS are not part of
// the header struct: the FCS is appended/verified with the helpers below, and the preamble only
// matters for timing (see formats.hpp for the OPNET-style size accounting).
struct EthernetHeader {
    MacAddress dst{};
    MacAddress src{};
    std::optional<VlanTag> tag;
    std::uint16_t ethertype = 0;

    static constexpr std::size_t untagged_size = 14;
    static constexpr std::size_t tagged_size = 18;
    constexpr std::size_t size() const { return tag ? tagged_size : untagged_size; }
    constexpr bool operator==(const EthernetHeader&) const = default;
};

CodecStatus encode(const EthernetHeader& h, packet::BitWriter& w);
CodecResult<Bytes> encode(const EthernetHeader& h);
template <>
CodecResult<Decoded<EthernetHeader>> decode<EthernetHeader>(ByteSpan data, std::size_t bit_offset);

// Frame check sequence helpers over the whole frame (header + payload, without preamble).
Bytes append_fcs(Bytes frame);             // appends 4 FCS bytes (LSB first)
bool verify_fcs(ByteSpan frame_with_fcs);  // false if shorter than 4 bytes or CRC mismatch

// Ethernet frame size constants (bytes, without preamble/SFD).
namespace ethernet_limits {
inline constexpr std::size_t min_frame = 64;        // header + payload + FCS
inline constexpr std::size_t max_frame = 1518;      // untagged, 1500-byte MTU
inline constexpr std::size_t max_tagged_frame = 1522;
inline constexpr std::size_t preamble_sfd = 8;      // 7 preamble + 1 SFD bytes
inline constexpr std::size_t interframe_gap = 12;   // bytes of silence at line rate
inline constexpr std::size_t min_payload = 46;
inline constexpr std::size_t mtu = 1500;
}  // namespace ethernet_limits

}  // namespace netlab::netaddr
