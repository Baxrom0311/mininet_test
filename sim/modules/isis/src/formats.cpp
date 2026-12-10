#include "netlab/isis/formats.hpp"

#include "netlab/process/kp.hpp"

namespace netlab::isis {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

packet::Bytes to_bytes(const std::vector<std::uint8_t>& v) {
    packet::Bytes out;
    out.reserve(v.size());
    for (const std::uint8_t b : v) out.push_back(static_cast<std::byte>(b));
    return out;
}

std::vector<std::uint8_t> from_bytes(const packet::Bytes& v) {
    std::vector<std::uint8_t> out;
    out.reserve(v.size());
    for (const std::byte b : v) out.push_back(static_cast<std::uint8_t>(b));
    return out;
}

}  // namespace

void register_formats(packet::FormatRegistry& reg) {
    if (reg.find(name::kPduFormat) == nullptr) {
        packet::FormatDef d;
        d.name = std::string(name::kPduFormat);
        d.fields = {
            // Zero bits: the type is there for inspection and contributes nothing to the size.
            packet::FieldDef::int_(std::string(field::kType), 0),
            packet::FieldDef::bytes(std::string(field::kHeader), 0),
            packet::FieldDef::bytes(std::string(field::kPduFields), 0),
        };
        (void)reg.add(std::move(d));
    }
    if (reg.find(name::kPktRcvdIci) == nullptr) {
        packet::FormatDef d;
        d.name = std::string(name::kPktRcvdIci);
        // The only ICI format IS-IS owns, and the model never creates one: the receive path
        // reads the receiving interface out of IP's own indication ICI instead (spec 10.1). It
        // is registered for fidelity and left unused.
        d.fields = {packet::FieldDef::int_(std::string(ici_field::kInterfaceRcvd), 32)};
        (void)reg.add(std::move(d));
    }
}

std::optional<packet::Packet> pdu_to_packet(const Pdu& pdu) {
    auto created = op_pk_create_fmt(name::kPduFormat);
    if (!created) return std::nullopt;
    packet::Packet pk = std::move(*created);
    (void)pk.set_int(field::kType, static_cast<std::int64_t>(pdu.header.pdu_type));
    (void)pk.set_bytes(field::kHeader, to_bytes(encode_header(pdu.header)));
    (void)pk.set_bytes(field::kPduFields, to_bytes(encode(pdu)));
    // The observable size: `pdu_len * 8` bits exactly (spec 9.1).
    (void)op_pk_total_size_set(pk, static_cast<std::uint64_t>(pdu.pdu_len) * 8);
    return pk;
}

bool is_isis_packet(const packet::Packet& pk) {
    return pk.valid() && pk.format() != nullptr && pk.format()->name() == name::kPduFormat;
}

std::optional<Pdu> packet_to_pdu(const packet::Packet& pk) {
    if (!is_isis_packet(pk)) return std::nullopt;
    auto bytes = pk.get_bytes(field::kPduFields);
    if (!bytes) return std::nullopt;
    return decode(from_bytes(*bytes));
}

}  // namespace netlab::isis
