#include <format>
#include <map>
#include <string>
#include <optional>

#include "netlab/ip/processes.hpp"

namespace netlab::ip {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

// The higher-layer protocol registry of spec 7.1: name -> protocol number.
const std::map<std::string, std::int32_t, std::less<>>& protocol_table() {
    static const std::map<std::string, std::int32_t, std::less<>> t = {
        {"icmp", proto::icmp},     {"icmpv6", proto::icmpv6}, {"igmp", proto::igmp},
        {"ip_in_ip", proto::ip_in_ip}, {"tcp", proto::tcp},   {"igrp", proto::igrp},
        {"udp", proto::udp},       {"ipv6", proto::ipv6},     {"rsvp", proto::rsvp},
        {"gre", proto::gre},       {"eigrp", proto::eigrp},   {"ospf", proto::ospf},
        {"pim", proto::pim},       {"isis", proto::isis},
    };
    return t;
}

std::optional<std::string> protocol_of(ObjId node, ObjId module) {
    auto handles = oms::oms_pr_process_discover(node, "", {});
    if (!handles) return std::nullopt;
    for (const ProHandle& h : *handles) {
        if (h.module != module) continue;
        auto v = oms::oms_pr_attr_get(h, "protocol");
        if (!v) continue;
        if (const auto* s = std::get_if<std::string>(&*v)) return *s;
    }
    return std::nullopt;
}

bool node_is_gateway(ObjId node) {
    auto handles = oms::oms_pr_process_discover(node, "ip", {{"protocol", AttrValue{std::string("ip")}}});
    if (!handles || handles->empty()) return false;
    return oms::oms_pr_attr_get(handles->front(), "gateway node").has_value();
}

}  // namespace

std::int32_t IpEncap::protocol_number(std::string_view name) {
    const auto& t = protocol_table();
    auto it = t.find(name);
    if (it != t.end()) return it->second;
    return proto::unspecified;
}

const FsmDef& IpEncap::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelEncap);
        d.initial = "INIT";
        d.states = {
            {"INIT", false, "init", "", "registers in the process registry as \"ip_encap\""},
            {"STRM_DEMUX", true, "demux", "", "discovers every neighbour protocol and its stream pair"},
            {"WAIT", false, "", "", "idle"},
            {"ENCAP", true, "encap", "", "builds the IP datagram from a transport PDU and its ICI"},
            {"DECAP", true, "decap", "", "strips the datagram and delivers the payload upward"},
        };
        d.transitions = {
            {"INIT", "STRM_DEMUX", "default", "", "tr_init"},
            {"STRM_DEMUX", "DECAP", "FROM_NETWORK", "", "tr_demux_decap"},
            {"STRM_DEMUX", "ENCAP", "", "", "tr_demux_encap"},
            {"WAIT", "ENCAP", "FROM_TRANSPORT", "", "tr_encap"},
            {"WAIT", "DECAP", "", "", "tr_decap"},
            {"ENCAP", "WAIT", "default", "", "tr_encap_done"},
            {"DECAP", "WAIT", "default", "", "tr_decap_done"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::vector<Neighbour> neighbours_",
                        "std::int32_t instrm_from_network_, outstrm_to_network_",
                        "bool gateway_, discovered_"};
        d.intrpts.begsim = true;
        d.doc = "Protocol multiplexer between IP and the transports and routing protocols.";
        return d;
    }();
    return def;
}

void IpEncap::bind(Binder& b) {
    b.exec("init", &IpEncap::init_enter);
    b.exec("demux", &IpEncap::demux_enter);
    b.exec("encap", &IpEncap::encap_enter);
    b.exec("decap", &IpEncap::decap_enter);
    b.cond("FROM_NETWORK", &IpEncap::from_network);
    b.cond("FROM_TRANSPORT", &IpEncap::from_transport);
}

void IpEncap::init_enter() {
    const ObjId module = op_id_self().value_or(kInvalidObjId);
    const ObjId node = op_id_parent(module).value_or(kInvalidObjId);
    (void)oms::oms_pr_process_register(node, module, self(), "ip_encap");
    (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{std::string("ip_encap")});
}

void IpEncap::demux_enter() {
    if (discovered_) return;
    discovered_ = true;
    const ObjId module = op_id_self().value_or(kInvalidObjId);
    const ObjId node = op_id_parent(module).value_or(kInvalidObjId);
    gateway_ = node_is_gateway(node);

    auto note = [this](std::int32_t protocol, std::string name, std::int32_t in_strm, std::int32_t out_strm) {
        for (Neighbour& n : neighbours_) {
            if (n.name == name) {
                if (in_strm != kPortNumInvalid) n.in_strm = in_strm;
                if (out_strm != kPortNumInvalid) n.out_strm = out_strm;
                return;
            }
        }
        neighbours_.push_back(Neighbour{protocol, std::move(name), in_strm, out_strm});
    };

    const int in_count = op_topo_assoc_count(module, OPC_TOPO_ASSOC_IN, OPC_OBJTYPE_STRM).value_or(0);
    for (int k = 0; k < in_count; ++k) {
        auto strm = op_topo_assoc(module, OPC_TOPO_ASSOC_IN, OPC_OBJTYPE_STRM, k);
        if (!strm) continue;
        auto far = op_topo_connect(*strm, module);
        auto index = op_ima_obj_attr_get_int32(*strm, "dest stream");
        if (!far || !index) continue;
        auto name = protocol_of(node, *far);
        if (!name) continue;
        if (*name == "ip") {
            instrm_from_network_ = *index;
            continue;
        }
        note(protocol_number(*name), *name, *index, kPortNumInvalid);
    }
    const int out_count = op_topo_assoc_count(module, OPC_TOPO_ASSOC_OUT, OPC_OBJTYPE_STRM).value_or(0);
    for (int k = 0; k < out_count; ++k) {
        auto strm = op_topo_assoc(module, OPC_TOPO_ASSOC_OUT, OPC_OBJTYPE_STRM, k);
        if (!strm) continue;
        auto far = op_topo_connect(*strm, module);
        auto index = op_ima_obj_attr_get_int32(*strm, "src stream");
        if (!far || !index) continue;
        auto name = protocol_of(node, *far);
        if (!name) continue;
        if (*name == "ip") {
            outstrm_to_network_ = *index;
            continue;
        }
        note(protocol_number(*name), *name, kPortNumInvalid, *index);
    }
    if (neighbours_.empty() && instrm_from_network_ == kPortNumInvalid) {
        (void)op_sim_error(OPC_SIM_ERROR_ABORT, "ip_encap found no neighbour process", "");
    }
}

bool IpEncap::from_network() const {
    const int strm = op_intrpt_strm().value_or(-1);
    return strm == instrm_from_network_;
}

bool IpEncap::from_transport() const { return !from_network(); }

const IpEncap::Neighbour* IpEncap::by_in_stream(std::int32_t strm) const {
    for (const Neighbour& n : neighbours_) {
        if (n.in_strm == strm) return &n;
    }
    return nullptr;
}

const IpEncap::Neighbour* IpEncap::by_protocol(std::int32_t protocol) const {
    for (const Neighbour& n : neighbours_) {
        if (n.protocol == protocol) return &n;
    }
    return nullptr;
}

void IpEncap::encap_enter() {
    const int strm = op_intrpt_strm().value_or(-1);
    if (strm < 0) return;
    auto pdu = op_pk_get(strm);
    if (!pdu) return;
    const Neighbour* n = by_in_stream(static_cast<std::int32_t>(strm));
    if (n == nullptr || n->protocol == proto::unspecified) {
        (void)op_sim_error(OPC_SIM_ERROR_ABORT,
                           std::format("ip_encap received a PDU on stream {} with no registered protocol", strm), "");
        (void)op_pk_destroy(*pdu);
        return;
    }
    const packet::Ici* ici = op_intrpt_ici().value_or(nullptr);
    if (ici == nullptr) {
        (void)op_sim_error(OPC_SIM_ERROR_ABORT, "ip_encap received a PDU without an encapsulation ICI", "");
        (void)op_pk_destroy(*pdu);
        return;
    }
    std::uint64_t data_len = pdu->size_bits() / 8;  // integer division; up to 7 bits unmodelled

    Dgram d;
    d.protocol = n->protocol;
    // An address field of the request comes either as the int32 of `ip_encap_req_v4` or as the
    // canonical text of `inet_encap_req`, which is the form the transport layer fills for a
    // protocol that may carry either address family (sim/docs/spec-udp-apps.md 4.7). Both are
    // accepted here, so the transport does not have to know which form IP wants.
    const auto address_of = [ici](std::string_view field) -> std::optional<netaddr::Ipv4Address> {
        if (auto v = ici->get_int(field)) {
            const auto raw = static_cast<std::int32_t>(*v);
            // -16843010 (254.254.254.254) is the "unspecified, let IP choose" default.
            if (raw == -16843010) return std::nullopt;
            return netaddr::Ipv4Address{static_cast<std::uint32_t>(*v)};
        }
        if (auto v = ici->get_string(field)) {
            if (v->empty()) return std::nullopt;
            if (auto a = netaddr::Ipv4Address::parse(*v)) return *a;
        }
        return std::nullopt;
    };
    if (auto a = address_of("dest_addr")) d.dest = *a;
    if (auto a = address_of("src_addr")) d.src = *a;
    if (auto v = ici->get_int("Type of Service")) d.tos = static_cast<std::uint32_t>(*v);
    if (auto v = ici->get_int("connection_class")) d.connection_class = static_cast<std::uint32_t>(*v);
    if (auto v = ici->get_int("TTL")) {
        const auto ttl = static_cast<std::int32_t>(*v);
        // Only a real TTL or the "unset" sentinel are accepted. -1 means "let IP choose 32", so
        // any other out-of-range value must not sneak in: it would otherwise be read as unset at
        // the next hop and the datagram would be given a fresh 32 hops (or circulate for ever).
        if (ttl == kTtlUnset || (ttl >= 0 && ttl <= 255)) {
            d.ttl = ttl;
        } else {
            (void)op_sim_error(OPC_SIM_ERROR_WARNING,
                               std::format("ip_encap: TTL {} is out of range; the datagram is sent "
                                           "with the default", ttl),
                               "");
            d.ttl = kTtlUnset;
        }
    }
    if (auto v = ici->get_int("ECN")) d.ect = *v != 0;
    if (auto v = ici->get_int("DF")) d.df = *v != 0;
    std::int32_t out_intf = kIfaceInvalid;
    if (auto v = ici->get_int("out_intf_index")) out_intf = static_cast<std::int32_t>(*v);
    // A protocol that multicasts to the link-local control block names the outgoing interface in
    // `multicast_major_port` instead of in `out_intf_index` (that is what the attribute is for),
    // so the two are equivalent here: both mean "leave by this interface, do not look the
    // destination up".
    if (out_intf == kIfaceInvalid && is_link_local_multicast(d.dest)) {
        if (auto v = ici->get_int("multicast_major_port")) {
            const auto port = static_cast<std::int32_t>(*v);
            if (port >= 0) out_intf = port;
        }
    }

    if (n->protocol == proto::isis) {
        // IS-IS PDUs do not carry an IP header, so 20 bytes come off the length.
        data_len = data_len > kIpv4HeaderBytes ? data_len - kIpv4HeaderBytes : 0;
        if (auto req = op_ici_create(fmt_name::rte_req_v4)) {
            (void)op_ici_attr_set_int32(*req, "out_intf_index", out_intf);
            (void)op_ici_install(std::move(*req));
        }
    } else if (out_intf != kIfaceInvalid) {
        if (auto req = op_ici_create(fmt_name::rte_req_v4)) {
            (void)op_ici_attr_set_int32(*req, "out_intf_index", out_intf);
            (void)op_ici_install(std::move(*req));
        }
    } else {
        (void)op_ici_install(std::nullopt);
    }

    auto dgram = op_pk_create_fmt(fmt_name::dgram_v4);
    if (!dgram) {
        (void)op_pk_destroy(*pdu);
        return;
    }
    d.orig_len = static_cast<std::uint32_t>(data_len);
    d.frag_len = d.orig_len;
    d.original_size = kIpv4HeaderBits + pdu->size_bits();
    (void)dgram_set(*dgram, d);
    dgram->set_abstract_size(dgram_own_bits(d));
    dgram->encapsulate(std::move(*pdu));
    (void)op_pk_send(std::move(*dgram), outstrm_to_network_);
    (void)op_ici_install(std::nullopt);
}

void IpEncap::decap_enter() {
    auto dgram = op_pk_get(instrm_from_network_);
    if (!dgram) return;
    auto maybe = dgram_get(*dgram);
    if (!maybe) {
        (void)op_pk_destroy(*dgram);
        return;
    }
    const Dgram d = *maybe;
    const Neighbour* n = by_protocol(d.protocol);
    if (n == nullptr || n->out_strm == kPortNumInvalid) {
        // Unknown protocol: destroyed with a trace message and no statistic (spec 7.3 rule 2).
        (void)op_sim_message(std::format("ip_encap destroyed a datagram for unknown protocol {}", d.protocol));
        (void)op_pk_destroy(*dgram);
        return;
    }
    if (!gateway_ && proto::is_routing_protocol(d.protocol)) {
        (void)op_pk_destroy(*dgram);
        return;
    }
    // The indication ICI: IP filled the receiving-interface values in (see deviation 20.27).
    auto ind = op_ici_create(fmt_name::encap_ind_v4);
    if (ind) {
        if (const packet::Ici* carried = dgram->ici(); carried != nullptr) {
            for (const char* field :
                 {"interface_received", "major_port_received", "minor_port_received", "incoming_intf_index",
                  "iface_mtu"}) {
                if (auto v = carried->get_int(field)) (void)op_ici_attr_set_int64(*ind, field, *v);
            }
            for (const char* field : {"iface_load", "iface_speed", "iface_reliability"}) {
                if (auto v = carried->get_double(field)) (void)op_ici_attr_set_dbl(*ind, field, *v);
            }
        }
        (void)op_ici_attr_set_int64(*ind, "src_addr", static_cast<std::int64_t>(d.src.value()));
        (void)op_ici_attr_set_int64(*ind, "dest_addr", static_cast<std::int64_t>(d.dest.value()));
        (void)op_ici_attr_set_int32(*ind, "Type of Service", static_cast<std::int32_t>(d.tos));
        (void)op_ici_attr_set_int32(*ind, "congestion_experienced", d.ce ? 1 : 0);
    }
    auto payload = dgram->decapsulate();
    (void)op_pk_destroy(*dgram);
    if (!payload) return;
    if (ind) (void)op_ici_install(std::move(*ind));
    (void)op_pk_send(std::move(*payload), n->out_strm);
    (void)op_ici_install(std::nullopt);
}

// ---- registration ------------------------------------------------------------------------------

void register_models(Network& net) {
    register_formats(net.formats());
    fwd::register_segment_format(net.formats());
    (void)net.models().add<IpDispatch>(std::string(kModelDispatch));
    (void)net.models().add<IpRteCentralCpu>(std::string(kModelCentralCpu));
    (void)net.models().add<IpOutputIface>(std::string(kModelOutputIface));
    (void)net.models().add<IpIcmp>(std::string(kModelIcmp));
    (void)net.models().add<IpEncap>(std::string(kModelEncap));
}

KpStatus post_iface_event(Network& net, ObjId ip_module, std::int32_t iface, bool fail, SimTime at) {
    return net.post_remote(ip_module, at, iface_event_code(iface, fail));
}

}  // namespace netlab::ip
