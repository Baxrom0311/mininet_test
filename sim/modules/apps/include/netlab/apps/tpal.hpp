#pragma once
// TPAL: the Transport Protocol Adaptation Layer the application layer talks to (spec 5).
//
// Applications never talk to UDP or TCP: they ask TPAL to open a session to a symbolic server
// name for a named service, send application packets on their stream to the `tpal` module with
// the session's request ICI installed, and receive remote interrupts (CONF_OPEN, IND_OPEN,
// IND_CLOSE, IND_ABORT) plus stream packets with the session's indication ICI installed.
//
// The transport below TPAL is pluggable: `TpalTransport` is the interface a transport interface
// child implements, and `DirectDelivery` is the built-in `ddp` transport ("Direct Delivery",
// spec 2), which hands the wrapper packet straight to the peer node's `tpal` module over a
// stream. The `udp` and `tcp` modules contribute `tpal_intf_udp_v3` / `tpal_intf_tcp_v3`
// through the same interface; see sim/docs/spec-udp-apps.md section 5 and the reconciliation
// note there.
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/apps/config.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/process.hpp"

namespace netlab::apps::tpal {

// Commands (`TPALC_CMD_*`) and event codes (bit masks, spec 5.1).
inline constexpr int kCmdOpen = 1;
inline constexpr int kCmdClose = 2;
inline constexpr int kCmdAbort = 3;
inline constexpr int kCmdServReg = 4;
inline constexpr int kCmdCloseConfirm = 5;
inline constexpr int kCmdRemoteDataRequest = 6;

inline constexpr int kEvReq = 0x01;
inline constexpr int kEvInd = 0x02;
inline constexpr int kEvConf = 0x04;
inline constexpr int kEvFinReceive = 0x08;
inline constexpr int kEvOpen = 0x10;
inline constexpr int kEvData = 0x20;
inline constexpr int kEvClose = 0x40;
inline constexpr int kEvAbort = 0x80;
inline constexpr int kEvIndOpen = kEvInd | kEvOpen;          // 0x12
inline constexpr int kEvIndData = kEvInd | kEvData;          // 0x22
inline constexpr int kEvIndClose = kEvInd | kEvClose;        // 0x42
inline constexpr int kEvIndAbort = kEvInd | kEvAbort;        // 0x82
inline constexpr int kEvIndFinReceive = kEvInd | kEvFinReceive;  // 0x0A
inline constexpr int kEvConfOpen = kEvConf | kEvOpen;        // 0x14
inline constexpr int kEvConfClose = kEvConf | kEvClose;      // 0x44
inline constexpr int kEvReqOpen = kEvReq | kEvOpen;          // 0x11
inline constexpr int kEvReqData = kEvReq | kEvData;          // 0x21
inline constexpr int kEvReqClose = kEvReq | kEvClose;        // 0x41
inline constexpr int kEvReqAbort = kEvReq | kEvAbort;        // 0x81

inline constexpr std::int32_t kFlagActive = 1;
inline constexpr std::int32_t kFlagPassive = 2;
inline constexpr std::int32_t kFlagExpeditedData = 4;
inline constexpr std::int32_t kPortUnspec = -1;
inline constexpr std::int64_t kSessionNil = -1;
inline constexpr std::int32_t kEphemeralPortStart = 1024;
inline constexpr std::int32_t kSessTypeActive = 1;
inline constexpr std::int32_t kSessTypePassive = 2;

inline constexpr std::string_view kFmtReq = "tpal_req";
inline constexpr std::string_view kFmtInd = "tpal_ind";
inline constexpr std::string_view kFmtServReg = "tpal_serv_reg";
inline constexpr std::string_view kFmtDdpCmd = "tpal_ddp_cmd";
inline constexpr std::string_view kProtoDdp = "ddp";
inline constexpr std::string_view kRandomHost = "";  // an unspecified Remote Address

void register_formats(packet::FormatRegistry& reg);

// ---- what a session looks like inside TPAL ----------------------------------------------------

struct Session {
    std::int64_t id = kSessionNil;
    bool open = false;
    bool active = false;
    bool bound = false;  // a passive session sharing another passive session's local port
    std::string protocol;
    std::string service;
    std::string remote_address;
    std::int32_t remote_port = kPortUnspec;
    std::int32_t local_port = kPortUnspec;
    std::int32_t tos = 0;
    std::int64_t application_id = 0;
    std::int32_t application_type = -2;
    std::int32_t sess_type = 0;
    ObjId app_module = kInvalidObjId;
    int app_out_stream = -1;  // output stream of the tpal module towards that application
    // Output stream of the tpal module towards the peer's tpal module, resolved once when the
    // session learns its remote address. Resolving it per packet meant one lookup in the
    // process-wide AppsEnv address map - behind a single mutex - for every application packet
    // in the simulation, which made the packet path scale negatively with the thread count.
    int peer_out_stream = -1;
    std::uint64_t sent_packets = 0, received_packets = 0;
};

class TpalRoot;

// What TPAL learned while processing an OPEN (see TpalRoot::last_open).
struct OpenResultData {
    std::int64_t session_id = kSessionNil;
    std::string remote_address;
    std::int32_t remote_port = kPortUnspec;
    std::int32_t local_port = kPortUnspec;
};

// A transport interface child: it carries one application packet of a session to the peer TPAL.
class TpalTransport {
public:
    virtual ~TpalTransport() = default;
    virtual std::string protocol() const = 0;
    // Called inside the TPAL module's invocation. `wrapper` is a zero-size packet whose payload
    // is the application packet (so TPAL has its own creation timestamp, spec 5.4).
    virtual process::KpStatus send(TpalRoot& root, const Session& s, packet::Packet wrapper) = 0;
    // An active open: the transport may refuse (returns false) or complete instantly (UDP/DDP).
    virtual bool open(TpalRoot& root, Session& s) = 0;
    virtual void close(TpalRoot& root, Session& s) { (void)root; (void)s; }

    // Who sent an arriving transport packet, as the ICI installed with it says.
    struct Arrival {
        std::string src_address;  // the peer's TPAL address
        std::int32_t src_port = kPortUnspec;
        std::int32_t dest_port = kPortUnspec;
        std::int32_t tos = 0;
    };
    // True when a stream interrupt arriving from `src_module` carries transport data of this
    // transport rather than a request from an application. TPAL's own classification - "a
    // stream from another `tpal` module is transport data, anything else is an application" -
    // is right for Direct Delivery only: UDP and TCP sit in a module of the SAME node, so their
    // interface child has to claim that stream. Default false, so `ddp` keeps its own rule.
    virtual bool owns_input(ObjId src_module) const {
        (void)src_module;
        return false;
    }
    // Reads the sender's identity out of the ICI installed with an arriving packet this
    // transport owns. The default is the `tpal_ddp_cmd` layout (`src_addr` already holds the
    // peer's TPAL address); a transport that names the peer by a network address translates
    // here, so that TPAL keeps matching sessions on TPAL addresses only.
    virtual Arrival read_arrival(const packet::Ici& ici) const;
};

// `ddp`: Direct Delivery. The wrapper packet is sent on the output stream of our `tpal` module
// that leads to the destination node's `tpal` module, so it bypasses every protocol layer; the
// stream delay models the network latency and is the kernel lookahead when the two nodes are in
// different partitions.
class DirectDelivery final : public TpalTransport {
public:
    std::string protocol() const override { return std::string(kProtoDdp); }
    process::KpStatus send(TpalRoot& root, const Session& s, packet::Packet wrapper) override;
    bool open(TpalRoot& root, Session& s) override;
};

// ---- the `tpal_v3` root process ---------------------------------------------------------------

const process::FsmDef& tpal_table();

class TpalRoot final : public process::Process {
public:
    explicit TpalRoot(EnvPtr env);
    const process::FsmDef& fsm() const override { return tpal_table(); }
    void bind(process::Binder& b) override;

    const std::string& address() const { return address_; }
    AppsEnv& env() const { return *env_; }
    // Output stream of this module towards the `tpal` module of the node whose TPAL address is
    // `a`, or -1 when there is none.
    int peer_stream(std::string_view a) const;
    // True when a transport interface child for `protocol` is attached. Usable before the run
    // (the root process exists as soon as the module does), so `load_configuration` can skip
    // the services of an unattached transport exactly as the SERV_REG handler does (spec 5.1).
    bool implements(std::string_view protocol) const;
    // Delivers an application packet to the session's application module with the session's
    // indication ICI installed (spec 5.5).
    process::KpStatus deliver_to_application(Session& s, packet::Packet pk, std::int32_t src_port);
    Session* session(std::int64_t id);
    // Live sessions by id (ascending id == creation order). A closed session is erased, so the
    // container holds the *open* sessions, not every session ever created.
    const std::map<std::int64_t, Session>& sessions() const { return sessions_; }
    // The result of the last OPEN this module processed. OPNET hands the result back by writing
    // into the caller's ICI, which is a shared pointer there and copy-on-write here, so the
    // application-side helper reads it from the TPAL process right after the forced remote
    // interrupt returns - the same synchronous semantics without a shared mutable ICI.
    const OpenResultData& last_open() const { return last_open_; }

    // Attaches a transport interface child. Called by the scenario builder before the run (the
    // process exists as soon as the module does), the way a node model adds a
    // `tpal_intf_<protocol>_v3` module. A protocol that is already attached is kept.
    void attach_transport(std::unique_ptr<TpalTransport> t);

    // The ten session statistics of spec 5.7, one set per transport protocol (group name =
    // the protocol in upper case, e.g. "UDP.Session Delay (sec)", "DDP.Session Delay (sec)").
    struct SessionStats {
        Stathandle sessions, send_pk, send_by, send_pks, send_bys;
        Stathandle recv_pk, recv_by, recv_pks, recv_bys, delay;
    };
    SessionStats& stats_for(std::string_view protocol);
    void stat_session_count(std::string_view protocol);

private:
    void init_enter();
    void wait_exit();
    void reg_enter();
    void open_enter();
    void req_enter();
    void data_send_enter();
    void data_receive_enter();
    void error_trap_enter();
    bool is_serv_reg() const { return event_ == Ev::ServReg; }
    bool is_open() const { return event_ == Ev::Open; }
    bool is_req() const { return event_ == Ev::Req; }
    bool is_data_send() const { return event_ == Ev::DataSend; }
    bool is_data_receive() const { return event_ == Ev::DataReceive; }
    bool is_error() const { return event_ == Ev::Error; }

    TpalTransport* transport(std::string_view protocol);
    // Builds the session's `tpal_ind` ICI, installs it and schedules the remote interrupt `code`
    // to the session's application module at the current time.
    void notify_application(const Session& s, int code, std::int32_t remote_port_override = -2);
    std::int32_t next_local_port();
    std::int64_t new_session_id();
    Session* session_for_incoming(std::int32_t local_port, std::int32_t remote_port, std::string_view remote);

    enum class Ev { None, ServReg, Open, Req, DataSend, DataReceive, Error };

    // Resolves and caches `peer_out_stream` for a session that has just learned its remote
    // address; returns the stream index.
    int bind_peer_stream(Session& s);
    void erase_session(std::int64_t id);

    EnvPtr env_;
    std::string address_;
    Ev event_ = Ev::None;
    // Open sessions by id. A closed record is erased at the end of the CLOSE handling, so
    // neither the per-packet lookups nor the memory grow with the number of sessions the run
    // has ever opened (spec 5.3 recycles the record; erasing it is the same observable thing,
    // since a late packet for a closed session is refused either way).
    std::map<std::int64_t, Session> sessions_;
    // Local ports in use by an open session, with the number of sessions sharing each (a
    // passive BOUND session shares another passive session's binding).
    std::map<std::int32_t, int> port_use_;
    std::int64_t session_counter_ = 0;
    std::int32_t ephemeral_ = kEphemeralPortStart;
    std::vector<std::unique_ptr<TpalTransport>> transports_;
    // applications: module -> output stream index of this module towards it
    std::map<ObjId, int> app_streams_;
    // peers: the `tpal` module of another node -> our output stream index towards it
    std::map<ObjId, int> peer_by_module_;
    std::vector<int> peer_in_streams_;  // input stream indices that carry peer traffic
    // the event being processed
    std::int64_t ev_session_ = kSessionNil;
    std::optional<packet::Ici> ev_ici_;
    int ev_strm_ = -1;
    // The transport that claimed the arriving stream, or nullptr for a Direct Delivery peer.
    // Only valid inside the handling of one stream interrupt.
    TpalTransport* ev_transport_ = nullptr;
    std::map<std::string, SessionStats, std::less<>> stats_;
    std::map<std::string, std::uint64_t, std::less<>> open_sessions_;
    OpenResultData last_open_{};
};

// ---- application-side helpers (`tpal_app_support.ex.c` equivalents, spec 6.4) ----------------

struct OpenRequest {
    bool active = true;
    std::string remote_address;  // empty = "random host"
    std::string service;
    std::int32_t remote_port = kPortUnspec;
    std::int32_t local_port = kPortUnspec;
    std::string protocol = "tcp";
    std::int32_t tos = 0;
    std::int64_t application_id = 0;
    std::int32_t application_type = -2;
};

struct OpenResult {
    std::int64_t session_id = kSessionNil;
    packet::Ici req_ici;
    std::string remote_address;
    std::int32_t local_port = kPortUnspec;
    bool ok() const { return session_id != kSessionNil; }
};

// Creates the `tpal_req` ICI, installs it and forces a remote OPEN on the `tpal` module; the
// result's `session_id` is NIL when the open failed (the caller then destroys itself).
process::KpResult<OpenResult> session_open(ObjId tpal_module, const OpenRequest& r);
// Sends one application packet on `out_stream` (the application's stream to `tpal`) with the
// session's request ICI installed. `forced` delivers it to the `tpal` module synchronously
// (`op_pk_send_forced`): an application that closes the session in the same executive must use
// it, or TPAL would process the queued stream interrupt after the session is already closed and
// drop the packet (spec 5.4, 10.2).
process::KpStatus session_send(packet::Packet pk, int out_stream, const packet::Ici& req_ici, bool forced = false);
// A `tpal_req` ICI that names an existing session: what a passive (server) session needs in
// order to send on a session it did not open itself.
process::KpResult<packet::Ici> make_session_ici(std::int64_t session_id);
// Forces a remote CLOSE (or ABORT) on the `tpal` module for that session.
process::KpStatus session_close(ObjId tpal_module, const packet::Ici& req_ici, bool abort = false);
// Registers one service with TPAL (`tpal_serv_reg` + forced remote SERV_REG).
process::KpStatus service_register(ObjId tpal_module, const ServiceRecord& r);

// The `tpal` module of `node` (through the process registry).
process::KpResult<ObjId> find_tpal_module(ObjId node);

// `tpal_serv_select`: a popularity-weighted choice among the services registered under that
// (service, protocol). Draws U(0, total popularity) from the calling process's RNG stream.
process::KpResult<ServiceRecord> serv_select(const AppsEnv& env, std::string_view service,
                                             std::string_view protocol);
// `app_server_name_select`: draws U(0,1) and walks the application's actual-server list with
// normalised weights (spec 6.4, 7.4).
struct ActualServer {
    std::string name;
    double weight = 1;
};
process::KpResult<std::string> server_name_select(const std::vector<ActualServer>& servers);

}  // namespace netlab::apps::tpal
