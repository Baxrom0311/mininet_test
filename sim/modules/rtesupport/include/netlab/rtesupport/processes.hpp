#pragma once
// The process models of the routing core.
//
//  * `ip_rte_support` -- the control-plane process: it creates the common route table and the
//    static route table, builds the registry record, inserts the connected and local routes,
//    parses the static routes and the default networks, publishes `routing information`, wakes
//    the routing protocols, redistributes the seeded table, drives the forwarding-table export
//    and handles the link/node failure and recovery events (spec sections 4, 12, 16.2, 5.5).
//    In the real model this work sits in the IP root process `ip_dispatch`; it is a separate
//    process model here so that the routing core can be driven and tested on its own, and so
//    that `sim/modules/ip` can adopt it without a circular dependency.
//  * `ip_rte_distrib_cpu` and `ip_rte_slot` -- the slot-based forwarding CPUs of spec 17: the
//    backplane CPU creates one slot child per populated slot, and the inter-slot hand-off is
//    free and synchronous when `Backplane Transfer Rate` is `Not Used` and a separate event
//    `size/rate` seconds later otherwise (17.5).
//
// The central CPU of 17.1 already exists in `sim/modules/ip` (`ip_rte_central_cpu`); the
// attribute names, defaults and statistic names of 17.2 and 17.4 are in `attributes.hpp`.
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/ip/iface.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"
#include "netlab/rtesupport/attributes.hpp"
#include "netlab/rtesupport/connected.hpp"
#include "netlab/rtesupport/otable.hpp"
#include "netlab/rtesupport/policy.hpp"
#include "netlab/rtesupport/registry.hpp"
#include "netlab/rtesupport/table.hpp"

namespace netlab::rtesupport {

// One row of the node's `Static Routing Table` as the parser hands it over (spec 11.2/18.3).
struct StaticRow {
    netaddr::Ipv4Address dest{};
    std::optional<unsigned> prefix_length;  // nullopt = `Class Based`, the natural mask
    std::string next_hop;                   // an address, an interface name, or `Null0`
    std::int64_t admin_weight = 1;          // the router table's column default
};

// The node configuration the control-plane process needs. In the real model all of it comes out
// of the node's attribute tree, which `sim/modules/ip` already parses; this struct is the seam.
struct CoreSetup {
    ip::IfaceTable ifaces;
    bool gateway = true;
    bool passive_rip = false;
    bool manet = false;
    bool bgp_configured_on_node = false;
    bool import_table = false;  // the simulation attribute says Import (spec 16.7)
    std::int32_t multipath_threshold = -1;  // `Multipath Routes Threshold` = Unlimited
    int load_balancing = 1;                 // `Load Balancing Options` = Destination-Based
    std::string router_id_text = "Auto Assigned";
    std::int64_t as_number = -1;  // `Auto Assigned`
    std::vector<StaticRow> static_routes;
    std::vector<netaddr::Ipv4Address> default_networks;
    std::vector<double> export_times;  // the module's `IP Forwarding Table` export times
    bool export_at_end = false;
    bool default_gateway_configured = false;
    // Keep a full in-memory history of the table's statistic writes, log entries, recoverable
    // errors and convergence stamps in the `RoutingCore` vectors below. They grow per route
    // update and nothing trims them, so a long run with route churn would reach hundreds of
    // megabytes per node; the authoritative sinks are the statistic and simulation-error kernel
    // calls, which happen either way. Off for a simulation run, on in the test fixtures.
    bool record_history = false;
};

// Everything the control-plane process owns, reachable from the module's memory.
struct RoutingCore {
    explicit RoutingCore(CommonRouteTable::Config cfg) : table(cfg) {}
    CoreSetup setup;
    CommonRouteTable table;
    StaticRouteTable statics;
    PolicyEngine policy;
    netaddr::Ipv4Address router_id{};
    std::int64_t as_number = -1;
    std::uint32_t protocol_mask = 0;
    // The wake-ups the process sent, in the order it sent them (spec 4.1, tests 71-75).
    struct WakeUp {
        std::string protocol;
        int code = 0;
        process::ObjId module = process::kInvalidObjId;
    };
    std::vector<WakeUp> wakeups;
    // The four histories below are filled from the table's sinks only when
    // `CoreSetup::record_history` is set; the configuration-time entries of phase 2 and phase 3
    // are recorded either way, because they are bounded by the configuration's own size.
    std::vector<LogEntry> logs;
    std::vector<std::string> errors;
    std::vector<std::pair<TableStat, double>> stat_writes;
    std::vector<std::pair<SimTime, std::string>> convergence;
    std::vector<OtTable> exports;
    // The six route-table statistics of spec 19, registered ONCE when the table is created -- so
    // a statistic that never gets a sample still appears in the results, as the reference
    // simulator's do -- and written through the stored handle afterwards.
    std::array<std::optional<process::Stathandle>, kTableStatCount> stat_handles{};
    std::size_t redist_injections = 0;
    // The interface a link/node event concerns, when the interrupt carries no stream index.
    std::int32_t pending_event_iface = 0;
    std::size_t whole_table_rounds = 0;
    ImportResult import_result{};
};

// The configuration a module's control-plane process picks up when it starts. Set before the
// run; the map is read-only while the simulation runs, so nothing about it can vary with the
// thread or partition count.
void set_core_setup(process::ObjId module, CoreSetup setup);
void clear_core_setups();
RoutingCore* core_of(process::ObjId module);

class RteSupport final : public process::Process {
public:
    ~RteSupport() override;
    static constexpr std::string_view kModelName = "ip_rte_support";
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    RoutingCore* core() const { return core_.get(); }

    static constexpr int kCodePhase1 = 1;
    static constexpr int kCodePhase2 = 2;
    static constexpr int kCodePhase3 = 3;
    static constexpr int kCodeExport = 4;

private:
    void init_enter();
    void phase1_exit();
    void phase2_exit();
    void phase3_exit();
    void idle_enter();
    void idle_exit();
    bool phase1() const;
    bool phase2() const;
    bool phase3() const;

    void create_tables();
    void wake_routing_protocols();
    void seed_routes();
    void parse_static_routes();
    void parse_default_networks();
    void start_export();
    void write_export(std::optional<double> at);
    void handle_observer(int code);

    std::unique_ptr<RoutingCore> core_;
    process::ObjId node_ = process::kInvalidObjId;
    process::ObjId module_ = process::kInvalidObjId;
    std::vector<double> export_times_;
    bool export_open_ = false;
};

// ---- the slot-based forwarding CPUs (spec 17) ------------------------------------------------
struct SlotInfo {
    std::int32_t slot = 0;
    double forwarding_rate = 100000;  // in `Forwarding Rate Units`
    bool rate_in_bits = false;
    std::uint64_t memory_size = 16u * 1024u * 1024u;
};

struct DistribSetup {
    // `Backplane Transfer Rate`: `Not Used` (the default) makes the inter-slot hand-off free and
    // synchronous; any configured rate makes it a separate event size/rate seconds later.
    double backplane_rate = kBackplaneNotUsed;
    std::vector<SlotInfo> slots;
    // Which slot serves the packets arriving on each input stream: in the real model every line
    // card's stream belongs to the slot the card sits in, and `ip slot information` is where
    // that mapping comes from. An index past the end means "the slot with that index".
    std::vector<std::size_t> stream_slot;
};

// The parent-to-child memory the slot model reads (spec 17.5).
struct DistribShared {
    DistribSetup setup;
    std::vector<process::ProHandle> slot_handles;
    process::ProHandle cpu{};
    std::vector<std::uint64_t> slot_received;
    std::vector<SimTime> slot_last_arrival;
    std::size_t pending_slot = 0;  // the index the next child reads
};

void set_distrib_setup(process::ObjId module, DistribSetup setup);
DistribShared* distrib_of(process::ObjId module);

// Spec 17.5: hand a packet to another slot through the backplane.
void slot_forward(packet::Packet pk, std::size_t slot_index, DistribShared& shared);

class RteSlot final : public process::Process {
public:
    static constexpr std::string_view kModelName = "ip_rte_slot";
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    std::size_t slot_index() const { return index_; }
    std::uint64_t received() const { return received_; }

private:
    void init_enter();
    void arrival_enter();
    bool arrival() const;

    DistribShared* shared_ = nullptr;
    std::size_t index_ = 0;
    std::uint64_t received_ = 0;
};

class RteDistribCpu final : public process::Process {
public:
    ~RteDistribCpu() override;
    static constexpr std::string_view kModelName = "ip_rte_distrib_cpu";
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    DistribShared* shared() const { return shared_; }
    std::size_t slot_count() const { return shared_ != nullptr ? shared_->slot_handles.size() : 0; }

private:
    void init_enter();
    void idle_exit();

    std::unique_ptr<DistribShared> owned_;
    DistribShared* shared_ = nullptr;
};

// Registers `ip_rte_support`, `ip_rte_distrib_cpu` and `ip_rte_slot`.
void register_models(process::ProcessModelRegistry& reg);

}  // namespace netlab::rtesupport
