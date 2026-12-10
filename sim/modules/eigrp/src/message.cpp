#include <bit>
#include <cstring>
#include <format>

#include "netlab/eigrp/message.hpp"

namespace netlab::eigrp {

namespace {

// A trivially deterministic little-endian encoder for the TLV payload. This is NOT the wire
// format -- the wire size is the declared 224 (or, in RFC mode, 352) bits per TLV, carried by the
// packet's own size; this is only how our `packet` module's Bytes field stores the TLV list
// (spec 20.6).
void put_u8(packet::Bytes& b, std::uint8_t v) { b.push_back(static_cast<std::byte>(v)); }
void put_u16(packet::Bytes& b, std::uint16_t v) {
    put_u8(b, static_cast<std::uint8_t>(v & 0xFFu));
    put_u8(b, static_cast<std::uint8_t>((v >> 8) & 0xFFu));
}
void put_u32(packet::Bytes& b, std::uint32_t v) {
    put_u16(b, static_cast<std::uint16_t>(v & 0xFFFFu));
    put_u16(b, static_cast<std::uint16_t>((v >> 16) & 0xFFFFu));
}
void put_u64(packet::Bytes& b, std::uint64_t v) {
    put_u32(b, static_cast<std::uint32_t>(v & 0xFFFFFFFFu));
    put_u32(b, static_cast<std::uint32_t>((v >> 32) & 0xFFFFFFFFu));
}
void put_dbl(packet::Bytes& b, double v) { put_u64(b, std::bit_cast<std::uint64_t>(v)); }

struct Reader {
    const packet::Bytes* b;
    std::size_t pos = 0;
    bool ok = true;
    bool need(std::size_t n) {
        if (!ok || pos + n > b->size()) {
            ok = false;
            return false;
        }
        return true;
    }
    std::uint8_t u8() {
        if (!need(1)) return 0;
        return static_cast<std::uint8_t>((*b)[pos++]);
    }
    std::uint16_t u16() {
        const std::uint16_t lo = u8();
        const std::uint16_t hi = u8();
        return static_cast<std::uint16_t>(lo | static_cast<std::uint16_t>(hi << 8));
    }
    std::uint32_t u32() {
        const std::uint32_t lo = u16();
        const std::uint32_t hi = u16();
        return lo | (hi << 16);
    }
    std::uint64_t u64() {
        const std::uint64_t lo = u32();
        const std::uint64_t hi = u32();
        return lo | (hi << 32);
    }
    double dbl() { return std::bit_cast<double>(u64()); }
};

}  // namespace

std::uint64_t tlv_bits(const RouteTlv& t, bool rfc_external_tlv) {
    // spec 14.2 / 19.16: every TLV is 224 bits, internal or external, unless the RFC external
    // TLV is switched on, in which case an external route carries the longer 0x0103 TLV.
    if (rfc_external_tlv && t.external()) return kExternalRouteTlvSize;
    return kInternalRouteTlvSize;
}

std::uint64_t message_bits(const OutMessage& m, bool rfc_external_tlv) {
    std::uint64_t bits = kPacketHeaderSize;
    if (m.params) {
        bits += kParametersTlvSize;
        // Only in `stub_routing` mode: RFC 7868's Stub TLV rides with the Parameters TLV (19.25).
        if (m.params->has_stub) bits += kStubTlvSize;
    }
    for (const RouteTlv& t : m.tlvs) bits += tlv_bits(t, rfc_external_tlv);
    return bits;
}

packet::FormatDef message_format_def() {
    // spec 14.1: the declared sizes are 8 / 32 / 120 / 0 / 0 bits, so the header is 160 bits.
    packet::FormatDef d;
    d.name = std::string(kMessageFormat);
    d.fields = {
        packet::FieldDef::int_(std::string(kFieldOpcode), 8),
        packet::FieldDef::int_(std::string(kFieldAs), 32),
        // The 120 bits the reference reserves for the header fields it does not simulate
        // (flags 32, sequence 32, ack 32, version 8, checksum 16). Our UInt fields stop at 64
        // bits, so the placeholder is a fixed-width byte field of the same declared size.
        packet::FieldDef::bytes(std::string(kFieldHeader), 120),
        packet::FieldDef::bytes(std::string(kFieldParametersTlv), 0),
        packet::FieldDef::bytes(std::string(kFieldRouteTlvs), 0),
    };
    return d;
}

void register_formats(packet::FormatRegistry& reg) {
    if (reg.find(kMessageFormat) == nullptr) (void)reg.add(message_format_def());
}

packet::Bytes encode_tlvs(const std::vector<RouteTlv>& tlvs) {
    packet::Bytes b;
    b.reserve(4 + tlvs.size() * 56);
    put_u32(b, static_cast<std::uint32_t>(tlvs.size()));
    for (const RouteTlv& t : tlvs) {
        put_u16(b, static_cast<std::uint16_t>(t.type));
        put_u8(b, static_cast<std::uint8_t>(t.prefix_length));
        put_u8(b, t.external() ? 1u : 0u);
        put_u32(b, static_cast<std::uint32_t>(t.length));
        put_u32(b, static_cast<std::uint32_t>(t.hopcount));
        put_u32(b, t.next_hop.value());
        put_u32(b, t.destination.value());
        put_dbl(b, t.m.delay);
        put_dbl(b, t.m.bandwidth);
        put_dbl(b, t.m.mtu);
        put_dbl(b, t.m.reliability);
        put_dbl(b, t.m.load);
        put_dbl(b, t.cost);
        if (t.ext) {
            put_u32(b, t.ext->orig_router.value());
            put_dbl(b, t.ext->ext_prot_metric);
            put_u32(b, static_cast<std::uint32_t>(static_cast<std::int32_t>(t.ext->ext_prot_id)));
            put_u32(b, t.ext->orig_as);
            put_u32(b, t.ext->arbitrary_tag);
            put_u32(b, t.ext->flags);
        }
    }
    return b;
}

std::optional<std::vector<RouteTlv>> decode_tlvs(const packet::Bytes& b) {
    Reader r{&b};
    const std::uint32_t count = r.u32();
    if (!r.ok) return std::nullopt;
    std::vector<RouteTlv> out;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        RouteTlv t;
        t.type = static_cast<std::int32_t>(r.u16());
        t.prefix_length = r.u8();
        const bool has_ext = r.u8() != 0;
        t.length = static_cast<std::int32_t>(r.u32());
        t.hopcount = static_cast<std::int32_t>(r.u32());
        t.next_hop = Ipv4Address{r.u32()};
        t.destination = Ipv4Address{r.u32()};
        t.m.delay = r.dbl();
        t.m.bandwidth = r.dbl();
        t.m.mtu = r.dbl();
        t.m.reliability = r.dbl();
        t.m.load = r.dbl();
        t.cost = r.dbl();
        if (has_ext) {
            ExternalData e;
            e.orig_router = Ipv4Address{r.u32()};
            e.ext_prot_metric = r.dbl();
            e.ext_prot_id = static_cast<ExtProtocolId>(static_cast<std::int32_t>(r.u32()));
            e.orig_as = r.u32();
            e.arbitrary_tag = r.u32();
            e.flags = r.u32();
            t.ext = e;
        }
        if (!r.ok) return std::nullopt;
        out.push_back(std::move(t));
    }
    if (r.pos != b.size()) return std::nullopt;
    return out;
}

packet::Bytes encode_parameters(const ParametersTlv& p) {
    packet::Bytes b;
    put_u32(b, static_cast<std::uint32_t>(p.type));
    put_u32(b, static_cast<std::uint32_t>(p.length));
    put_dbl(b, p.value);
    put_u32(b, p.stub_flags);
    put_u8(b, p.has_stub ? 1u : 0u);
    return b;
}

packet::Bytes encode_header(std::uint32_t sequence, std::uint32_t ack) {
    // spec 14.1: flags 32, sequence 32, ack 32 of the 120-bit header field. The declared size is
    // the format's, so what is written here costs no bits of its own.
    packet::Bytes b;
    put_u32(b, 0u);  // flags: not modelled
    put_u32(b, sequence);
    put_u32(b, ack);
    return b;
}

void decode_header(const packet::Bytes& b, std::uint32_t& sequence, std::uint32_t& ack) {
    Reader r{&b};
    (void)r.u32();
    const std::uint32_t seq = r.u32();
    const std::uint32_t a = r.u32();
    if (!r.ok) return;
    sequence = seq;
    ack = a;
}

std::optional<ParametersTlv> decode_parameters(const packet::Bytes& b) {
    Reader r{&b};
    ParametersTlv p;
    p.type = static_cast<std::int32_t>(r.u32());
    p.length = static_cast<std::int32_t>(r.u32());
    p.value = r.dbl();
    p.stub_flags = r.u32();
    p.has_stub = r.u8() != 0;
    if (!r.ok || r.pos != b.size()) return std::nullopt;
    return p;
}

std::string print_message(Opcode op, const std::vector<RouteTlv>& tlvs) {
    // `eigrp_pkt_print_debug` (spec 18.3): a header naming the message type, then one line per
    // TLV. `eigrp_pkt_field_opcode_print` is wired up here, unlike in the reference (19.30).
    std::string out = std::format("EIGRP {} message, {} route TLV(s)\n", to_string(op), tlvs.size());
    for (const RouteTlv& t : tlvs) {
        out += std::format(
            "  {}/{} via {} cost {} rd {} delay {} bw {} rel {} load {} mtu {} hops {}{}\n",
            t.destination.to_string(), t.prefix_length, t.next_hop.to_string(), t.cost, t.cost, t.m.delay,
            t.m.bandwidth, t.m.reliability, t.m.load, t.m.mtu, t.hopcount,
            t.external() ? std::format(" external({} via {})", to_string(t.ext->ext_prot_id),
                                       t.ext->orig_router.to_string())
                         : std::string{});
    }
    return out;
}

std::string print_parameters(const ParametersTlv& p) {
    return std::format("EIGRP Parameters TLV type {:#06x} length {} hold time {}\n", p.type, p.length, p.value);
}

}  // namespace netlab::eigrp
