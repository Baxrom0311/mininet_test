#pragma once
// The five process models of the OSPF module (spec-ospf.md sections 3, 4, 5, 6 and 10.8), the
// two event-dispatch tables that sit in front of the interface and neighbour FSMs
// (sections 5.13 and 6.22) and the five receive handlers (sections 6.16 - 6.21).
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/ospf/model.hpp"
#include "netlab/process/process.hpp"

namespace netlab::ospf {

// ---- invocation info (spec 1.1) ---------------------------------------------------------------
// The parent-invocation path fills in ONLY the event; the create-time invocation that runs the
// bootstrap state fills in the rest.
struct InterfaceInvokeInfo {
    OspfInterface* interface_ptr = nullptr;
    const ip::Iface* ip_interface = nullptr;
    double reference_bandwidth = 1e8;
    InterfaceEvent interface_event = InterfaceEvent::IntfDown;
    bool bootstrap = false;
};

struct NeighborInvokeInfo {
    OspfNeighbor* neighbor_ptr = nullptr;
    NeighborEvent neighbor_event = NeighborEvent::HelloRcvd;
    Ipv4Address neighbor_addr{};
    int neighbor_priority = 1;
    bool bootstrap = false;
};

// ---- the dispatch tables (spec 5.13, 6.22) ----------------------------------------------------
enum class IntfDispatch : std::uint8_t { Invoke, Interrupt, Suppress, WaitCancelInvoke, Undefined };
enum class NbrDispatch : std::uint8_t { Invoke, InactiveReset, AdjReform, Suppress, Undefined };

IntfDispatch interface_dispatch(InterfaceState state, InterfaceEvent event);
NbrDispatch neighbor_dispatch(NeighborState state, NeighborEvent event);

// Dispatches `event` to the interface / neighbour through its table. The FSM is entered only
// where the table says so.
void interface_invoke(OspfInterface& intf, InterfaceEvent event);
void neighbor_invoke(OspfNeighbor& nbr, NeighborEvent event);

// Creates the child process of an interface / a neighbour and runs its bootstrap state.
bool interface_process_create(OspfInterface& intf, const ip::Iface* f, double reference_bandwidth);
bool neighbor_process_create(OspfNeighbor& nbr);

// ---- timers (spec 13) -------------------------------------------------------------------------
void interface_hello_timer_set(OspfInterface& intf);
void interface_wait_timer_set(OspfInterface& intf);
void neighbor_inactive_timer_start(OspfNeighbor& nbr);
void neighbor_inactive_reset(OspfNeighbor& nbr);
void neighbor_lsa_rxmt(OspfNeighbor& nbr);
void neighbor_message_rxmt(OspfNeighbor& nbr);
void lsa_ack_delay_timer_handler(OspfInterface& intf);

// ---- the receive handlers (spec 6.16 - 6.21) --------------------------------------------------
// Maps the receiving interface address and the packet's area id onto the interface the packet
// arrived on, or nothing (spec 6.16).
OspfInterface* rcvd_pkt_header_check(OspfRouter& router, const PktHeader& hdr, Ipv4Address rcv_intf_addr,
                                     Ipv4Address src_addr);
void hello_message_rcvd(OspfRouter& router, packet::Packet& pk, Ipv4Address rcv_intf_addr, Ipv4Address src_addr);
void dbase_desc_message_rcvd(OspfRouter& router, packet::Packet& pk, Ipv4Address rcv_intf_addr,
                             Ipv4Address src_addr);
void link_state_request_message_rcvd(OspfRouter& router, packet::Packet& pk, Ipv4Address rcv_intf_addr,
                                     Ipv4Address src_addr);
void link_state_update_message_rcvd(OspfRouter& router, packet::Packet& pk, Ipv4Address rcv_intf_addr,
                                    Ipv4Address src_addr, bool is_dest_multicast);
void link_state_ack_message_rcvd(OspfRouter& router, packet::Packet& pk, Ipv4Address rcv_intf_addr,
                                 Ipv4Address src_addr);

// ---- the SPF calculation and route installation (spec 9, 10) ----------------------------------
void routing_table_calc(OspfRouter& router);

// ---- external routes and the default route (spec 10.7) ----------------------------------------
void external_routes_originate(OspfRouter& router);
void default_route_lsa_originate(OspfRouter& router);
void asbr_announcement_originate(OspfRouter& router);
// One redistributed route from IP's redistribution sink.
void redistributed_route(OspfRouter& router, const netaddr::Ipv4Prefix& prefix, int metric,
                         ExternalMetricType type, bool withdraw);

// ---- the process models -----------------------------------------------------------------------

// `ospf_v2` -- the root process: module data, the registry record, the global statistics, IP
// discovery, the per-AS router array and the packet hand-over to the right child (spec 3).
class OspfRoot final : public process::Process {
public:
    static constexpr std::string_view kModelName = "ospf_v2";
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    OspfModuleData* data() const { return data_.get(); }

private:
    void init_enter();
    void init_exit();
    void import_enter();
    bool import_table() const;
    bool ip_notification() const;
    bool message_received() const;
    bool failure_or_recovery() const;
    bool spf_calc() const;
    void forward_packet();
    void fail_recover();
    void mpls_spf_calc();

    void build_routers();
    void discover_ip();
    void create_interfaces(OspfRouter& router);
    void create_virtual_links(OspfRouter& router);

    std::unique_ptr<OspfModuleData> data_;
    process::ObjId module_ = process::kInvalidObjId;
    process::ObjId node_ = process::kInvalidObjId;
    bool initialised_ = false;
};

// `ospf_process` -- one per OSPF process tag (spec 4).
class OspfProcessModel final : public process::Process {
public:
    static constexpr std::string_view kModelName = "ospf_process";
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

private:
    void init_enter();
    void start_process();
    void store_intrpt_info();
    void ext_route();
    void message_received_action();
    void failure_recovery();
    void routing_table_calc_action();
    bool ospf_start() const;
    bool ext_route_cond() const;
    bool message_received() const;
    bool failure_or_recovery() const;
    bool routing_table_calc_cond() const;

    OspfRouter* router_ = nullptr;
    OspfModuleData* md_ = nullptr;
    // Redistributions that arrived before the process started (spec 4).
    struct CachedRedist {
        netaddr::Ipv4Prefix prefix{};
        int metric = 20;
        ExternalMetricType type = ExternalMetricType::Type2;
        bool withdraw = false;
    };
    std::vector<CachedRedist> cache_;
};

// `ospf_interface_v2` -- the interface FSM, the Hello protocol and the DR/BDR election (spec 5).
class OspfInterfaceProc final : public process::Process {
public:
    static constexpr std::string_view kModelName = "ospf_interface_v2";
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    InterfaceEvent current_event() const { return event_; }

private:
    void bootstrap_enter();
    void down_enter();
    void down_exit();
    void ptp_enter();
    void dr_other_enter();
    void waiting_enter();
    void calc_dr_enter();
    void dr_enter();
    void backup_enter();
    void refresh_event();

    bool interface_up() const;
    bool interface_down() const;
    bool neighbor_change() const;
    bool pt_to_pt() const;
    bool dr_eligible() const;
    bool manet_intf() const;
    bool backup_seen() const;
    bool wait_timer() const;
    bool is_dr() const;
    bool is_backup() const;
    bool is_dr_other() const;

    OspfInterface* intf_ = nullptr;
    InterfaceEvent event_ = InterfaceEvent::IntfDown;
    DrStatus dr_status_ = DrStatus::Other;
};

// `ospf_neighbor_v2` -- the neighbour FSM and the database exchange (spec 6).
class OspfNeighborProc final : public process::Process {
public:
    static constexpr std::string_view kModelName = "ospf_neighbor_v2";
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    NeighborEvent current_event() const { return event_; }

private:
    void bootstrap_enter();
    void down_enter();
    void attempt_enter();
    void init_enter();
    void two_way_enter();
    void ex_start_enter();
    void exchange_enter();
    void loading_enter();
    void full_enter();
    void refresh_event();
    void lsa_regenerate();

    bool hello_received() const;
    bool start_event() const;
    bool two_way_rcvd() const;
    bool one_way_rcvd() const;
    bool neg_done() const;
    bool exchg_done() const;
    bool adj_ok() const;
    bool bad_ls_req() const;
    bool load_done() const;
    bool seq_num_mismatch() const;
    bool neighbor_down() const;
    bool form_adj() const;
    bool not_form_adj() const;
    bool adj_reset() const;
    bool adj_teardown() const;
    bool req_pending() const;
    bool exchg_done_req_pending() const;
    bool exchg_done_no_req() const;
    bool sig_change() const;
    void adj_tear_action();

    OspfNeighbor* nbr_ = nullptr;
    NeighborEvent event_ = NeighborEvent::HelloRcvd;
};

// `ospf_virtual_interface_v2` -- the three-state virtual interface (spec 10.8).
class OspfVirtualInterfaceProc final : public process::Process {
public:
    static constexpr std::string_view kModelName = "ospf_virtual_interface_v2";
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

private:
    void bootstrap_enter();
    void down_enter();
    void down_exit();
    void ptp_enter();
    void refresh_event();
    bool interface_up() const;
    bool interface_down() const;

    OspfInterface* intf_ = nullptr;
    InterfaceEvent event_ = InterfaceEvent::IntfDown;
};

// Registers all five models.
void register_models(process::ProcessModelRegistry& reg);

}  // namespace netlab::ospf
