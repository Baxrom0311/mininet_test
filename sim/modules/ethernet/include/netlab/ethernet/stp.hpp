#pragma once
// `bridge_protocol_entity`: the spanning-tree bridge protocol entity (802.1D and 802.1w) as a
// child process of the dispatch. See sim/docs/spec-ethernet-arp.md section 12.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/ethernet/bridge.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"

namespace netlab::ethernet {

// The information a configuration/RST BPDU carries (and the per-port stored vector).
struct BpduMessage {
    BridgeId root_id = 0;
    double root_path_cost = 0;
    BridgeId bridge_id = 0;
    int port_id = 0;
    double message_age = 0;
    double max_age = 20.0;
    double hello_time = 2.0;
    double forward_delay = 15.0;
    int type = kBpduTypeConfig;
    int flags = 0;
    int version = 0;
};

struct StpPort {
    int port_no = 0;
    int port_id = 0;
    double path_cost = 19;
    // stored vector
    BridgeId designated_root = 0;
    double designated_cost = 0;
    BridgeId designated_bridge = 0;
    int designated_port = 0;
    bool topology_change_acknowledge = false;
    bool config_pending = false;
    // timers
    bool fd_running = false, msg_age_running = false, hold_running = false;
    SimTime msg_age_start{};
    SimTime msg_age_expiry{};
    // RSTP
    PortRole role = PortRole::Designated;
    bool oper_ptp = true;
    bool oper_edge = false;
    bool synced = true;
    bool proposing = false;
    bool proposed = false;
    bool sync = false;
    bool agreed = false;
    bool new_info = false;
    int tx_count = 0;
    SimTime tx_count_update{};
    SimTime protocol_migration_time{};
    // The last time the port was the root (resp. a backup) port. `*_set` false means "long
    // expired": the studied model initialises the two timers to `now - forward_delay` and
    // `now - 2 x hello`, which our picosecond clock cannot represent when a timer is 1e100.
    SimTime recent_root_time{};
    bool recent_root_set = false;
    SimTime recent_backup_time{};
    bool recent_backup_set = false;
    bool tc_running = false;
    double msg_age_timeout = 0;  // value the message age timer was last started with
    int version = 0;  // protocol version run on this port (0 = STP, 2 = RSTP)
};

class BridgeProtocolEntity final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    // Introspection for tests.
    BridgeId designated_root() const { return designated_root_; }
    double root_path_cost() const { return root_path_cost_; }
    int root_port() const { return root_port_; }
    bool is_root() const { return designated_root_ == bridge_id_; }
    PortRole role_of(int port_no) const;
    PortState state_of(int port_no) const;
    std::uint64_t bpdus_sent() const { return bpdus_sent_; }
    // Per-port spanning-tree record (tests inspect the timers and flags).
    const StpPort* port_record(int port_no) const { return port(port_no); }
    std::uint64_t bpdus_received() const { return bpdus_received_; }
    // The last BPDU this port sent (tests check the vector an agreement carries).
    const BpduMessage* last_sent_bpdu(int port_no) const {
        auto it = last_sent_.find(port_no);
        return it == last_sent_.end() ? nullptr : &it->second;
    }

private:
    void init_enter();
    void init_exit();
    void idle_enter();
    void idle_exit();
    void busy_enter();
    void busy_exit();
    void timer_enter();
    bool handle_invocation();
    bool c_bpdu_service_start() const;
    bool c_timer() const;
    bool c_queue_empty() const;

    // --- 802.1D procedures
    void initialize_port(StpPort& p);
    void become_designated(StpPort& p);
    void root_selection();
    void designated_port_selection();
    bool supersedes(const StpPort& p, const BpduMessage& m) const;
    // The port's stored vector names this bridge *and* this very port: the studied model's
    // `designated port` predicate. A port that received a BPDU from a sibling port of the same
    // bridge stores our bridge id with the sibling's port id and is therefore *not* designated.
    bool is_designated_port(const StpPort& p) const;
    // The condition under which designated-port selection makes the port designated.
    bool should_become_designated(const StpPort& p) const;
    void configuration_update();
    void port_state_selection(bool initial);
    void make_forwarding(StpPort& p);
    void make_blocking(StpPort& p);
    void make_disabled(int port_no);
    void topology_change_detection();
    void topology_change_acknowledged();
    void acknowledge_topology_change(StpPort& p);
    void transmit_config(StpPort& p);
    void transmit_tcn();
    void config_bpdu_generation();
    void record_configuration_information(StpPort& p, const BpduMessage& m);
    void record_config_timeout_values(const BpduMessage& m);
    void process_bpdu(packet::Packet pk);
    void process_config_bpdu(StpPort& p, const BpduMessage& m);
    void process_tcn_bpdu(StpPort& p);
    void message_age_timer_expiry(int port_no);
    void forward_delay_expiry(int port_no);
    void hello_timer_expiry();
    void tcn_timer_expiry();
    void topology_change_timer_expiry();
    void hold_timer_expiry(int port_no);

    // --- 802.1w additions
    void rstp_initial_roles();
    void received_bpdu_process(StpPort& p, const BpduMessage& m);
    // 802.1w: the message vector is strictly superior to the port's stored vector (no "equal"
    // case, unlike the 802.1D `supersedes`), resp. exactly equal to it.
    bool strict_superiority(const StpPort& p, const BpduMessage& m) const;
    bool equal_vector(const StpPort& p, const BpduMessage& m) const;
    void make_root_port_forwarding(StpPort& rp, int old_root_port, SimTime now);
    void root_forward_expiry(int port_no);
    void designated_forward_expiry(int port_no);
    // Time left in the recent-root timer of the best other port (0 when all have expired), and
    // in this port's own recent-backup timer.
    double recent_root_while(int except_port, SimTime now) const;
    double recent_backup_while(const StpPort& p, SimTime now) const;
    void port_state_and_role_selection(bool skip_roles);
    void tc_flags_process(StpPort& p, const BpduMessage& m);
    void start_tc_procedure(StpPort& origin);
    void send_new_info();
    void set_port_state(StpPort& p, PortState s);

    // --- helpers
    void send_bpdu(StpPort& p, const BpduMessage& m, int type);
    void schedule_timer(int code, SimTime at);
    void stop_timer(int code);
    bool timer_pending(int code) const;
    int fd_code(int port_no) const { return kTimerForwardDelayBase + port_no; }
    int msg_age_code(int port_no) const { return kTimerForwardDelayBase + n_ports_ + port_no; }
    int hold_code(int port_no) const { return kTimerForwardDelayBase + 2 * n_ports_ + port_no; }
    int root_fwd_code(int port_no) const { return kTimerForwardDelayBase + 3 * n_ports_ + port_no; }
    int desig_fwd_code(int port_no) const { return kTimerForwardDelayBase + 4 * n_ports_ + port_no; }
    StpPort* port(int port_no);
    const StpPort* port(int port_no) const;
    PortInfo* info(int port_no);
    void log(std::string line) const;
    bool rstp() const { return shared_->cfg.stp == StpVersion::Rstp; }
    double now_s() const;

    BridgeShared* shared_ = nullptr;
    ObjId self_ = process::kInvalidObjId;
    std::vector<StpPort> ports_;
    int n_ports_ = 0;
    BridgeId bridge_id_ = 0;
    BridgeId designated_root_ = 0;
    double root_path_cost_ = 0;
    int root_port_ = 0;
    double max_age_ = 20.0, hello_time_ = 2.0, forward_delay_ = 15.0;
    double bridge_max_age_ = 20.0, bridge_hello_ = 2.0, bridge_fd_ = 15.0;
    bool topology_change_detected_ = false;
    bool topology_change_ = false;
    double topology_change_time_ = 35.0;
    SimTime bpdu_service_time_{};
    std::map<int, Evhandle> timers_;
    int return_state_ = 0;  // 0 = idle, 1 = busy (Timer_pr returns there)
    std::uint64_t bpdus_sent_ = 0, bpdus_received_ = 0;
    std::map<int, BpduMessage> last_sent_;
    Stathandle bpdu_rx_, bpdu_tx_, gbpdu_rx_, gbpdu_tx_;
    bool init_entered_ = false;
};

}  // namespace netlab::ethernet
