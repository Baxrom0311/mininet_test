#include <map>
#include <string>
#include <utility>

#include "netlab/udp/formats.hpp"
#include "netlab/udp/tpal.hpp"
#include "topo_util.hpp"

namespace netlab::udp {

using namespace process::kp;
using process::IntrptType;
using process::ObjType;

namespace {
std::int64_t ici_int(const packet::Ici& ici, std::string_view f, std::int64_t fallback = 0) {
    auto v = op_ici_attr_get_int64(ici, f);
    return v ? *v : fallback;
}
std::string ici_str(const packet::Ici& ici, std::string_view f) {
    auto v = op_ici_attr_get_str(ici, f);
    return v ? *v : std::string{};
}
// The interface process model that drives a transport, as the reference's protocol table maps it.
std::string intf_model_for(std::string_view protocol) {
    if (protocol == kProtocolUdp) return std::string(kTpalIntfUdpModel);
    return {};  // tcp, aal, x25, fr, ncp, ddp, fc_trans: not part of this module
}
// Log sites of this process (see netlab/udp/log_limit.hpp).
enum : int {
    kLogServUnattached = 1,
    kLogRandomHost,
    kLogTransUnattached,
    kLogNoServer,
    kLogNoService,
    kLogForeignApp,
    kLogNoTransport,
    kLogUnknownIci,
};
}  // namespace

const FsmDef& TpalRoot::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = kTpalModel;
        d.initial = "init";
        d.states = {
            {"init", false, "init", "init_exit",
             "read the TPAL address; discover the attached applications and transports and create "
             "one interface child per transport"},
            {"wait", false, "", "wait_exit", "classify the ICI format and the interrupt code"},
            {"reg", true, "reg", "", "add one service to the simulation-wide registry"},
            {"open", true, "open", "", "resolve the destination and hand the OPEN to the transport"},
            {"req", true, "req", "", "hand a CLOSE / ABORT / data request to the session's transport"},
            {"xport", true, "xport", "", "hand data arriving from a transport to its interface child"},
            {"error_trap", true, "error_trap", "",
             "a request that named no attached transport, or an unknown ICI: find the transport by "
             "the interrupt's source or by the ICI's Protocol field"},
        };
        d.transitions = {
            {"init", "wait", "default", "", "tr_1"},
            {"wait", "xport", "XPORT", "", "tr_18"},
            {"wait", "reg", "SERV_REG", "", "tr_19"},
            {"wait", "open", "OPEN", "", "tr_21"},
            {"wait", "req", "REQ", "", "tr_25"},
            {"wait", "error_trap", "ERROR_TRAP", "", "tr_23"},
            {"reg", "wait", "default", "", "tr_20"},
            {"open", "wait", "default", "", "tr_22"},
            // Declaration order is evaluation order: a request with no usable transport goes to
            // error_trap, everything else back to wait.
            {"req", "error_trap", "NO_TRANS", "", "tr_60"},
            {"req", "wait", "default", "", "tr_26"},
            {"xport", "wait", "default", "", "tr_17"},
            {"error_trap", "wait", "default", "", "tr_24"},
        };
        d.attributes = {
            {"Address", process::AttrValue{std::string(kTpalAutoAssigned)}, "",
             "TPAL address of this node; Auto Assigned = the node name",
             {}},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::string tpal_addr_",
                        "std::vector<AppRec> apps_",
                        "std::vector<TransRec> transports_",
                        "OpenArg cur_open_",
                        "ObjId own_mod_, own_node_, own_subnet_, xport_source_",
                        "TpalIpMode ip_mode_",
                        "IciFmt ici_fmt_",
                        "bool req_no_trans_",
                        "std::optional<packet::Ici> ici_",
                        "process::ProcessorModule::LogHandle log_",
                        "LogLimiter log_lim_"};
        d.intrpts.begsim = true;
        d.doc = "Transport adaptation layer root: service registry, name resolution, OPEN dispatch.";
        return d;
    }();
    return def;
}

void TpalRoot::bind(Binder& b) {
    b.exec("init", &TpalRoot::init_enter);
    b.exec("init_exit", &TpalRoot::init_exit);
    b.exec("wait_exit", &TpalRoot::wait_exit);
    b.exec("reg", &TpalRoot::reg_enter);
    b.exec("open", &TpalRoot::open_enter);
    b.exec("req", &TpalRoot::req_enter);
    b.exec("xport", &TpalRoot::xport_enter);
    b.exec("error_trap", &TpalRoot::error_trap_enter);
    b.cond("XPORT", &TpalRoot::cond_xport);
    b.cond("SERV_REG", &TpalRoot::cond_serv_reg);
    b.cond("OPEN", &TpalRoot::cond_open);
    b.cond("ERROR_TRAP", &TpalRoot::cond_error);
    b.cond("REQ", &TpalRoot::cond_req);
    b.cond("NO_TRANS", &TpalRoot::cond_no_trans);
}

const TpalRoot::TransRec* TpalRoot::transport(std::string_view protocol) const {
    for (const TransRec& t : transports_)
        if (t.name == protocol) return &t;
    return nullptr;
}
const TpalRoot::AppRec* TpalRoot::app(ObjId module) const {
    for (const AppRec& a : apps_)
        if (a.objid == module) return &a;
    return nullptr;
}

void TpalRoot::log_write(int site, std::string text) {
    if (auto line = log_lim_.wrap(site, std::move(text))) (void)op_prg_log_entry_write(log_, *line);
}

void TpalRoot::init_enter() {
    own_mod_ = op_id_self().value_or(process::kInvalidObjId);
    own_node_ = op_topo_parent(own_mod_).value_or(process::kInvalidObjId);
    // The subnet of the node is what "local" means for a random-local open; in a flat network
    // every node shares the one top-level object, so every server counts as local there.
    own_subnet_ = op_topo_parent(own_node_).value_or(process::kInvalidObjId);
    log_ = op_prg_log_handle_create(0, "TPAL", "Session").value_or(process::ProcessorModule::LogHandle{});

    tpal_addr_ = op_ima_obj_attr_get_str(own_mod_, "Address").value_or(std::string(kTpalAutoAssigned));
    if (tpal_addr_.empty() || tpal_addr_ == kTpalAutoAssigned) {
        // The node's hierarchical name, so that two nodes of the same name in different subnets
        // get different TPAL addresses.
        tpal_addr_ = op_kp_network()->hname(own_node_);
    }

    // Publish the TPAL so that the applications of the node can find their own transport layer.
    (void)op_pro_registry_register(kTpalModel);
    if (auto self = op_pro_self()) {
        (void)op_pro_registry_attr_set(*self, "protocol", process::AttrValue{std::string("tpal")});
        (void)op_pro_registry_attr_set(*self, "node objid", process::AttrValue{static_cast<std::int64_t>(own_node_)});
        (void)op_pro_registry_attr_set(*self, "module objid", process::AttrValue{static_cast<std::int64_t>(own_mod_)});
        (void)op_pro_registry_attr_set(*self, "Server Address", process::AttrValue{tpal_addr_});
    }
    // Discovery happens on a self interrupt at the same time, so that every neighbour's own
    // init has registered by then.
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
}

void TpalRoot::init_exit() {
    // The `protocol` each process of this node published, by module. A neighbour that published
    // one is a transport; a neighbour that did not is an application. This is the only registry
    // scan the TPAL layer of a node makes: the interface children are handed what they need.
    std::map<ObjId, std::string> protocol_of;
    std::string primary_address;
    if (auto handles = process::oms::oms_pr_process_discover(own_node_, "", {})) {
        for (const auto& h : *handles) {
            auto entry = op_kp_network()->registry().entry(h);
            if (!entry) continue;
            auto it = entry->attrs.find("protocol");
            if (it == entry->attrs.end()) continue;
            const auto* s = std::get_if<std::string>(&it->second);
            if (s == nullptr) continue;
            protocol_of.emplace(entry->module, *s);
            // The IP layer of the node publishes the node's primary address; the interface
            // children need it and must not scan the registry again for it.
            if (*s == kProtocolIpEncap) {
                if (auto v = entry->attrs.find("primary address"); v != entry->attrs.end())
                    if (const auto* a = std::get_if<std::string>(&v->second)) primary_address = *a;
            }
        }
    }
    if (primary_address.empty()) {
        // No IP module yet: a node may state its address directly (sim/docs/spec-udp-apps.md 5.8.5).
        primary_address = op_ima_obj_attr_get_str(own_node_, "Primary IP Address").value_or(std::string{});
    }
    ip_mode_ = TpalIpMode::Unknown;
    if (auto a = InetAddress::parse(primary_address); a && a->valid())
        ip_mode_ = a->is_v4() ? TpalIpMode::V4Only : TpalIpMode::V6Only;

    const int outs = op_topo_assoc_count(own_mod_, process::TopoAssoc::Out, ObjType::Stream).value_or(0);
    for (int i = 0; i < outs; ++i) {
        auto stream = op_topo_assoc(own_mod_, process::TopoAssoc::Out, ObjType::Stream, i);
        if (!stream) continue;
        const ObjId peer = op_topo_connect(*stream, own_mod_).value_or(process::kInvalidObjId);
        if (peer == process::kInvalidObjId) continue;
        const auto streams = detail::neighbour_streams(own_mod_, peer);

        std::string protocol;
        if (auto it = protocol_of.find(peer); it != protocol_of.end()) protocol = it->second;

        if (protocol.empty()) {
            apps_.push_back(AppRec{peer, streams.out_index});
            continue;
        }
        if (transport(protocol) != nullptr) {
            (void)op_sim_end("TPAL cannot start:",
                             "two streams of this tpal module reach the same transport protocol.");
            return;
        }
        const std::string model = intf_model_for(protocol);
        if (model.empty()) continue;  // a transport this build does not implement
        TransRec rec;
        rec.name = protocol;
        rec.stream_idx = streams.out_index;
        rec.mod_objid = peer;
        rec.init.tpal_addr = tpal_addr_;
        rec.init.primary_address = primary_address;
        rec.init.trans_mod = peer;
        rec.init.out_strm = streams.out_index;
        rec.init.in_strm = streams.in_index;
        transports_.push_back(std::move(rec));
    }
    // Create the interface children after the loop, so that transports_ no longer moves.
    for (TransRec& t : transports_) {
        auto h = op_pro_create(intf_model_for(t.name), nullptr);
        if (!h) {
            (void)op_sim_end("TPAL cannot start:", "the transport interface process could not be created.");
            return;
        }
        t.intf = *h;
        // Invoking the child lets it run its own init with everything the parent already knows.
        (void)op_pro_invoke(t.intf, &t.init);
    }
}

void TpalRoot::wait_exit() {
    intrpt_code_ = 0;
    req_no_trans_ = false;
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t != IntrptType::Stream) intrpt_code_ = op_intrpt_code().value_or(0);
    xport_source_ = process::kInvalidObjId;
    if (t == IntrptType::Stream) {
        const ObjId src = op_intrpt_source().value_or(process::kInvalidObjId);
        for (const TransRec& tr : transports_)
            if (tr.mod_objid == src) xport_source_ = src;
    }
    ici_.reset();
    ici_fmt_ = IciFmt::Unknown;
    if (auto p = op_intrpt_ici(); p && *p) {
        ici_ = **p;
        const std::string fmt = op_ici_format(*ici_).value_or(std::string{});
        if (fmt == formats::tpal_req_name) ici_fmt_ = IciFmt::Req;
        else if (fmt == formats::tpal_serv_reg_name) ici_fmt_ = IciFmt::ServReg;
    }
}

bool TpalRoot::cond_xport() const { return xport_source_ != process::kInvalidObjId; }
bool TpalRoot::cond_serv_reg() const { return ici_fmt_ == IciFmt::ServReg && intrpt_code_ == TPALC_CMD_SERV_REG; }
bool TpalRoot::cond_open() const { return ici_fmt_ == IciFmt::Req && intrpt_code_ == TPALC_CMD_OPEN; }
bool TpalRoot::cond_error() const { return ici_fmt_ == IciFmt::Unknown; }
bool TpalRoot::cond_req() const { return ici_fmt_ == IciFmt::Req && !cond_open(); }
bool TpalRoot::cond_no_trans() const { return req_no_trans_; }

void TpalRoot::reg_enter() {
    if (!ici_) return;
    TpalService s;
    s.host = tpal_addr_;
    s.protocol = ici_str(*ici_, "Protocol");
    s.service = ici_str(*ici_, "Service Name");
    s.port = static_cast<int>(ici_int(*ici_, "Port", TPALC_PORT_UNSPEC));
    s.popularity = op_ici_attr_get_dbl(*ici_, "Popularity").value_or(0.0);
    s.server_type = static_cast<int>(ici_int(*ici_, "Server Type", TPALC_SERVER_STANDALONE));
    s.tpal_module = own_mod_;
    s.node = own_node_;
    s.subnet = own_subnet_;
    s.ip_mode = ip_mode_;
    // aal5 / aal2 both register as the transport "aal"; the AAL type is carried separately.
    if (s.protocol == "aal5" || s.protocol == "aal2") s.protocol = "aal";

    if (transport(s.protocol) == nullptr) {
        log_write(kLogServUnattached, "service '" + s.service + "' names transport '" + s.protocol +
                                          "' which is not attached to this node; registration dropped");
        return;
    }
    tpal_globals(*op_kp_network()).add_service(std::move(s), op_sim_time().value_or(SimTime{}));
}

std::optional<std::string> TpalRoot::serv_select(const TransRec& trans, std::string_view host_class,
                                                 std::string_view service, int port) {
    // Collect the eligible services, then pick one with probability proportional to its weight.
    const auto all = tpal_globals(*op_kp_network()).services(op_sim_time().value_or(SimTime{}));
    std::vector<const TpalService*> eligible;
    double pop_total = 0;
    for (const TpalService& s : all) {
        // A server this node cannot address at all is not a candidate, and must not count
        // towards the weight total either.
        if (!tpal_ip_modes_are_compatible(ip_mode_, s.ip_mode)) continue;
        if (!service.empty()) {
            if (s.service != service || s.protocol != trans.name) continue;
        } else {
            if (s.port != port || s.protocol != trans.name) continue;
        }
        // A stand-alone node never serves itself.
        if (s.server_type == TPALC_SERVER_STANDALONE && s.host == tpal_addr_) continue;
        // "Local" is the same subnet, not the same node.
        const bool is_local = s.subnet == own_subnet_;
        if (host_class == TpalC_Host_Random || (host_class == TpalC_Host_Random_Local && is_local) ||
            (host_class == TpalC_Host_Random_Remote && !is_local)) {
            eligible.push_back(&s);
            pop_total += s.popularity;
        }
    }
    if (eligible.empty()) return std::nullopt;
    const double pick = op_dist_uniform(pop_total).value_or(0.0);
    double running = 0;
    for (const TpalService* s : eligible) {
        running += s->popularity;
        if (pick < running) return s->host;
    }
    return eligible.back()->host;
}

void TpalRoot::open_enter() {
    auto live = op_intrpt_ici_mut();
    if (!live || !*live) return;
    packet::Ici& req = **live;

    const std::string protocol = ici_str(req, "Protocol");
    if (protocol.empty()) {
        (void)op_sim_end("TPAL cannot process an OPEN request:", "the request ICI names no transport protocol.");
        return;
    }
    std::string host_spec = ici_str(req, "Remote Address");
    const std::string serv_name = ici_str(req, "Service");
    int port = static_cast<int>(ici_int(req, "Remote Port", TPALC_PORT_UNSPEC));
    const int flags = static_cast<int>(ici_int(req, "flags", 0));

    if (host_spec.empty()) {
        // No destination was named at all: fall back to a popularity-weighted random server.
        // (TpalC_Host_Unspec is *not* this case - it is a host name of its own, which a passive
        // open uses to say "no destination yet".)
        host_spec = TpalC_Host_Random;
        log_write(kLogRandomHost, "no remote host set for service '" + serv_name +
                                      "'; the destination is now a random host");
    }

    std::string tmp_protocol = protocol;
    int aal_type = 5;
    if (protocol == "aal5" || protocol == "aal2") {
        tmp_protocol = "aal";
        aal_type = protocol == "aal5" ? 5 : 2;
    }
    (void)op_ici_attr_set_int64(req, "AAL Type", aal_type);

    const TransRec* trans = transport(tmp_protocol);
    if (trans == nullptr) {
        log_write(kLogTransUnattached, "transport '" + tmp_protocol +
                                           "' is not attached to this node; OPEN for service '" + serv_name +
                                           "' dropped");
        return;
    }

    std::optional<std::string> host_name;
    if (host_spec == TpalC_Host_Random || host_spec == TpalC_Host_Random_Local ||
        host_spec == TpalC_Host_Random_Remote) {
        host_name = serv_select(*trans, host_spec, serv_name, port);
        if (host_name) (void)op_ici_attr_set_str(req, "Remote Address", *host_name);
    } else {
        host_name = host_spec;
    }

    if (!host_name) {
        log_write(kLogNoServer, "no registered server matches service '" + serv_name + "' over '" + trans->name +
                                    "'; OPEN dropped");
        return;
    }

    bool port_found = false;
    bool invoke_transport = true;
    if (name_is_ip_mcast_addr(*host_name)) {
        port_found = true;  // a multicast group needs no service record
    } else if (!serv_name.empty() && (flags & TPALC_OPT_ACTIVE) != 0) {
        if (*host_name == TPALC_BROADCAST_ADDRESS || *host_name == TPALC_MPLS_BROADCAST_ADDRESS) {
            port_found = true;
        } else {
            for (const TpalService& s : tpal_globals(*op_kp_network()).services(op_sim_time().value_or(SimTime{}))) {
                if (s.host != *host_name || s.protocol != trans->name) continue;
                if (!s.service.empty() && s.service == serv_name) {
                    // A server that registered a real port is only accepted when the request
                    // asks for that very port: a service may be offered on several ports (a
                    // custom application spawns passive clients on further ports), so the
                    // request decides which one it wants. Only a registration with an
                    // unspecified port lets the registry choose the port. This is the reference
                    // rule; sim/docs/spec-udp-apps.md 5.1 states it.
                    if (s.port != TPALC_PORT_UNSPEC) {
                        if (port == s.port) {
                            (void)op_ici_attr_set_int64(req, "Remote Port", s.port);
                            port_found = true;
                            break;
                        }
                    } else {
                        port = s.port;
                        (void)op_ici_attr_set_int64(req, "Remote Port", port);
                        port_found = true;
                        break;
                    }
                } else if (s.port == port) {
                    port_found = true;
                    break;
                }
            }
        }
        if (!port_found) {
            log_write(kLogNoService, "host '" + *host_name + "' does not offer service '" + serv_name + "' on port " +
                                         std::to_string(port) + " over '" + trans->name + "'");
            invoke_transport = false;
        }
    }

    if (!((port_found || port != TPALC_PORT_UNSPEC || (flags & TPALC_OPT_PASSIVE) != 0) && invoke_transport)) return;

    const ObjId source = op_intrpt_source().value_or(process::kInvalidObjId);
    const AppRec* a = app(source);
    if (a == nullptr) {
        log_write(kLogForeignApp, "OPEN request from a module that is not an attached application");
        return;
    }
    cur_open_.app = *a;
    cur_open_.protocol = trans->name;
    (void)op_pro_invoke(trans->intf, &cur_open_);
}

void TpalRoot::req_enter() {
    if (!ici_) return;
    // A data, CLOSE or ABORT request names its transport through the session handle, and
    // (for fidelity with the reference ICI) also through the `Transport ID` the OPEN wrote back.
    const auto session = static_cast<SessionId>(ici_int(*ici_, "Session ID", 0));
    ObjId trans_mod = session_transport(session);
    if (trans_mod == process::kInvalidObjId || session == kNoSession) {
        const auto tid = ici_int(*ici_, "Transport ID", 0);
        trans_mod = tid > 0 ? static_cast<ObjId>(tid - 1) : process::kInvalidObjId;
    }
    const TransRec* trans = nullptr;
    for (const TransRec& t : transports_)
        if (t.mod_objid == trans_mod) trans = &t;
    if (trans == nullptr) {
        // The request carries no usable transport: the error_trap state takes it from here and
        // identifies the transport by the interrupt's source or by the ICI's Protocol field.
        // Leaving it here would strand a data request's packet in the input stream, where the
        // next send would pick it up instead of its own.
        req_no_trans_ = true;
        return;
    }
    cur_open_.app = AppRec{};
    cur_open_.protocol = trans->name;
    (void)op_pro_invoke(trans->intf, nullptr);
}

void TpalRoot::xport_enter() {
    // Data arriving from a transport module belongs to that transport's interface child.
    for (const TransRec& t : transports_) {
        if (t.mod_objid != xport_source_) continue;
        cur_open_.app = AppRec{};
        cur_open_.protocol = t.name;
        (void)op_pro_invoke(t.intf, nullptr);
        return;
    }
}

bool TpalRoot::forward_to_transport_by_source_or_protocol() {
    // First the interrupt's source: an indication coming from a transport module belongs to that
    // transport's interface child.
    const ObjId source = op_intrpt_source().value_or(process::kInvalidObjId);
    for (const TransRec& t : transports_) {
        if (t.mod_objid != source) continue;
        cur_open_.app = AppRec{};
        cur_open_.protocol = t.name;
        (void)op_pro_invoke(t.intf, nullptr);
        return true;
    }
    // Then the ICI's protocol name: a request from an application names its transport there.
    if (ici_) {
        const std::string protocol = ici_str(*ici_, "Protocol");
        if (!protocol.empty()) {
            for (const TransRec& t : transports_) {
                if (t.name != protocol) continue;
                cur_open_.app = AppRec{};
                cur_open_.protocol = t.name;
                (void)op_pro_invoke(t.intf, nullptr);
                return true;
            }
        }
    }
    return false;
}

void TpalRoot::error_trap_enter() {
    if (forward_to_transport_by_source_or_protocol()) return;
    if (req_no_trans_) {
        log_write(kLogNoTransport, "request carries no usable transport id and names no attached transport; dropped");
    } else {
        log_write(kLogUnknownIci, "interrupt with an unknown ICI format received by TPAL");
    }
    // A stream interrupt whose packet nobody will take would stay at the head of the input
    // stream and be handed to the *next* send on this module, so it is destroyed here.
    if (op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Stream) {
        if (auto pk = op_pk_get(op_intrpt_strm().value_or(-1))) (void)op_pk_destroy(*pk);
    }
}

}  // namespace netlab::udp
