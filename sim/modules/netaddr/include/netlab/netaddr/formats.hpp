#pragma once
#include <string_view>
#include <vector>

#include "netlab/netaddr/headers.hpp"
#include "netlab/packet/error.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/record.hpp"

// OPNET-style abstract packet formats: typed fields whose declared sizes equal the real header
// field sizes, so a simulation model can read/write header fields on a packet::Packet without
// serialising, while size_bits() still equals the wire header length. The to_record/from_record
// pairs move data between these fields and the bit-exact header structs of headers.hpp. The
// name-by-name mapping is documented in sim/docs/netaddr.md.
namespace netlab::netaddr::formats {

inline constexpr std::string_view ethernet_ii_name = "netaddr.ethernet_ii";
inline constexpr std::string_view ethernet_802_1q_name = "netaddr.ethernet_802_1q";
inline constexpr std::string_view arp_name = "netaddr.arp";
inline constexpr std::string_view ipv4_name = "netaddr.ipv4";
inline constexpr std::string_view ipv6_name = "netaddr.ipv6";
inline constexpr std::string_view icmp_name = "netaddr.icmp";
inline constexpr std::string_view udp_name = "netaddr.udp";
inline constexpr std::string_view tcp_name = "netaddr.tcp";

packet::FormatDef ethernet_ii();      // dst_mac 48, src_mac 48, ethertype 16, fcs 32          = 144
packet::FormatDef ethernet_802_1q();  // + tpid 16, pcp 3, dei 1, vid 12 before ethertype     = 176
packet::FormatDef arp();              // Ethernet/IPv4 ARP, nine fields                       = 224
packet::FormatDef ipv4();             // 15 fixed fields = 160, plus variable `options` bytes
packet::FormatDef ipv6();             // 8 fields                                             = 320
packet::FormatDef icmp();             // type 8, code 8, checksum 16, rest 32                 = 64
packet::FormatDef udp();              // 4 fields                                             = 64
packet::FormatDef tcp();              // 10 fixed fields = 160, plus variable `options` bytes

// All formats above, in a fixed order.
std::vector<packet::FormatDef> all();
packet::Status register_all(packet::FormatRegistry& reg);

// Header struct -> record fields (record must use the matching format) and back.
packet::Status to_record(const EthernetHeader& h, packet::Record& r);
packet::Result<EthernetHeader> from_record(const packet::Record& r, EthernetHeader* = nullptr);
packet::Status to_record(const ArpPacket& h, packet::Record& r);
packet::Result<ArpPacket> from_record(const packet::Record& r, ArpPacket* = nullptr);
packet::Status to_record(const Ipv4Header& h, packet::Record& r);
packet::Result<Ipv4Header> from_record(const packet::Record& r, Ipv4Header* = nullptr);
packet::Status to_record(const Ipv6Header& h, packet::Record& r);
packet::Result<Ipv6Header> from_record(const packet::Record& r, Ipv6Header* = nullptr);
packet::Status to_record(const IcmpHeader& h, packet::Record& r);
packet::Result<IcmpHeader> from_record(const packet::Record& r, IcmpHeader* = nullptr);
packet::Status to_record(const UdpHeader& h, packet::Record& r);
packet::Result<UdpHeader> from_record(const packet::Record& r, UdpHeader* = nullptr);
packet::Status to_record(const TcpHeader& h, packet::Record& r);
packet::Result<TcpHeader> from_record(const packet::Record& r, TcpHeader* = nullptr);

// from_record<EthernetHeader>(r) and friends: picks the overload by the requested header type.
template <class Header>
packet::Result<Header> from_record(const packet::Record& r) {
    return from_record(r, static_cast<Header*>(nullptr));
}

// Convenience: typed address access on any record field of the right width.
packet::Status set_mac(packet::Record& r, std::string_view field, const MacAddress& m);
packet::Result<MacAddress> get_mac(const packet::Record& r, std::string_view field);
packet::Status set_ipv4(packet::Record& r, std::string_view field, Ipv4Address a);
packet::Result<Ipv4Address> get_ipv4(const packet::Record& r, std::string_view field);
packet::Status set_ipv6(packet::Record& r, std::string_view field, const Ipv6Address& a);
packet::Result<Ipv6Address> get_ipv6(const packet::Record& r, std::string_view field);

}  // namespace netlab::netaddr::formats
