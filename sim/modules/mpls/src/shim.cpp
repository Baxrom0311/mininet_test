#include "netlab/mpls/shim.hpp"

#include <algorithm>

namespace netlab::mpls {

namespace {

std::uint64_t own_bits_without_stack(const packet::Packet& pk, std::size_t depth) {
    const std::uint64_t carried = static_cast<std::uint64_t>(depth) * MplsC_Shim_Header_Size;
    const std::uint64_t own = pk.own_size_bits();
    return own >= carried ? own - carried : 0;
}

}  // namespace

packet::Bytes shim_encode(const LabelStack& stack) {
    packet::Bytes out;
    out.reserve(stack.size() * 4);
    for (const LabelStackEntry& e : stack) {
        const std::uint32_t label = static_cast<std::uint32_t>(std::clamp(e.label, 0, kMaxLabelValue));
        const std::uint32_t exp = static_cast<std::uint32_t>(e.exp) & 0x7u;
        const std::uint32_t sel = static_cast<std::uint32_t>(e.selector) & 0x1u;
        const std::uint32_t ttl = static_cast<std::uint32_t>(std::clamp(e.ttl, 0, 255));
        const std::uint32_t word = (label << 12) | (exp << 9) | (sel << 8) | ttl;
        out.push_back(static_cast<std::byte>((word >> 24) & 0xFFu));
        out.push_back(static_cast<std::byte>((word >> 16) & 0xFFu));
        out.push_back(static_cast<std::byte>((word >> 8) & 0xFFu));
        out.push_back(static_cast<std::byte>(word & 0xFFu));
    }
    return out;
}

LabelStack shim_decode(const packet::Bytes& bytes) {
    LabelStack stack;
    stack.reserve(bytes.size() / 4);
    for (std::size_t i = 0; i + 3 < bytes.size(); i += 4) {
        const std::uint32_t word = (static_cast<std::uint32_t>(bytes[i]) << 24) |
                                   (static_cast<std::uint32_t>(bytes[i + 1]) << 16) |
                                   (static_cast<std::uint32_t>(bytes[i + 2]) << 8) |
                                   static_cast<std::uint32_t>(bytes[i + 3]);
        LabelStackEntry e;
        e.label = static_cast<std::int32_t>(word >> 12);
        e.exp = static_cast<std::int32_t>((word >> 9) & 0x7u);
        e.selector = static_cast<std::int32_t>((word >> 8) & 0x1u);
        e.ttl = static_cast<std::int32_t>(word & 0xFFu);
        stack.push_back(e);
    }
    return stack;
}

bool shim_present(const packet::Packet& pk) { return shim_depth(pk) > 0; }

std::size_t shim_depth(const packet::Packet& pk) {
    if (!pk.valid()) return 0;
    // The length only. This runs on every forwarded packet (twice on a swap), so it must not
    // copy the whole byte field to divide its size by four.
    auto n = pk.bytes_size(field::shim_header);
    if (!n) return 0;
    return *n / 4;
}

LabelStack shim_get(const packet::Packet& pk) {
    if (!pk.valid()) return {};
    auto b = pk.get_bytes(field::shim_header);
    if (!b) return {};
    return shim_decode(*b);
}

bool shim_set(packet::Packet& pk, const LabelStack& stack) {
    if (!pk.valid()) return false;
    const std::uint64_t base = own_bits_without_stack(pk, shim_depth(pk));
    if (!pk.set_bytes(field::shim_header, shim_encode(stack))) return false;
    pk.set_abstract_size(base + static_cast<std::uint64_t>(stack.size()) * MplsC_Shim_Header_Size);
    return true;
}

bool shim_remove(packet::Packet& pk) {
    if (!pk.valid()) return false;
    const std::uint64_t base = own_bits_without_stack(pk, shim_depth(pk));
    if (!pk.set_bytes(field::shim_header, packet::Bytes{})) return false;
    pk.set_abstract_size(base);
    return true;
}

bool mpls_info_set(packet::Packet& pk, SimTime tx_time) {
    if (!pk.valid()) return false;
    // Picoseconds, not seconds: a double of absolute simulated seconds resolves to about 20 ps
    // around 1e5 s, so a delay sample taken from it would carry an error that grows with the
    // run length rather than depending only on the elapsed interval (CONTRACT.md).
    return pk.set_int(field::mpls_info, tx_time.ps()).has_value();
}

std::optional<SimTime> mpls_info_get(const packet::Packet& pk) {
    if (!pk.valid()) return std::nullopt;
    auto v = pk.get_int(field::mpls_info);
    if (!v) return std::nullopt;
    return SimTime::from_ps(*v);
}

}  // namespace netlab::mpls
