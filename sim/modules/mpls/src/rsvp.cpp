#include "netlab/mpls/rsvp.hpp"

#include <format>

#include "netlab/mpls/codec.hpp"

namespace netlab::mpls::rsvp {

std::string_view to_string(MessageType t) {
    switch (t) {
        case MessageType::RsvpC_Path: return "Path";
        case MessageType::RsvpC_Resv: return "Resv";
        case MessageType::RsvpC_Path_Error: return "PathErr";
        case MessageType::RsvpC_Resv_Error: return "ResvErr";
        case MessageType::RsvpC_Path_Tear: return "PathTear";
        case MessageType::RsvpC_Resv_Tear: return "ResvTear";
        case MessageType::RsvpC_Resv_Conf: return "ResvConf";
        case MessageType::RsvpC_Set_LSP: return "Set_LSP";
        case MessageType::RsvpC_Message_Type_Undef: return "undefined";
    }
    return "?";
}

std::uint64_t msg_size_bytes(MessageType type, const MessageFields& f) {
    // Path and PathTear return early: nothing is added to them.
    if (type == MessageType::RsvpC_Path) return RSVP_MSG_PATH_SIZE;
    if (type == MessageType::RsvpC_Path_Tear) return RSVP_MSG_PATH_TEAR_SIZE;

    std::uint64_t total = 0;
    const auto scope = [&f] {
        // The scope-object size *replaces* total rather than adding to it, which is harmless
        // only because total is 0 at that point (spec 14.4).
        return RSVP_MSG_OBJECT_HEADER_SIZE + RSVP_MSG_SCOPE_ADDR_SIZE * f.scope_list.size();
    };
    switch (type) {
        case MessageType::RsvpC_Resv:
            if (!f.scope_list.empty()) total = scope();
            if (f.nd_to_confirm_valid) total += RSVP_MSG_RESV_CONFIRM_OBJ_SIZE;
            total += RSVP_MSG_RESV_FIXED_PART_SIZE;
            break;
        case MessageType::RsvpC_Resv_Error:
            if (!f.scope_list.empty()) total = scope();
            total += RSVP_MSG_RESV_ERR_FIXED_PART_SIZE;
            break;
        case MessageType::RsvpC_Resv_Tear:
            if (!f.scope_list.empty()) total = scope();
            total += RSVP_MSG_RESV_TEAR_FIXED_PART_SIZE;
            break;
        case MessageType::RsvpC_Resv_Conf:
            total = RSVP_MSG_RESV_CONF_FIXED_PART_SIZE;
            break;
        default:
            break;
    }
    for (const SenderDescr& d : f.sender_descrs) {
        total += RSVP_MSG_TSPEC_SIZE + RSVP_MSG_SENDER_TEMPLATE_SIZE * d.senders.size();
    }
    return total;
}

void register_formats(packet::FormatRegistry& reg) {
    using packet::FieldDef;
    packet::FormatDef d;
    d.name = std::string(kRsvpFormat);
    // The format declares two structure fields, both overridden per message when the packet is
    // built. Ours carry the encoded contents; the sizes come from `msg_packet_create`.
    d.fields = {
        FieldDef::string(std::string(field::header)),
        FieldDef::string(std::string(field::fields)),
        FieldDef::int_("message type", 32),
        FieldDef::uint_("message length", 32),
    };
    (void)reg.add(d);
}

namespace {

void write_lsp_id(codec::Writer& w, std::string_view prefix, const LspIdentifier& id) {
    w.put(std::format("{}lsp_name", prefix), id.lsp_name);
    w.put_int(std::format("{}lsp_objid", prefix), static_cast<std::int64_t>(id.lsp_objid));
}

std::optional<LspIdentifier> read_lsp_id(const codec::Reader& r, std::string_view prefix) {
    auto name = r.get(std::format("{}lsp_name", prefix));
    if (!name) return std::nullopt;
    LspIdentifier id;
    id.lsp_name = *name;
    id.lsp_objid = static_cast<process::ObjId>(
        r.get_int(std::format("{}lsp_objid", prefix), static_cast<std::int64_t>(process::kInvalidObjId)));
    return id;
}

void write_hops(codec::Writer& w, std::string_view key, const std::vector<RouteHop>& hops) {
    w.put_int(std::format("{}_count", key), static_cast<std::int64_t>(hops.size()));
    for (std::size_t i = 0; i < hops.size(); ++i) {
        w.open(key, i);
        w.put_int("L", hops[i].L);
        w.put_int("type", hops[i].type);
        w.put_int("addr", hops[i].hop_address.value());
        w.put("node", hops[i].node_name);
        w.put_int("label", hops[i].incoming_label);
        w.put_int("frr", static_cast<std::int64_t>(hops[i].frr_flags));
        w.close();
    }
}

std::vector<RouteHop> read_hops(const codec::Reader& r, std::string_view key) {
    std::vector<RouteHop> out;
    const auto n = static_cast<std::size_t>(r.get_int(std::format("{}_count", key)));
    for (std::size_t i = 0; i < n; ++i) {
        RouteHop h;
        h.L = static_cast<std::int32_t>(r.get_int(codec::Reader::element(key, i, "L")));
        h.type = static_cast<std::int32_t>(r.get_int(codec::Reader::element(key, i, "type"), 1));
        h.hop_address =
            netaddr::Ipv4Address{static_cast<std::uint32_t>(r.get_int(codec::Reader::element(key, i, "addr")))};
        h.node_name = r.get(codec::Reader::element(key, i, "node")).value_or("");
        h.incoming_label = static_cast<std::uint32_t>(r.get_int(codec::Reader::element(key, i, "label")));
        h.frr_flags = static_cast<unsigned>(r.get_int(codec::Reader::element(key, i, "frr")));
        out.push_back(std::move(h));
    }
    return out;
}

std::string encode_fields(const MessageFields& f) {
    codec::Writer w;
    if (f.session) {
        w.put_int("session_dest", f.session->dest_address.value());
        w.put_int("session_port", f.session->dest_port);
        w.put_int("session_proto", f.session->protocol_id);
        w.put_int("session_frr", static_cast<std::int64_t>(f.session->fast_reroute_flags));
        if (f.session->lsp_id) write_lsp_id(w, "session_", *f.session->lsp_id);
    }
    w.put_int("hop", f.hop.value());
    w.put_dbl("time_values", f.time_values);
    if (f.explicit_route) write_hops(w, "ero", f.explicit_route->hops);
    if (f.label_request) {
        w.put_int("lr_type", f.label_request->type);
        w.put_int("lr_proto", f.label_request->layer_3_protocol_id);
    }
    if (f.error_spec) {
        w.put_int("err_node", f.error_spec->node_address.value());
        w.put_int("err_code", static_cast<std::int32_t>(f.error_spec->error_code));
        w.put_int("err_in_place", f.error_spec->in_place_flag ? 1 : 0);
    }
    w.put_int("scope_count", static_cast<std::int64_t>(f.scope_list.size()));
    for (std::size_t i = 0; i < f.scope_list.size(); ++i) {
        w.open("scope", i);
        w.put_int("addr", f.scope_list[i].value());
        w.close();
    }
    w.put_int("style", static_cast<std::int32_t>(f.style));
    if (f.nd_to_confirm_valid) w.put_int("nd_to_confirm", f.nd_to_confirm.value());
    w.put_int("sd_count", static_cast<std::int64_t>(f.sender_descrs.size()));
    for (std::size_t i = 0; i < f.sender_descrs.size(); ++i) {
        const SenderDescr& d = f.sender_descrs[i];
        w.open("sd", i);
        if (d.traff_spec) {
            w.put_dbl("rate", d.traff_spec->bucket_rate);
            w.put_dbl("size", d.traff_spec->bucket_size);
            w.put_dbl("delay", d.traff_spec->delay);
            w.put_int("label", d.traff_spec->lsp_label);
        }
        w.put_int("sender_count", static_cast<std::int64_t>(d.senders.size()));
        for (std::size_t j = 0; j < d.senders.size(); ++j) {
            w.put_int(std::format("sender.{}.addr", j), d.senders[j].sender_addr.value());
            w.put_int(std::format("sender.{}.port", j), d.senders[j].sender_port);
            if (d.senders[j].lsp_id) {
                w.put(std::format("sender.{}.lsp_name", j), d.senders[j].lsp_id->lsp_name);
                w.put_int(std::format("sender.{}.lsp_objid", j),
                          static_cast<std::int64_t>(d.senders[j].lsp_id->lsp_objid));
            }
        }
        w.close();
        if (d.record_route) write_hops(w, std::format("rro{}", i), d.record_route->hops);
    }
    w.put_int("downstream_nd", static_cast<std::int64_t>(f.downstream_nd_objid));
    w.put_int("sender_nd", static_cast<std::int64_t>(f.sender_nd_objid));
    w.put_int("tunnel_type", static_cast<std::int32_t>(f.msg_tunnel_type));
    for (const std::string& s : f.route_data) w.put("route_data", s);
    return w.str();
}

MessageFields decode_fields(std::string_view encoded) {
    const codec::Reader r(encoded);
    MessageFields f;
    if (r.get("session_dest")) {
        Session s;
        s.dest_address = netaddr::Ipv4Address{static_cast<std::uint32_t>(r.get_int("session_dest"))};
        s.dest_port = static_cast<std::int32_t>(r.get_int("session_port"));
        s.protocol_id = static_cast<std::int32_t>(r.get_int("session_proto"));
        s.fast_reroute_flags = static_cast<unsigned>(r.get_int("session_frr"));
        s.lsp_id = read_lsp_id(r, "session_");
        f.session = s;
    }
    f.hop = netaddr::Ipv4Address{static_cast<std::uint32_t>(r.get_int("hop"))};
    f.time_values = r.get_dbl("time_values");
    if (r.get("ero_count")) {
        ExplicitRoute e;
        e.hops = read_hops(r, "ero");
        f.explicit_route = e;
    }
    if (r.get("lr_type")) {
        LabelRequest lr;
        lr.type = static_cast<std::int32_t>(r.get_int("lr_type"));
        lr.layer_3_protocol_id = static_cast<std::int32_t>(r.get_int("lr_proto"));
        f.label_request = lr;
    }
    if (r.get("err_code")) {
        ErrorSpec e;
        e.node_address = netaddr::Ipv4Address{static_cast<std::uint32_t>(r.get_int("err_node"))};
        e.error_code = static_cast<ErrorCode>(r.get_int("err_code"));
        e.in_place_flag = r.get_int("err_in_place") != 0;
        f.error_spec = e;
    }
    const auto scopes = static_cast<std::size_t>(r.get_int("scope_count"));
    for (std::size_t i = 0; i < scopes; ++i) {
        f.scope_list.emplace_back(static_cast<std::uint32_t>(r.get_int(codec::Reader::element("scope", i, "addr"))));
    }
    f.style = static_cast<Style>(r.get_int("style"));
    if (r.get("nd_to_confirm")) {
        f.nd_to_confirm = netaddr::Ipv4Address{static_cast<std::uint32_t>(r.get_int("nd_to_confirm"))};
        f.nd_to_confirm_valid = true;
    }
    const auto descrs = static_cast<std::size_t>(r.get_int("sd_count"));
    for (std::size_t i = 0; i < descrs; ++i) {
        SenderDescr d;
        if (r.get(codec::Reader::element("sd", i, "rate"))) {
            Tspec t;
            t.bucket_rate = r.get_dbl(codec::Reader::element("sd", i, "rate"));
            t.bucket_size = r.get_dbl(codec::Reader::element("sd", i, "size"));
            t.delay = r.get_dbl(codec::Reader::element("sd", i, "delay"));
            t.lsp_label = static_cast<std::uint32_t>(r.get_int(codec::Reader::element("sd", i, "label")));
            d.traff_spec = t;
        }
        const auto senders =
            static_cast<std::size_t>(r.get_int(codec::Reader::element("sd", i, "sender_count")));
        for (std::size_t j = 0; j < senders; ++j) {
            Sender s;
            s.sender_addr = netaddr::Ipv4Address{static_cast<std::uint32_t>(
                r.get_int(codec::Reader::element("sd", i, std::format("sender.{}.addr", j))))};
            s.sender_port = static_cast<std::int32_t>(
                r.get_int(codec::Reader::element("sd", i, std::format("sender.{}.port", j))));
            if (auto n = r.get(codec::Reader::element("sd", i, std::format("sender.{}.lsp_name", j)))) {
                LspIdentifier id;
                id.lsp_name = *n;
                id.lsp_objid = static_cast<process::ObjId>(
                    r.get_int(codec::Reader::element("sd", i, std::format("sender.{}.lsp_objid", j)),
                              static_cast<std::int64_t>(process::kInvalidObjId)));
                s.lsp_id = id;
            }
            d.senders.push_back(std::move(s));
        }
        const std::string rro_key = std::format("rro{}", i);
        if (r.get(std::format("{}_count", rro_key))) {
            RecordRoute rr;
            rr.hops = read_hops(r, rro_key);
            d.record_route = rr;
        }
        f.sender_descrs.push_back(std::move(d));
    }
    f.downstream_nd_objid = static_cast<process::ObjId>(
        r.get_int("downstream_nd", static_cast<std::int64_t>(process::kInvalidObjId)));
    f.sender_nd_objid =
        static_cast<process::ObjId>(r.get_int("sender_nd", static_cast<std::int64_t>(process::kInvalidObjId)));
    f.msg_tunnel_type = static_cast<TunnelType>(r.get_int("tunnel_type"));
    f.route_data = r.get_all("route_data");
    return f;
}

}  // namespace

bool fields_set(packet::Packet& pk, MessageType type, const MessageFields& f) {
    // `msg_size_bytes` is the whole message INCLUDING the header, which is what goes in the
    // header's own length field and what the packet's size is set from. Adding the header on top
    // of it made every Path, Resv, PathTear, ResvErr, ResvTear and ResvConf eight bytes too big
    // and gave it a message length eight too high -- a 7 % inflation of every Path, and a
    // contradiction of this module's own spec, which fixes a Path at 112 bytes (spec 14.4).
    const std::uint64_t bytes = msg_size_bytes(type, f);
    if (!pk.set_string(field::fields, encode_fields(f))) return false;
    if (!pk.set_string(field::header, std::format("{}:{}", static_cast<std::int32_t>(type), bytes))) return false;
    (void)pk.set_int("message type", static_cast<std::int32_t>(type));
    (void)pk.set_uint("message length", bytes);
    pk.set_abstract_size(bytes * 8);
    return true;
}

packet::Packet msg_packet_create(packet::PacketIdGenerator& ids, SimTime now,
                                 const std::shared_ptr<const packet::Format>& fmt, MessageType type,
                                 const MessageFields& f) {
    packet::Packet pk = packet::Packet::create(ids, now, fmt);
    (void)fields_set(pk, type, f);
    return pk;
}

std::optional<MessageType> message_type(const packet::Packet& pk) {
    if (!pk.valid() || pk.format() == nullptr || pk.format()->name() != kRsvpFormat) return std::nullopt;
    auto v = pk.get_int("message type");
    if (!v) return std::nullopt;
    return static_cast<MessageType>(*v);
}

std::uint64_t message_length(const packet::Packet& pk) {
    auto v = pk.get_uint("message length");
    return v ? *v : 0;
}

MessageFields fields_get(const packet::Packet& pk) {
    return decode_fields(pk.get_string(field::fields).value_or(std::string{}));
}

void fast_reroute_flags_in_session_set(Session& session, std::int32_t node_frr_status, const PathAttrs& attrs) {
    // Both branches read the LSP's own scheme only when the session has an LSP identifier, but
    // test it unconditionally afterwards; our port initialises both to None / NA and says so
    // (spec 26 item 11).
    FrrProtectionScheme scheme = FrrProtectionScheme::RsvpC_Frr_Protection_Scheme_None;
    ManytooneScheme m2o = ManytooneScheme::RsvpC_Manytoone_Scheme_NA;

    if (node_frr_status == FRR_STATUS_ENABLED) {
        if (session.lsp_id.has_value()) {
            scheme = attrs.protection_scheme;
            m2o = (scheme == FrrProtectionScheme::RsvpC_Frr_Protection_Scheme_Manytoone)
                      ? attrs.manytoone_scheme
                      : ManytooneScheme::RsvpC_Manytoone_Scheme_NA;
        }
        // The flags are cleared first in this branch.
        session.fast_reroute_flags = RSVPC_INITIALIZE_FLAGS;
        session.fast_reroute_flags |= RSVPC_LOCAL_PROTECTION_DESIRED;
        session.fast_reroute_flags |= RSVPC_LABEL_RECORDING_DESIRED;
        // Always set alongside the other two, and the reference model says it is not used, so a
        // transit node must not read it as a real constraint.
        session.fast_reroute_flags |= RSVPC_BANDWIDTH_PROTECTION_DESIRED;
        if (m2o == ManytooneScheme::RsvpC_Manytoone_Scheme_Node) {
            session.fast_reroute_flags |= RSVPC_NODE_PROTECTION_DESIRED;
        }
        return;
    }
    if (node_frr_status == FRR_STATUS_PER_LSP_CONFIG) {
        if (session.lsp_id.has_value()) scheme = attrs.protection_scheme;
        // Only the many-to-one scheme turns protection on: an LSP configured for one-to-one gets
        // no flags at all, which is consistent with one-to-one being declared and unimplemented.
        if (scheme == FrrProtectionScheme::RsvpC_Frr_Protection_Scheme_Manytoone) {
            // NOTE: no clear first in this branch, so the flags accumulate.
            session.fast_reroute_flags |= RSVPC_LOCAL_PROTECTION_DESIRED;
            session.fast_reroute_flags |= RSVPC_LABEL_RECORDING_DESIRED;
            session.fast_reroute_flags |= RSVPC_BANDWIDTH_PROTECTION_DESIRED;
            m2o = attrs.manytoone_scheme;
            if (m2o == ManytooneScheme::RsvpC_Manytoone_Scheme_Node) {
                session.fast_reroute_flags |= RSVPC_NODE_PROTECTION_DESIRED;
            }
        }
        return;
    }
    // FRR_STATUS_DISABLED: nothing is set at all.
}

}  // namespace netlab::mpls::rsvp
