#pragma once
// The three IS-IS process models (spec-isis.md sections 4, 5 and 6), written as process models
// on the NetLab FSM engine exactly as the OPNET models are: a state table whose executives and
// conditions are bound by name, dynamic children invoked synchronously with an argument block,
// and a neighbour process that destroys itself from its own `Down` enter executive.
//
//   `isis`                -- root process, one per node
//   `isis_interface_fsm`  -- one child per (interface, level)
//   `isis_neighbor_fsm`   -- one child per neighbour per (interface, level)
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/isis/defs.hpp"
#include "netlab/isis/spf.hpp"
#include "netlab/process/process.hpp"

namespace netlab::isis {

// ---- the root process (spec 4) ----------------------------------------------------------------
class Isis final : public process::Process {
public:
    static constexpr std::string_view kModelName = name::kRootModel;
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    System* system() const { return sys_.get(); }
    bool config_error() const { return config_error_; }

private:
    // states
    void init_enter();
    void init_exit();
    void wait_exit();
    void idle_exit();
    void net_check_enter();
    void import_enter();
    void stop_exit();
    // conditions
    bool ip_notification() const;
    bool import_table() const;
    bool isis_start() const;
    bool isis_message_rcvd() const;
    bool routing_table_calc_cond() const;
    bool ext_route_cond() const;
    bool sig_change_cond() const;
    bool failure_recovery_cond() const;
    bool ls_change_cond() const;
    bool config_error_cond() const;
    // transition actions
    void start_processing();
    void park_interrupt();
    void latch_event();
    void message_receive();
    void routing_table_calc_wrapper();
    void failure_recovery();
    void ext_route();
    void sig_change();
    void ls_change();

    // helpers
    bool proc_init();
    bool sv_init();
    bool net_list_parse();
    void intf_info_parse();
    void redist_init();
    void pending_interrupts_process();
    void message_process(std::int32_t iface_index, Pdu&& pdu);
    void ls_change_code(int code);
    void link_fail_recover(std::int32_t iface, bool up, Level& affected);
    void system_status_change(bool up);
    void post_ls_change(Level affected, bool failure);

    std::unique_ptr<System> sys_;
    process::ObjId module_ = process::kInvalidObjId;
    process::ObjId node_ = process::kInvalidObjId;
    bool config_error_ = false;
    // Latched by the exit executives, exactly as the model's state variables are.
    process::IntrptType ev_type_ = process::IntrptType::Invalid;
    int ev_code_ = 0;
    int ev_strm_ = -1;
    // The receiving interface index out of IP's indication ICI, latched with the rest of the
    // event: an interrupt parked in `Wait` is replayed after its ICI is gone, so the index has
    // to travel with the parked entry (spec 4.1, 4.5 and 21.4).
    std::int32_t ev_iface_ = -1;
    struct Parked {
        process::IntrptType type = process::IntrptType::Invalid;
        int code = 0;
        int strm = -1;
        std::int32_t iface = -1;
    };
    std::vector<Parked> parked_;
    bool replaying_ = false;
};

// ---- the interface FSM (spec 5) ---------------------------------------------------------------
class IsisInterfaceFsm final : public process::Process {
public:
    static constexpr std::string_view kModelName = name::kIntfModel;
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    IntfFsm* fsm_data() const { return fsm_; }

private:
    void init_enter();
    void down_enter();
    void waiting_enter();
    void calc_dis_enter();
    void p2p_enter();
    void dis_enter();
    void dis_exit();
    void dis_other_enter();
    void common_exit();

    bool interface_up() const;
    bool interface_down() const;
    bool message_rcvd() const;
    bool neighbor_change() const;
    bool wait_timer_cond() const;
    bool pt_to_pt() const;
    bool is_dis() const;
    bool is_dis_other() const;

    void fsm_down();  // the transition action of every INTERFACE_DOWN arc
    void state_change(IntfState new_state);
    void kill_all_neighbors();
    void lan_message_process();
    void p2p_message_process();
    void message_received(std::unique_ptr<Pdu> pdu);
    void discard_with_log(std::string_view reason);
    void current_event();
    void post_intf_change();

    IntfFsm* fsm_ = nullptr;
    Interface* intf_ = nullptr;
    System* sys_ = nullptr;
    int event_code_ = 0;
    std::unique_ptr<Pdu> event_pdu_;
};

// ---- the neighbour FSM (spec 6) ---------------------------------------------------------------
class IsisNeighborFsm final : public process::Process {
public:
    static constexpr std::string_view kModelName = name::kNbrModel;
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    Neighbor* neighbor() const { return nbr_; }

private:
    void init_enter();
    void initializing_enter();
    void up_enter();
    void up_exit();
    void down_enter();
    void common_exit();

    bool p2p_iih_rcvd() const;
    bool lan_two_way() const;
    bool lan_one_way() const;
    bool message_rcvd() const;
    bool kill_nbr() const;

    void current_event();
    void state_change(NbrState new_state);
    void up_iih_received();
    void initializing_message_process(bool write_log);

    Neighbor* nbr_ = nullptr;
    IntfFsm* fsm_ = nullptr;
    Interface* intf_ = nullptr;
    System* sys_ = nullptr;
    int event_code_ = 0;
    std::unique_ptr<Pdu> event_pdu_;
};

// Registers the three process models, the `isis_pdu` packet format and the `isis_pkt_rcvd` ICI
// format in `net`.
void register_models(process::Network& net);

// The node attribute the start-up reads to decide whether the node is failed at the IS-IS start
// time: absent or non-zero means the node is up (spec 4.1, 21.4).
inline constexpr std::string_view kNodeConditionAttr = "condition";

}  // namespace netlab::isis
