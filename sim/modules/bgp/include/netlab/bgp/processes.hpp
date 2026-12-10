#pragma once
// spec-bgp.md sections 3, 4, 5, 6 and 12.5: the two process models.
//
//  * `bgp` (`Bgp`) -- the speaker: 12 states, 25 transitions (3.2). One per node. It owns the
//    Loc-RIB, the connection list, the statistics, the attribute parsing, the redistribution,
//    the decision process and the demultiplexing of received TCP data to the right child.
//  * `bgp_conn` (`BgpConn`) -- one dynamic child per configured neighbour: 7 states, 17
//    transitions (4.2), the three timers plus the Restart timer, and the TCP connection.
//
// BGP has no ICI formats of its own (1.2): the parent and the child share one mutable
// `ConnInfo`, and a message hand-off is a plain `IntrptInfo` passed as argument memory.
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/bgp/pipeline.hpp"
#include "netlab/bgp/session.hpp"
#include "netlab/ip/routing_api.hpp"
#include "netlab/ip/types.hpp"
#include "netlab/process/process.hpp"
#include "netlab/rng/generator.hpp"
#include "netlab/tcp/api.hpp"

namespace netlab::bgp {

// 19.3: the interrupt codes BGP sees from the IP module, in our numbering.
inline constexpr int IPC_EXT_RTE_REMOTE_INTRPT_CODE = ip::kCodeRedistribute;  // -100
inline constexpr int IPC_INTRPT_TYPE_LINK_FAIL = ip::kCodeLinkFail;           // -9001
// Every observer code is below this; the speaker's FAST_EXTERNAL_FALLOVER condition tests it.
inline constexpr int IPC_OBSERVER_INTRPT_LIMIT = -9000;
// The wake-up codes `ip_dispatch` uses: 0 = operate, 1 = the forwarding table will be imported.
inline constexpr int IP_OPERATE = 0;
inline constexpr int IP_IMPORT_TABLE = 1;

// `BgpT_Intrpt_Info` (1.1): the second hand-off structure, passed as argument memory.
struct IntrptInfo {
    PacketType msg_type = PacketType::None;
    packet::Packet* msg_pkptr = nullptr;
};

// The node configuration the speaker picks up when it starts, the way `rtesupport::CoreSetup`
// is the routing core's seam. In a full node this is what the attribute tree parses into.
struct BgpSetup {
    BgpConfig config;
    // 3.2: `disabled` is set only by the router-id / interface-count test, never by the
    // `Status` attribute.
    netaddr::Ipv4Address router_id{};
    std::size_t interface_count = 1;
    AsNumber as_number = BGPC_DEFAULT_AS_NUMBER;
    // One of the node's IP interfaces: its own address and the length of the network it is on.
    // Used for the own-interface filter of 9.4 and, in 6.4, to answer "the local address the
    // transport chose for this connection" -- which in a correctly configured node is this
    // node's address on the network that reaches the peer.
    struct InterfaceAddr {
        netaddr::Ipv4Address address{};
        unsigned prefix_length = 24;
        netaddr::Ipv4Prefix network() const { return netaddr::Ipv4Prefix{address, prefix_length}; }
    };
    std::vector<InterfaceAddr> interfaces;
    // 14.3: the node's first loopback, which an external-AS stub also advertises.
    std::optional<netaddr::Ipv4Address> first_loopback;
    // 14.3: the route file of each neighbour row, by row index.
    std::vector<std::vector<std::string>> route_file_lines;
    bool mpls_enabled = false;
    // Attach to the node's `ip` module through RouteApi. Off in a unit test that has no IP.
    bool use_route_api = true;
};

void set_bgp_setup(process::ObjId module, BgpSetup setup);
void clear_bgp_setups();

// What the speaker owns. Reachable while the simulation runs, for tests and diagnostics.
struct SpeakerRuntime {
    LocalSystemInfo local;
    Stats stats;
    tcp::TcpApi tcp;
    BgpSetup setup;
    rtesupport::PolicyEngine policy;
    ip::RouteApi route_api;
    tcp::TcpApi::Connection passive{};
    bool disabled = false;
    SpeakerState state = SpeakerState::Init;
    // Diagnostics the acceptance tests read.
    std::size_t messages_sent = 0;
    std::size_t messages_received = 0;
    std::size_t notifications_sent = 0;
    std::size_t updates_sent = 0;
    std::size_t open_indications_rejected = 0;
    std::size_t passive_rearms = 0;
    std::size_t children_created = 0;
    std::size_t children_destroyed = 0;
    // 3.6: peer ids come from one monotonically increasing counter and are never reused, because
    // a route's `local_adv_receive_peer_id`, a child's report code and the Adj-RIB-Out ownership
    // test are all keyed on them. The reference's counter is pre-incremented, so its first
    // configured peer is 1 and ours is 0; nothing outside the module reads the value, and both
    // satisfy the ">= BGPC_INITIAL_PEER_ID means a real peer" test.
    int next_peer_id = BGPC_INITIAL_PEER_ID;
    std::size_t scan_passes = 0;
    // 12.4: how many of those passes got past the "the FIB changed within one scan period"
    // early-out and actually walked the `network` routes and the neighbour list.
    std::size_t scan_bodies = 0;
    std::size_t convergence_events = 0;
    std::size_t half_closed_drops = 0;
};

SpeakerRuntime* speaker_of(process::ObjId module);

// ---- the speaker -------------------------------------------------------------------------------

class Bgp final : public process::Process {
public:
    ~Bgp() override;
    static constexpr std::string_view kModelName = "bgp";
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    SpeakerRuntime* runtime() const { return rt_.get(); }

    // 9.7 / 14.5: which of IP's two BGP route protocols a route belongs to. The reference reads
    // it off the route's ADMINISTRATIVE DISTANCE, never off the advertising AS, and the add /
    // update / delete decision of `unfeasible_routes_process` and `reachable_rte_process` is made
    // on the same quantity -- so the two can never disagree about which entry IP holds.
    static ip::RouteProto route_proto_of(const RteEntry& e, int ibgp_admin_distance) {
        return e.admin == ibgp_admin_distance ? ip::RouteProto::Ibgp : ip::RouteProto::Bgp;
    }

private:
    // states
    void init_enter();
    void init_exit();
    void create_connection_enter();
    void active_enter();
    void active_exit();
    void receive_enter();
    void data_arrival_enter();
    void update_message_enter();
    void open_indication_enter();
    void open_confirm_enter();
    void node_failure_enter();
    void disabled_enter();
    // transition actions
    void dec_num_pkts();
    void rtr_id_log();
    void ext_rte_ind_active();
    void ext_rte_ind_init_too();
    void node_recovery_handle();
    void fast_fail_notify();
    // conditions
    bool enabled() const;
    bool is_disabled() const;
    bool import_table() const;
    bool bgp_start() const;
    bool ip_rte_ind() const;
    bool bgp_child_ind() const;
    bool tcp_open_ind() const;
    bool tcp_intrpt() const;
    bool tcp_pk_rcvd() const;
    bool bgp_message() const;
    bool update_rcvd() const;
    bool processing_done() const;
    bool node_failure() const;
    bool restart() const;
    bool fast_external_fallover() const;

    // helpers
    void collect_child_withdrawals(ConnInfo& conn);
    // `Active`'s exit executives: a child reports that its session went away and parked a
    // withdrawal list in the shared record. The interrupt CODE is the calling peer id.
    void child_report(int calling_peer_id);
    void propagate_after_child(ConnInfo& conn, std::vector<MpPrefix>* withdrawn);
    bool collision_clear(ConnInfo& neu, ConnInfo& dup);
    ConnInfo* duplicate_connection_find(netaddr::Ipv4Address remote_bgp_id, bool locally_initiated);
    void neighbor_connection_close(ConnInfo& conn);
    void neighbor_connection_delete(int tcp_conn_id);
    // 3.6: the same by identity, for the inbound-open path, where the record to remove is in hand
    // as a pointer and its tcp_connection_id may still be the unset -1.
    void neighbor_connection_delete(const ConnInfo* which);
    void create_children();
    // 5.5: installs the connection's MRAI send event, as a procedure call that invokes the child.
    void install_mrai_hook(const ConnInfoPtr& conn);
    void passive_transport_conn_open();
    void arm_periodic_scan();
    // 12.4: the scan reschedules itself every period, unconditionally.
    void rearm_scan(double period);
    void run_scan(double period);
    // 12.4: the scan's early-out -- "the IP route table's last update is within one scan period".
    bool fib_changed_recently(double period) const;
    void install_route(const LocalSystemInfo::IpUpdate& u);
    // 3.8: on the first node failure, the peer-learned part of the Loc-RIB goes, IP included.
    void node_failure_ribs_purge();

    std::unique_ptr<SpeakerRuntime> rt_;
    process::ObjId module_ = process::kInvalidObjId;
    process::ObjId node_ = process::kInvalidObjId;
    int num_pkts_ = 0;
    std::optional<packet::Ici> transport_ici_;
    IntrptInfo shared_intrpt_info_{};
    packet::Packet cur_pk_;
    // 3.8: unset until the node fails, and reset on RESTART. A second failure while the speaker
    // is already in `Node failure` deliberately leaves it at the FIRST failure's time.
    std::optional<SimTime> failure_time_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    process::Evhandle scan_event_{};
    process::Evhandle recovery_wait_event_{};
};

// ---- the per-peer child -------------------------------------------------------------------------

class BgpConn final : public process::Process {
public:
    ~BgpConn() override;
    static constexpr std::string_view kModelName = "bgp_conn";
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    ConnInfo* conn() const { return conn_; }
    int connect_retry_count() const { return connect_retry_count_; }
    std::size_t keepalives_sent() const { return keepalives_sent_; }
    std::size_t opens_sent() const { return opens_sent_; }
    std::size_t notifications_sent() const { return notifications_sent_; }
    std::size_t updates_sent() const { return updates_sent_; }
    std::size_t active_opens() const { return active_opens_; }
    bool hold_timer_set() const { return is_hold_timer_set_; }
    // 4.10: how many times the hard-wired 240 s initial Hold timer was armed on entry to
    // OPEN_SENT, and the deadline of the last one.
    std::size_t initial_hold_arms() const { return initial_hold_arms_; }
    SimTime initial_hold_deadline() const { return initial_hold_deadline_; }
    bool keepalive_timer_set() const { return is_keepalive_timer_set_; }
    bool restart_timer_set() const { return is_restart_timer_set_; }
    bool connect_retry_timer_set() const { return is_connect_retry_timer_set_; }

private:
    // states
    void init_enter();
    void idle_enter();
    void idle_exit();
    void connect_enter();
    void connect_exit();
    void active_enter();
    void active_exit();
    void open_sent_enter();
    void open_sent_exit();
    void open_confirm_enter();
    void open_confirm_exit();
    void established_enter();
    void established_exit();
    void local_intf_find();
    // conditions
    bool c_restart() const;
    bool c_recovery() const;
    bool c_scan_found_neighbor_up() const;
    bool c_hold_timer_expiry() const;
    bool c_connect_retry_timer_expiry() const;
    bool c_max_retry_count_reached() const;
    bool c_error_notification() const;
    bool c_as_number_mismatch() const;
    bool c_node_failure() const;
    bool c_fast_fallover() const;
    bool c_close_dup_conn() const;
    bool c_error() const;
    bool c_open() const;
    bool c_keep_alive() const;
    bool c_tcp_conn_established() const;
    bool c_tcp_conn_failure() const;
    bool c_tcp_abort() const;
    bool c_restart_or_recovery() const;
    bool c_error_or_max_retry() const;
    bool c_error_or_tcp_abort() const;

    // 5: the four timers.
    void timer_start(TimerType t);
    void timer_stop(TimerType t);
    void timer_reset(TimerType t);
    bool sim_efficiency() const;
    double jitter(double limit);

    void send_open_message();
    void send_keepalive_message();
    void send_notification(ErrorCode code);
    // Takes ownership: the prefixes and the path-attribute block move into the message (9.12).
    void send_update(UpdateOut&& u);
    void handle_new_route_indication();
    void handle_update_message(packet::Packet& pk);
    void advertise_initial_table();
    void tcp_receive_one();
    void tcp_close();
    // True once BGP knows this connection's transport is gone (6.5).
    bool transport_known_gone() const;
    void note_transport_status();
    void set_state(ConnState s);
    void tag_set();
    tcp::TcpApi* api() const;
    tcp::TcpApi::Connection tcp_conn() const;
    void read_transport_status();

    ConnInfo* conn_ = nullptr;
    // Each child registers with TCP itself; the handle is cheap and the discovery is scoped to
    // this node, so there is nothing to share with the speaker (6).
    tcp::TcpApi tcp_;
    int connect_retry_count_ = 0;
    TcpConnStatus transp_conn_status_ = TcpConnStatus::None;
    bool as_number_mismatch_ = false;
    bool unexpected_signal_received_ = false;
    bool is_connect_retry_timer_set_ = false;
    bool is_hold_timer_set_ = false;
    bool is_keepalive_timer_set_ = false;
    bool is_restart_timer_set_ = false;
    process::Evhandle connect_retry_event_{};
    process::Evhandle hold_event_{};
    process::Evhandle keepalive_event_{};
    process::Evhandle restart_event_{};
    std::optional<SimTime> mrai_event_time_;
    std::size_t keepalives_sent_ = 0;
    std::size_t opens_sent_ = 0;
    std::size_t notifications_sent_ = 0;
    std::size_t updates_sent_ = 0;
    std::size_t active_opens_ = 0;
    std::size_t initial_hold_arms_ = 0;
    SimTime initial_hold_deadline_{};
    // Guards the keepalive callback, which runs outside the FSM and must not touch a destroyed
    // process (5.2).
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

// Registers both process models.
void register_models(process::ProcessModelRegistry& reg);

}  // namespace netlab::bgp
