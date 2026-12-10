#include "netlab/mpls/ldp.hpp"

#include <algorithm>
#include <charconv>
#include <format>

#include "netlab/mpls/codec.hpp"

namespace netlab::mpls {

std::string_view to_string(LdpMessageType t) {
    switch (t) {
        case LdpMessageType::MplsC_Ldp_Notification: return "Notification";
        case LdpMessageType::MplsC_Ldp_Hello: return "Hello";
        case LdpMessageType::MplsC_Ldp_Initialization: return "Initialization";
        case LdpMessageType::MplsC_Ldp_KeepAlive: return "KeepAlive";
        case LdpMessageType::MplsC_Ldp_Address: return "Address";
        case LdpMessageType::MplsC_Ldp_Address_Withdraw: return "Address Withdraw";
        case LdpMessageType::MplsC_Ldp_Label_Mapping: return "Label Mapping";
        case LdpMessageType::MplsC_Ldp_Label_Request: return "Label Request";
        case LdpMessageType::MplsC_Ldp_Label_Withdraw: return "Label Withdraw";
        case LdpMessageType::MplsC_Ldp_Label_Release: return "Label Release";
        case LdpMessageType::MplsC_Ldp_Label_Abort_Request: return "Label Abort Request";
    }
    return "?";
}

std::string LdpIdentifier::key() const { return std::format("{}:{}", router_name, label_space_id); }

std::string LspIdentifier::key() const { return std::format("{}:{}", router_name, lsp_id); }

void register_formats(packet::FormatRegistry& reg) {
    using packet::FieldDef;
    packet::FormatDef d;
    d.name = std::string(kLdpPduFormat);
    d.fields = {
        FieldDef::uint_(std::string(ldp_field::version), 16),
        FieldDef::uint_(std::string(ldp_field::pdu_length), 16),
        // The format declares 48 bits for the identifier, although the structure it carries is a
        // name plus an integer: the declared size is a modelling choice, not a layout
        // (spec 26 item 13). The name travels in a string field beside it.
        FieldDef::uint_(std::string(ldp_field::ldp_identifier), 48),
        FieldDef::uint_(std::string(ldp_field::u_bit), 1),
        FieldDef::uint_(std::string(ldp_field::message_type), 7),
        FieldDef::uint_(std::string(ldp_field::message_length), 16),
        FieldDef::real(std::string(ldp_field::message_id)),
        FieldDef::string(std::string(ldp_field::mandatory)),
        FieldDef::int_(std::string(ldp_field::ldp_type), 8),
        FieldDef::string(std::string(ldp_field::optional)),
        FieldDef::string(std::string(ldp_field::prev_hop)),
        FieldDef::uint_(std::string(ldp_field::message_type_code), 0),
        FieldDef::string(std::string(ldp_field::ldp_identifier_name)),
    };
    (void)reg.add(d);
}

PduSizes pdu_sizes(LdpMessageType type, bool cr_ldp, bool with_lsp_id) {
    PduSizes s;
    switch (type) {
        case LdpMessageType::MplsC_Ldp_Hello:
            s.mandatory_bits = 32;
            break;
        case LdpMessageType::MplsC_Ldp_Initialization:
            s.mandatory_bits = 72;
            break;
        case LdpMessageType::MplsC_Ldp_KeepAlive:
            break;
        case LdpMessageType::MplsC_Ldp_Label_Request:
            if (cr_ldp) {
                s.mandatory_bits = 96;
                s.optional_bits = 200;
            } else {
                s.mandatory_bits = 96;
            }
            break;
        case LdpMessageType::MplsC_Ldp_Label_Mapping:
            if (cr_ldp) {
                s.mandatory_bits = 128;
                s.optional_bits = 96;
            } else {
                s.mandatory_bits = 96;
            }
            break;
        case LdpMessageType::MplsC_Ldp_Label_Release:
            s.mandatory_bits = 32;
            s.optional_bits = 32;
            break;
        case LdpMessageType::MplsC_Ldp_Notification:
            s.mandatory_bits = 112;
            s.optional_bits = with_lsp_id ? 32 : 0;
            break;
        default:
            break;
    }
    return s;
}

bool status_code_is_forwarded(StatusCode c) {
    return c == StatusCode::MplsC_LDP_No_Route || c == StatusCode::MplsC_LDP_Route_Recovered ||
           c == StatusCode::MplsC_LDP_Label_Request_Aborted;
}

packet::Packet ldp_packet_create(packet::PacketIdGenerator& ids, SimTime now,
                                 const std::shared_ptr<const packet::Format>& fmt, LdpMessageType type,
                                 std::int32_t ldp_type, const LdpIdentifier* local_id,
                                 std::uint32_t message_id) {
    packet::Packet pk = packet::Packet::create(ids, now, fmt);
    (void)pk.set_uint(ldp_field::version, static_cast<std::uint64_t>(kLdpVersion));
    if (local_id != nullptr) {
        (void)pk.set_uint(ldp_field::ldp_identifier, static_cast<std::uint64_t>(local_id->label_space_id));
        (void)pk.set_string(ldp_field::ldp_identifier_name, local_id->router_name);
    }
    // `Message Id` is the sender's own per-run sequence number. The packet id must never reach
    // a packet field: its high bits are the partition number.
    (void)pk.set_double(ldp_field::message_id, static_cast<double>(message_id));
    (void)pk.set_uint(ldp_field::message_type, static_cast<std::uint64_t>(static_cast<std::int32_t>(type)) & 0x7Fu);
    (void)pk.set_int(ldp_field::ldp_type, ldp_type);
    (void)pk.set_uint(ldp_field::message_type_code, static_cast<std::uint64_t>(static_cast<std::int32_t>(type)));
    pk.set_abstract_size(kLdpPduFixedBits);
    return pk;
}

namespace {

void write_fec(codec::Writer& w, const TlvFec& f) {
    for (const std::string& s : f.fecs) w.put("fec", s);
}

TlvFec read_fec(const codec::Reader& r) {
    TlvFec f;
    f.fecs = r.get_all("fec");
    return f;
}

void write_lsp_id(codec::Writer& w, std::string_view prefix, const LspIdentifier& id) {
    w.put(std::format("{}router_name", prefix), id.router_name);
    w.put_int(std::format("{}lsp_id", prefix), id.lsp_id);
    w.put(std::format("{}lsp_name", prefix), id.lsp_name);
    w.put_int(std::format("{}lsp_objid", prefix), static_cast<std::int64_t>(id.lsp_objid));
    w.put_int(std::format("{}next_hop", prefix), id.next_hop_addr.value());
}

LspIdentifier read_lsp_id(const codec::Reader& r, std::string_view prefix) {
    LspIdentifier id;
    id.router_name = r.get(std::format("{}router_name", prefix)).value_or("");
    id.lsp_id = static_cast<std::int32_t>(r.get_int(std::format("{}lsp_id", prefix)));
    id.lsp_name = r.get(std::format("{}lsp_name", prefix)).value_or("");
    id.lsp_objid = static_cast<process::ObjId>(r.get_int(std::format("{}lsp_objid", prefix),
                                                         static_cast<std::int64_t>(process::kInvalidObjId)));
    id.next_hop_addr = netaddr::Ipv4Address{static_cast<std::uint32_t>(r.get_int(std::format("{}next_hop", prefix)))};
    return id;
}

void write_er(codec::Writer& w, const TlvEr& er) {
    w.put_int("er_priority", er.priority);
    w.put_int("er_count", static_cast<std::int64_t>(er.routes.size()));
    for (std::size_t i = 0; i < er.routes.size(); ++i) {
        const TlvErHop& h = er.routes[i];
        w.open("er", i);
        w.put_int("L", h.L);
        w.put("hop_address", h.hop_address);
        w.put_int("hop_ip", h.hop_ip_address.value());
        w.put("link_name", h.link_name);
        w.close();
    }
}

TlvEr read_er(const codec::Reader& r) {
    TlvEr er;
    er.priority = static_cast<std::int32_t>(r.get_int("er_priority"));
    const auto n = static_cast<std::size_t>(r.get_int("er_count"));
    for (std::size_t i = 0; i < n; ++i) {
        TlvErHop h;
        h.L = static_cast<std::int32_t>(r.get_int(codec::Reader::element("er", i, "L")));
        h.hop_address = r.get(codec::Reader::element("er", i, "hop_address")).value_or("");
        h.hop_ip_address =
            netaddr::Ipv4Address{static_cast<std::uint32_t>(r.get_int(codec::Reader::element("er", i, "hop_ip")))};
        h.link_name = r.get(codec::Reader::element("er", i, "link_name")).value_or("");
        er.routes.push_back(std::move(h));
    }
    return er;
}

}  // namespace

bool ldp_pdu_set(packet::Packet& pk, const LdpPdu& pdu, LdpMessageType type, bool cr_ldp) {
    codec::Writer mand;
    if (pdu.hello) {
        mand.put_dbl("hold_time", pdu.hello->hello_hold_time);
        mand.put_int("T", pdu.hello->T);
        mand.put_int("R", pdu.hello->R);
    }
    if (pdu.init) {
        mand.put_int("protocol_version", pdu.init->protocol_version);
        mand.put_int("keep_alive_time", pdu.init->keep_alive_time);
        mand.put_int("A", pdu.init->A);
        mand.put_int("D", pdu.init->D);
        mand.put_int("PVlim", pdu.init->PVlim);
        mand.put_int("Max_PDU_Length", pdu.init->Max_PDU_Length);
    }
    if (pdu.status) {
        mand.put_int("U", pdu.status->U);
        mand.put_int("F", pdu.status->F);
        mand.put_int("Error_Bit", pdu.status->Error_Bit);
        mand.put_int("Forward_Bit", pdu.status->Forward_Bit);
        mand.put_int("Status_Data", static_cast<std::int32_t>(pdu.status->Status_Data));
        mand.put_int("Message_Id", pdu.status->Message_Id);
        mand.put_int("Message_Type", pdu.status->Message_Type);
    }
    if (pdu.fec) write_fec(mand, *pdu.fec);
    if (pdu.label) mand.put_int("label", *pdu.label);
    if (pdu.lsp_id) write_lsp_id(mand, "", *pdu.lsp_id);

    codec::Writer opt;
    if (pdu.er) write_er(opt, *pdu.er);
    if (pdu.opt_lsp_id) write_lsp_id(opt, "opt_", *pdu.opt_lsp_id);
    if (pdu.released_label) opt.put_int("released_label", *pdu.released_label);

    if (!pk.set_string(ldp_field::mandatory, mand.str())) return false;
    if (!pk.set_string(ldp_field::optional, opt.str())) return false;

    const bool with_lsp_id =
        pdu.status.has_value() && status_code_is_forwarded(pdu.status->Status_Data) && pdu.opt_lsp_id.has_value();
    const PduSizes s = pdu_sizes(type, cr_ldp, with_lsp_id);
    // The declared sizes are constants, independent of how many FECs or ER hops the TLVs hold.
    pk.set_abstract_size(s.total_bits());
    return true;
}

LdpPdu ldp_pdu_get(const packet::Packet& pk) {
    LdpPdu pdu;
    const codec::Reader mand(pk.get_string(ldp_field::mandatory).value_or(std::string{}));
    const codec::Reader opt(pk.get_string(ldp_field::optional).value_or(std::string{}));

    if (mand.get("hold_time")) {
        TlvHelloMand h;
        h.hello_hold_time = mand.get_dbl("hold_time");
        h.T = static_cast<std::int32_t>(mand.get_int("T"));
        h.R = static_cast<std::int32_t>(mand.get_int("R"));
        pdu.hello = h;
    }
    if (mand.get("keep_alive_time")) {
        TlvInitMand i;
        i.protocol_version = static_cast<std::int32_t>(mand.get_int("protocol_version"));
        i.keep_alive_time = static_cast<std::uint32_t>(mand.get_int("keep_alive_time"));
        i.A = static_cast<std::int32_t>(mand.get_int("A"));
        i.D = static_cast<std::int32_t>(mand.get_int("D"));
        i.PVlim = static_cast<std::int32_t>(mand.get_int("PVlim"));
        i.Max_PDU_Length = static_cast<std::int32_t>(mand.get_int("Max_PDU_Length"));
        pdu.init = i;
    }
    if (mand.get("Status_Data")) {
        TlvStatus s;
        s.U = static_cast<std::int32_t>(mand.get_int("U"));
        s.F = static_cast<std::int32_t>(mand.get_int("F"));
        s.Error_Bit = static_cast<std::int32_t>(mand.get_int("Error_Bit"));
        s.Forward_Bit = static_cast<std::int32_t>(mand.get_int("Forward_Bit"));
        s.Status_Data = static_cast<StatusCode>(mand.get_int("Status_Data"));
        s.Message_Id = static_cast<std::int32_t>(mand.get_int("Message_Id"));
        s.Message_Type = static_cast<std::int32_t>(mand.get_int("Message_Type"));
        pdu.status = s;
    }
    if (!mand.get_all("fec").empty()) pdu.fec = read_fec(mand);
    if (mand.get("label")) pdu.label = static_cast<std::int32_t>(mand.get_int("label"));
    if (mand.get("router_name")) pdu.lsp_id = read_lsp_id(mand, "");
    if (opt.get("er_count")) pdu.er = read_er(opt);
    if (opt.get("opt_router_name")) pdu.opt_lsp_id = read_lsp_id(opt, "opt_");
    if (opt.get("released_label")) pdu.released_label = static_cast<std::int32_t>(opt.get_int("released_label"));
    return pdu;
}

std::optional<LdpMessageType> ldp_message_type(const packet::Packet& pk) {
    if (!pk.valid() || pk.format() == nullptr || pk.format()->name() != kLdpPduFormat) return std::nullopt;
    auto v = pk.get_uint(ldp_field::message_type_code);
    if (!v || *v == 0) return std::nullopt;
    return static_cast<LdpMessageType>(static_cast<std::int32_t>(*v));
}

std::int32_t ldp_type_get(const packet::Packet& pk) {
    auto v = pk.get_int(ldp_field::ldp_type);
    return v ? static_cast<std::int32_t>(*v) : 0;
}

bool ldp_packet_is_cr_ldp(const packet::Packet& pk) { return ldp_type_get(pk) == MPLSC_LDP_TYPE_CR_LDP; }

std::optional<LdpIdentifier> ldp_identifier_get(const packet::Packet& pk) {
    auto name = pk.get_string(ldp_field::ldp_identifier_name);
    if (!name) return std::nullopt;
    LdpIdentifier id;
    id.router_name = *name;
    if (auto v = pk.get_uint(ldp_field::ldp_identifier)) id.label_space_id = static_cast<std::int32_t>(*v);
    return id;
}

SessionRole session_role_determine(std::string_view peer_name, std::string_view my_name) {
    // If the peer's name sorts strictly after ours we are passive; the tie gives Active for both,
    // which cannot occur with unique node names.
    return peer_name.compare(my_name) > 0 ? SessionRole::LDP_Session_Passive : SessionRole::LDP_Session_Active;
}

std::string AdjacencyTable::node_and_iface_key(std::string_view node, std::int32_t iface) {
    return std::format("{}-{}", node, iface);
}

std::size_t AdjacencyTable::add(HelloAdjacency adj) {
    const std::size_t index = adjacencies_.size();
    const LdpIdentifier rid = adj.remote_ldp_identifier;
    const std::int32_t iface = adj.iface_index;
    const std::string link = adj.link_name;
    adjacencies_.push_back(std::move(adj));
    index_[AdjKey{LdpSearchType::MplsC_LDP_Search_By_LDP_ID, rid.key()}] = index;
    by_iface_[iface] = index;
    index_[AdjKey{LdpSearchType::MplsC_LDP_Search_By_Link_Name, link}] = index;
    index_[AdjKey{LdpSearchType::MplsC_LDP_Search_By_Address, rid.router_name}] = index;
    index_[AdjKey{LdpSearchType::MplsC_LDP_Search_By_Node_And_Iface,
                  node_and_iface_key(rid.router_name, iface)}] = index;
    return index;
}

HelloAdjacency* AdjacencyTable::find(LdpSearchType type, std::string_view key) {
    if (type == LdpSearchType::MplsC_LDP_Search_By_Iface) {
        std::int32_t iface = 0;
        const char* first = key.data();
        const char* last = key.data() + key.size();
        if (std::from_chars(first, last, iface).ec != std::errc{}) return nullptr;
        return find_by_iface(iface);
    }
    auto it = index_.find(AdjKeyLess::View{type, key});
    if (it == index_.end()) return nullptr;
    return &adjacencies_[it->second];
}

HelloAdjacency* AdjacencyTable::find_by_ldp_id(const LdpIdentifier& id) {
    return find(LdpSearchType::MplsC_LDP_Search_By_LDP_ID, id.key());
}

HelloAdjacency* AdjacencyTable::find_by_iface(std::int32_t iface) {
    auto it = by_iface_.find(iface);
    if (it == by_iface_.end()) return nullptr;
    return &adjacencies_[it->second];
}

HelloAdjacency* AdjacencyTable::find_by_node_and_iface(std::string_view node, std::int32_t iface) {
    return find(LdpSearchType::MplsC_LDP_Search_By_Node_And_Iface, node_and_iface_key(node, iface));
}

HelloAdjacency* AdjacencyTable::at(std::size_t index) {
    if (index >= adjacencies_.size()) return nullptr;
    return &adjacencies_[index];
}

std::vector<std::string> AdjacencyTable::keys() const {
    std::vector<std::string> out;
    out.reserve(index_.size() + by_iface_.size());
    for (const auto& [key, index] : index_) {
        (void)index;
        out.push_back(key.key);
    }
    for (const auto& [iface, index] : by_iface_) {
        (void)index;
        out.push_back(std::format("{}", iface));
    }
    std::sort(out.begin(), out.end());  // one deterministic order whichever map holds a key
    return out;
}

std::size_t AdjacencyTable::key_count() const { return index_.size() + by_iface_.size(); }

void clamp_session_config(SessionConfig& c) {
    // Only an exact zero is corrected here.
    if (c.hold_time == 0.0) c.hold_time = -1.0;
    if (c.keepalive_interval == 0.0) c.keepalive_interval = -1.0;
}

void clamp_discovery_config(DiscoveryConfig& c) {
    // Anything non-positive is corrected here: note the asymmetry with the session values.
    if (c.link_hello_hold_time <= 0) c.link_hello_hold_time = 1000000.0;
    if (c.link_hello_interval <= 0) c.link_hello_interval = 20.0;
}

double hello_hold_time_resolve(double local_hold_time, double advertised_hold_time) {
    return std::min(local_hold_time, advertised_hold_time);
}

}  // namespace netlab::mpls
