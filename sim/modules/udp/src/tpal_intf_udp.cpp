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
// The `command` field of an unsegmented application packet, if it has one.
int app_command(const packet::Packet& pk) {
    if (op_pk_format(pk).value_or(std::string{}) != "gna") return TPALC_CMD_UNDEF;
    return static_cast<int>(op_pk_nfd_get_int64(pk, "command").value_or(TPALC_CMD_UNDEF));
}
// "This session has no destination yet": the unspecified host, which is what a passive open
// names. An empty string means the same thing for an application that left the field alone.
bool addr_is_unspec(std::string_view a) { return a.empty() || a == TpalC_Host_Unspec; }
// Log sites of this process (see netlab/udp/log_limit.hpp).
enum : int {
    kLogNoWrapper = 1,
    kLogNoCommandIci,
    kLogNoSession,
    kLogUnregisteredSource,
    kLogStrayPacket,
    kLogOpenNoIp,
    kLogOpenNoApp,
    kLogOpenNoAddress,
    kLogOpenPortFailed,
    kLogOpenBound,
    kLogSendClosed,
    kLogUnknownInd,
    kLogUnknownReq,
    kLogCloseClosed,
};
}  // namespace

// ---- FSM table ---------------------------------------------------------------------------------

const FsmDef& TpalIntfUdp::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = kTpalIntfUdpModel;
        d.initial = "init";
        d.states = {
            {"init", false, "init", "init_exit",
             "take the TPAL address from the parent, then register the address mapping, find the "
             "udp module and register the ten UDP.Session* statistics"},
            {"wait", false, "", "wait_exit", "classify the event"},
            {"open", true, "open", "", "process an OPEN request"},
            {"data_rcv", true, "data_rcv", "", "hand one datagram's payload to the application"},
            {"ind", true, "ind", "", "swallow a nonspecific indication"},
            {"data_snd", true, "data_snd", "", "hand one application packet to UDP"},
            {"req", true, "req", "", "process a CLOSE / ABORT request"},
        };
        d.transitions = {
            {"init", "wait", "default", "", "tr_0"},
            {"wait", "data_snd", "DATA_REQ", "", "tr_2"},
            {"wait", "open", "OPEN_REQ", "", "tr_3"},
            {"wait", "data_rcv", "DATA_IND", "", "tr_6"},
            {"wait", "ind", "INDICATION", "", "tr_10"},
            {"wait", "req", "REQUEST", "", "tr_12"},
            {"open", "wait", "default", "", "tr_4"},
            {"data_rcv", "wait", "default", "", "tr_7"},
            {"ind", "wait", "default", "", "tr_11"},
            {"data_snd", "wait", "default", "", "tr_1"},
            {"req", "wait", "default", "", "tr_14"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::vector<Session> sessions_",
                        "int cur_assigned_port_",
                        "std::uint64_t next_session_seq_",
                        "std::int64_t num_udp_sessions_",
                        "bool passive_session_, multicast_mode_enabled_, ip_addr_found_",
                        "InetAddress local_ipv4_",
                        "std::string tpal_addr_, primary_address_",
                        "ObjId trans_mod_, own_mod_, own_node_",
                        "int trans_out_strm_, trans_in_strm_",
                        "int ev_code_",
                        "std::size_t cur_session_",
                        "std::optional<packet::Packet> wrapper_, inner_",
                        "std::optional<packet::Ici> ici_",
                        "std::int32_t rcvd_iface_v4_",
                        "std::uint64_t no_session_, unregistered_source_",
                        "Stathandle st_sessions_, st_snd_pk_, st_snd_byte_, st_snd_pk_sec_, st_snd_byte_sec_",
                        "Stathandle st_rcv_pk_, st_rcv_byte_, st_rcv_pk_sec_, st_rcv_byte_sec_, st_delay_",
                        "process::ProcessorModule::LogHandle log_",
                        "LogLimiter log_lim_"};
        d.doc =
            "UDP session emulation: ephemeral ports, passive binding, session matching and the "
            "ten per-session UDP statistics. An active UDP session is established instantly.";
        return d;
    }();
    return def;
}

void TpalIntfUdp::bind(Binder& b) {
    b.exec("init", &TpalIntfUdp::init_enter);
    b.exec("init_exit", &TpalIntfUdp::init_exit);
    b.exec("wait_exit", &TpalIntfUdp::wait_exit);
    b.exec("open", &TpalIntfUdp::open_enter);
    b.exec("data_rcv", &TpalIntfUdp::data_rcv_enter);
    b.exec("ind", &TpalIntfUdp::ind_enter);
    b.exec("data_snd", &TpalIntfUdp::data_snd_enter);
    b.exec("req", &TpalIntfUdp::req_enter);
    b.cond("DATA_REQ", &TpalIntfUdp::cond_data_req);
    b.cond("OPEN_REQ", &TpalIntfUdp::cond_open_req);
    b.cond("DATA_IND", &TpalIntfUdp::cond_data_ind);
    b.cond("INDICATION", &TpalIntfUdp::cond_indication);
    b.cond("REQUEST", &TpalIntfUdp::cond_request);
}

// ---- init --------------------------------------------------------------------------------------

void TpalIntfUdp::init_enter() {
    own_mod_ = op_id_self().value_or(process::kInvalidObjId);
    own_node_ = op_topo_parent(own_mod_).value_or(process::kInvalidObjId);
    log_ = op_prg_log_handle_create(0, "TPAL", "UDP Session").value_or(process::ProcessorModule::LogHandle{});
    // The parent hands everything it already knows down as the invocation's argument memory:
    // the node's TPAL address, its primary IP address and the transport module with the streams
    // that reach it. Discovering any of it again would scan every process of the simulation.
    if (const auto* a = static_cast<const TpalRoot::IntfInitArg*>(op_pro_argmem_access().value_or(nullptr))) {
        tpal_addr_ = a->tpal_addr;
        primary_address_ = a->primary_address;
        trans_mod_ = a->trans_mod;
        trans_out_strm_ = a->out_strm;
        trans_in_strm_ = a->in_strm;
    }
    // IP addresses are not configured yet, so the rest waits for a self interrupt at this time.
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
}

void TpalIntfUdp::init_exit() {
    local_ipv4_ = InetAddress::parse(primary_address_).value_or(InetAddress::invalid());
    ip_addr_found_ = local_ipv4_.valid();

    // Multicast is enabled unless the node says otherwise.
    multicast_mode_enabled_ = op_ima_obj_attr_get_toggle(own_node_, "Multicast Mode").value_or(true);

    if (!tpal_addr_.empty()) {
        TpalAddress e;
        e.tpal_addr = tpal_addr_;
        e.ipv4 = local_ipv4_.is_v4() ? local_ipv4_ : InetAddress::invalid();
        e.ipv6 = local_ipv4_.is_v6() ? local_ipv4_ : InetAddress::invalid();
        e.tpal_module = own_mod_;
        e.node = own_node_;
        e.ip_mode = local_ipv4_.is_v4() ? TpalIpMode::V4Only
                                        : (local_ipv4_.is_v6() ? TpalIpMode::V6Only : TpalIpMode::Unknown);
        // A TPAL address identifies a node, so two nodes may not share one: the reference ends
        // the simulation for a statically configured duplicate, and nothing that follows in the
        // scenario would be meaningful either (one of the two nodes would be unreachable by
        // name, silently).
        if (tpal_globals(*op_kp_network())
                .register_address(std::move(e), op_sim_time().value_or(SimTime{})) ==
            TpalGlobals::AddrResult::Duplicate) {
            (void)op_sim_end("Two tpal modules claim the same TPAL address:",
                             tpal_addr_ + " - TPAL addresses must be unique, change one of them.");
            return;
        }
    }

    cur_assigned_port_ = kTpalMinAssignedPort;
    num_udp_sessions_ = 0;

    st_sessions_ =
        op_stat_reg("UDP.Number of Sessions over UDP", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    st_snd_pk_ =
        op_stat_reg("UDP.Session Send Rate (packets)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    st_snd_byte_ =
        op_stat_reg("UDP.Session Send Rate (bytes)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    st_snd_pk_sec_ =
        op_stat_reg("UDP.Session Send Rate (packets/sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    st_snd_byte_sec_ =
        op_stat_reg("UDP.Session Send Rate (bytes/sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    st_rcv_pk_ =
        op_stat_reg("UDP.Session Receive Rate (packets)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    st_rcv_byte_ =
        op_stat_reg("UDP.Session Receive Rate (bytes)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    st_rcv_pk_sec_ = op_stat_reg("UDP.Session Receive Rate (packets/sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)
                         .value_or(Stathandle{});
    st_rcv_byte_sec_ = op_stat_reg("UDP.Session Receive Rate (bytes/sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)
                           .value_or(Stathandle{});
    st_delay_ = op_stat_reg("UDP.Session Delay (sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
}

// ---- helpers -----------------------------------------------------------------------------------

std::size_t TpalIntfUdp::index_of(SessionId id) const {
    for (std::size_t i = 0; i < sessions_.size(); ++i)
        if (sessions_[i].id == id) return i;
    return kNoIndex;
}

bool TpalIntfUdp::check_passive_open(int local_port) const {
    // UDP never unbinds a port, so one bind per port is enough: a second passive session on the
    // same port is marked bound without a CREATE_PORT command.
    for (const Session& s : sessions_)
        if (s.passive() && s.loc_port == local_port) return true;
    return false;
}

void TpalIntfUdp::write_session_count() {
    (void)op_stat_write(st_sessions_, static_cast<double>(num_udp_sessions_));
}

void TpalIntfUdp::install_session_ici(const Session& s) {
    if (!s.ind) return;
    (void)op_ici_install(*s.ind);
}

void TpalIntfUdp::log_write(int site, std::string text) {
    if (auto line = log_lim_.wrap(site, std::move(text))) (void)op_prg_log_entry_write(log_, *line);
}

// ---- wait: classify the event ------------------------------------------------------------------

void TpalIntfUdp::wait_exit() {
    ev_code_ = TPALC_EV_UNKNOWN;
    cur_session_ = kNoIndex;
    wrapper_.reset();
    inner_.reset();
    ici_.reset();
    passive_session_ = false;
    rcvd_iface_v4_ = kIpv4AddrInvalid;

    if (auto p = op_intrpt_ici(); p && *p) ici_ = **p;
    const IntrptType type = op_intrpt_type().value_or(IntrptType::Invalid);
    const ObjId source = op_intrpt_source().value_or(process::kInvalidObjId);

    // The reference model tells data arriving from the transport apart from a request coming
    // from an application by the invocation mode (a stream port registration hands the former
    // straight to this child). We use the interrupt's type and source, which carries the same
    // information and needs no port registration.
    if (type == IntrptType::Stream && source == trans_mod_) {
        ev_code_ = TPALC_EV_IND_DATA;
        auto wrapper = op_pk_get(trans_in_strm_);
        if (!wrapper) {
            log_write(kLogNoWrapper, "unable to get the packet UDP handed to TPAL");
            ev_code_ = TPALC_EV_MASK_IND;
            return;
        }
        wrapper_ = std::move(*wrapper);
        if (auto in = op_pk_nfd_get_pkt(*wrapper_, "payload")) inner_ = std::move(*in);

        if (!ici_) {
            log_write(kLogNoCommandIci, "datagram from UDP carries no command ICI");
            ev_code_ = TPALC_EV_MASK_IND;
            return;
        }
        const InetAddress rem = InetAddress::parse(ici_str(*ici_, "rem_addr")).value_or(InetAddress::invalid());
        const int rem_port = static_cast<int>(ici_int(*ici_, "rem_port", TPALC_PORT_UNSPEC));
        const int loc_port = static_cast<int>(ici_int(*ici_, "local_port", TPALC_PORT_UNSPEC));
        const InetAddress iface =
            InetAddress::parse(ici_str(*ici_, "interface received")).value_or(InetAddress::invalid());
        // Only an IPv4 interface address reaches the application, so that applications never
        // have to deal with the other family.
        rcvd_iface_v4_ = iface.is_v4() ? iface.to_ipv4_int() : kIpv4AddrInvalid;

        cur_session_ = sess_from_port(rem, rem_port, loc_port, inner_ ? &*inner_ : nullptr);
        if (cur_session_ == kNoIndex) {
            ++no_session_;
            log_write(kLogNoSession, "received data for a nonexistent session; discarded");
            if (inner_) {
                (void)op_pk_destroy(*inner_);
                inner_.reset();
            }
            ev_code_ = TPALC_EV_MASK_IND;  // a nonspecific indication
        }
        return;
    }

    if (type == IntrptType::Stream) {
        // A data request: the application sent a packet with its session's request ICI.
        ev_code_ = TPALC_EV_REQ_DATA;
        if (ici_) cur_session_ = index_of(static_cast<SessionId>(ici_int(*ici_, "Session ID", 0)));
        return;
    }
    if (type == IntrptType::Remote) {
        if (source == trans_mod_) {
            log_write(kLogUnknownInd, "unexpected remote interrupt from the UDP transport process");
            ev_code_ = TPALC_EV_UNKNOWN;
            return;
        }
        switch (op_intrpt_code().value_or(0)) {
            case TPALC_CMD_OPEN: ev_code_ = TPALC_EV_REQ_OPEN; break;
            case TPALC_CMD_CLOSE:
            case TPALC_CMD_ABORT:
                ev_code_ = op_intrpt_code().value_or(0) == TPALC_CMD_CLOSE ? TPALC_EV_REQ_CLOSE : TPALC_EV_REQ_ABORT;
                if (ici_) cur_session_ = index_of(static_cast<SessionId>(ici_int(*ici_, "Session ID", 0)));
                break;
            default:
                log_write(kLogUnknownReq, "unknown request code received by the UDP interface");
                ev_code_ = TPALC_EV_UNKNOWN;
                break;
        }
        return;
    }
    ev_code_ = TPALC_EV_UNKNOWN;
}

bool TpalIntfUdp::cond_data_req() const { return ev_code_ == TPALC_EV_REQ_DATA; }
bool TpalIntfUdp::cond_open_req() const { return ev_code_ == TPALC_EV_REQ_OPEN; }
bool TpalIntfUdp::cond_data_ind() const { return ev_code_ == TPALC_EV_IND_DATA; }
bool TpalIntfUdp::cond_indication() const {
    return (tpal_is_ind(ev_code_) && !cond_data_ind()) || ev_code_ == TPALC_EV_CONF_OPEN;
}
bool TpalIntfUdp::cond_request() const { return tpal_is_req(ev_code_) && !cond_data_req() && !cond_open_req(); }

// ---- session matching --------------------------------------------------------------------------

std::size_t TpalIntfUdp::sess_from_port(const InetAddress& rem_addr, int rem_port, int loc_port,
                                        const packet::Packet* pk) {
    TpalGlobals& g = tpal_globals(*op_kp_network());
    // The sender's TPAL name is only needed when a session cannot be matched by the IP address
    // it is already talking to, and when a passive session adopts its peer. Resolving it for
    // every datagram would put a lookup in the whole simulation's address map on the per-packet
    // receive path, so it is resolved at most once per datagram, on demand.
    bool peer_resolved = false;
    std::optional<TpalAddress> peer;
    const auto peer_of = [&]() -> const std::optional<TpalAddress>& {
        if (!peer_resolved) {
            peer_resolved = true;
            peer = g.address_by_ip(rem_addr, op_sim_time().value_or(SimTime{}));
            if (!peer) {
                ++unregistered_source_;
                log_write(kLogUnregisteredSource, "received a UDP packet from a host that is not in the TPAL "
                                                  "address map");
            }
        }
        return peer;
    };

    const int command = pk != nullptr ? app_command(*pk) : TPALC_CMD_UNDEF;
    const std::uint64_t pk_size = pk != nullptr ? pk->size_bits() : 0;

    std::size_t unused = kNoIndex;
    for (std::size_t i = 0; i < sessions_.size(); ++i) {
        const Session& s = sessions_[i];
        if (!s.open()) continue;
        // An established session: both ports and the peer must match. The peer matches by the
        // IP address the session last talked to, or - for a session opened by name whose peer
        // answers from another address of the same node - by its TPAL name.
        if (s.loc_port == loc_port && s.rem_port == rem_port &&
            (s.rem_ip == rem_addr || (peer_of() && peer->tpal_addr == s.rem_addr))) {
            passive_session_ = false;
            return i;
        }
        if (multicast_mode_enabled_ && name_is_ip_mcast_addr(s.rem_addr) && s.loc_port == loc_port &&
            s.rem_port == rem_port) {
            passive_session_ = false;
            return i;
        }
        if (s.rem_port == TPALC_PORT_UNSPEC && s.loc_port == loc_port) {
            // A passive session waiting for its first datagram. The scan keeps looking, so the
            // *last* such session on the port is the candidate.
            passive_session_ = true;
            unused = i;
        }
    }

    // A bare CLOSE command for a passive session that was never used is a stray packet: the
    // size check keeps a multi-tier application's "data plus CLOSE" packet out of this branch.
    if (passive_session_ && command == TPALC_CMD_CLOSE && pk_size <= 8) {
        passive_session_ = false;
        log_write(kLogStrayPacket, "stray packet received; discarding");
        return kNoIndex;
    }
    if (unused == kNoIndex) {
        passive_session_ = false;
        return kNoIndex;
    }

    // Adopt the sender as the destination of the passive session. The session's indication ICI
    // learns the peer here and nowhere else, which is why an OPEN confirmation carries no remote
    // address: at that moment the session does not have one.
    Session& s = sessions_[unused];
    const bool known = peer_of().has_value();
    if (s.ind) {
        if (known) (void)op_ici_attr_set_str(*s.ind, "Remote Address", peer->tpal_addr);
        (void)op_ici_attr_set_int64(*s.ind, "Remote Port", rem_port);
    }
    if (addr_is_unspec(s.rem_addr)) s.rem_addr = known ? peer->tpal_addr : std::string(kTpalNatAddress);
    if (s.rem_port == TPALC_PORT_UNSPEC) s.rem_port = rem_port;
    s.rem_ip = rem_addr;
    return unused;
}

// ---- OPEN --------------------------------------------------------------------------------------

void TpalIntfUdp::open_enter() {
    auto live = op_intrpt_ici_mut();
    if (!live || !*live) return;
    packet::Ici& req = **live;

    const std::string tpal_addr = ici_str(req, "Remote Address");
    const int rem_port = static_cast<int>(ici_int(req, "Remote Port", TPALC_PORT_UNSPEC));
    const int loc_port = static_cast<int>(ici_int(req, "Local Port", TPALC_PORT_UNSPEC));
    const int flags = static_cast<int>(ici_int(req, "flags", 0));
    const int tos = static_cast<int>(ici_int(req, "Type of Service", 0));

    // `Want Indication` is the request's own field (OpenRequest::want_indication): 0 asks for a
    // session without the TPALC_EV_CONF_OPEN confirmation. It defaults to 1, which is what the
    // reference's OPEN state passes, so a plain open behaves exactly as before.
    const bool want_ind = ici_int(req, "Want Indication", 1) != 0;

    if (!ip_addr_found_) {
        // Without a local IP address there is nothing to open.
        (void)op_ici_attr_set_int64(req, "Session ID", 0);
        log_write(kLogOpenNoIp, "OPEN failed: this node has no local IP address");
        return;
    }
    const auto* arg = static_cast<const TpalRoot::OpenArg*>(op_pro_argmem_access().value_or(nullptr));
    if (arg == nullptr) {
        (void)op_ici_attr_set_int64(req, "Session ID", 0);
        log_write(kLogOpenNoApp, "OPEN request carries no application record");
        return;
    }
    open_process(req, tpal_addr, rem_port, loc_port, flags, arg->app, tos, want_ind);
}

void TpalIntfUdp::open_process(packet::Ici& req, const std::string& tpal_addr, int rem_port, int loc_port, int flags,
                               const TpalRoot::AppRec& app, int tos, bool send_indication) {
    TpalGlobals& g = tpal_globals(*op_kp_network());

    // 1. resolve the destination
    InetAddress remote_ip;
    std::string resolved = tpal_addr;
    bool continue_further = false;
    if (multicast_mode_enabled_ && name_is_ip_mcast_addr(tpal_addr)) {
        remote_ip = InetAddress::parse(tpal_addr).value_or(InetAddress::invalid());
        continue_further = true;
    } else if (tpal_addr == TPALC_BROADCAST_ADDRESS || tpal_addr == TPALC_MPLS_BROADCAST_ADDRESS) {
        remote_ip = InetAddress::broadcast_v4();
        continue_further = true;
    } else if (const std::optional<TpalAddress> e = g.address_by_name(tpal_addr, op_sim_time().value_or(SimTime{}));
               e) {
        remote_ip = e->ipv4.valid() ? e->ipv4 : e->ipv6;
        resolved = e->tpal_addr;
        continue_further = true;
    } else {
        (void)op_ici_attr_set_int64(req, "Session ID", 0);
        log_write(kLogOpenNoAddress, "OPEN failed: no TPAL address '" + tpal_addr + "' is registered");
        return;
    }
    if (!continue_further) return;

    // 2. pick the local port
    std::size_t si = kNoIndex;
    if (loc_port == TPALC_PORT_UNSPEC) {
        // The counter is incremented before it is tested, so the first port handed out is 1025.
        const int orig = cur_assigned_port_++;
        for (; cur_assigned_port_ != orig; ++cur_assigned_port_) {
            if (cur_assigned_port_ > kTpalMaxAssignedPort &&
                static_cast<int>(sessions_.size()) < kTpalMaxAssignedPort) {
                cur_assigned_port_ = kTpalMinAssignedPort;
            }
            std::size_t blocked = kNoIndex;
            bool recycled = false;
            for (std::size_t i = 0; i < sessions_.size(); ++i) {
                const Session& s = sessions_[i];
                if (s.open() && s.loc_port == cur_assigned_port_) {
                    blocked = i;
                    break;
                }
                if (!s.open() && s.active()) {
                    // A closed active record is reused together with the port it held.
                    si = i;
                    loc_port = s.loc_port;
                    recycled = true;
                    break;
                }
            }
            if (blocked == kNoIndex && !recycled) {
                si = kNoIndex;
                loc_port = cur_assigned_port_;
                break;
            }
            if (recycled) break;
        }
    } else {
        for (std::size_t i = 0; i < sessions_.size(); ++i)
            if (!sessions_[i].open() && sessions_[i].loc_port == loc_port && sessions_[i].passive()) {
                si = i;
                break;
            }
    }
    if (loc_port == TPALC_PORT_UNSPEC) {
        log_write(kLogOpenPortFailed, "unable to assign a local port index");
        (void)op_sim_end("The TPAL UDP interface cannot open a session:",
                         "no local port is free for it.");
        return;
    }

    // 3. create or recycle the session record
    const bool fresh = si == kNoIndex;
    if (fresh) {
        Session s;
        s.id = make_session_id(trans_mod_, static_cast<std::uint32_t>(++next_session_seq_));
        sessions_.push_back(s);
        si = sessions_.size() - 1;
    }
    ++num_udp_sessions_;
    {
        Session& s = sessions_[si];
        s.flags |= TPALC_UDP_SESS_FLAG_OPEN;
        if ((flags & TPALC_OPT_ACTIVE) != 0) {
            s.flags |= TPALC_UDP_SESS_FLAG_ACTIVE;
        } else {
            s.flags &= ~TPALC_UDP_SESS_FLAG_ACTIVE;
            if (passive_session_) {
                passive_session_ = false;
                s.flags |= TPALC_UDP_SESS_FLAG_BOUND;
            }
            if (check_passive_open(loc_port)) s.flags |= TPALC_UDP_SESS_FLAG_BOUND;
        }
        s.rem_addr = tpal_addr;
        s.rem_port = rem_port;
        s.type_of_service = tos;
        s.stream_idx = app.stream_idx;
        s.app_objid = app.objid;
        s.loc_port = loc_port;
        s.rem_ip = remote_ip;
        s.application_id = static_cast<std::uint64_t>(ici_int(req, "Application ID", 0));
        s.sess_type = static_cast<int>(ici_int(req, "Sess Type", 0));
        s.application_type = static_cast<int>(ici_int(req, "Application Type", -2));
    }

    // 4./5. reserve the socket at UDP unless the port is already bound
    if (!sessions_[si].bound()) {
        auto cmd = formats::create_ici(formats::udp_command_inet_name);
        if (!cmd) return;
        (void)op_ici_attr_set_str(*cmd, "rem_addr", sessions_[si].rem_ip.to_string());
        (void)op_ici_attr_set_int64(*cmd, "rem_port", sessions_[si].rem_port);
        (void)op_ici_attr_set_int64(*cmd, "local_port", sessions_[si].loc_port);
        (void)op_ici_attr_set_int64(*cmd, "Type of Service", sessions_[si].type_of_service);
        (void)op_ici_attr_set_int64(*cmd, "strm_index", UDPC_STRM_INDEX_UNSPEC);
        (void)op_ici_attr_set_int64(*cmd, "status", UDPC_IND_NONE);
        (void)op_ici_install(*cmd);
        (void)op_intrpt_force_remote(UDPC_COMMAND_CREATE_PORT, trans_mod_);
        // UDP answered in the very ICI we installed.
        const packet::Ici* answered = op_kp_module()->installed_ici() ? &*op_kp_module()->installed_ici() : nullptr;
        const int status = answered != nullptr ? static_cast<int>(ici_int(*answered, "status", UDPC_IND_NONE))
                                               : UDPC_IND_NONE;
        if (status != UDPC_IND_SUCCESS) {
            // The local socket could not be bound: scrap the session. The session counter is
            // *not* given back - the reference increments it before the bind and never undoes
            // that, so `UDP.Number of Sessions over UDP` stays one too high for every open
            // whose port was already taken. A 1:1 rebuild has to show that, so the counter is
            // left alone here on purpose (sim/docs/udp.md, reproduced reference quirks).
            (void)op_ici_attr_set_int64(req, "Session ID", 0);
            if (fresh) sessions_.pop_back();
            else sessions_[si].flags &= ~TPALC_UDP_SESS_FLAG_OPEN;
            log_write(kLogOpenBound, "OPEN failed: the local socket is already bound");
            return;
        }
        sessions_[si].flags |= TPALC_UDP_SESS_FLAG_BOUND;
    }

    // 6. answer the application
    Session& s = sessions_[si];
    (void)op_ici_attr_set_int64(req, "Transport ID", transport_id_of(trans_mod_));
    (void)op_ici_attr_set_int64(req, "Session ID", static_cast<std::int64_t>(s.id));
    (void)op_ici_attr_set_str(req, "Remote Address", resolved);
    (void)op_ici_attr_set_int64(req, "Local Port", s.loc_port);

    // The session's indication ICI, created once and then amended in place. Only these four
    // fields are written here: `Remote Address` and `Remote Port` are written when a passive
    // session adopts its peer, `interface received` when a datagram arrives. A recycled session
    // record keeps whatever its ICI held before, as in the reference.
    if (!s.ind) {
        if (auto ind = formats::create_ici(formats::tpal_ind_name)) s.ind = std::move(*ind);
    }
    if (s.ind) {
        (void)op_ici_attr_set_int64(*s.ind, "Session ID", static_cast<std::int64_t>(s.id));
        (void)op_ici_attr_set_int64(*s.ind, "Application ID", static_cast<std::int64_t>(s.application_id));
        (void)op_ici_attr_set_int64(*s.ind, "Sess Type", s.sess_type);
        (void)op_ici_attr_set_int64(*s.ind, "Application Type", s.application_type);
    }
    if (send_indication) {
        // UDP has no handshake: an active session is established at once. The session gauge is
        // written here, with the confirmation, exactly where the reference writes it.
        install_session_ici(s);
        (void)op_intrpt_schedule_remote(op_sim_time().value_or(SimTime{}), TPALC_EV_CONF_OPEN, s.app_objid);
        write_session_count();
    }
}

// ---- data send ---------------------------------------------------------------------------------

void TpalIntfUdp::data_snd_enter() {
    const int strm = op_intrpt_strm().value_or(-1);
    auto pk = op_pk_get(strm);
    if (!pk) return;
    if (cur_session_ == kNoIndex || !sessions_[cur_session_].open()) {
        log_write(kLogSendClosed, "tried to send data on a closed session; request ignored");
        (void)op_pk_destroy(*pk);
        return;
    }
    auto live = op_intrpt_ici_mut();
    packet::Ici* req = live ? *live : nullptr;

    {
        Session& s = sessions_[cur_session_];
        if (addr_is_unspec(s.rem_addr) || s.rem_port == TPALC_PORT_UNSPEC) {
            // The application may name the destination on the request itself.
            if (ici_) {
                const std::string a = ici_str(*ici_, "Remote Address");
                if (!addr_is_unspec(a)) s.rem_addr = a;
                const int p = static_cast<int>(ici_int(*ici_, "Remote Port", TPALC_PORT_UNSPEC));
                if (p != TPALC_PORT_UNSPEC) s.rem_port = p;
            }
        }
        if (addr_is_unspec(s.rem_addr) || s.rem_port == TPALC_PORT_UNSPEC) {
            // Nothing can be done with this packet, and a model that sends on a session with no
            // destination is mis-wired: the reference ends the simulation here, and so do we -
            // dropping the traffic silently would leave the scenario's statistics quietly wrong.
            (void)op_pk_destroy(*pk);
            (void)op_sim_end("The TPAL UDP interface cannot send data:",
                             "the session has no remote address or port, and the request names none.");
            return;
        }
        if (req != nullptr) {
            (void)op_ici_attr_set_str(*req, "Remote Address", s.rem_addr);
            (void)op_ici_attr_set_int64(*req, "Remote Port", s.rem_port);
            (void)op_ici_attr_set_int64(*req, "Type of Service", s.type_of_service);
        }
    }

    const std::string rem_addr = sessions_[cur_session_].rem_addr;
    if (multicast_mode_enabled_ && name_is_ip_mcast_addr(rem_addr)) {
        data_send(std::move(*pk), InetAddress::parse(rem_addr).value_or(InetAddress::invalid()), cur_session_);
        return;
    }
    if (rem_addr == TPALC_BROADCAST_ADDRESS || rem_addr == TPALC_MPLS_BROADCAST_ADDRESS) {
        // One copy per addressed, active, non-loopback interface. This build models a single
        // interface per node, so that is one copy to its subnet broadcast address; the limited
        // broadcast address stands in for the subnet one until the IP module supplies the mask.
        auto copy = op_pk_copy(*pk);
        if (copy) data_send(std::move(*copy), InetAddress::broadcast_v4(), cur_session_);
        (void)op_pk_destroy(*pk);
        return;
    }
    data_send(std::move(*pk), sessions_[cur_session_].rem_ip, cur_session_);
}

void TpalIntfUdp::data_send(packet::Packet pk, const InetAddress& remote_ip, std::size_t si) {
    Session& s = sessions_[si];
    if (!(s.rem_ip == remote_ip)) s.rem_ip = remote_ip;

    // Created with the format's declared defaults (src_addr NIL = let IP choose the outgoing
    // interface address, src_mac_addr -1, routing instance -1, inet_support 1).
    auto cmd = formats::create_ici(formats::udp_command_inet_name);
    if (!cmd) {
        (void)op_pk_destroy(pk);
        return;
    }
    (void)op_ici_attr_set_str(*cmd, "rem_addr", s.rem_ip.to_string());
    (void)op_ici_attr_set_int64(*cmd, "rem_port", s.rem_port);
    (void)op_ici_attr_set_int64(*cmd, "local_port", s.loc_port);
    (void)op_ici_attr_set_int64(*cmd, "Type of Service", s.type_of_service);

    const double bytes = static_cast<double>(pk.size_bits()) / 8.0;
    (void)op_stat_write(st_snd_pk_, 1.0);
    (void)op_stat_write(st_snd_byte_, bytes);
    (void)op_stat_write(st_snd_pk_sec_, 1.0);
    (void)op_stat_write(st_snd_byte_sec_, bytes);
    (void)op_stat_write(st_snd_pk_sec_, 0.0);
    (void)op_stat_write(st_snd_byte_sec_, 0.0);

    const int command = app_command(pk);

    // The application packet travels inside a zero-size wrapper, so that the session delay is
    // measured from the moment TPAL handed it down, not from the application's own timestamp.
    auto wrapper = op_pk_create_fmt("tpal_wrapper");
    if (!wrapper) {
        (void)op_pk_destroy(pk);
        return;
    }
    (void)op_pk_nfd_set_pkt(*wrapper, "payload", std::move(pk));
    (void)op_ici_install(*cmd);
    (void)op_pk_send_forced(std::move(*wrapper), trans_out_strm_);

    if (command == TPALC_CMD_CLOSE_CONFIRM) {
        // UDP has no close, so the session is simply dropped locally.
        Session& s2 = sessions_[si];
        s2.flags &= ~TPALC_UDP_SESS_FLAG_OPEN;
        install_session_ici(s2);
        (void)op_intrpt_schedule_remote(op_sim_time().value_or(SimTime{}), TPALC_EV_IND_CLOSE, s2.app_objid);
        --num_udp_sessions_;
        write_session_count();
    }
}

// ---- data receive ------------------------------------------------------------------------------

void TpalIntfUdp::data_rcv_enter() {
    if (cur_session_ == kNoIndex) return;
    Session& s = sessions_[cur_session_];

    // The interface a datagram was received on is session state: it is written into this
    // session's own indication ICI, never into a variable shared by every session. The reference
    // writes it after it has scheduled the OPEN indication below, but its ICIs are shared by
    // pointer, so the application still reads the new value when the indication is delivered;
    // `netlab::process` copies the installed ICI when an interrupt is scheduled, so the write
    // has to come first for the application to see the same thing.
    if (s.ind) (void)op_ici_attr_set_int64(*s.ind, "interface received", rcvd_iface_v4_);

    if (passive_session_) {
        // The first datagram of a passive session establishes it.
        passive_session_ = false;
        s.flags |= TPALC_UDP_SESS_FLAG_OPEN;
        if (s.type_of_service == -1 && ici_) {
            // "As requested by the client": adopt the sender's class of service.
            s.type_of_service = static_cast<int>(ici_int(*ici_, "Type of Service", 0));
        }
        install_session_ici(s);
        (void)op_intrpt_schedule_remote(op_sim_time().value_or(SimTime{}), TPALC_EV_IND_OPEN, s.app_objid);
    }

    if (!inner_) {
        if (wrapper_) {
            (void)op_pk_destroy(*wrapper_);
            wrapper_.reset();
        }
        return;
    }

    const SimTime now = op_sim_time().value_or(SimTime{});
    const SimTime sent = op_pk_creation_time_get(*wrapper_).value_or(now);
    (void)op_stat_write(st_delay_, (now - sent).seconds());

    const double bytes = static_cast<double>(inner_->size_bits()) / 8.0;
    (void)op_stat_write(st_rcv_pk_, 1.0);
    (void)op_stat_write(st_rcv_byte_, bytes);
    (void)op_stat_write(st_rcv_pk_sec_, 1.0);
    (void)op_stat_write(st_rcv_byte_sec_, bytes);
    (void)op_stat_write(st_rcv_pk_sec_, 0.0);
    (void)op_stat_write(st_rcv_byte_sec_, 0.0);

    install_session_ici(s);
    (void)op_pk_send(std::move(*inner_), s.stream_idx);
    inner_.reset();
    if (wrapper_) {
        (void)op_pk_destroy(*wrapper_);
        wrapper_.reset();
    }
}

void TpalIntfUdp::ind_enter() {
    if (ev_code_ == TPALC_EV_MASK_IND) return;  // the catch-all nonspecific indication
    log_write(kLogUnknownInd, "unknown indication received from the transport");
}

// ---- CLOSE / ABORT -----------------------------------------------------------------------------

void TpalIntfUdp::req_enter() {
    if (ev_code_ != TPALC_EV_REQ_CLOSE && ev_code_ != TPALC_EV_REQ_ABORT) {
        log_write(kLogUnknownReq, "unknown request received by the UDP interface");
        return;
    }
    if (cur_session_ == kNoIndex || !sessions_[cur_session_].open()) {
        log_write(kLogCloseClosed, "ignoring a CLOSE/ABORT request for a closed session");
        return;
    }
    // A connectionless session reports both CLOSE and ABORT as TPALC_EV_IND_CLOSE: UDP has
    // nothing to abort, and the reference schedules IND_CLOSE for either request.
    Session& s = sessions_[cur_session_];
    s.flags &= ~TPALC_UDP_SESS_FLAG_OPEN;
    install_session_ici(s);
    (void)op_intrpt_schedule_remote(op_sim_time().value_or(SimTime{}), TPALC_EV_IND_CLOSE, s.app_objid);
    --num_udp_sessions_;
    write_session_count();
}

}  // namespace netlab::udp
