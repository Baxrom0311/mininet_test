#pragma once
#include <vector>

#include "netlab/netaddr/arp.hpp"
#include "netlab/netaddr/ethernet.hpp"
#include "netlab/netaddr/icmp.hpp"
#include "netlab/netaddr/ip.hpp"
#include "netlab/netaddr/tcp.hpp"
#include "netlab/netaddr/udp.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/record.hpp"

// OPNET-style abstract packet formats: typed fields whose declared bit sizes equal the real header
// sizes, so a simulation model can set/get fields by name and Packet::size_bits() is the true wire
// size without ever serialising. Payloads are carried with Packet::encapsulate (the equivalent of
// a "data" packet field). See docs/netaddr.md for the mapping to the reference model's formats.
namespace netlab::netaddr::formats {

namespace names {
inline constexpr const char* ethernet = "eth_frame";
inline constexpr const char* ethernet_tagged = "eth_frame_tagged";
inline constexpr const char* arp = "arp";
inline constexpr const char* ipv4 = "ip_dgram";
inline constexpr const char* ipv6 = "ipv6_dgram";
inline constexpr const char* icmp = "icmp";
inline constexpr const char* udp = "udp_dgram";
inline constexpr const char* tcp = "tcp_seg";
}  // namespace names

// preamble 64 | dst_addr 48 | src_addr 48 | type 16 | fcs 32  = 208 bits (26 bytes incl. preamble+SFD)
packet::FormatDef ethernet();
// ... | tpid 16 | pcp 3 | dei 1 | vid 12 | type 16 | fcs 32  = 240 bits
packet::FormatDef ethernet_tagged();
// hardware_type 16 | protocol_type 16 | hardware_length 8 | protocol_length 8 | opcode 16 |
// sender_hw_addr 48 | sender_proto_addr 32 | target_hw_addr 48 | target_proto_addr 32  = 224 bits
packet::FormatDef arp();
// version 4 | ihl 4 | dscp 6 | ecn 2 | total_length 16 | identification 16 | flags 3 | fragment_offset 13 |
// ttl 8 | protocol 8 | header_checksum 16 | src_addr 32 | dst_addr 32 | options (variable bytes)  = 160 + options
packet::FormatDef ipv4();
// version 4 | traffic_class 8 | flow_label 20 | payload_length 16 | next_header 8 | hop_limit 8 |
// src_addr 128 | dst_addr 128  = 320 bits
packet::FormatDef ipv6();
// type 8 | code 8 | checksum 16 | rest 32  = 64 bits (v4 and v6 share the layout)
packet::FormatDef icmp();
// src_port 16 | dst_port 16 | length 16 | checksum 16  = 64 bits
packet::FormatDef udp();
// src_port 16 | dst_port 16 | seq 32 | ack 32 | data_offset 4 | reserved 3 | flags 9 | window 16 |
// checksum 16 | urgent_pointer 16 | options (variable bytes, the encoded option area)  = 160 + options
packet::FormatDef tcp();

std::vector<packet::FormatDef> all();
packet::Status register_all(packet::FormatRegistry& reg);

// Bridges: wire struct <-> typed record (a Packet's or an Ici's). The record's format must be the
// matching one above (tagged frames need ethernet_tagged). Derived fields (ihl, data_offset,
// checksums) are stored as the encoder would compute them, except checksums which are stored as 0
// unless the struct carries a received value.
packet::Status store(const EthernetHeader& h, packet::Record& r);
packet::Status store(const ArpPacket& h, packet::Record& r);
packet::Status store(const Ipv4Header& h, packet::Record& r);
packet::Status store(const Ipv6Header& h, packet::Record& r);
packet::Status store(const IcmpHeader& h, packet::Record& r);
packet::Status store(const UdpHeader& h, packet::Record& r);
packet::Status store(const TcpHeader& h, packet::Record& r);

template <class H>
packet::Result<H> load(const packet::Record& r);
template <> packet::Result<EthernetHeader> load<EthernetHeader>(const packet::Record& r);
template <> packet::Result<ArpPacket> load<ArpPacket>(const packet::Record& r);
template <> packet::Result<Ipv4Header> load<Ipv4Header>(const packet::Record& r);
template <> packet::Result<Ipv6Header> load<Ipv6Header>(const packet::Record& r);
template <> packet::Result<IcmpHeader> load<IcmpHeader>(const packet::Record& r);
template <> packet::Result<UdpHeader> load<UdpHeader>(const packet::Record& r);
template <> packet::Result<TcpHeader> load<TcpHeader>(const packet::Record& r);

}  // namespace netlab::netaddr::formats
