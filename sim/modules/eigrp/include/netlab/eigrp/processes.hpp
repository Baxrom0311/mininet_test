#pragma once
// The two EIGRP process models of sim/docs/spec-eigrp.md sections 3 and 4, written on the
// netlab::process engine as OPNET writes them: a static FSM table plus executives and conditions
// bound by name, talking to the kernel only through the op_* KP layer.
//
//   eigrp      the root, one per `eigrp` processor module (spec 3)
//   eigrp_as   a dynamic child, one per configured address family / AS (spec 4)
//
// The child is also the engine's `AsHost`: everything the protocol logic needs of the node goes
// through it, which is what lets the same engine run under the test fixture.
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "netlab/ip/convergence.hpp"
#include "netlab/eigrp/config.hpp"
#include "netlab/eigrp/engine.hpp"
#include "netlab/eigrp/host.hpp"
#include "netlab/ip/processes.hpp"
#include "netlab/ip/routing_api.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"

namespace netlab::eigrp {

inline constexpr std::string_view kModelRoot = "eigrp";
inline constexpr std::string_view kModelAs = "eigrp_as";

struct ModuleMemory;

// `EigrpT_Event` (spec 1.1): what the root fills and hands to a child through op_pro_invoke.
struct Event {
    packet::Packet* pkt = nullptr;      // borrowed; the child consumes or destroys it
    const packet::Ici* ici = nullptr;   // the `ip_encap_ind_v4` ICI that came with the packet
    EventType ev_type = EventType::MsgRcvd;
    std::int32_t intf_index = -1;       // for a link event, already resolved by the root
};

// One AS's parameter block (`EigrpT_AS_Params`), passed to the child as its parmem.
struct AsParams {
    AsConfig cfg;
    std::size_t index = 0;  // position in the array, and the per-AS statistic index
    ModuleMemory* module = nullptr;
    process::Stathandle sent_bits, sent_pkts, rcvd_bits, rcvd_pkts, table_size;
    bool collect_table_size = true;
};

// `EigrpT_Module_Sv`: the root's module memory, which every child reads.
struct ModuleMemory {
    process::ObjId module = process::kInvalidObjId;
    process::ObjId node = process::kInvalidObjId;
    std::string node_name;
    ip::RouteApi api;
    bool gateway_status = false;
    bool debug_mode = false;
    NodeConfig cfg;
    MetricComponentTable metric_table;
    // nullopt = no stop time at all (simulation efficiency disabled).
    std::optional<SimTime> stop_time;
    bool auto_summary_status = true;  // 19.12: the module-wide flag, for the reference's behaviour
    double latest_start_time = 0;
    std::vector<std::unique_ptr<AsParams>> ases;
    std::vector<process::ProHandle> children;
    std::vector<IfaceInit> ifaces;  // IP's interface table as the engine needs it
    // Node-level and global statistics (spec 17.1).
    process::Stathandle sent_bits, sent_pkts, rcvd_bits, rcvd_pkts, g_sent_bits, g_rcvd_bits;
    // Convergence statistics (spec 17.3).
    process::Stathandle conv_duration, conv_activity, net_conv_duration, net_conv_activity;
    // The five log handles of spec 18.1.
    std::optional<process::ProcessorModule::LogHandle> attr_log, conf_log, results_log, import_log,
        own_log;
    std::set<LogKind> once_written;
    // Configuration entries the root produced before the log handles existed (the start-time
    // sampling of spec 3.1 step 5 runs in INIT enter, the handles are created in INIT exit), so
    // they are written once the handles are there.
    std::vector<std::pair<LogKind, std::string>> deferred_log;
    // Counters the tests assert on.
    std::uint64_t packets_received = 0;
    std::uint64_t packets_sent = 0;
    std::uint64_t packets_from_unsupported_as = 0;
    // The shared routing-convergence object (finding R1). The reference's handle hangs off the
    // route table (`(my_as_params_ptr->route_table)->convergence_handle`), i.e. one per AS; ours is
    // per module, which is where this module registers the four statistics, and the difference is
    // only visible on a node running several EIGRP autonomous systems. See
    // netlab/ip/convergence.hpp.
    netlab::ip::Convergence convergence;
    std::uint64_t convergence_events = 0;  // diagnostics only; no statistic is derived from it
    bool shutdown = false;
};

// ---- eigrp: the root ---------------------------------------------------------------------------

class Eigrp final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    ModuleMemory& memory() { return *mm_; }
    const ModuleMemory& memory() const { return *mm_; }

private:
    // INIT
    void sv_init_start();
    void intrpt_disable_fail_rec();
    void init_exit();
    void ip_notif_process();
    bool import_table() const;
    bool ip_notif() const;
    // WAIT
    void wait_exit();
    bool is_shutdown() const;
    bool pkt_rcvd() const;
    bool fail_rec() const;
    void intrpt_disable();
    void pkt_to_as_process_forward();
    void fail_rec_intrpt_process();
    // SHUTDOWN / IMPORT
    void shutdown_exit();

    void sv_init_complete();
    void notification_log_init();
    void stats_register();
    void as_stats_register(AsParams& as);

    std::unique_ptr<ModuleMemory> mm_;
    process::IntrptType type_ = process::IntrptType::Invalid;
    int code_ = 0;
};

// ---- eigrp_as: one per AS ------------------------------------------------------------------------

class EigrpAs final : public process::Process, public AsHost {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    AsEngine* engine() { return eng_.get(); }
    const AsEngine* engine() const { return eng_.get(); }

    // ---- AsHost ----------------------------------------------------------------------------------
    SimTime now() const override;
    double uniform(double limit) override;
    void fib(const FibRequest& r) override;
    std::int32_t port_of(Ipv4Address next_hop) const override;
    void send(const OutMessage& m) override;
    Timer schedule(SimTime at, int code) override;
    void cancel(const Timer& t) override;
    bool pending(const Timer& t) const override;
    void stat(AsStat s, double v) override;
    bool stat_collected(AsStat s) const override;
    void log(LogKind k, std::string text) override;
    void convergence_event() override;
    bool trace_active(std::string_view label) const override;
    void trace(std::string_view label, std::string text) override;
    void internal_error(std::string text) override;

private:
    // INIT
    void init_enter();
    void init_exit();
    bool eigrp_start() const;
    bool init_pkt_rcvd() const;
    bool ext_route() const;
    void first_hello_send();
    void as_redistribute();
    // WAIT
    void wait_exit();
    bool node_fail() const;
    bool node_rec() const;
    bool link_fail_rec_cond() const;
    bool reply_received() const;
    bool query_received() const;
    bool hello_received() const;
    bool send_hello() const;
    bool hold_timeout() const;
    bool update_received() const;
    bool sia_timeout_cond() const;
    bool rtp_timeout_cond() const;
    void down_node_process();
    void node_recover();
    void link_fail_rec_action();
    void reply_process();
    void query_process();
    void hello_process();
    void hello_send_action();
    void neighbor_down_process();
    void update_process();
    void sia_timeout_action();
    void rtp_timeout_action();

    void build_engine();
    RxMessage read_message(packet::Packet& pk, const packet::Ici* ici) const;

    ModuleMemory* mm_ = nullptr;
    AsParams* as_ = nullptr;
    std::unique_ptr<AsEngine> eng_;
    bool perform_init_ = true;
    process::InvokeMode mode_ = process::InvokeMode::Indirect;
    process::IntrptType type_ = process::IntrptType::Invalid;
    int code_ = 0;
    EventType ev_type_ = EventType::MsgRcvd;
    std::int32_t ev_intf_ = -1;
    bool have_event_ = false;
    RxPrepared rx_{};
    std::optional<packet::Ici> req_ici_;  // created once in INIT and reused (spec 15.1)
    std::map<std::uint64_t, process::Evhandle> timers_;
    std::uint64_t next_timer_id_ = 0;
};

// Registers both models and the `eigrp_message` packet format.
void register_models(process::Network& net);

// Writes the `EIGRP Parameters` tree of spec 16.1 onto an `eigrp` module, and reads it back the
// way the process model does. The process only ever reads attributes.
void apply_config(process::Network& net, process::ObjId eigrp_module, const NodeConfig& cfg);
NodeConfig read_config(process::ObjId eigrp_module);

// The attribute interface of the `eigrp` process model: `FsmDef::attributes`, which is what the
// CLI (`netlab info`) and the process editor read. Every entry's default is the value
// `read_config` falls back to when the attribute is absent, so seeding the declared defaults onto
// a module changes nothing about a run.
//
// Three notes on the shape, all of them consequences of `AttrDef` being flat where the reference's
// tree is nested (sim/docs/eigrp.md section "The attribute interface"):
//   * a leaf of a compound is declared under its own name, as `rip` declares its interface-row
//     columns; the nesting lives in the attribute store, which `apply_config` builds;
//   * `Name`, the row-identity column of every table, is not declared: it identifies a row rather
//     than configuring anything, and a flat `Name` on the module would be read as the module's;
//   * the eight simulation attributes are declared here as documentation of the model's interface,
//     as `rip` declares its own; the model reads them with `op_ima_sim_attr_get`, so they are set
//     with `Network::set_sim_attr` and not on the module.
//
// `eigrp_as`, the per-AS child, declares nothing: the reference's `eigrp_as.pr.m` carries no
// attribute of its own either, so an empty list there is the parity-correct answer.
const std::vector<process::AttrDef>& attribute_defs();

}  // namespace netlab::eigrp
