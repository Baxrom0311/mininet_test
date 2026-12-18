#pragma once
// `rip_v3`: the whole of RIP as one process model on netlab::process, with the 12 states and 21
// transitions of sim/docs/spec-rip.md section 3, the executives of section 4, the timers of
// section 9, the output and input processing of sections 10 and 11, redistribution (12),
// failure and recovery (13), the statistics of 15 and the log sites of 16.
//
// There is no child process per interface and no child per neighbour: one FSM owns every
// interface, every route and every timer of the node (spec 1). The only child it would ever
// create is `rip_ng`, which belongs to the IPv6 wave (spec 17); the two state variables and the
// two forwarding sites it needs are here already, as spec 19.1 asks.
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "netlab/ip/routing_api.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"
#include "netlab/ip/convergence.hpp"
#include "netlab/rip/attributes.hpp"
#include "netlab/rip/constants.hpp"
#include "netlab/rip/formats.hpp"
#include "netlab/rip/table.hpp"

namespace netlab::rip {

// ---- spec 2.8: the event state a self interrupt carries ----------------------------------------
// The interrupt code says which kind of timer fired, never which route; the identity of the
// route travels with the event. The reference model heap-allocates a record and installs the
// pointer; we install a pointer into a slab we own, and the route is named by its prefix rather
// than by a pointer, so nothing a result depends on can derive from an address.
struct IntrptState {
    std::int64_t id = -1;  // index in the owning process's slab, so a handler can release it
    int routing_instance = 0;
    netaddr::Ipv4Prefix entry{};
    bool has_entry = false;
    bool used = false;
};

// ---- spec 2.6: the per-routing-instance parameters ---------------------------------------------
struct ProcessParams {
    bool valid = false;
    double gar_coll_val = kFlushDefault - kRouteInvalidDefault;  // Flush - Route Invalid
    double timeout_val = kRouteInvalidDefault;
    double update_interval = kUpdateIntervalDefault;
    bool clear_routes = false;    // `Failure Impact` == Clear Route Table
    VersionMode version = VersionMode::RIPv1;
    bool auto_summary = true;
    bool silent_process = true;   // starts enabled, cleared by the first Active interface
    Compat compatibility = Compat::Bcast;
    bool first_update = true;
    RipRouteTable rip_rte_table{static_cast<std::uint32_t>(kAdminWeightDefault)};
    process::Evhandle triggered_update_timer{};
    std::int64_t triggered_state = -1;
    process::Evhandle regular_update_timer{};
    std::int64_t regular_state = -1;
    double start_time = 5.0;
    std::uint32_t admin = static_cast<std::uint32_t>(kAdminWeightDefault);
    RedistConfig redist{};
};

// ---- spec 2.7: the per-interface record --------------------------------------------------------
// One element per IP interface-table index, so the array is parallel to IP's interface table.
struct IfaceRec {
    bool rip_enabled = false;
    int cost = 0;
    AdvertiseMode advertise_mode = AdvertiseMode::Actual;
    OperationalMode operational_mode = OperationalMode::Disabled;
    VersionMode send_version = VersionMode::None;
    VersionMode rec_version = VersionMode::None;
    bool triggered_mode = false;
};

// ---- what a test looks at ----------------------------------------------------------------------
struct LogRecord {
    LogSite site = LogSite::AttributeSettings;
    SimTime time{};
    std::string text;
};

// One message handed to UDP (spec 10.4), kept so a test can assert the entries and their order.
struct SentRecord {
    SimTime time{};
    std::int32_t iface = -1;
    netaddr::Ipv4Address dest{};
    netaddr::Ipv4Address src{};
    int update_code = RIPC_REGULAR_ROUTE_UPDATE;
    std::uint64_t bits = 0;
    RteUpdateSet updates;
};

struct RipState {
    process::ObjId module = process::kInvalidObjId;
    process::ObjId node = process::kInvalidObjId;
    process::ObjId udp_module = process::kInvalidObjId;
    std::string node_name;
    int input_strm = -1;
    int output_strm = -1;
    int local_port = RIPC_PORT_NUMBER;
    bool gateway_status = false;
    bool passive_rip = false;
    std::size_t global_routing_instance_index = 0;
    std::vector<ProcessParams> processes;
    std::vector<IfaceRec> ifaces;
    Deviations deviations{};
    SimEffMode sim_eff_mode = SimEffMode::Disabled;
    double update_stop_time = kStopTimeDefault;
    int export_import = kExportImportNotUsed;
    bool ripng_child_process_created = false;
    // Counters and histories the tests read; never used for a decision.
    std::uint64_t messages_sent = 0;
    std::uint64_t messages_received = 0;
    std::uint64_t requests_received = 0;
    std::uint64_t responses_accepted = 0;
    std::uint64_t responses_ignored = 0;
    std::uint64_t regular_updates_fired = 0;
    std::uint64_t triggered_updates_fired = 0;
    std::uint64_t triggered_updates_scheduled = 0;
    std::uint64_t triggered_updates_cancelled = 0;
    std::uint64_t route_timeouts = 0;
    std::uint64_t route_flushes = 0;
    // The shared routing-convergence object (finding R1). Until 2026-12-18 this module counted
    // events and wrote the Duration once at end of simulation, spanning the node's whole activity
    // instead of one sample per cycle, and wrote the Activity series as an instantaneous 1-then-0
    // at the trigger -- the reference's trigger writes no sample at all. See
    // netlab/ip/convergence.hpp.
    netlab::ip::Convergence convergence;
    std::uint64_t convergence_events = 0;  // diagnostics only; no statistic is derived from it
    std::uint64_t packets_leaked = 0;  // always 0: our port destroys what the model leaks
    std::vector<LogRecord> logs;
    std::vector<SentRecord> sent;
    // Off unless a `RipHooks` asks for it: `logs` and `sent` are read by nothing but the tests,
    // and a production node would retain a copy of every message it ever sent.
    bool record_history = false;
    bool recorded_overflow = false;
    std::vector<double> start_time_draws;
    std::vector<double> triggered_delay_draws;

    std::size_t count_logs(LogSite s) const;
    std::size_t count_sent_on(std::int32_t iface) const;
    const ProcessParams& global() const { return processes[global_routing_instance_index]; }
    ProcessParams& global() { return processes[global_routing_instance_index]; }
};

// Test hooks and the few node facts our engine cannot answer on its own. Set before the run; the
// map is read-only while the simulation runs.
struct RipHooks {
    // spec 13.4: link recovery is refused while a node at the far end of the link is down. Our
    // process engine has no link objects and no way to ask whether another node is enabled, so
    // the test is a predicate on the recovering interface index. The default accepts.
    std::function<bool(std::int32_t)> peer_up;
    // Keep `RipState::logs` and `RipState::sent`. Test-only; off by default (see RipState).
    bool record_history = false;
};
void set_rip_hooks(process::ObjId module, RipHooks hooks);
void clear_rip_hooks();
RipState* state_of(process::ObjId module);

class RipV3 final : public process::Process {
public:
    RipV3();
    ~RipV3() override;
    static constexpr std::string_view kModelName = kModelRipV3;
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    RipState* state() const { return st_.get(); }

private:
    // ---- states (spec 4) -----------------------------------------------------------------------
    void init_enter();
    void init_exit();
    void init_rte_table_enter();
    void init_rte_table_exit();
    void wait_enter();
    void wait_exit();
    void output_enter();
    void request_enter();
    void response_enter();
    void delete_enter();
    void extroute_enter();
    void import_rte_table_enter();
    void node_fail_rec_enter();
    void link_fail_rec_enter();
    void idle_exit();

    // ---- transition conditions (spec 3.1) ------------------------------------------------------
    bool cond_ip_notification() const;
    bool cond_import_table() const;
    bool cond_no_ipv4() const;
    bool cond_has_ipv4() const;
    bool cond_output_processing() const;
    bool cond_request() const;
    bool cond_response() const;
    bool cond_route_timers() const;
    bool cond_ext_route() const;
    bool cond_node_fail_rec() const;
    bool cond_link_fail_rec() const;

    // ---- initialisation (spec 4.2, 4.4, 4.6, 4.7, 4.8) -----------------------------------------
    void sv_init_begsim();
    void sv_init_later();
    void sim_eff_mode_determine();
    void init_rte_table();
    void process_info_read(const RipConfig& cfg);
    void intf_table_row_read(std::int32_t index, const IfaceRowConfig* row, bool passive);
    bool create_udp_rcv_port();

    // ---- timers (spec 9) -----------------------------------------------------------------------
    void regular_update_schedule();
    bool triggered_update_schedule();
    void rte_timeout_schedule(RteEntry& e, double seconds);
    void rte_timer_initialize(RteEntry& e);
    void rte_timer_kill(RteEntry& e);
    void rte_deletion_process_start(RteEntry& e);
    void event_delete(process::Evhandle& h, std::int64_t& state_id);

    // ---- table maintenance (spec 8.6, 8.7) -----------------------------------------------------
    RteEntry* rte_new_entry_add(netaddr::Ipv4Address dest, netaddr::Ipv4Address mask,
                                netaddr::Ipv4Address next_hop, int metric, bool permanent, int update_version,
                                std::int32_t table_index, const ip::Iface* iface, bool redistributed);
    void rte_entry_update(RteEntry& e, netaddr::Ipv4Address next_hop, int metric, bool permanent,
                          const ip::Iface* iface, const RteUpdate& u, std::int32_t intf_index);
    // `next_hop_override` installs a next hop other than the entry's own, which is how a
    // poisoned route reaches IP with IPC_ADDR_INVALID while the entry keeps the gateway it
    // learned the route from (spec 9.3, 18.14.1).
    void fib_install(const RteEntry& e, netaddr::Ipv4Address old_hop,
                     std::optional<netaddr::Ipv4Address> next_hop_override = std::nullopt);
    void fib_withdraw(const RteEntry& e);
    bool route_install_hook(netaddr::Ipv4Prefix prefix);

    // ---- output (spec 10) ----------------------------------------------------------------------
    void rte_message_broadcast(int update_code);
    // `all` is the one route-table traversal the whole broadcast shares (spec 10.1).
    void rte_message_send(int update_code, const ip::AddressRange& range, std::int32_t intf_index,
                          std::span<RteEntry* const> all);
    void rip_send(packet::Packet pk, netaddr::Ipv4Address src, netaddr::Ipv4Address dest, std::int32_t intf_index,
                  int update_code, const RteUpdateSet& set);

    // ---- input (spec 11) -----------------------------------------------------------------------
    std::optional<packet::Packet> rip_receive(int& src_port, netaddr::Ipv4Address& src_addr);

    // ---- failure and recovery (spec 13) --------------------------------------------------------
    void node_fail();
    void node_recover();
    bool link_fail(std::int32_t intf_index);
    bool link_recover(std::int32_t intf_index);

    // ---- helpers -------------------------------------------------------------------------------
    ProcessParams& params() { return st_->processes[inst()]; }
    const ProcessParams& params() const { return st_->processes[inst()]; }
    std::size_t inst() const;
    void log_write(LogSite site, std::string text);
    // True when `log_write` would drop the text. Call sites that have to build their message
    // first test this, so a run past the limit pays no formatting (spec 16.1).
    bool log_full(LogSite site) const;
    // Writes the once-per-simulation small-flush entry, if this process is the one that owns it.
    void small_flush_entry_emit();
    void convergence_event();
    std::int64_t state_alloc(int instance, const netaddr::Ipv4Prefix* entry);
    void state_free(std::int64_t id);
    IntrptState* state_at(std::int64_t id);
    void add_connected_route(std::int32_t index, const ip::AddressRange& range, int update_version,
                             bool permanent = false);
    const ip::Iface* iface_at(std::int32_t index) const;

    std::unique_ptr<RipState> st_;
    ip::RouteApi ip_{};
    // The event-state slab. Records are addressed by index, never by pointer identity; a deque
    // so that a record's address stays valid while a pending event still carries it.
    std::deque<IntrptState> states_;
    std::vector<std::int64_t> free_states_;
    // The one long-lived `udp_command_v3` ICI, created once and reused for every send (spec 5.3).
    std::optional<packet::Ici> command_ici_;
    std::optional<rng::Distribution> triggered_update_dist_;
    std::array<std::optional<process::Stathandle>, 4> stats_{};
    std::array<std::optional<process::Stathandle>, 2> global_stats_{};
    std::array<std::optional<process::Stathandle>, 4> conv_stats_{};
    std::array<process::ProcessorModule::LogHandle, kLogSiteCount> log_handles_{};
    std::array<int, 4> log_limits_{};
    std::array<int, kLogSiteCount> log_written_{};
    RipHooks hooks_{};
    process::ProHandle ripng_child_{};

    // The demultiplexed event (the locals the reference keeps in its temporary-variable block).
    process::IntrptType intrpt_type_ = process::IntrptType::Invalid;
    int intrpt_code_ = -99;
    int command_ = 0;
    int src_port_ = -1;
    netaddr::Ipv4Address src_addr_{};
    std::optional<packet::Packet> pkptr_;
    bool node_status_change_ = false;
    bool link_status_change_ = false;
    bool fail_event_ = false;  // the pending status change is a failure, not a recovery
    std::int32_t intf_index_ = -1;
    int current_routing_instance_ = -1000;
    bool initialised_ = false;
};

// The state the reference keeps in file-scope statics shared by every RIP process of the
// simulation (spec 2.9). It lives per network, not in a translation-unit global, so two networks
// in one test binary cannot interfere.
//
// Every RIP process of the network reaches it, and `init_rte_table` runs inside the parallel
// event loop, so the record is only ever touched under the store's mutex and never handed out by
// reference. Initialisation accumulates offenders; the single log entry is written at the end of
// the simulation by the process with the lowest module objid, so its text, its count and the
// module it is attributed to are the same for any partitioning and any thread count (spec 16.2,
// 18.12p).
struct RipGlobals {
    std::vector<process::ObjId> small_flush_modules;  // ascending, no duplicates
    std::size_t small_flush_entries = 0;              // 0 or 1; 1 once the entry has been written
};
// A copy of the record, for the tests. Taken under the lock.
RipGlobals globals_of(process::Network& net);
// Records `module` as a process whose `Flush` is at or below its `Route Invalid`. Idempotent.
void note_small_flush(process::Network& net, process::ObjId module);
// Claims the one small-flush log entry for `module`: returns the sorted offender list when
// `module` is the lowest-numbered offender and the entry has not been written yet, and an empty
// vector otherwise. The whole read-modify-write happens under the lock.
std::vector<process::ObjId> claim_small_flush_entry(process::Network& net, process::ObjId module);
void clear_globals();

// Registers `rip_v3` and the packet format `rip_message2` (spec 19.1).
void register_models(process::Network& net);

}  // namespace netlab::rip
