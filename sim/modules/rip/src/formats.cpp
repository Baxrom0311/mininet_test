#include "netlab/rip/formats.hpp"

#include <string>

namespace netlab::rip {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {
void put_u16(packet::Bytes& out, std::uint16_t v) {
    out.push_back(static_cast<std::byte>(v >> 8));
    out.push_back(static_cast<std::byte>(v & 0xFFu));
}
void put_u32(packet::Bytes& out, std::uint32_t v) {
    out.push_back(static_cast<std::byte>(v >> 24));
    out.push_back(static_cast<std::byte>((v >> 16) & 0xFFu));
    out.push_back(static_cast<std::byte>((v >> 8) & 0xFFu));
    out.push_back(static_cast<std::byte>(v & 0xFFu));
}
std::uint16_t get_u16(const packet::Bytes& b, std::size_t at) {
    return static_cast<std::uint16_t>((static_cast<unsigned>(b[at]) << 8) | static_cast<unsigned>(b[at + 1]));
}
std::uint32_t get_u32(const packet::Bytes& b, std::size_t at) {
    return (static_cast<std::uint32_t>(b[at]) << 24) | (static_cast<std::uint32_t>(b[at + 1]) << 16) |
           (static_cast<std::uint32_t>(b[at + 2]) << 8) | static_cast<std::uint32_t>(b[at + 3]);
}
}  // namespace

packet::Bytes encode_updates(const RteUpdateSet& set) {
    packet::Bytes out;
    out.reserve(set.size() * kEntryBytes);
    for (const RteUpdate& u : set) {
        put_u16(out, kAfiIpv4);
        put_u16(out, static_cast<std::uint16_t>(u.route_tag));
        put_u32(out, u.dest_net_addr.value());
        put_u32(out, u.dest_net_smask.value());
        // RFC 2453 section 4.1 reserves 0.0.0.0 in the Next Hop field for "route via the
        // originator of this advertisement", which is exactly what the reference's
        // IPC_ADDR_INVALID means in that slot (spec 6.2). The sentinel is translated on the way
        // out and back, so the blob is genuinely RFC-decodable and the round trip is exact.
        put_u32(out, u.next_hop == ipc_addr_invalid() ? 0u : u.next_hop.value());
        put_u32(out, static_cast<std::uint32_t>(u.metric));
    }
    return out;
}

RteUpdateSet decode_updates(const packet::Bytes& blob, std::size_t count, int version) {
    RteUpdateSet out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t at = i * kEntryBytes;
        if (at + kEntryBytes > blob.size()) break;
        RteUpdate u;
        u.route_tag = static_cast<int>(get_u16(blob, at + 2));
        u.dest_net_addr = netaddr::Ipv4Address{get_u32(blob, at + 4)};
        u.dest_net_smask = netaddr::Ipv4Address{get_u32(blob, at + 8)};
        const std::uint32_t hop = get_u32(blob, at + 12);
        u.next_hop = hop == 0 ? ipc_addr_invalid() : netaddr::Ipv4Address{hop};
        // The metric is range-checked here, where the wire enters the model: a RIP metric is
        // 0..16 (the reference advertises 0 for a connected route, so 0 is accepted even though
        // RFC 2453 section 3.9.2 floors a received metric at 1). Anything else is not a RIP
        // metric and the entry is dropped, which is what keeps the arithmetic downstream inside
        // the protocol's range (spec 6.2, 18.12n).
        const std::uint32_t raw_metric = get_u32(blob, at + 16);
        if (raw_metric > static_cast<std::uint32_t>(RIPC_METRIC_INFINITY)) continue;
        u.metric = static_cast<int>(raw_metric);
        u.update_version = version;
        out.push_back(u);
    }
    return out;
}

packet::FormatDef rip_message2() {
    return {std::string(kFormatRipMessage2),
            {packet::FieldDef::int_(std::string(fd_command), 8), packet::FieldDef::int_(std::string(fd_header), 24),
             packet::FieldDef::bytes(std::string(fd_routing_information), 0),
             // Zero-size pseudo field: the per-entry `update_version` of spec 6.2.
             packet::FieldDef::int_(std::string(fd_update_version), 0)}};
}

packet::Status register_formats(packet::FormatRegistry& reg) {
    if (reg.find(kFormatRipMessage2) == nullptr) {
        auto r = reg.add(rip_message2());
        if (!r) return std::unexpected(r.error());
    }
    return {};
}

KpResult<packet::Packet> make_response(const RteUpdateSet& set) {
    auto pk = op_pk_create_fmt(kFormatRipMessage2);
    if (!pk) return pk;
    // `command` is 2 in every message RIP sends; `header` is never written (spec 6.1, test 14).
    (void)op_pk_nfd_set_int32(*pk, fd_command, RIPC_COMMAND_RESPONSE);
    (void)pk->set_bytes(fd_routing_information, encode_updates(set));
    const int version = set.empty() ? static_cast<int>(VersionMode::RIPv1) : set.front().update_version;
    (void)op_pk_nfd_set_int32(*pk, fd_update_version, version);
    return pk;
}

std::size_t updates_in_packet(std::uint64_t total_bits) {
    const std::uint64_t bytes = total_bits / 8;
    if (bytes < 4) return 0;
    return static_cast<std::size_t>((bytes - 4) / kEntryBytes);
}

RteUpdateSet read_updates(const packet::Packet& pk) {
    const std::size_t count = updates_in_packet(pk.size_bits());
    const int version = static_cast<int>(op_pk_nfd_get_int32(pk, fd_update_version).value_or(0));
    auto blob = pk.get_bytes(fd_routing_information);
    if (!blob) return {};
    return decode_updates(*blob, count, version);
}

}  // namespace netlab::rip
