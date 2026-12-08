#pragma once
#include <cstdint>

#include "netlab/netaddr/codec.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/mac.hpp"

namespace netlab::netaddr {

// RFC 826 ARP for Ethernet (hardware type 1, 6-byte addresses) over IPv4 (protocol 0x0800,
// 4-byte addresses): 28 bytes. The codec rejects other address lengths with not_serializable.
struct ArpPacket {
    enum class Op : std::uint16_t { request = 1, reply = 2 };
    static constexpr std::uint16_t hardware_ethernet = 1;

    std::uint16_t hardware_type = hardware_ethernet;
    std::uint16_t protocol_type = 0x0800;
    std::uint8_t hardware_length = 6;
    std::uint8_t protocol_length = 4;
    Op operation = Op::request;
    MacAddress sender_mac{};
    Ipv4Address sender_ip{};
    MacAddress target_mac{};
    Ipv4Address target_ip{};

    static constexpr std::size_t size = 28;
    constexpr bool is_request() const { return operation == Op::request; }
    constexpr bool is_reply() const { return operation == Op::reply; }
    // Sender announcing its own address (sender_ip == target_ip).
    constexpr bool is_gratuitous() const { return sender_ip == target_ip; }
    constexpr bool operator==(const ArpPacket&) const = default;

    static constexpr ArpPacket request(const MacAddress& sender_mac, const Ipv4Address& sender_ip, const Ipv4Address& target_ip) {
        ArpPacket p;
        p.sender_mac = sender_mac;
        p.sender_ip = sender_ip;
        p.target_ip = target_ip;
        return p;
    }
    static constexpr ArpPacket reply(const MacAddress& sender_mac, const Ipv4Address& sender_ip, const MacAddress& target_mac,
                                     const Ipv4Address& target_ip) {
        ArpPacket p;
        p.operation = Op::reply;
        p.sender_mac = sender_mac;
        p.sender_ip = sender_ip;
        p.target_mac = target_mac;
        p.target_ip = target_ip;
        return p;
    }
};

CodecStatus encode(const ArpPacket& h, packet::BitWriter& w);
CodecResult<Bytes> encode(const ArpPacket& h);
template <>
CodecResult<Decoded<ArpPacket>> decode<ArpPacket>(ByteSpan data, std::size_t bit_offset);

}  // namespace netlab::netaddr
