#pragma once
// The transport adaptation layer (TPAL): the root process `tpal_v3` and its UDP session
// interface `tpal_intf_udp_v3`, plus the C++ interface an application process uses to reach
// either transport uniformly. See sim/docs/spec-udp-apps.md section 5 and 5.8.
//
// What an application does, and what it sees:
//   * server side: `tpal_register_service` once per supported service, then open a passive
//     session per service (`OpenRequest` with flags = TPALC_OPT_PASSIVE and the service's port).
//   * client side: `tpal_open` with a protocol, a destination (a TPAL address, "" for a
//     popularity-weighted random server, "broadcast", or a multicast group) and a service name.
//     The call returns when the transport has answered: for UDP that is immediately, for TCP
//     after the handshake, so an application must treat a successful open as "requested" and
//     wait for the TPALC_EV_CONF_OPEN indication before relying on the session.
//   * data: `tpal_send` on an open session; arriving data is a *stream* interrupt with the
//     session's `tpal_ind` ICI installed, read with `tpal_indication`.
//   * indications: remote interrupts whose code is one of the TPALC_EV_* values, each with the
//     session's `tpal_ind` ICI installed (CONF_OPEN, IND_OPEN, IND_CLOSE, IND_ABORT).
//   * close: `tpal_close` / `tpal_abort`, or - the connectionless idiom - a last application
//     packet whose `command` field is TPALC_CMD_CLOSE_CONFIRM, which closes the session as it
//     is handed to the transport.
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/packet/error.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/process.hpp"
#include "netlab/udp/constants.hpp"
#include "netlab/udp/inet_address.hpp"

namespace netlab::udp {

using process::Binder;
using process::FsmDef;
using process::KpResult;
using process::KpStatus;
using process::ObjId;
using process::Stathandle;

// A session handle. Dense and deterministic, never a pointer: the objid of the transport module
// the session runs over in the high half, a per-interface counter starting at 1 in the low half.
// 0 is the invalid handle, which is what an application sees when an open failed. Carrying the
// transport in the handle lets a later send or close be routed without a second handle.
using SessionId = std::uint64_t;
inline constexpr SessionId kNoSession = 0;
constexpr SessionId make_session_id(ObjId transport_module, std::uint32_t seq) {
    return (static_cast<SessionId>(transport_module) << 32) | seq;
}
constexpr ObjId session_transport(SessionId s) { return static_cast<ObjId>(s >> 32); }
// The `Transport ID` an ICI carries for that transport module (0 is NIL, so it is offset by one).
constexpr std::int64_t transport_id_of(ObjId transport_module) {
    return static_cast<std::int64_t>(transport_module) + 1;
}

// ---- simulation-wide TPAL tables ---------------------------------------------------------------

// One entry of the service registry: a server node told TPAL that it answers `service` on
// `port` over `protocol`, with a selection weight.
struct TpalService {
    std::string host;      // TPAL address of the serving node
    std::string protocol;  // "udp", "tcp", ...
    std::string service;   // service (application definition) name
    int port = TPALC_PORT_UNSPEC;
    double popularity = 0;
    int server_type = TPALC_SERVER_STANDALONE;
    ObjId tpal_module = process::kInvalidObjId;
    ObjId node = process::kInvalidObjId;
};

// One entry of the TPAL address map: the IP addresses behind a TPAL (node) name.
struct TpalAddress {
    std::string tpal_addr;
    InetAddress ipv4;
    InetAddress ipv6;
    ObjId tpal_module = process::kInvalidObjId;
    ObjId node = process::kInvalidObjId;
};

// The two tables every TPAL in a simulation shares. Iteration order is (owning tpal module
// objid, registration counter), never arrival order, so the order does not depend on the
// partition count or the thread count; for a model where each node registers once at init that
// is the order the reference implementation's chronological list has too.
class TpalGlobals {
public:
    void register_address(TpalAddress e);
    // Lookups answer by value: a pointer into the table would outlive the lock, and a node's
    // init may run on another thread than the lookup.
    std::optional<TpalAddress> address_by_name(std::string_view name) const;
    std::optional<TpalAddress> address_by_ip(const InetAddress& ip) const;

    void add_service(TpalService s);
    std::vector<TpalService> services() const;
    std::size_t service_count() const;

    void clear();

private:
    struct Key {
        ObjId module;
        std::uint64_t seq;
        auto operator<=>(const Key&) const = default;
    };
    mutable std::mutex mu_;
    std::map<std::string, TpalAddress, std::less<>> addrs_;
    std::map<Key, TpalService> services_;
    std::map<ObjId, std::uint64_t> seq_;
};

// The tables of one network. `register_udp` resets them, so a scenario always starts clean.
TpalGlobals& tpal_globals(process::Network& net);

// ---- module registration -----------------------------------------------------------------------

// Registers the UDP/TPAL packet and ICI formats and the process models `rip_udp_v3`,
// `tpal_v3` and `tpal_intf_udp_v3` on `net`, and clears the simulation-wide TPAL tables.
// Call once, before building the topology.
packet::Status register_udp(process::Network& net);

// ---- the application-facing interface -----------------------------------------------------------

struct ServiceRegistration {
    std::string protocol = kProtocolTcp;  // transport the service runs over
    std::string service_name;             // application definition name
    int port = TPALC_PORT_UNSPEC;
    double popularity = 10.0;  // the server's selection weight
    int server_type = TPALC_SERVER_STANDALONE;
};

struct OpenRequest {
    std::string protocol = kProtocolUdp;
    // Destination: a TPAL address, "" (a popularity-weighted random server of `service`),
    // "broadcast"/"mpls_broadcast", or the text form of a multicast group.
    std::string remote_address;
    std::string service;
    int remote_port = TPALC_PORT_UNSPEC;
    int local_port = TPALC_PORT_UNSPEC;
    int flags = TPALC_OPT_ACTIVE;
    int type_of_service = 0;  // -1 on a passive open: "as requested by the client"
    int sess_type = 0;        // 1 active, 2 passive (carried through to the indications)
    int application_type = -2;
    std::uint64_t application_id = 0;  // the application's own opaque session key
    bool want_indication = true;       // schedule TPALC_EV_CONF_OPEN on success
};

struct OpenResult {
    SessionId session = kNoSession;
    int local_port = TPALC_PORT_UNSPEC;
    int remote_port = TPALC_PORT_UNSPEC;
    std::string remote_address;
    bool ok() const { return session != kNoSession; }
};

// Fields of the `tpal_ind` ICI that accompanies every indication and every data delivery.
struct Indication {
    int event = TPALC_EV_UNKNOWN;  // the interrupt code; 0 for a data stream interrupt
    SessionId session = kNoSession;
    std::uint64_t application_id = 0;
    std::string remote_address;
    int remote_port = TPALC_PORT_UNSPEC;
    int sess_type = 0;
    int application_type = -1;
    std::int32_t interface_received = kIpv4AddrInvalid;
};

// All five calls run inside an application process's executive and address the node's `tpal`
// module by objid (`tpal_module_of(own_module)` finds it).

// Adds one service to the simulation-wide registry (a forced remote TPALC_CMD_SERV_REG).
KpStatus tpal_register_service(ObjId tpal_module, const ServiceRegistration& reg);

// Issues an OPEN. Synchronous: TPAL and the transport interface run nested inside this call and
// the result is read back out of the request ICI, so `ok()` already tells whether the session
// exists. A failed open leaves nothing behind.
KpResult<OpenResult> tpal_open(ObjId tpal_module, const OpenRequest& req);

// Hands one application packet to the session's transport. `remote_address` / `remote_port`
// name the destination of a session that does not have one yet (a passive session before its
// first datagram); leave them empty to use the session's own destination.
KpStatus tpal_send(ObjId tpal_module, SessionId session, packet::Packet pk, std::string remote_address = {},
                   int remote_port = TPALC_PORT_UNSPEC);

KpStatus tpal_close(ObjId tpal_module, SessionId session);
KpStatus tpal_abort(ObjId tpal_module, SessionId session);

// The indication carried by the current interrupt (a remote TPALC_EV_* interrupt, or a stream
// interrupt that delivers data). KpError::NotFound when no `tpal_ind` ICI is installed.
KpResult<Indication> tpal_indication();

// The `tpal` module of the node that owns `module`: the neighbour whose process registered the
// protocol label "tpal". KpError::NotFound when the node has no TPAL.
KpResult<ObjId> tpal_module_of(ObjId module);

// ---- the process models -------------------------------------------------------------------------

// Root TPAL process: owns the node's TPAL address, discovers the attached applications and
// transports, keeps the service registry and dispatches OPEN / CLOSE / ABORT requests to the
// transport interface child that serves the requested protocol.
class TpalRoot final : public process::Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    // One attached application module and the stream that reaches it.
    struct AppRec {
        ObjId objid = process::kInvalidObjId;
        int stream_idx = -1;
    };
    // One attached transport and the interface child that drives it.
    struct TransRec {
        std::string name;
        process::ProHandle intf{};
        int stream_idx = -1;  // output stream of tpal towards the transport module
        ObjId mod_objid = process::kInvalidObjId;
    };

    // What an OPEN hands to the transport interface child as its argument memory.
    struct OpenArg {
        AppRec app;
        std::string protocol;
    };

    const std::string& address() const { return tpal_addr_; }
    const std::vector<AppRec>& apps() const { return apps_; }
    const std::vector<TransRec>& transports() const { return transports_; }
    const TransRec* transport(std::string_view protocol) const;
    const AppRec* app(ObjId module) const;

private:
    void init_enter();
    void init_exit();
    void wait_exit();
    void reg_enter();
    void open_enter();
    void req_enter();
    void xport_enter();
    void error_trap_enter();
    bool cond_xport() const;
    bool cond_serv_reg() const;
    bool cond_open() const;
    bool cond_error() const;
    bool cond_req() const;

    // Popularity-weighted server choice over the registered services (op_dist_uniform over the
    // total weight, walked in registry order).
    std::optional<std::string> serv_select(const TransRec& trans, std::string_view host_class,
                                           std::string_view service, int port);

    std::string tpal_addr_;
    std::vector<AppRec> apps_;
    std::vector<TransRec> transports_;
    OpenArg cur_open_{};  // argument memory of the invocation in flight (stable address)
    ObjId own_mod_ = process::kInvalidObjId;
    ObjId own_node_ = process::kInvalidObjId;
    bool node_connected_ = true;

    enum class IciFmt { Unknown, Req, ServReg };
    IciFmt ici_fmt_ = IciFmt::Unknown;
    int intrpt_code_ = 0;
    std::optional<packet::Ici> ici_;
    // A stream interrupt whose source is one of the attached transports: the interface child of
    // that transport handles it (what a stream port registration does in the reference model).
    ObjId xport_source_ = process::kInvalidObjId;
    process::ProcessorModule::LogHandle log_{};
};

// UDP session interface: emulates sessions over connectionless UDP. One instance per node,
// created by TpalRoot as a child process.
class TpalIntfUdp final : public process::Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    struct Session {
        SessionId id = kNoSession;
        int flags = 0;
        std::string rem_addr;  // TPAL address of the peer; "" = not known yet
        int rem_port = TPALC_PORT_UNSPEC;
        int loc_port = TPALC_PORT_UNSPEC;
        int type_of_service = 0;
        int stream_idx = -1;  // stream from tpal to the owning application
        ObjId app_objid = process::kInvalidObjId;
        std::uint64_t application_id = 0;
        int sess_type = 0;
        int application_type = -2;
        InetAddress rem_ip;
        bool open() const { return (flags & TPALC_UDP_SESS_FLAG_OPEN) != 0; }
        bool active() const { return (flags & TPALC_UDP_SESS_FLAG_ACTIVE) != 0; }
        bool passive() const { return (flags & TPALC_UDP_SESS_FLAG_ACTIVE) == 0; }
        bool bound() const { return (flags & TPALC_UDP_SESS_FLAG_BOUND) != 0; }
    };

    const std::vector<Session>& sessions() const { return sessions_; }
    int current_port_counter() const { return cur_assigned_port_; }
    std::int64_t open_sessions() const { return num_udp_sessions_; }

private:
    void init_enter();
    void init_exit();
    void wait_exit();
    void open_enter();
    void data_snd_enter();
    void data_rcv_enter();
    void ind_enter();
    void req_enter();
    bool cond_data_req() const;
    bool cond_open_req() const;
    bool cond_data_ind() const;
    bool cond_indication() const;
    bool cond_request() const;

    static constexpr std::size_t kNoIndex = static_cast<std::size_t>(-1);

    void open_process(packet::Ici& req, const std::string& tpal_addr, int rem_port, int loc_port, int flags,
                      const TpalRoot::AppRec& app, int tos, bool send_indication);
    void data_send(packet::Packet pk, const InetAddress& remote_ip, std::size_t si);
    // Sessions are addressed by index, never by pointer: the vector grows while an open runs.
    std::size_t sess_from_port(const InetAddress& rem_addr, int rem_port, int loc_port, const packet::Packet* pk);
    std::size_t index_of(SessionId id) const;
    bool check_passive_open(int local_port) const;
    void write_session_count();
    packet::Ici make_app_ici(const Session& s) const;

    std::vector<Session> sessions_;
    int cur_assigned_port_ = kTpalMinAssignedPort;
    std::uint64_t next_session_seq_ = 0;
    std::int64_t num_udp_sessions_ = 0;
    bool passive_session_ = false;  // the last session lookup matched a passive candidate
    bool multicast_mode_enabled_ = true;
    bool ip_addr_found_ = false;
    InetAddress local_ipv4_;
    std::string tpal_addr_;

    // The transport this interface drives, found at init through the process registry.
    ObjId trans_mod_ = process::kInvalidObjId;
    int trans_out_strm_ = -1;  // output stream of tpal towards the udp module
    int trans_in_strm_ = -1;   // input stream of tpal fed by the udp module
    ObjId own_mod_ = process::kInvalidObjId;
    ObjId own_node_ = process::kInvalidObjId;

    // what `wait` decided about the current interrupt
    int ev_code_ = TPALC_EV_UNKNOWN;
    std::size_t cur_session_ = kNoIndex;
    std::optional<packet::Packet> wrapper_;  // the TPAL wrapper a data indication arrived in
    std::optional<packet::Packet> inner_;    // the application packet inside it
    std::optional<packet::Ici> ici_;
    std::int32_t rcvd_iface_v4_ = kIpv4AddrInvalid;

    Stathandle st_sessions_, st_snd_pk_, st_snd_byte_, st_snd_pk_sec_, st_snd_byte_sec_;
    Stathandle st_rcv_pk_, st_rcv_byte_, st_rcv_pk_sec_, st_rcv_byte_sec_, st_delay_;
    process::ProcessorModule::LogHandle log_{};
};

}  // namespace netlab::udp
