#include "netlab/ospf/formats.hpp"

#include <utility>

#include "netlab/process/kp.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

packet::FieldDef addr_field(std::string n) { return packet::FieldDef::uint_(std::move(n), 32); }

void add_common(packet::FormatDef& d, std::uint8_t type_default) {
    (void)type_default;
    d.fields.push_back(packet::FieldDef::uint_("type", 8));
    d.fields.push_back(addr_field("router_id"));
    d.fields.push_back(addr_field("area_id"));
    d.fields.push_back(packet::FieldDef::uint_("ospf_version", 8));
    d.fields.push_back(packet::FieldDef::uint_("instance_id", 8));
}

void write_common(packet::Packet& pk, MsgType t, const PktHeader& h) {
    (void)pk.set_uint("type", static_cast<std::uint64_t>(t));
    (void)pk.set_uint("router_id", h.router_id.value());
    (void)pk.set_uint("area_id", h.area_id.value());
    (void)pk.set_uint("ospf_version", static_cast<std::uint64_t>(h.ospf_version));
    (void)pk.set_uint("instance_id", h.instance_id);
}

std::optional<PktHeader> read_common(const packet::Packet& pk) {
    auto rid = pk.get_uint("router_id");
    auto aid = pk.get_uint("area_id");
    auto ver = pk.get_uint("ospf_version");
    auto iid = pk.get_uint("instance_id");
    if (!rid || !aid || !ver || !iid) return std::nullopt;
    PktHeader h;
    h.router_id = Ipv4Address{static_cast<std::uint32_t>(*rid)};
    h.area_id = Ipv4Address{static_cast<std::uint32_t>(*aid)};
    h.ospf_version = static_cast<int>(*ver);
    h.instance_id = static_cast<std::uint8_t>(*iid);
    return h;
}

std::vector<std::byte> encode_addresses(const std::vector<Ipv4Address>& as) {
    std::vector<std::byte> out;
    out.reserve(as.size() * 4);
    for (const Ipv4Address& a : as) {
        const std::uint32_t v = a.value();
        out.push_back(static_cast<std::byte>((v >> 24) & 0xFFu));
        out.push_back(static_cast<std::byte>((v >> 16) & 0xFFu));
        out.push_back(static_cast<std::byte>((v >> 8) & 0xFFu));
        out.push_back(static_cast<std::byte>(v & 0xFFu));
    }
    return out;
}

std::optional<std::vector<Ipv4Address>> decode_addresses(const std::vector<std::byte>& b) {
    if (b.size() % 4 != 0) return std::nullopt;
    std::vector<Ipv4Address> out;
    out.reserve(b.size() / 4);
    for (std::size_t i = 0; i < b.size(); i += 4) {
        const std::uint32_t v = (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[i])) << 24) |
                                (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[i + 1])) << 16) |
                                (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[i + 2])) << 8) |
                                static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[i + 3]));
        out.push_back(Ipv4Address{v});
    }
    return out;
}

}  // namespace

void register_formats(packet::FormatRegistry& reg) {
    if (reg.find(fmt_name::hello) == nullptr) {
        packet::FormatDef d;
        d.name = std::string(fmt_name::hello);
        add_common(d, 1);
        d.fields.push_back(addr_field("network_mask"));
        d.fields.push_back(packet::FieldDef::real("hello_interval"));
        d.fields.push_back(packet::FieldDef::int_("router_priority", 32));
        d.fields.push_back(packet::FieldDef::real("dead_interval"));
        d.fields.push_back(addr_field("designated_router"));
        d.fields.push_back(addr_field("backup_designated_router"));
        d.fields.push_back(packet::FieldDef::int_("options", 32));
        d.fields.push_back(packet::FieldDef::bytes("neighbor_list"));
        (void)reg.add(std::move(d));
    }
    if (reg.find(fmt_name::dbase_desc) == nullptr) {
        packet::FormatDef d;
        d.name = std::string(fmt_name::dbase_desc);
        add_common(d, 2);
        d.fields.push_back(packet::FieldDef::int_("options", 32));
        d.fields.push_back(packet::FieldDef::int_("IMS_bits", 32));
        d.fields.push_back(packet::FieldDef::int_("sequence_number", 32));
        d.fields.push_back(packet::FieldDef::bytes("LSA_header_list"));
        (void)reg.add(std::move(d));
    }
    if (reg.find(fmt_name::ls_request) == nullptr) {
        packet::FormatDef d;
        d.name = std::string(fmt_name::ls_request);
        add_common(d, 3);
        d.fields.push_back(packet::FieldDef::bytes("LSA_header_list"));
        (void)reg.add(std::move(d));
    }
    if (reg.find(fmt_name::ls_update) == nullptr) {
        packet::FormatDef d;
        d.name = std::string(fmt_name::ls_update);
        add_common(d, 4);
        d.fields.push_back(packet::FieldDef::int_("num_advertisements", 32));
        d.fields.push_back(packet::FieldDef::bytes("LSA_list"));
        (void)reg.add(std::move(d));
    }
    if (reg.find(fmt_name::ls_ack) == nullptr) {
        packet::FormatDef d;
        d.name = std::string(fmt_name::ls_ack);
        add_common(d, 5);
        d.fields.push_back(packet::FieldDef::bytes("LSA_header_list"));
        (void)reg.add(std::move(d));
    }
}

std::size_t max_lsr_headers(std::uint32_t mtu_bytes) {
    const std::uint64_t bits = static_cast<std::uint64_t>(mtu_bytes) * 8;
    if (bits <= kLsrHeaderBits) return 0;
    return static_cast<std::size_t>((bits - kLsrHeaderBits) / kLsRequestEntryBits);
}

std::size_t max_lsack_headers(std::uint32_t mtu_bytes) {
    const std::uint64_t bits = static_cast<std::uint64_t>(mtu_bytes) * 8;
    if (bits <= kLsAckHeaderBits) return 0;
    return static_cast<std::size_t>((bits - kLsAckHeaderBits) / kLsaHeaderBits);
}

std::size_t max_dd_headers(std::uint32_t mtu_bytes) {
    const std::uint64_t bits = static_cast<std::uint64_t>(mtu_bytes) * 8;
    if (bits <= kDdHeaderBits) return 0;
    return static_cast<std::size_t>((bits - kDdHeaderBits) / kLsaHeaderBits);
}

std::uint64_t hello_size_bits(std::size_t neighbors) {
    return kHelloBaseBits + kNetworkRouterBits * static_cast<std::uint64_t>(neighbors);
}
std::uint64_t dd_size_bits(std::size_t headers) {
    return kDdBaseBits + kLsaHeaderBits * static_cast<std::uint64_t>(headers);
}
std::uint64_t lsr_size_bits(std::size_t entries) {
    return kLsrBaseBits + kLsRequestEntryBits * static_cast<std::uint64_t>(entries);
}
std::uint64_t ls_ack_size_bits(std::size_t headers) {
    return kLsAckBaseBits + kLsaHeaderBits * static_cast<std::uint64_t>(headers);
}
std::uint64_t ls_update_size_bits(const std::vector<Lsa>& lsas) {
    std::uint64_t bits = kLsUpdateBaseBits;
    for (const Lsa& l : lsas) bits += l.size_bits();
    return bits;
}

// ---- builders ---------------------------------------------------------------------------------

std::optional<packet::Packet> build_hello(const HelloFields& f) {
    auto pk = op_pk_create_fmt(fmt_name::hello);
    if (!pk) return std::nullopt;
    write_common(*pk, MsgType::Hello, f.hdr);
    (void)pk->set_uint("network_mask", f.network_mask.value());
    (void)pk->set_double("hello_interval", f.hello_interval);
    (void)pk->set_int("router_priority", f.router_priority);
    (void)pk->set_double("dead_interval", f.dead_interval);
    (void)pk->set_uint("designated_router", f.designated_router.value());
    (void)pk->set_uint("backup_designated_router", f.backup_designated_router.value());
    (void)pk->set_int("options", f.options);
    (void)pk->set_bytes("neighbor_list", encode_addresses(f.neighbors));
    pk->set_abstract_size(hello_size_bits(f.neighbors.size()));
    return std::move(*pk);
}

std::optional<packet::Packet> build_dbase_desc(const DbaseDescFields& f) {
    auto pk = op_pk_create_fmt(fmt_name::dbase_desc);
    if (!pk) return std::nullopt;
    write_common(*pk, MsgType::DbaseDesc, f.hdr);
    (void)pk->set_int("options", f.options);
    (void)pk->set_int("IMS_bits", f.ims_bits);
    (void)pk->set_int("sequence_number", f.sequence_number);
    (void)pk->set_bytes("LSA_header_list", encode_lsa_headers(f.headers));
    pk->set_abstract_size(dd_size_bits(f.headers.size()));
    return std::move(*pk);
}

std::optional<packet::Packet> build_ls_request(const LsRequestFields& f) {
    auto pk = op_pk_create_fmt(fmt_name::ls_request);
    if (!pk) return std::nullopt;
    write_common(*pk, MsgType::LsRequest, f.hdr);
    (void)pk->set_bytes("LSA_header_list", encode_lsa_headers(f.headers));
    pk->set_abstract_size(lsr_size_bits(f.headers.size()));
    return std::move(*pk);
}

std::optional<packet::Packet> build_ls_update(const LsUpdateFields& f) {
    auto pk = op_pk_create_fmt(fmt_name::ls_update);
    if (!pk) return std::nullopt;
    write_common(*pk, MsgType::LsUpdate, f.hdr);
    (void)pk->set_int("num_advertisements", static_cast<std::int32_t>(f.lsas.size()));
    (void)pk->set_bytes("LSA_list", encode_lsas(f.lsas));
    pk->set_abstract_size(ls_update_size_bits(f.lsas));
    return std::move(*pk);
}

std::optional<packet::Packet> build_ls_ack(const LsAckFields& f) {
    auto pk = op_pk_create_fmt(fmt_name::ls_ack);
    if (!pk) return std::nullopt;
    write_common(*pk, MsgType::LsAck, f.hdr);
    (void)pk->set_bytes("LSA_header_list", encode_lsa_headers(f.headers));
    pk->set_abstract_size(ls_ack_size_bits(f.headers.size()));
    return std::move(*pk);
}

// ---- parsers ----------------------------------------------------------------------------------

std::optional<MsgType> packet_type(const packet::Packet& pk) {
    if (!pk.valid() || pk.format() == nullptr) return std::nullopt;
    auto t = pk.get_uint("type");
    if (!t || *t < 1 || *t > 5) return std::nullopt;
    return static_cast<MsgType>(*t);
}

std::optional<PktHeader> packet_header(const packet::Packet& pk) {
    if (!pk.valid() || pk.format() == nullptr) return std::nullopt;
    return read_common(pk);
}

std::optional<HelloFields> parse_hello(const packet::Packet& pk) {
    if (!pk.valid() || pk.format() == nullptr || pk.format()->name() != fmt_name::hello) return std::nullopt;
    auto h = read_common(pk);
    if (!h) return std::nullopt;
    HelloFields f;
    f.hdr = *h;
    if (auto v = pk.get_uint("network_mask")) f.network_mask = Ipv4Address{static_cast<std::uint32_t>(*v)};
    if (auto v = pk.get_double("hello_interval")) f.hello_interval = *v;
    if (auto v = pk.get_int("router_priority")) f.router_priority = static_cast<int>(*v);
    if (auto v = pk.get_double("dead_interval")) f.dead_interval = *v;
    if (auto v = pk.get_uint("designated_router")) f.designated_router = Ipv4Address{static_cast<std::uint32_t>(*v)};
    if (auto v = pk.get_uint("backup_designated_router")) {
        f.backup_designated_router = Ipv4Address{static_cast<std::uint32_t>(*v)};
    }
    if (auto v = pk.get_int("options")) f.options = static_cast<int>(*v);
    if (auto v = pk.get_bytes("neighbor_list")) {
        auto as = decode_addresses(*v);
        if (!as) return std::nullopt;
        f.neighbors = std::move(*as);
    }
    return f;
}

std::optional<DbaseDescFields> parse_dbase_desc(const packet::Packet& pk) {
    if (!pk.valid() || pk.format() == nullptr || pk.format()->name() != fmt_name::dbase_desc) return std::nullopt;
    auto h = read_common(pk);
    if (!h) return std::nullopt;
    DbaseDescFields f;
    f.hdr = *h;
    if (auto v = pk.get_int("options")) f.options = static_cast<int>(*v);
    if (auto v = pk.get_int("IMS_bits")) f.ims_bits = static_cast<int>(*v);
    if (auto v = pk.get_int("sequence_number")) f.sequence_number = static_cast<std::int32_t>(*v);
    if (auto v = pk.get_bytes("LSA_header_list")) {
        auto hs = decode_lsa_headers(*v);
        if (!hs) return std::nullopt;
        f.headers = std::move(*hs);
    }
    return f;
}

std::optional<LsRequestFields> parse_ls_request(const packet::Packet& pk) {
    if (!pk.valid() || pk.format() == nullptr || pk.format()->name() != fmt_name::ls_request) return std::nullopt;
    auto h = read_common(pk);
    if (!h) return std::nullopt;
    LsRequestFields f;
    f.hdr = *h;
    if (auto v = pk.get_bytes("LSA_header_list")) {
        auto hs = decode_lsa_headers(*v);
        if (!hs) return std::nullopt;
        f.headers = std::move(*hs);
    }
    return f;
}

std::optional<LsUpdateFields> parse_ls_update(const packet::Packet& pk) {
    if (!pk.valid() || pk.format() == nullptr || pk.format()->name() != fmt_name::ls_update) return std::nullopt;
    auto h = read_common(pk);
    if (!h) return std::nullopt;
    LsUpdateFields f;
    f.hdr = *h;
    if (auto v = pk.get_int("num_advertisements")) f.num_advertisements = static_cast<std::int32_t>(*v);
    if (auto v = pk.get_bytes("LSA_list")) {
        auto ls = decode_lsas(*v);
        if (!ls) return std::nullopt;
        f.lsas = std::move(*ls);
    }
    return f;
}

std::optional<LsAckFields> parse_ls_ack(const packet::Packet& pk) {
    if (!pk.valid() || pk.format() == nullptr || pk.format()->name() != fmt_name::ls_ack) return std::nullopt;
    auto h = read_common(pk);
    if (!h) return std::nullopt;
    LsAckFields f;
    f.hdr = *h;
    if (auto v = pk.get_bytes("LSA_header_list")) {
        auto hs = decode_lsa_headers(*v);
        if (!hs) return std::nullopt;
        f.headers = std::move(*hs);
    }
    return f;
}

}  // namespace netlab::ospf
