#include "netlab/apps/tpal.hpp"

#include <algorithm>
#include <cctype>

#include "netlab/apps/common.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::apps::tpal {
namespace kp = netlab::process::kp;
namespace oms = netlab::process::oms;
using process::AttrValue;
using process::FsmDef;
using process::IntrptType;
using process::KpError;
using process::KpResult;
using process::KpStatus;
using process::kp_fail;
using process::StateDef;
using process::TransitionDef;

void register_formats(packet::FormatRegistry& reg) {
    using packet::FieldDef;
    // The three TPAL ICIs are declared by this module and by `udp`, and the two declarations must
    // be identical: a format is found by name, so the module that registers second loses every
    // write to an attribute the registered definition does not have, and `set_*` returns an error
    // its call site discards. `netlab_format_agreement_tests` is the gate.
    //
    // Names, kinds and order are the reference's, read off tpal/tpal_req.ic.m, tpal/tpal_ind.ic.m
    // and tpal/tpal_serv_reg.ic.m. Integer attributes carry no declared width, as the reference's
    // own files declare none and a width on an ICI only adds a range check that can refuse a
    // legitimate value (sim/docs/validation.md section 24). A `structure` attribute is carried as
    // an opaque handle, never a pointer value (sim/CONTRACT.md); `Protocol`, `Service`,
    // `Remote Address` and `Service Name` are carried as text instead, which is this project's
    // choice and is the same on both sides.
    auto num = [](std::string n) { return FieldDef::int_(std::move(n), 0); };
    // The same, with the default the reference's ICI file declares. `udp` declares these three
    // formats too and must declare them identically, defaults included -- that is what
    // netlab_format_agreement_tests checks, and on 2026-12-18 it is what caught this module
    // registering them WITHOUT defaults. Whichever module registers a shared name first wins, so
    // an `apps`-first network handed every tpal_req an AAL Type of 0 instead of 5 and an
    // Application Type of 0 instead of -2 (finding K1, the same shape as the TCP one).
    auto numd = [](std::string n, std::int64_t d) { return FieldDef::int_(std::move(n), 0, d); };
    // A handle attribute, carrying the nil default the reference declares for every one of them in
    // these ICI files (`@OPC_NIL@` in tpal_req, `@0@` in tpal_ind). Without it the field reads as
    // unset and `op_ici_attr_get` fails on an attribute the reference answers (finding K2). Must
    // stay in step with `handle()` in sim/modules/udp/src/formats.cpp, which declares the same
    // formats; netlab_format_agreement_tests holds the two to it.
    auto handle = [](std::string n) { return FieldDef::int_(std::move(n), 64, 0); };
    if (!reg.find(kFmtReq)) {
        (void)reg.add({std::string(kFmtReq),
                       {handle("Transport ID"), handle("Session ID"), num("flags"),
                        handle("Application ID"), FieldDef::string("Remote Address", 0, std::string{}),
                        FieldDef::string("Service", 0, std::string{}), num("Remote Port"), num("Local Port"),
                        FieldDef::string("Protocol"), numd("Type of Service", 0), numd("Sess Type", 0),
                        numd("AAL Type", 5),
                        // The reference's thirteenth attribute, which this module left out until
                        // 2026-12-17. Only `udp` writes it, and only ever as nil.
                        handle("RSVP Parameters"), numd("Application Type", -2),
                        // `udp`'s own addition, not one of the reference's fourteen: the reference
                        // passes "tell me when the session is open" as a C argument of its
                        // open_process function. Declared here too so the two declarations agree.
                        // Its absence was not a lost field but a changed decision: `udp` writes 0
                        // for an application that asked not to be told, and the transport reads
                        // the attribute with a default of 1, so the write being refused turned a
                        // "no" into a "yes" (sim/docs/validation.md section 26).
                        numd("Want Indication", 1)}});
    }
    if (!reg.find(kFmtInd)) {
        (void)reg.add({std::string(kFmtInd),
                       {handle("Session ID"), handle("Application ID"), numd("flags", 0),
                        FieldDef::string("Remote Address", 0, std::string{}), numd("Remote Port", 0), numd("Sess Type", 0),
                        numd("Application Type", -1),
                        // Ours rather than the reference's: the invalid IPv4 address, so that an
                        // indication for a session that has not received a datagram yet reads as
                        // "no interface" instead of as 0.0.0.0.
                        numd("interface received", -16843010)}});
    }
    if (!reg.find(kFmtServReg)) {
        // `Protocol` is the file's FIRST attribute, not its last.
        (void)reg.add({std::string(kFmtServReg),
                       {FieldDef::string("Protocol"), FieldDef::string("Service Name", 0, std::string{}), numd("Port", 0),
                        FieldDef::real("Popularity", 0.0), // tpal/tpal_serv_reg.ic.m declares `Server Type@integer@@` -- no default,
                        // i.e. no value until written (finding K2). It reads as 0 either way
                        // today; not declaring one keeps the claim honest.
                        num("Server Type")}});
    }
    if (!reg.find(kFmtDdpCmd)) {
        // Our Direct Delivery command ICI, the analogue of `udp_command_inet` (spec 4.7): it
        // carries what the peer TPAL needs to match the datagram to a session.
        (void)reg.add({std::string(kFmtDdpCmd),
                       {FieldDef::string("src_addr"), FieldDef::int_("src_port", 32),
                        FieldDef::int_("dest_port", 32), FieldDef::int_("Type of Service", 32)}});
    }
}

namespace {

std::string upper(std::string_view s) {
    std::string o(s);
    for (char& c : o) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return o;
}

std::int64_t ici_int(const packet::Ici& i, std::string_view f, std::int64_t def = 0) {
    if (auto v = kp::op_ici_attr_get_int64(i, f)) return *v;
    return def;
}
std::string ici_str(const packet::Ici& i, std::string_view f) {
    if (auto v = kp::op_ici_attr_get_str(i, f)) return *v;
    return {};
}
double ici_dbl(const packet::Ici& i, std::string_view f, double def = 0) {
    if (auto v = kp::op_ici_attr_get_dbl(i, f)) return *v;
    return def;
}

// A "rate" statistic: the value followed by an extra 0.0 sample (spec 4.4 step 4).
void write_rate(const Stathandle& h, double v) {
    (void)kp::op_stat_write(h, v);
    (void)kp::op_stat_write(h, 0.0);
}

}  // namespace

// ---- the transport interface ------------------------------------------------------------------

TpalTransport::Arrival TpalTransport::read_arrival(const packet::Ici& ici) const {
    Arrival a;
    a.src_address = ici_str(ici, "src_addr");
    a.src_port = static_cast<std::int32_t>(ici_int(ici, "src_port", kPortUnspec));
    a.dest_port = static_cast<std::int32_t>(ici_int(ici, "dest_port", kPortUnspec));
    a.tos = static_cast<std::int32_t>(ici_int(ici, "Type of Service"));
    return a;
}

// ---- Direct Delivery --------------------------------------------------------------------------

bool DirectDelivery::open(TpalRoot& root, Session& s) {
    if (s.active && root.peer_stream(s.remote_address) < 0) {
        (void)kp::op_prg_odb_print_major("ddp open failed: no stream to " + s.remote_address);
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "tpal ddp: no direct delivery stream to peer",
                               s.remote_address);
        return false;
    }
    return true;  // no handshake: a direct-delivery session is established instantly
}

KpStatus DirectDelivery::send(TpalRoot& root, const Session& s, packet::Packet wrapper) {
    // Resolved once per session (see Session::peer_out_stream); the fallback covers a session
    // whose remote address was only learned from the ICI of this very send.
    const int strm = s.peer_out_stream >= 0 ? s.peer_out_stream : root.peer_stream(s.remote_address);
    if (strm < 0) {
        (void)kp::op_pk_destroy(wrapper);
        return kp_fail(KpError::InvalidStream);
    }
    auto ici = kp::op_ici_create(kFmtDdpCmd);
    if (!ici) return kp_fail(ici.error());
    (void)kp::op_ici_attr_set_str(*ici, "src_addr", root.address());
    (void)kp::op_ici_attr_set_int32(*ici, "src_port", s.local_port);
    (void)kp::op_ici_attr_set_int32(*ici, "dest_port", s.remote_port);
    (void)kp::op_ici_attr_set_int32(*ici, "Type of Service", s.tos);
    if (auto st = kp::op_ici_install(*ici); !st) return st;
    auto st = kp::op_pk_send(std::move(wrapper), strm);
    (void)kp::op_ici_install(std::nullopt);
    return st;
}

// ---- the FSM table ----------------------------------------------------------------------------

const FsmDef& tpal_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "tpal_v3";
        d.initial = "init";
        d.states = {
            StateDef{"init", true, "init", "", "read the TPAL address, discover neighbours"},
            StateDef{"wait", false, "", "wait", "classify the event"},
            StateDef{"reg", true, "reg", "", "register one service"},
            StateDef{"open", true, "open", "", "process an OPEN request"},
            StateDef{"data_snd", true, "data_snd", "", "application data -> transport"},
            StateDef{"data_rcv", true, "data_rcv", "", "transport data -> application"},
            StateDef{"req", true, "req", "", "CLOSE / ABORT request"},
            StateDef{"error_trap", true, "error_trap", "", "unknown request"},
        };
        d.transitions = {
            TransitionDef{"init", "wait", "default", "", "tr_init"},
            TransitionDef{"wait", "reg", "SERV_REG", "", "tr_reg"},
            TransitionDef{"wait", "open", "OPEN", "", "tr_open"},
            TransitionDef{"wait", "data_snd", "DATA_REQ", "", "tr_snd"},
            TransitionDef{"wait", "data_rcv", "DATA_IND", "", "tr_rcv"},
            TransitionDef{"wait", "req", "REQ", "", "tr_req"},
            TransitionDef{"wait", "error_trap", "ERROR", "", "tr_err"},
            TransitionDef{"wait", "wait", "default", "", "tr_idle"},
            TransitionDef{"reg", "wait", "default", "", "tr_reg_out"},
            TransitionDef{"open", "wait", "default", "", "tr_open_out"},
            TransitionDef{"data_snd", "wait", "default", "", "tr_snd_out"},
            TransitionDef{"data_rcv", "wait", "default", "", "tr_rcv_out"},
            TransitionDef{"req", "wait", "default", "", "tr_req_out"},
            TransitionDef{"error_trap", "wait", "default", "", "tr_err_out"},
        };
        d.attributes = {process::AttrDef{"Address", AttrValue{std::string("Auto Assigned")}, "", "TPAL address", {}}};
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"EnvPtr env_",
                        "std::string address_",
                        "Ev event_",
                        "std::map<std::int64_t, Session> sessions_",
                        "std::map<std::int32_t, int> port_use_",
                        "std::int64_t session_counter_",
                        "std::int32_t ephemeral_",
                        "std::vector<std::unique_ptr<TpalTransport>> transports_",
                        "std::map<ObjId, int> app_streams_",
                        "std::map<ObjId, int> peer_by_module_",
                        "std::vector<int> peer_in_streams_"};
        d.intrpts.begsim = true;
        d.doc = "Transport Protocol Adaptation Layer (spec 5)";
        return d;
    }();
    return def;
}

// ---- TpalRoot ---------------------------------------------------------------------------------

TpalRoot::TpalRoot(EnvPtr env) : env_(std::move(env)) { transports_.push_back(std::make_unique<DirectDelivery>()); }

void TpalRoot::bind(process::Binder& b) {
    b.exec("init", &TpalRoot::init_enter);
    b.exec("wait", &TpalRoot::wait_exit);
    b.exec("reg", &TpalRoot::reg_enter);
    b.exec("open", &TpalRoot::open_enter);
    b.exec("data_snd", &TpalRoot::data_send_enter);
    b.exec("data_rcv", &TpalRoot::data_receive_enter);
    b.exec("req", &TpalRoot::req_enter);
    b.exec("error_trap", &TpalRoot::error_trap_enter);
    b.cond("SERV_REG", &TpalRoot::is_serv_reg);
    b.cond("OPEN", &TpalRoot::is_open);
    b.cond("DATA_REQ", &TpalRoot::is_data_send);
    b.cond("DATA_IND", &TpalRoot::is_data_receive);
    b.cond("REQ", &TpalRoot::is_req);
    b.cond("ERROR", &TpalRoot::is_error);
}

// The real `tpal_v3` splits initialisation in two: the enter executive of the unforced `init`
// state reads the attributes and schedules a self interrupt, and the exit executive discovers
// the neighbours once the lower layers have configured their IP addresses (spec 5.1). Our
// `init` is forced and does both at once, for two reasons: nothing it reads depends on another
// module having run (the topology and the neighbours' process models are static), and our
// kernel orders simultaneous events by (time, priority, module, sequence) rather than by
// scheduling order, so a model may not wait for a second round of t = 0 self interrupts - it
// would be overtaken by a lower-numbered module. Every begsim interrupt is processed before any
// other event of t = 0 (begsim has the lowest priority value), so an application that calls
// TPAL from a t = 0 self interrupt always finds it initialised.
void TpalRoot::init_enter() {
    const ObjId me = kp::op_id_self().value_or(kInvalidObjId);
    const ObjId node = kp::op_id_parent(me).value_or(kInvalidObjId);
    address_ = kp::op_ima_obj_attr_get_str(me, "Address").value_or("Auto Assigned");
    if (address_ == "Auto Assigned" || address_.empty())
        address_ = kp::op_ima_obj_hname_get(node).value_or("node");
    // `load_configuration` has already derived the address map from the topology (spec 5.1):
    // writing it again during the run would be a registry write a concurrent partition could
    // read, so the write only happens when the scenario did not pre-load the configuration.
    if (!env_->configured()) env_->register_address(address_, node, me);
    (void)oms::oms_pr_process_register(node, me, self(), "tpal");

    auto* m = kp::op_kp_module();
    if (!m) return;
    // Walk our own output streams: a neighbour that is another `tpal` module is a Direct
    // Delivery peer, every other neighbour that does not register a `protocol` attribute is an
    // application (spec 5.1).
    // Whether a neighbour is another TPAL is read from its process model, not from the process
    // registry: at t = 0 the registration order of the nodes is an event-order detail, and the
    // classification must not depend on it.
    auto is_tpal = [](ObjId module) {
        auto mm = kp::op_kp_module_of(module);
        return mm && (*mm)->attrs().process_model == "tpal_v3";
    };
    const auto& outs = m->out_streams();
    for (std::size_t i = 0; i < outs.size(); ++i) {
        const ObjId dest = outs[i].dest_module;
        if (dest == kInvalidObjId) continue;
        const int index = static_cast<int>(i);
        if (is_tpal(dest)) {
            peer_by_module_[dest] = index;
        } else {
            app_streams_[dest] = index;
        }
    }
    const auto& ins = m->in_streams();
    for (std::size_t i = 0; i < ins.size(); ++i) {
        const ObjId src = ins[i].src_module;
        if (src != kInvalidObjId && is_tpal(src)) peer_in_streams_.push_back(static_cast<int>(i));
    }
    (void)stats_for(kProtoDdp);
}


int TpalRoot::peer_stream(std::string_view a) const {
    // The TPAL address is resolved through the address map every time, so the answer does not
    // depend on the order in which the nodes initialised.
    if (auto addr = env_->address(a)) {
        auto by_mod = peer_by_module_.find(addr->second);
        if (by_mod != peer_by_module_.end()) return by_mod->second;
    }
    return -1;
}

bool TpalRoot::implements(std::string_view protocol) const {
    for (const auto& t : transports_)
        if (t->protocol() == protocol) return true;
    return false;
}

TpalTransport* TpalRoot::transport(std::string_view protocol) {
    for (auto& t : transports_)
        if (t->protocol() == protocol) return t.get();
    return nullptr;
}

void TpalRoot::attach_transport(std::unique_ptr<TpalTransport> t) {
    if (!t || transport(t->protocol())) return;
    transports_.push_back(std::move(t));
}

std::int32_t TpalRoot::next_local_port() {
    // Spec 5.3: scan from the current ephemeral counter (post-increment, start 1024); a port is
    // usable if no OPEN session uses it.
    for (int i = 0; i < 65536; ++i) {
        const std::int32_t port = ephemeral_++;
        if (ephemeral_ > 65535) ephemeral_ = kEphemeralPortStart;
        if (port_use_.find(port) == port_use_.end()) return port;
    }
    return kPortUnspec;
}

std::int64_t TpalRoot::new_session_id() {
    const ObjId me = kp::op_id_self().value_or(0);
    if (++session_counter_ > kMaxSessionId) session_counter_ = 1;
    return (static_cast<std::int64_t>(me) << 32) | session_counter_;
}

Session* TpalRoot::session(std::int64_t id) {
    auto it = sessions_.find(id);
    return it == sessions_.end() ? nullptr : &it->second;
}

int TpalRoot::bind_peer_stream(Session& s) {
    s.peer_out_stream = s.remote_address.empty() ? -1 : peer_stream(s.remote_address);
    return s.peer_out_stream;
}

void TpalRoot::erase_session(std::int64_t id) {
    auto it = sessions_.find(id);
    if (it == sessions_.end()) return;
    auto pu = port_use_.find(it->second.local_port);
    if (pu != port_use_.end() && --pu->second <= 0) port_use_.erase(pu);
    sessions_.erase(it);
}

TpalRoot::SessionStats& TpalRoot::stats_for(std::string_view protocol) {
    auto it = stats_.find(protocol);
    if (it != stats_.end()) return it->second;
    const std::string g = upper(protocol);
    SessionStats s;
    s.sessions = kp::op_stat_reg(g + ".Number of Sessions over " + g, process::kStatIndexNone,
                                 process::StatScope::Local)
                     .value_or(Stathandle{});
    auto reg = [&](const std::string& n) {
        return kp::op_stat_reg(g + "." + n, process::kStatIndexNone, process::StatScope::Local)
            .value_or(Stathandle{});
    };
    s.send_pk = reg("Session Send Rate (packets)");
    s.send_by = reg("Session Send Rate (bytes)");
    s.send_pks = reg("Session Send Rate (packets/sec)");
    s.send_bys = reg("Session Send Rate (bytes/sec)");
    s.recv_pk = reg("Session Receive Rate (packets)");
    s.recv_by = reg("Session Receive Rate (bytes)");
    s.recv_pks = reg("Session Receive Rate (packets/sec)");
    s.recv_bys = reg("Session Receive Rate (bytes/sec)");
    s.delay = reg("Session Delay (sec)");
    return stats_.emplace(std::string(protocol), s).first->second;
}

void TpalRoot::stat_session_count(std::string_view protocol) {
    (void)kp::op_stat_write(stats_for(protocol).sessions, static_cast<double>(open_sessions_[std::string(protocol)]));
}

void TpalRoot::wait_exit() {
    event_ = Ev::None;
    ev_ici_.reset();
    ev_session_ = kSessionNil;
    ev_strm_ = -1;
    ev_transport_ = nullptr;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    const packet::Ici* ici = kp::op_intrpt_ici().value_or(nullptr);
    if (ici) ev_ici_ = *ici;
    if (type == IntrptType::Remote) {
        const int code = kp::op_intrpt_code().value_or(0);
        const std::string fmt = ici ? kp::op_ici_format(*ici).value_or(std::string{}) : std::string{};
        if (code == kCmdServReg && fmt == kFmtServReg) {
            event_ = Ev::ServReg;
        } else if (code == kCmdOpen && fmt == kFmtReq) {
            event_ = Ev::Open;
        } else if ((code == kCmdClose || code == kCmdAbort) && fmt == kFmtReq) {
            event_ = Ev::Req;
            ev_session_ = ici ? ici_int(*ici, "Session ID", kSessionNil) : kSessionNil;
        } else {
            event_ = Ev::Error;
        }
    } else if (type == IntrptType::Stream) {
        ev_strm_ = kp::op_intrpt_strm().value_or(-1);
        bool from_peer =
            std::find(peer_in_streams_.begin(), peer_in_streams_.end(), ev_strm_) != peer_in_streams_.end();
        // A transport whose peer module sits in this node (UDP, TCP) claims its own input
        // stream: without this the datagram coming back up from `udp` would be taken for an
        // application's send request.
        if (!from_peer) {
            if (auto* m = kp::op_kp_module()) {
                const auto& ins = m->in_streams();
                if (ev_strm_ >= 0 && static_cast<std::size_t>(ev_strm_) < ins.size()) {
                    const ObjId src = ins[static_cast<std::size_t>(ev_strm_)].src_module;
                    for (auto& t : transports_)
                        if (t->owns_input(src)) {
                            ev_transport_ = t.get();
                            from_peer = true;
                            break;
                        }
                }
            }
        }
        if (from_peer) {
            event_ = Ev::DataReceive;
        } else {
            event_ = Ev::DataSend;
            ev_session_ = ici ? ici_int(*ici, "Session ID", kSessionNil) : kSessionNil;
        }
    }
}

void TpalRoot::reg_enter() {
    if (!ev_ici_) return;
    ServiceRecord r;
    r.host = address_;
    r.protocol = ici_str(*ev_ici_, "Protocol");
    r.service = ici_str(*ev_ici_, "Service Name");
    r.port = static_cast<std::int32_t>(ici_int(*ev_ici_, "Port"));
    r.popularity = ici_dbl(*ev_ici_, "Popularity", kSelectionWeightDefault);
    r.server_type = static_cast<int>(ici_int(*ev_ici_, "Server Type"));
    r.tpal_module = kp::op_id_self().value_or(kInvalidObjId);
    r.node = kp::op_id_parent(r.tpal_module).value_or(kInvalidObjId);
    if (!transport(r.protocol)) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "tpal: service registered for an unattached transport",
                               r.protocol);
        return;
    }
    // Pre-loaded by `load_configuration` from the `Application: Supported Services` rows; see
    // the note in init_enter.
    if (env_->configured()) return;
    env_->register_service(std::move(r));
}

void TpalRoot::open_enter() {
    last_open_ = OpenResultData{};
    if (!ev_ici_) return;
    packet::Ici req = *ev_ici_;
    const std::int32_t flags = static_cast<std::int32_t>(ici_int(req, "flags"));
    const bool active = (flags & kFlagActive) != 0;
    const std::string protocol = ici_str(req, "Protocol");
    const std::string service = ici_str(req, "Service");
    std::string remote = ici_str(req, "Remote Address");
    std::int32_t remote_port = static_cast<std::int32_t>(ici_int(req, "Remote Port", kPortUnspec));
    std::int32_t local_port = static_cast<std::int32_t>(ici_int(req, "Local Port", kPortUnspec));

    TpalTransport* t = transport(protocol);
    if (!t) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "tpal: open for an unattached transport", protocol);
        return;
    }
    if (active) {
        if (remote.empty()) {
            // "random host": popularity-weighted selection among the registered servers.
            auto pick = serv_select(*env_, service, protocol);
            if (!pick) {
                // A recoverable error, not a warning: a failed OPEN silently kills the
                // application instance, so it must be visible in `Network::errors()`.
                (void)kp::op_sim_error(process::SimErrorKind::Recover, "tpal: no server for service", service);
                return;
            }
            remote = pick->host;
            remote_port = pick->port;
            (void)kp::op_prg_odb_print_minor("tpal: random host selected", remote);
        } else if (!service.empty()) {
            auto found = env_->find_service(remote, protocol, service);
            if (!found) {
                (void)kp::op_sim_error(process::SimErrorKind::Recover, "tpal: host not found for service",
                                       remote + "/" + service);
                return;  // Session ID stays NIL: the application destroys itself
            }
            if (remote_port == kPortUnspec || remote_port != found->port) remote_port = found->port;
        }
    }

    Session s;
    s.id = new_session_id();
    s.active = active;
    s.protocol = protocol;
    s.service = service;
    s.remote_address = active ? remote : std::string{};
    s.remote_port = active ? remote_port : kPortUnspec;
    s.local_port = local_port == kPortUnspec ? next_local_port() : local_port;
    s.tos = static_cast<std::int32_t>(ici_int(req, "Type of Service"));
    s.application_id = ici_int(req, "Application ID");
    s.application_type = static_cast<std::int32_t>(ici_int(req, "Application Type", -2));
    s.sess_type = static_cast<std::int32_t>(ici_int(req, "Sess Type"));
    s.app_module = kp::op_intrpt_source().value_or(kInvalidObjId);
    if (auto it = app_streams_.find(s.app_module); it != app_streams_.end()) s.app_out_stream = it->second;
    if (s.app_out_stream < 0) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "tpal: no stream back to the application", "");
        return;
    }
    if (!active) {
        // UDP and DDP never unbind a port: a second passive session on the same local port is
        // marked BOUND and shares the binding (spec 5.3).
        s.bound = std::any_of(sessions_.begin(), sessions_.end(), [&](const auto& kv) {
            return !kv.second.active && kv.second.local_port == s.local_port;
        });
    }
    s.open = true;
    if (!t->open(*this, s)) return;
    bind_peer_stream(s);
    const std::int64_t id = s.id;
    const std::int32_t port = s.local_port;
    auto [it, inserted] = sessions_.emplace(id, std::move(s));
    if (!inserted) return;
    ++port_use_[port];
    ++open_sessions_[protocol];
    stat_session_count(protocol);
    const Session& ns = it->second;
    last_open_ = OpenResultData{ns.id, ns.remote_address, ns.remote_port, ns.local_port};

    if (active) {
        // There is no handshake for DDP/UDP: the session is established instantly and the
        // application is told at the current simulation time (spec 5.3 step 6).
        notify_application(ns, kEvConfOpen);
    }
}

void TpalRoot::notify_application(const Session& s, int code, std::int32_t remote_port_override) {
    auto ind = kp::op_ici_create(kFmtInd);
    if (!ind) return;
    (void)kp::op_ici_attr_set_int64(*ind, "Session ID", s.id);
    (void)kp::op_ici_attr_set_int64(*ind, "Application ID", s.application_id);
    (void)kp::op_ici_attr_set_int32(*ind, "Sess Type", s.sess_type);
    (void)kp::op_ici_attr_set_int32(*ind, "Application Type", s.application_type);
    (void)kp::op_ici_attr_set_str(*ind, "Remote Address", s.remote_address);
    (void)kp::op_ici_attr_set_int32(*ind, "Remote Port",
                                    remote_port_override == -2 ? s.remote_port : remote_port_override);
    (void)kp::op_ici_install(*ind);
    (void)kp::op_intrpt_schedule_remote(kp::op_sim_time().value_or(SimTime{}), code, s.app_module);
    (void)kp::op_ici_install(std::nullopt);
}

KpStatus TpalRoot::deliver_to_application(Session& s, packet::Packet pk, std::int32_t src_port) {
    auto ind = kp::op_ici_create(kFmtInd);
    if (!ind) return kp_fail(ind.error());
    (void)kp::op_ici_attr_set_int64(*ind, "Session ID", s.id);
    (void)kp::op_ici_attr_set_int64(*ind, "Application ID", s.application_id);
    (void)kp::op_ici_attr_set_int32(*ind, "Sess Type", s.sess_type);
    (void)kp::op_ici_attr_set_int32(*ind, "Application Type", s.application_type);
    (void)kp::op_ici_attr_set_str(*ind, "Remote Address", s.remote_address);
    (void)kp::op_ici_attr_set_int32(*ind, "Remote Port", src_port);
    (void)kp::op_ici_attr_set_int32(*ind, "interface received", 0);
    if (auto st = kp::op_ici_install(*ind); !st) return st;
    auto st = kp::op_pk_send(std::move(pk), s.app_out_stream);
    (void)kp::op_ici_install(std::nullopt);
    return st;
}

void TpalRoot::data_send_enter() {
    auto pk = kp::op_pk_get(ev_strm_);
    if (!pk) return;
    Session* s = session(ev_session_);
    if (!s || !s->open) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "tpal: data for a closed session", "");
        (void)kp::op_pk_destroy(*pk);
        return;
    }
    if (s->remote_address.empty() && ev_ici_) {
        s->remote_address = ici_str(*ev_ici_, "Remote Address");
        s->remote_port = static_cast<std::int32_t>(ici_int(*ev_ici_, "Remote Port", kPortUnspec));
        bind_peer_stream(*s);
    }
    if (s->remote_address.empty()) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "tpal: session has no destination", "");
        (void)kp::op_pk_destroy(*pk);
        return;
    }
    const std::uint64_t bits = kp::op_pk_total_size_get(*pk).value_or(0);
    std::int32_t command = kCmdNone;
    if (auto fmt = kp::op_pk_format(*pk); fmt && *fmt == kFmtGna)
        if (auto c = kp::op_pk_nfd_get_int32(*pk, "command")) command = *c;

    SessionStats& st = stats_for(s->protocol);
    (void)kp::op_stat_write(st.send_pk, 1.0);
    (void)kp::op_stat_write(st.send_by, static_cast<double>(bits) / 8.0);
    write_rate(st.send_pks, 1.0);
    write_rate(st.send_bys, static_cast<double>(bits) / 8.0);
    ++s->sent_packets;

    // The application packet is wrapped in a new zero-size packet so that TPAL has its own
    // creation timestamp, which is what `Session Delay (sec)` measures (spec 5.4).
    auto wrapper = kp::op_pk_create(0);
    if (!wrapper) {
        (void)kp::op_pk_destroy(*pk);
        return;
    }
    if (auto e = kp::op_pk_encap(*wrapper, std::move(*pk)); !e) return;
    TpalTransport* t = transport(s->protocol);
    const std::int64_t id = s->id;
    const std::string protocol = s->protocol;
    const ObjId app = s->app_module;
    if (t) (void)t->send(*this, *s, std::move(*wrapper));

    if (command == kCmdCloseConfirm) {
        // The transport has no close of its own: the session is closed locally and the
        // application is told at the current time (spec 5.4).
        if (Session* cur = session(id)) {
            cur->open = false;
            if (open_sessions_[protocol] > 0) --open_sessions_[protocol];
            notify_application(*cur, kEvIndClose);
            erase_session(id);
        }
        stat_session_count(protocol);
    }
    (void)app;
}

Session* TpalRoot::session_for_incoming(std::int32_t local_port, std::int32_t remote_port, std::string_view remote) {
    // Spec 5.5: an OPEN session with equal local port, remote port and remote host first; then
    // the first OPEN passive session on that local port adopts the sender.
    for (auto& [id, s] : sessions_)
        if (s.open && s.local_port == local_port && s.remote_port == remote_port && s.remote_address == remote)
            return &s;
    for (auto& [id, s] : sessions_)
        if (s.open && !s.active && s.local_port == local_port && s.remote_port == kPortUnspec) return &s;
    return nullptr;
}

void TpalRoot::data_receive_enter() {
    auto wrapper = kp::op_pk_get(ev_strm_);
    if (!wrapper) return;
    std::string src_addr;
    std::int32_t src_port = kPortUnspec, dest_port = kPortUnspec, tos = 0;
    if (ev_ici_) {
        // The owning transport reads its own ICI layout; with no transport this is a Direct
        // Delivery peer and the default `tpal_ddp_cmd` reading applies.
        const TpalTransport::Arrival a = ev_transport_ != nullptr
                                             ? ev_transport_->read_arrival(*ev_ici_)
                                             : TpalTransport::Arrival{ici_str(*ev_ici_, "src_addr"),
                                                   static_cast<std::int32_t>(ici_int(*ev_ici_, "src_port", kPortUnspec)),
                                                   static_cast<std::int32_t>(ici_int(*ev_ici_, "dest_port", kPortUnspec)),
                                                   static_cast<std::int32_t>(ici_int(*ev_ici_, "Type of Service"))};
        src_addr = a.src_address;
        src_port = a.src_port;
        dest_port = a.dest_port;
        tos = a.tos;
    }
    Session* s = session_for_incoming(dest_port, src_port, src_addr);
    if (!s) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "tpal: no session for an arriving packet", src_addr);
        (void)kp::op_pk_destroy(*wrapper);
        return;
    }
    bool adopted = false;
    if (!s->active && s->remote_port == kPortUnspec) {
        s->remote_address = src_addr;
        s->remote_port = src_port;
        if (s->tos == -1) s->tos = tos;
        bind_peer_stream(*s);
        adopted = true;
    }
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const SimTime created = kp::op_pk_creation_time_get(*wrapper).value_or(now);
    auto inner = kp::op_pk_decap(*wrapper);
    (void)kp::op_pk_destroy(*wrapper);
    if (!inner) return;
    const std::uint64_t bits = kp::op_pk_total_size_get(*inner).value_or(0);

    SessionStats& st = stats_for(s->protocol);
    (void)kp::op_stat_write(st.delay, (now - created).seconds());
    (void)kp::op_stat_write(st.recv_pk, 1.0);
    (void)kp::op_stat_write(st.recv_by, static_cast<double>(bits) / 8.0);
    write_rate(st.recv_pks, 1.0);
    write_rate(st.recv_bys, static_cast<double>(bits) / 8.0);
    ++s->received_packets;

    if (adopted) notify_application(*s, kEvIndOpen);
    (void)deliver_to_application(*s, std::move(*inner), src_port);
}

void TpalRoot::req_enter() {
    Session* s = session(ev_session_);
    if (!s || !s->open) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "tpal: close of a closed session", "");
        return;
    }
    const std::string protocol = s->protocol;
    const std::int64_t id = s->id;
    s->open = false;
    if (TpalTransport* t = transport(protocol)) t->close(*this, *s);
    if (open_sessions_[protocol] > 0) --open_sessions_[protocol];
    notify_application(*s, kEvIndClose);
    erase_session(id);
    stat_session_count(protocol);
}

void TpalRoot::error_trap_enter() {
    (void)kp::op_sim_error(process::SimErrorKind::Warning, "tpal: unknown request", "");
}

// ---- application-side helpers -----------------------------------------------------------------

KpResult<ObjId> find_tpal_module(ObjId node) {
    auto handles = oms::oms_pr_process_discover(node, "tpal");
    if (!handles || handles->empty()) return kp_fail(KpError::NotFound);
    return kp::op_pro_mod_objid(handles->front());
}

namespace {
TpalRoot* tpal_process(ObjId tpal_module) {
    auto m = kp::op_kp_module_of(tpal_module);
    if (!m) return nullptr;
    process::Process* p = (*m)->process((*m)->root());
    return dynamic_cast<TpalRoot*>(p);
}
}  // namespace

KpResult<OpenResult> session_open(ObjId tpal_module, const OpenRequest& r) {
    auto ici = kp::op_ici_create(kFmtReq);
    if (!ici) return kp_fail(ici.error());
    (void)kp::op_ici_attr_set_int64(*ici, "Transport ID", -1);
    (void)kp::op_ici_attr_set_int64(*ici, "Session ID", kSessionNil);
    (void)kp::op_ici_attr_set_int32(*ici, "flags", r.active ? kFlagActive : kFlagPassive);
    (void)kp::op_ici_attr_set_int64(*ici, "Application ID", r.application_id);
    (void)kp::op_ici_attr_set_str(*ici, "Remote Address", r.remote_address);
    (void)kp::op_ici_attr_set_str(*ici, "Service", r.service);
    (void)kp::op_ici_attr_set_int32(*ici, "Remote Port", r.remote_port);
    (void)kp::op_ici_attr_set_int32(*ici, "Local Port", r.local_port);
    (void)kp::op_ici_attr_set_str(*ici, "Protocol", r.protocol);
    (void)kp::op_ici_attr_set_int32(*ici, "Type of Service", r.tos);
    (void)kp::op_ici_attr_set_int32(*ici, "Sess Type", r.active ? kSessTypeActive : kSessTypePassive);
    (void)kp::op_ici_attr_set_int32(*ici, "AAL Type", 5);
    (void)kp::op_ici_attr_set_int32(*ici, "Application Type", r.application_type);
    if (auto st = kp::op_ici_install(*ici); !st) return kp_fail(st.error());
    const auto forced = kp::op_intrpt_force_remote(kCmdOpen, tpal_module);
    (void)kp::op_ici_install(std::nullopt);
    if (!forced) return kp_fail(forced.error());

    OpenResult out;
    out.req_ici = *ici;
    if (TpalRoot* root = tpal_process(tpal_module)) {
        const OpenResultData& d = root->last_open();
        out.session_id = d.session_id;
        out.remote_address = d.remote_address;
        out.local_port = d.local_port;
        // The request ICI is the one every later data send carries (spec 6.4).
        (void)kp::op_ici_attr_set_int64(out.req_ici, "Session ID", d.session_id);
        (void)kp::op_ici_attr_set_str(out.req_ici, "Remote Address", d.remote_address);
        (void)kp::op_ici_attr_set_int32(out.req_ici, "Remote Port", d.remote_port);
        (void)kp::op_ici_attr_set_int32(out.req_ici, "Local Port", d.local_port);
    }
    return out;
}

KpResult<packet::Ici> make_session_ici(std::int64_t session_id) {
    auto ici = kp::op_ici_create(kFmtReq);
    if (!ici) return kp_fail(ici.error());
    (void)kp::op_ici_attr_set_int64(*ici, "Session ID", session_id);
    (void)kp::op_ici_attr_set_int32(*ici, "Remote Port", kPortUnspec);
    (void)kp::op_ici_attr_set_int32(*ici, "Local Port", kPortUnspec);
    return ici;
}

KpStatus session_send(packet::Packet pk, int out_stream, const packet::Ici& req_ici, bool forced) {
    if (auto st = kp::op_ici_install(req_ici); !st) return st;
    auto st = forced ? kp::op_pk_send_forced(std::move(pk), out_stream) : kp::op_pk_send(std::move(pk), out_stream);
    (void)kp::op_ici_install(std::nullopt);
    return st;
}

KpStatus session_close(ObjId tpal_module, const packet::Ici& req_ici, bool abort) {
    if (auto st = kp::op_ici_install(req_ici); !st) return st;
    auto st = kp::op_intrpt_force_remote(abort ? kCmdAbort : kCmdClose, tpal_module);
    (void)kp::op_ici_install(std::nullopt);
    return st;
}

KpStatus service_register(ObjId tpal_module, const ServiceRecord& r) {
    auto ici = kp::op_ici_create(kFmtServReg);
    if (!ici) return kp_fail(ici.error());
    (void)kp::op_ici_attr_set_str(*ici, "Service Name", r.service);
    (void)kp::op_ici_attr_set_int32(*ici, "Port", r.port);
    (void)kp::op_ici_attr_set_dbl(*ici, "Popularity", r.popularity);
    (void)kp::op_ici_attr_set_int32(*ici, "Server Type", r.server_type);
    (void)kp::op_ici_attr_set_str(*ici, "Protocol", r.protocol);
    if (auto st = kp::op_ici_install(*ici); !st) return st;
    auto st = kp::op_intrpt_force_remote(kCmdServReg, tpal_module);
    (void)kp::op_ici_install(std::nullopt);
    return st;
}

KpResult<ServiceRecord> serv_select(const AppsEnv& env, std::string_view service, std::string_view protocol) {
    const auto list = env.services_of(service, protocol);
    if (list.empty()) return kp_fail(KpError::NotFound);
    double total = 0;
    for (const auto& s : list) total += s.popularity;
    if (total <= 0) return list.front();
    auto draw = kp::op_dist_uniform(total);
    if (!draw) return kp_fail(draw.error());
    double acc = 0;
    for (const auto& s : list) {
        acc += s.popularity;
        if (*draw <= acc) return s;
    }
    return list.back();
}

KpResult<std::string> server_name_select(const std::vector<ActualServer>& servers) {
    if (servers.empty()) return std::string{};
    double total = 0;
    for (const auto& s : servers) total += s.weight;
    auto draw = kp::op_dist_uniform(1.0);
    if (!draw) return kp_fail(draw.error());
    if (total <= 0) return servers.front().name;
    double acc = 0;
    for (const auto& s : servers) {
        acc += s.weight / total;
        if (*draw <= acc) return s.name;
    }
    return servers.back().name;
}

}  // namespace netlab::apps::tpal
