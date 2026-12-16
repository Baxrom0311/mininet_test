#pragma once
// The eight process models of spec-mpls.md section 1.1, written on netlab::process exactly as
// the reference model writes them: a static FSM table per model, executives and conditions bound
// by name, children created with op_pro_create and driven with op_pro_invoke, packets on
// streams, timers as self interrupts and scheduled calls.
//
//  | our class          | reference process model |
//  |--------------------|-------------------------|
//  | `MplsMgr`          | `mpls_mgr`              |
//  | `MplsLdpMgr`       | `mpls_ldp_mgr`          |
//  | `MplsDiscoveryMgr` | `mpls_discovery_mgr`    |
//  | `MplsSessionMgr`   | `mpls_session_mgr`      |
//  | `MplsLspMgr`       | `mpls_lsp_mgr`          |
//  | `MplsLdpTopo`      | `mpls_ldp_topo`         |
//  | `Rsvp`             | `rsvp`                  |
//  | `MplsConfig`       | `mpls_config`           |
//
// Transport: the reference LDP children speak to TPAL, which owns the UDP (discovery) and TCP
// (session) connections on port 646. Our port keeps the same shape -- every send is an ordinary
// `op_pk_send` on a stream and every arrival an ordinary stream interrupt -- but the stream is
// the one towards the peer's LDP module rather than towards a transport module, because the
// TPAL binding is not written yet (recorded as an open item in sim/docs/mpls.md). The session
// handle the reference model keeps in `adj.session_ici_ptr` is the adjacency's interface here,
// which is what picks the right connection.
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"
#include "netlab/mpls/forward.hpp"
#include "netlab/mpls/ldp.hpp"
#include "netlab/mpls/log.hpp"
#include "netlab/mpls/node.hpp"
#include "netlab/mpls/rsvp.hpp"

namespace netlab::mpls {

namespace model {
inline constexpr std::string_view mpls_mgr = "mpls_mgr";
inline constexpr std::string_view mpls_ldp_mgr = "mpls_ldp_mgr";
inline constexpr std::string_view mpls_discovery_mgr = "mpls_discovery_mgr";
inline constexpr std::string_view mpls_session_mgr = "mpls_session_mgr";
inline constexpr std::string_view mpls_lsp_mgr = "mpls_lsp_mgr";
inline constexpr std::string_view mpls_ldp_topo = "mpls_ldp_topo";
inline constexpr std::string_view rsvp = "rsvp";
inline constexpr std::string_view mpls_config = "mpls_config";
}  // namespace model

// ---- what IP hands to `mpls_mgr` (spec 1.2) --------------------------------------------------
// The reference `MplsT_Invoke_Info` is a type plus a void*; for a packet arrival the void* is the
// packet, and MPLS reads the rest out of the packet's routing-indication ICI. Ours carries the
// same information explicitly, so the manager never needs the IP accessors.
struct PacketArrival {
    packet::Packet* pkt = nullptr;  // moved out by the manager
    Invocation inv{};
    DgramView dg{};                 // in and out: the TTL the manager writes back
    ForwardResult result{};         // what the manager decided
};

struct InvokeInfo {
    InvokeType type = InvokeType::MplsC_Invoke_Invalid;
    PacketArrival* arrival = nullptr;
    // For MplsC_Invoke_Fail_Rec: the observer code and the object it concerns.
    int fail_rec_code = 0;
    process::ObjId fail_rec_object = process::kInvalidObjId;
    bool recovery = false;
};

// ---- one LDP-enabled link of the node --------------------------------------------------------
struct LdpLink {
    std::int32_t iface = kNoOutgoingInterface;
    std::int32_t out_strm = -1;
    std::int32_t in_strm = -1;
    std::string link_name;
    std::string peer_name;  // the node at the far end
    netaddr::Ipv4Address local_addr{};
    netaddr::Ipv4Address peer_addr{};
};

// ---- the node configuration the processes pick up --------------------------------------------
// In the reference model all of it comes out of the node's attribute tree and the simulation
// attributes; this struct is the seam, as `rtesupport::CoreSetup` is for the routing core.
struct MplsSetup {
    NodeData* data = nullptr;  // not owned: the scenario owns one per node
    process::ObjId ip_module = process::kInvalidObjId;
    process::ObjId ldp_module = process::kInvalidObjId;
    process::ObjId rsvp_module = process::kInvalidObjId;
    process::ObjId mpls_module = process::kInvalidObjId;
    // Interface <-> stream wiring of the MPLS data plane and of LDP.
    std::map<std::int32_t, std::int32_t> iface_out_strm;
    std::vector<LdpLink> ldp_links;

    // Simulation attributes (spec 18.2).
    double ldp_discovery_start_time = -1.0;
    double ldp_discovery_end_time = 250.0;
    double lsp_start_time = 150.0;
    double cspf_retry_timer = 45.0;
    std::int32_t lsp_signaling_protocol = MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP;
    std::int32_t mpls_config_log_limit = 64;
    std::int32_t mpls_ldp_log_limit = 128;

    // Node attributes (spec 18.3, 18.4, 18.5).
    bool mpls_status = false;  // `MPLS Parameters.Status`
    DiscoveryConfig discovery{};
    SessionConfig session{};
    bool ldp_status = false;
    double rsvp_waiting_time = 1.0;
    double rsvp_refresh_interval = 30.0;
    double rsvp_lifetime_multiplier = 3.0;
    double rsvp_blockade_multiplier = 1.0;
    bool rsvp_jitter = true;  // the 0.5 + uniform(0,1) scaling of spec 13.5
    bool rsvp_sim_efficiency = false;
};

// The seam between the attribute interfaces of attributes.hpp and `MplsSetup`, applied once by
// `mpls_mgr` when it initialises -- and so for every process of the node, because they share the
// one setup record. An attribute whose value differs from the default its model declared for it
// wins over the field `set_mpls_setup` installed; an absent attribute, or one still at its
// declared default, leaves the setup alone, so a scenario configured in C++ behaves exactly as it
// did before. Idempotent.
//
// Only the node-wide scalars are read. The tables -- `Interface Information`, `FEC
// Specifications`, `Traffic Trunk Definitions`, the LSP path objects -- are declared so that a
// tool can see them, and are still installed through `MplsSetup` and `NodeData`.
namespace attr {
void apply_attribute_overrides(process::ObjId module, MplsSetup& setup);
}  // namespace attr

void set_mpls_setup(process::ObjId module, MplsSetup setup);
void clear_mpls_setups();
MplsSetup* setup_of(process::ObjId module);

// ---- the LDP manager's shared state (spec 7.4) ------------------------------------------------
struct PendingRequest {
    std::int32_t label_space_iface = 0;
    std::vector<std::string> fecs;
};

struct LdpShared {
    NodeData* nd = nullptr;
    MplsSetup* setup = nullptr;
    std::string node_name;
    process::ObjId module = process::kInvalidObjId;
    std::shared_ptr<const packet::Format> pdu_fmt;
    AdjacencyTable adjacencies;
    std::map<std::string, LspInfo, std::less<>> lsps;  // keyed "<router>:<lsp_id>"
    std::int32_t local_lsp_id = 0;
    std::int32_t lsp_id_counter = 0;
    // The node's own `Message Id` sequence, shared by every LDP child of this manager. It is a
    // per-run counter, not the packet id, whose high bits are the partition number (spec 12.1).
    std::uint32_t message_id_counter = 0;
    std::uint32_t next_message_id() { return ++message_id_counter; }
    bool node_fail_status = false;
    process::ProHandle ldp_topo_prohandle{};
    // The pending label-request queue of spec 11.5, keyed "<peer>-<iface>" and drained from the
    // TAIL, i.e. last in first out, because that order decides the order on the wire.
    std::map<std::string, std::deque<PendingRequest>, std::less<>> pending_requests;

    // Diagnostics the tests read; never used for a decision.
    std::map<std::int32_t, std::uint64_t> sent, received;
    std::uint64_t discovery_children = 0;
    std::uint64_t targeted_children = 0;
    std::uint64_t session_children = 0;
    std::uint64_t lsp_children = 0;
    std::uint64_t operational_sessions = 0;
    std::vector<std::string> operational_order;
    std::uint64_t unknown_message_types = 0;
    std::uint64_t discarded_withdraws = 0;
    std::uint64_t adjacencies_torn_down = 0;

    std::uint64_t sent_count(LdpMessageType t) const;
    std::uint64_t received_count(LdpMessageType t) const;
    void count_sent(LdpMessageType t) { ++sent[static_cast<std::int32_t>(t)]; }
    void count_received(LdpMessageType t) { ++received[static_cast<std::int32_t>(t)]; }
    const LdpLink* link_of_iface(std::int32_t iface) const;
    const LdpLink* link_of_instrm(std::int32_t instrm) const;
    const LdpLink* link_of_peer(std::string_view peer) const;
};

// ---- the parent-to-child memory blocks (spec 1.3, 8.2, 9.1, 10.1, 11.2) ----------------------
struct LdpDiscoveryInfo {
    LdpShared* shared = nullptr;
    double interval_time = 20.0;
    double hold_time = 1000000.0;
    double start_time = 0;
    double end_time = 250.0;
    std::int32_t hello_mode = MplsC_LDP_No_Targeted_Hellos;
    // The reference child is given one outgoing and one incoming stream towards TPAL; ours is
    // given the links it sends on, because a link hello reaches every LDP-enabled interface.
    std::vector<std::int32_t> ifaces;
    std::string remote_name;  // empty = the broadcast (link-hello) child
};

struct LdpSessionInfo {
    LdpShared* shared = nullptr;
    SessionRole role = SessionRole::LDP_Session_Active;
    double keepalive_interval = -1.0;
    double hold_time = -1.0;
    LdpMgrCommand command = LdpMgrCommand::MplsC_LDP_Mgr_Internal_Init;
    std::optional<LdpIdentifier> local_id;
    std::optional<LdpIdentifier> remote_id;
    std::int32_t iface = kNoOutgoingInterface;
    packet::Packet* incoming = nullptr;  // the packet the manager is relaying
};

struct LspManagerInfo {
    LdpShared* shared = nullptr;
    LspIdentifier lsp_id;
    LdpIdentifier ldp_id;
    std::int32_t ldp_request = MPLSC_NON_EGRESS_ROUTER_REQUEST;
    TlvEr explicit_route;
    std::vector<std::string> advertised_fecs;
    double weight = 0;
    double end_time = -1.0;
    double bandwidth = 0;
    bool from_core_lsr = false;
    bool switchover = false;
    std::string old_lsp_name;
    std::int32_t upstream_iface = kNoOutgoingInterface;
    std::int32_t downstream_iface = kNoOutgoingInterface;
    std::int32_t downstream_label = MPLSC_Label_Invalid;
    LdpMgrCommand command = LdpMgrCommand::MplsC_LDP_Mgr_Internal_Init;
    packet::Packet* incoming = nullptr;
};

// The event the manager and the session child hand to the topology child (spec 11.2).
enum class LdpTopoEvent : std::int32_t {
    MplsC_LDP_Topo_Ev_None = 0,
    MplsC_LDP_Topo_Ev_Label_Request = 1,
    MplsC_LDP_Topo_Ev_Label_Release = 2,
    MplsC_LDP_Topo_Ev_Label_Mapping = 3,
    MplsC_LDP_Topo_Ev_Adjacency_Up = 4,
};

struct LdpTopoInfo {
    LdpShared* shared = nullptr;
    // The reference block names these two members the wrong way round and the child's own
    // initialisation swaps them back (spec 11.2); ours are named for what they are.
    std::int32_t out_strm = -1;
    std::int32_t in_strm = -1;
};

struct LdpTopoEventArg {
    LdpTopoEvent ev_type = LdpTopoEvent::MplsC_LDP_Topo_Ev_None;
    packet::Packet* incoming_packet = nullptr;
    HelloAdjacency* local_adj = nullptr;
};

// ---- mpls_mgr --------------------------------------------------------------------------------
class MplsMgr final : public process::Process, public ForwardHost {
public:
    static constexpr std::string_view kModelName = model::mpls_mgr;
    const process::FsmDef& fsm() const override;
    void bind(process::Binder& b) override;

    // ForwardHost
    SimTime now() const override;
    double uniform() override;
    void deliver_to_ip(packet::Packet pk, std::int32_t instrm) override;
    void forward_on_interface(packet::Packet pk, std::int32_t iface, netaddr::Ipv4Address next_hop,
                              std::int32_t traffic_class) override;
    void discard(packet::Packet pk, std::string_view reason) override;
    void stats_in(const Nhlfe& n, std::uint64_t bits) override;
    void stats_out(const Nhlfe& n, std::uint64_t bits, SimTime delay) override;

    // Diagnostics.
    bool cr_ldp_invoked() const { return cr_ldp_invoked_; }
    bool ingress_ler() const { return ingress_ler_; }
    std::size_t static_lsps_parsed() const { return static_lsps_parsed_; }
    const std::vector<std::string>& config_errors() const { return config_errors_; }

private:
    void init_enter();
    void pre_init_wait_enter();
    void init_wait_enter();
    void init_wait_exit();
    bool cond_fail_rec();
    void act_lsp_fail_rec();
    void act_packet_process();

    // `mpls_lsps_from_file_parse` (spec 6.2) and the traffic-engineering parse of step 3.
    bool parse_static_lsps();
    void parse_te_lsps();
    void register_lsp_statistics(process::ObjId lsp_objid);

    MplsSetup* setup_ = nullptr;
    NodeData* nd_ = nullptr;
    bool cr_ldp_invoked_ = false;
    bool ingress_ler_ = false;
    std::size_t static_lsps_parsed_ = 0;
    std::vector<std::string> config_errors_;
};

// ---- mpls_ldp_mgr ----------------------------------------------------------------------------
class MplsLdpMgr final : public process::Process {
public:
    static constexpr std::string_view kModelName = model::mpls_ldp_mgr;
    const process::FsmDef& fsm() const override;
    void bind(process::Binder& b) override;
    LdpShared& shared() { return *shared_; }

private:
    void init_enter();
    void init1_enter();
    void init2_enter();
    void init2_exit();
    void wait_exit();
    bool cond_init_complete();
    bool cond_mpls_mgr_complete();
    bool cond_open_ind();
    bool cond_sim_end();
    bool cond_fail_rec();
    void act_open_passive();
    void act_end_process();
    void act_check_source();
    // `mpls_ldp_mgr_timer_expires`: a hello or keepalive hold time ran out.
    void timer_expires();

    void discovery_init();
    void start_lsps();
    void start_lsp(process::ObjId lsp_objid);
    void incoming_packet_process();
    void hello_packet_process(packet::Packet& pk, std::int32_t iface);
    void keepalive_packet_process(packet::Packet& pk);
    void label_request_packet_process(packet::Packet& pk, std::int32_t iface);
    void label_mapping_packet_process(packet::Packet& pk, std::int32_t iface);
    void label_release_packet_process(packet::Packet& pk, std::int32_t iface);
    void notification_packet_process(packet::Packet& pk);
    process::ProHandle session_start(SessionRole role, const LdpIdentifier* local, const LdpIdentifier* remote,
                                     std::int32_t iface);
    void ldp_topo_start();
    void relay_to_topo(LdpTopoEvent ev, packet::Packet* pk, HelloAdjacency* adj);

    std::unique_ptr<LdpShared> shared_;
    MplsSetup* setup_ = nullptr;
    int lower_layer_inits_ = 0;
    bool registered_ = false;
    bool init2_done_ = false;
    DiscoveryConfig discovery_{};
    SessionConfig session_{};
    // The spare passive listener: there is always exactly one per transport, and the manager
    // re-arms it on every open indication.
    process::ProHandle passive_session_{};
};

// ---- mpls_discovery_mgr ----------------------------------------------------------------------
class MplsDiscoveryMgr final : public process::Process {
public:
    static constexpr std::string_view kModelName = model::mpls_discovery_mgr;
    const process::FsmDef& fsm() const override;
    void bind(process::Binder& b) override;

private:
    void init_enter();
    void open_enter();
    void open_exit();
    bool cond_estab();
    bool cond_hello_send();
    void act_hello_send();

    LdpDiscoveryInfo info_{};
    bool session_estab_ = false;
    std::int32_t common_tlv_index_ = -1;
};

// ---- mpls_session_mgr ------------------------------------------------------------------------
class MplsSessionMgr final : public process::Process {
public:
    static constexpr std::string_view kModelName = model::mpls_session_mgr;
    const process::FsmDef& fsm() const override;
    void bind(process::Binder& b) override;

private:
    void init_enter();
    void nonexist_enter();
    void nonexist_exit();
    void initialized_enter();
    void initialized_exit();
    void opensent_exit();
    void openrec_exit();
    void operational_enter();
    bool cond_session_estab();
    bool cond_error();
    bool cond_accept_init();
    bool cond_rcv_keepalive();
    bool cond_passive_role();
    bool cond_active_role();
    bool cond_keepalive();
    void act_send_keepalive();

    void init_msg_send();
    void keepalive_msg_send();
    void keepalive_schedule();
    void hello_adjacency_update();
    packet::Packet* relayed();

    LdpSessionInfo info_{};
    bool session_estab_ = false;
    bool error_transition_ = false;
    bool accept_init_message_ = false;
    bool rcvd_keepalive_message_ = false;
    bool self_woken_ = false;
    LdpIdentifier loc_id_{}, dest_id_{};
    // The identifier of an Initialization the passive side has read but not yet answered: the
    // reference model answers it in the same executive, but it needs its hello adjacency, which
    // our port looks up one activation later (the TPAL event the reference model gets for free).
    LdpIdentifier pending_init_id_{};
};

// ---- mpls_lsp_mgr ----------------------------------------------------------------------------
class MplsLspMgr final : public process::Process {
public:
    static constexpr std::string_view kModelName = model::mpls_lsp_mgr;
    const process::FsmDef& fsm() const override;
    void bind(process::Binder& b) override;

    // Transition codes (spec 10.1).
    static constexpr int NEW_TRANSITION = -1;
    static constexpr int LDP_MAPPING_TRUE = 1;
    static constexpr int LDP_RELEASE_TRUE = 2;
    static constexpr int LDP_INTERNAL_ERROR = 3;
    static constexpr int LDP_DEFAULT_TRANSITION = 4;

private:
    void init_enter();
    void idle_enter();
    void idle_exit();
    void response_exit();
    void estab_enter();
    void estab_exit();
    bool cond_ldp_mapping();
    bool cond_error();
    bool cond_ldp_request_1();
    bool cond_ldp_request_2();
    bool cond_label_release();
    bool cond_never();
    void act_default();

    void ldp_request_send();
    void ldp_mapping_send();
    void ldp_release_send();
    void notification_send(StatusCode code);
    bool resource_reserve();
    void resources_free();
    void trace_print(std::string_view what);

    LspManagerInfo info_{};
    int transition_ = NEW_TRANSITION;
    bool egress_ = false;
    std::int32_t incoming_label_ = MPLSC_Label_Invalid;
    bool reserved_ = false;
};

// ---- mpls_ldp_topo ---------------------------------------------------------------------------
class MplsLdpTopo final : public process::Process {
public:
    static constexpr std::string_view kModelName = model::mpls_ldp_topo;
    const process::FsmDef& fsm() const override;
    void bind(process::Binder& b) override;

private:
    void init_enter();
    void idle_exit();
    bool cond_message_rcvd();
    bool cond_redistribution();
    bool cond_adjacency_up();
    void act_packet_process();
    void act_label_refresh();
    void act_queued_send();

    void label_request_send(HelloAdjacency& adj, std::int32_t out_iface, const std::vector<std::string>& fecs);
    void label_request_packet_process(packet::Packet& pk, HelloAdjacency& adj);
    void label_mapping_packet_process(packet::Packet& pk, HelloAdjacency& adj);

    LdpTopoInfo info_{};
    LdpTopoEventArg ev_{};
    bool indirect_ = false;
    // Opened once in `init_enter`: a log built on the stack per event would restart its counter
    // every time, so the configured message limit would never be reached.
    MplsLog config_log_;
    MplsLog signaling_log_;
};

// ---- rsvp ------------------------------------------------------------------------------------
// One path and one resv state block. The reference process keeps four lists; ours keeps the two
// that matter for LSP signalling plus the blockade list, and the traffic-control state is the TE
// bandwidth counter of node.hpp.
struct PathState {
    rsvp::Session session;
    rsvp::Sender sender;
    rsvp::Tspec tspec;
    rsvp::ExplicitRoute explicit_route;
    std::optional<rsvp::LabelRequest> label_request;
    std::optional<rsvp::RecordRoute> record_route;
    netaddr::Ipv4Address previous_hop{};
    std::int32_t in_intf = kNoOutgoingInterface;
    std::vector<std::pair<std::int32_t, netaddr::Ipv4Address>> out_intf_list;
    // SimTime, not double seconds: the expiry is compared against the engine's clock and then
    // re-derived into a scheduled event, and a double of absolute simulated seconds stops being
    // exact as the run gets long (CONTRACT.md).
    SimTime exp_time{};
    bool local_only_flag = false;
    TunnelType mpls_tunnel_type = TunnelType::MplsC_Lsp_Tunnel;
    std::string lsp_name;
    process::ObjId lsp_objid = process::kInvalidObjId;
    std::vector<std::string> route_data;
};

struct ResvState {
    rsvp::Session session;
    rsvp::Sender sender;
    rsvp::Tspec flowspec;
    rsvp::Style style = rsvp::Style::RsvpC_Fixed_Filter;
    netaddr::Ipv4Address next_hop{};
    // The interface the Resv message arrived on, which is the interface the bandwidth was
    // reserved on and therefore the interface it has to be released on.
    std::int32_t resv_interface = kNoOutgoingInterface;
    // The label space `lsp_label` was taken from: the interface the Path arrived on. It is the
    // same as `resv_interface` only on a node with a global label space.
    std::int32_t label_iface = kNoOutgoingInterface;
    std::uint32_t lsp_label = 0;
    // True when THIS node allocated `lsp_label` out of its own label space, i.e. on a transit
    // LSR. At the head end `lsp_label` is the label the downstream hop handed us and at the
    // egress it is the null label, and neither may be given back here.
    bool owns_label = false;
    SimTime exp_time{};
    // True when this node's admission control actually took the bandwidth for this state. The
    // egress answers a session without reserving anything, so a release must not guess from the
    // flowspec alone or the counter would go negative on a teardown.
    bool reserved = false;
    std::string lsp_name;
    process::ObjId lsp_objid = process::kInvalidObjId;
};

struct BlockadeState {
    rsvp::Session session;
    rsvp::Sender sender;
    SimTime exp_time{};
};

class Rsvp final : public process::Process {
public:
    static constexpr std::string_view kModelName = model::rsvp;
    const process::FsmDef& fsm() const override;
    void bind(process::Binder& b) override;

    // Diagnostics the tests read.
    const std::vector<PathState>& path_states() const { return path_states_; }
    const std::vector<ResvState>& resv_states() const { return resv_states_; }
    const std::vector<BlockadeState>& blockade_states() const { return blockade_states_; }
    double refresh_timer() const { return refresh_timer_; }
    std::uint64_t path_sent() const { return path_sent_; }
    std::uint64_t resv_sent() const { return resv_sent_; }
    std::uint64_t resv_err_sent() const { return resv_err_sent_; }
    std::uint64_t setup_attempts() const { return setup_attempts_; }
    std::uint64_t successful_resv() const { return number_success_resv_; }
    std::uint64_t rejected_resv() const { return number_reject_resv_; }
    std::uint64_t path_tear_sent() const { return path_tear_sent_; }
    std::uint64_t resv_tear_sent() const { return resv_tear_sent_; }
    // Path messages dropped because the session named no LSP; see `act_process_path_msg`.
    std::uint64_t non_te_sessions_ignored() const { return non_te_sessions_ignored_; }
    const std::vector<std::string>& switchover_log() const { return switchover_log_; }

private:
    void init1_enter();
    void init2_exit();
    void idle_exit();
    bool cond_ip_or_mpls_notif();
    bool cond_path();
    bool cond_resv();
    bool cond_wait();
    bool cond_send_label();
    bool cond_fail_rec();
    bool cond_refresh();
    bool cond_err_confirm();
    bool cond_sender();
    bool cond_tear();
    void act_process_path_msg();
    void act_process_resv_msg();
    void act_send_label();
    void act_lsp_fail_rec();
    void act_send_refresh_msg();
    void act_process_err_con_msg();
    void act_sender_start_session();
    void act_process_tear_msg();

    void sv_init();
    void refresh_schedule();
    void lsps_sort_and_schedule();
    void send_label_request(process::ObjId lsp_objid, rsvp::IntrptCode code);
    void start_lsp_switchover(process::ObjId lsp_objid, int reason);
    bool path_state_build(PathState& ps, const PathObject& lsp);
    void msg_send(rsvp::MessageType type, const rsvp::MessageFields& f, std::int32_t iface,
                  netaddr::Ipv4Address next_hop);
    // This node's own configured link on one interface, i.e. where its own address comes from.
    const LdpLink* link_of_iface(std::int32_t iface) const;
    void write_state_counters();
    // `rsvp_pstate_tear_for_lsp` and the two tear handlers all unwind the same way: drop the
    // local state, pass the tear on, and give back what the reservation took.
    // Sends a PathTear for `ps` on every interface of its outgoing list.
    void path_tear_send(const PathState& ps);
    // Sends a ResvTear for `rs` upstream, towards `rs.next_hop` on `rs.resv_interface`.
    void resv_tear_send(const ResvState& rs, std::int32_t iface, netaddr::Ipv4Address next_hop);
    // Gives back everything one resv state holds: the reserved bandwidth on its reservation
    // interface, the label it allocated for the upstream hop, and that label's ILM binding.
    void release_reservation(const ResvState& rs);
    // Removes every resv state of `lsp_name`, releasing each one. Returns how many went.
    std::size_t resv_states_release(std::string_view lsp_name);
    // `rsvp_pstate_tear_for_lsp`: drops this node's state for one LSP, PathTears it downstream so
    // the rest of the LSP unwinds, and gives back what the reservation held. Used both when the
    // LSP reaches its configured end time and when a failed setup is abandoned.
    void lsp_teardown(process::ObjId lsp_objid);
    // Cancels this LSP's pending setup timer, if it still has one.
    void retry_timer_cancel(process::ObjId lsp_objid);
    // `rsvp_tcstate_update` for an expiring state: for an LSP session the reference model's
    // traffic-control update returns at once and frees nothing, so an expired LSP reservation
    // only ever goes through a tear. Kept as a named step so the two paths stay distinguishable.
    void tcstate_update_on_expiry(const ResvState& rs);

    MplsSetup* setup_ = nullptr;
    NodeData* nd_ = nullptr;
    bool rsvp_status_ = false;
    bool mpls_initialized_ = false;
    bool ingress_ler_ = false;
    bool lsps_exist_ = false;
    double refresh_timer_ = 30.0;
    double lifetime_multiplier_ = 3.0;
    double blockade_multiplier_ = 1.0;
    double waiting_time_ = 1.0;
    std::uint64_t number_success_resv_ = 0, number_reject_resv_ = 0;
    std::uint64_t path_sent_ = 0, resv_sent_ = 0, resv_err_sent_ = 0, setup_attempts_ = 0;
    std::uint64_t path_tear_sent_ = 0, resv_tear_sent_ = 0;
    std::uint64_t non_te_sessions_ignored_ = 0;
    // Opened once in `sv_init`, so the configured message limit is actually reached.
    MplsLog signaling_log_;
    // The setup (retry) timer of each LSP this node is the head end of, armed when the Path goes
    // out and cancelled when the Resv comes back: an established LSP must not be torn down and
    // re-signalled one retry timer after it came up (spec 15.9).
    std::map<process::ObjId, process::Evhandle> retry_events_;
    std::vector<PathState> path_states_;
    std::vector<ResvState> resv_states_;
    std::vector<BlockadeState> blockade_states_;
    std::vector<std::string> switchover_log_;
    std::map<std::string, process::Stathandle, std::less<>> stats_;
    std::shared_ptr<const packet::Format> fmt_;
    // The message currently being handled.
    std::optional<rsvp::MessageType> message_type_;
    rsvp::MessageFields fields_{};
    std::int32_t in_interface_ = kNoOutgoingInterface;
    int event_code_ = 0;
};

// ---- mpls_config -----------------------------------------------------------------------------
// The single processor module of the `MPLS_Config` utility node: it holds the network-wide FEC
// specifications, traffic-trunk profiles, EXP maps and the LSP specification file (spec 18.1)
// and publishes them in the process registry so every node's MPLS process can find them.
struct MplsConfigData {
    std::vector<FecInfo> fec_specifications;
    std::vector<TrafficTrunk> traffic_trunk_profiles;
    ExpPhbMap exp_to_phb;                 // `EXP <--> PHB`, default Standard Mappings
    ExpPhbMap exp_to_drop_precedence;     // `EXP <--> Drop Precedence`
    std::string lsp_specification_file;   // `Not Used` by default
    PathList* paths = nullptr;            // the LSPs the specification file names
};

void set_mpls_config(process::ObjId module, MplsConfigData data);
MplsConfigData* mpls_config_of(process::ObjId module);

class MplsConfig final : public process::Process {
public:
    static constexpr std::string_view kModelName = model::mpls_config;
    const process::FsmDef& fsm() const override;
    void bind(process::Binder& b) override;

private:
    void init_enter();
    MplsConfigData* data_ = nullptr;
};

// Registers all eight models and the two packet formats.
void register_models(process::ProcessModelRegistry& reg);
void register_all_formats(packet::FormatRegistry& reg);

}  // namespace netlab::mpls
