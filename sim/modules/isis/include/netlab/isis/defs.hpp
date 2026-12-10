#pragma once
// The data structures the IS-IS processes own (spec-isis.md sections 1, 11, 14.4 and 16).
//
// OPNET keeps all of this in `IsisT_System` and friends, allocated out of named memory pools and
// reached through pointers kept in process state variables. We keep the same shape -- one
// `System` per node, owned by the root process and installed as the module's memory, with the
// interface table indexed by IP interface index and one interface FSM per (interface, level) --
// but with owning smart pointers and stable addresses, so that nothing a result depends on can
// be derived from an address (CONTRACT.md).
//
// Two structural departures from OPNET, both recorded in sim/docs/isis.md:
//
//  * the LSP database is per NODE, indexed by level with the area list as a filter, instead of
//    the process-wide singleton keyed by (level, area set) that OPNET shares between every
//    IS-IS system in the simulation (spec 11.1);
//  * the sequence-number counters start at 1, so that sequence number 0 stays reserved for the
//    "I know of this LSP but have not got it yet" placeholder of spec 12.4 (spec 11.3, T-18).
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/ip/routing_api.hpp"
#include "netlab/isis/config.hpp"
#include "netlab/isis/const.hpp"
#include "netlab/isis/graph.hpp"
#include "netlab/isis/id.hpp"
#include "netlab/isis/log.hpp"
#include "netlab/isis/pdu.hpp"
#include "netlab/isis/stats.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::isis {

struct System;
struct Interface;
struct IntfFsm;

// ---- a neighbour of one (interface, level) (spec 6, 7) ----------------------------------------
struct Neighbor {
    Id system_id{};
    NbrState state = NbrState::Initializing;  // `isis_neighbor_create` pre-sets this (spec 6.8)
    NbrState prev_state = NbrState::Initializing;
    // Latched from an IIH only while the neighbour is `Up` (spec 6.5): a neighbour that has
    // never been `Up` has priority 0 and an empty LAN id and cannot win a DIS election.
    std::uint32_t priority = 0;
    Id lan_id{};
    netaddr::Ipv4Address address{};  // latched on FIRST sight and never updated
    IpSupport ip_support = IpSupport::None;
    IpSupport mt_attach_status = IpSupport::None;
    process::ProHandle proc{};
    process::Evhandle hold_timer{};
    IntfFsm* fsm = nullptr;  // the (interface, level) this neighbour belongs to

    bool address_valid() const { return !address.is_unspecified(); }
};

// ---- one interface FSM: one per (interface, level) (spec 5) ------------------------------------
struct IntfFsm {
    IntfLevel level = IntfLevel::L1;
    Interface* intf = nullptr;
    System* system = nullptr;
    process::ProHandle proc{};

    IntfState state = IntfState::Down;
    IntfState prev_state = IntfState::Down;
    DisStatus dis_status = DisStatus::Dis;
    Id dis_sysid{};        // the placeholder of spec 5.1 until the first election
    Id lan_id{};           // our own LAN id, or the winner's
    Id prev_dis_sysid{};   // saved on entering `Calc DIS` (spec 5.4)
    Neighbor* dis_nbr = nullptr;

    std::uint32_t priority = kDefaultPriority;
    std::uint32_t metric = kDefaultMetric;
    // `lan_iih_send_interval` is the live period: it becomes `lan_dis_iih_interval` while the
    // local system is the DIS and is restored from `lan_iih_interval` on leaving `DIS`.
    double lan_iih_send_interval = kDefaultHelloInterval;
    double lan_iih_interval = kDefaultHelloInterval;
    double lan_dis_iih_interval = kDefaultHelloInterval / kDefaultHelloMultiplier;
    double wait_interval = kDefaultHelloInterval * kWaitMultiplier;
    double csnp_interval = kDefaultCsnpInterval;
    std::uint32_t hello_multiplier = kDefaultHelloMultiplier;

    bool psnp_required = false;
    // `Timers.Retransmit Interval`, per (interface, level) as the model keeps it: a short tick
    // count compared against a double (spec 5.8).
    double retrans_interval = kDefaultRetransmitInterval;
    // The counter is only ever incremented, compared and zeroed, so its width is not observable
    // -- but a signed 16-bit one overflows (undefined behaviour) for a configured interval above
    // 32767, where the reset condition is never reached (spec 5.8, 24.19). The attribute itself
    // is clamped to `kMaxRetransmitInterval` where it is read.
    std::uint32_t retrans_count = 0;
    std::size_t num_up_neighbors = 0;

    process::Evhandle lan_iih_timer{};
    process::Evhandle wait_timer{};
    process::Evhandle csnp_timer{};
    process::Evhandle psnp_timer{};

    // Insertion order matters: a new neighbour goes to the HEAD of the list (spec 7.1, 7.2).
    std::vector<std::unique_ptr<Neighbor>> neighbors;

    Level isis_level() const { return level_of(level); }
    Neighbor* find_neighbor(const Id& system_id);
    const Neighbor* find_neighbor(const Id& system_id) const;
};

// ---- one interface (spec 16.2) -----------------------------------------------------------------
struct Interface {
    System* system = nullptr;  // so that a timer callback can reach the system from the handle
    std::int32_t index = kIntfIndexInvalid;  // the IP interface-table index
    std::string name;
    IntfType type = IntfType::P2P;
    Level circuit_type = Level::L1L2;
    bool loopback = false;
    // The coarse Up/Down the parent interface carries, which `interface_pdu_send` and LSP
    // generation test; a level-1-2 circuit that is up at either level counts as up for both
    // (spec 5.2).
    IntfState state = IntfState::Down;
    netaddr::Ipv4Address ip_address{};
    netaddr::Ipv4Prefix prefix{};
    std::vector<netaddr::Ipv4Address> secondary_addresses;
    std::vector<netaddr::Ipv4Prefix> secondary_prefixes;
    IpSupport ip_support = IpSupport::Ipv4;
    // Hard-coded true in `isis_interface_create` and never written again, which is why every
    // IPv4 point-to-point neighbour entry in a generated LSP carries a TE sub-TLV (spec 13.3).
    bool te_enabled = true;
    // `ip_rte_intf_is_unconnected`: an interface with no link attached reaches `Waiting` or
    // `Point-to-Point` but never starts its hello chain (spec 4.1, 5.3, 5.5).
    bool connected = true;

    // Per-interface, NOT per-level: on a level-1-2 point-to-point circuit there is exactly one
    // ISH chain and one IIH chain for both levels (spec 6.2).
    double ish_send_interval = kDefaultHelloInterval;
    double p2p_iih_send_interval = kDefaultHelloInterval;
    double retrans_interval = kDefaultRetransmitInterval;
    process::Evhandle ish_timer{};
    process::Evhandle p2p_iih_timer{};

    std::array<std::unique_ptr<IntfFsm>, kIntfLevelMax> fsm{};

    IntfFsm* fsm_of(Level l) {
        const std::size_t k = index_of(intf_level_of(l));
        return fsm[k].get();
    }
    const IntfFsm* fsm_of(Level l) const {
        const std::size_t k = index_of(intf_level_of(l));
        return fsm[k].get();
    }
    bool runs_level(Level l) const { return fsm_of(l) != nullptr; }
    std::uint8_t circuit_id() const { return static_cast<std::uint8_t>(index + 1); }
    // `ISIS_INTF_IS_UP`: exactly `Up`, so a loopback (whose coarse state is `Loopback`) is not
    // "up" and nothing can be sent on it. LSP generation skips only `Down`, which is why a
    // loopback's address still reaches the LSP (spec 13.3).
    bool is_up() const { return state == IntfState::Up; }
    bool is_down() const { return state == IntfState::Down; }
};

// ---- per-level control block (spec 4, 11.3) ---------------------------------------------------
struct LevelControl {
    Level level = Level::L1;
    // Our port starts both counters at 1 (spec 11.3); OPNET starts them at 0.
    std::uint32_t next_lsp_seq_num = 1;
    std::uint32_t next_psn_seq_num = 1;
    std::vector<Interface*> interfaces;  // the interfaces that run this level, in index order
    process::Evhandle lsp_gen_ev{};
    // The scheduling stamp of spec 4.3: "when we last decided", written even when the call is
    // deferred.
    std::array<SimTime, kNumTopology> last_rt_calc_time{};
    // The stamp spec 14.2 compares against the area database's `last_update`: when the SPF for
    // this (level, topology) last actually ran.
    std::array<SimTime, kNumTopology> last_spf_time{};
    std::array<double, kNumTopology> rt_calc_time{kDefaultSpfMinInterval, kDefaultSpfMinInterval};
    std::array<process::Evhandle, kNumTopology> rt_calc_call{};
};

// ---- the LSP database (spec 11) ----------------------------------------------------------------
struct AreaLspDb {
    Level level = Level::L1;
    std::vector<Id> areas;
    // Sorted by `Id::compare_with_length` over the LSP ids: id length first, then the bytes
    // (spec 11.1). `unique_ptr` keeps the addresses stable, because the SPF graph's vertex and
    // edge client states point into the stored PDUs.
    std::vector<std::unique_ptr<Pdu>> lsps;
    std::array<bool, kNumTopology> dirty{true, true};
    std::array<SimTime, kNumTopology> last_update{};
    std::array<std::unique_ptr<graph::Graph>, kNumTopology> graphs{};

    std::size_t find(const Id& lsp_id) const;  // npos when absent (prefix comparison, spec 11.2)
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);
};

struct LspDatabase {
    std::vector<std::unique_ptr<AreaLspDb>> dbs;
    // The (level, area) database, created on first use.
    AreaLspDb* get(Level level, const std::vector<Id>& areas);
    AreaLspDb* find(Level level, const std::vector<Id>& areas) const;
};

// ---- the IS-IS route table (spec 14.4) ---------------------------------------------------------
struct RteNextHop {
    netaddr::Ipv4Address address{};
    std::int32_t intf_index = kIntfIndexInvalid;
    friend bool operator==(const RteNextHop&, const RteNextHop&) = default;
};

struct RteEntry {
    netaddr::Ipv4Prefix dest{};
    std::uint64_t cost = 0;
    RteType rte_type = RteType::L1Internal;
    SimTime last_update_time{};
    std::vector<RteNextHop> next_hops;
    // "Was this prefix already touched in this SPF run?" is decided by `last_update_time`; the
    // previous run's entry is kept so that the IP-table update can tell an add from a change.
    bool existed_before = false;
    std::uint64_t cost_before = 0;
    RteType type_before = RteType::L1Internal;
    std::vector<RteNextHop> hops_before;
};

struct RteTable {
    // Sorted in DESCENDING prefix order, because the model's comparator swaps its arguments
    // (spec 14.4).
    std::vector<std::unique_ptr<RteEntry>> entries;
    std::int64_t admin_weight = kDefaultAdminWeight;
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    // The position of a destination, or `npos`: a binary search on the order the inserts keep.
    std::size_t index_of_dest(const netaddr::Ipv4Prefix& p) const;
    RteEntry* find(const netaddr::Ipv4Prefix& p);
    const RteEntry* find(const netaddr::Ipv4Prefix& p) const;
};

// Diagnostics the tests read. They are never used for a decision, so nothing about them can
// reach a result; the counters are unconditional and bounded, the trace is only kept when the
// module attribute `isis record history` is on (the same arrangement the routing core uses).
struct Counters {
    std::uint64_t pdus_sent = 0;
    std::uint64_t pdus_received = 0;
    std::uint64_t ish_sent = 0;
    std::uint64_t iih_sent = 0;
    std::uint64_t lsp_sent = 0;
    std::uint64_t csnp_sent = 0;
    std::uint64_t psnp_sent = 0;
    std::uint64_t lsp_generated = 0;
    std::uint64_t psn_lsp_generated = 0;
    std::uint64_t lsp_installed = 0;
    std::uint64_t lsp_retransmitted = 0;
    std::uint64_t spf_runs = 0;
    std::uint64_t elections = 0;
    // The notifications of spec 6.8, counted where they are posted: a broadcast circuit posts
    // ISISC_NEIGHBOR_CHANGE_CODE to its interface FSM, a point-to-point one an LS-change code to
    // the root. T-12 counts them.
    std::uint64_t neighbor_change_posted = 0;
    std::uint64_t ls_nbr_change_posted = 0;
    std::uint64_t ls_intf_change_posted = 0;
    std::uint64_t ls_fail_recover_posted = 0;
    std::uint64_t ls_ext_route_posted = 0;
};

struct PduTraceEntry {
    SimTime time{};
    PduType type = PduType::Invalid;
    std::int32_t iface = kIntfIndexInvalid;
    std::uint64_t bits = 0;
    bool sent = false;
    std::uint32_t sequence_num = 0;  // LSPs and SNP entries only
};

// The argument of a scheduled route-calculation callback: one per (level, topology) pair, held
// in the system so that the callback carries no global state.
struct RteCalcArg {
    System* sys = nullptr;
    std::uint8_t code = 0;
};

// ---- the system (one per node) -----------------------------------------------------------------
struct System {
    process::ObjId node = process::kInvalidObjId;
    process::ObjId module = process::kInvalidObjId;
    std::string node_name;
    process::ProHandle root{};

    Id system_id{};
    std::vector<Id> areas;
    Level system_type = Level::L1L2;
    std::size_t system_id_len = kDefaultSystemIdLen;
    std::uint8_t max_area_addrs = static_cast<std::uint8_t>(kDefaultMaxAreaAddrs);
    std::uint8_t options = 0;  // the ISISC_OPT_* bits of spec 2.4
    IpSupport node_ip_support = IpSupport::Ipv4;
    bool isis_active = false;
    double start_time = kDefaultStartTime;
    double lsp_gen_time = kDefaultLspGenInterval;  // parsed, never used (spec 13.6)
    int ip_outstrm = 0;                            // the stream index towards ip_encap

    std::array<LevelControl, kIntfLevelMax> level_control{};
    // Indexed by IP interface index; a null entry is an interface that does not run IS-IS. Its
    // size is what the SRM/SSN bit arrays are sized from (spec 12.1).
    std::vector<std::unique_ptr<Interface>> intf_table;
    LspDatabase db;
    RteTable rte_table;
    std::vector<IpReach> ext_routes;  // the redistributed routes of spec 15.4

    IsisConfig cfg;
    SimAttrs sim;
    Counters counters;
    std::vector<PduTraceEntry> pdu_trace;
    Logger log;
    Stats stats;
    ip::RouteApi ip{};

    // Damping state of spec 4.2 / 4.3.
    process::Evhandle ls_change_ext_ev{};
    process::Evhandle ls_change_sig_ev{};
    std::array<process::Evhandle, kNumTopology> rt_calc_ev{};
    std::array<RteCalcArg, 4> calc_args{};
    std::array<RteCalcArg, kIntfLevelMax> lsp_gen_args{};
    // The redistribution metric per source protocol, -1 = this source is not redistributed
    // (spec 15.3). Indexed by `ip::RouteProto`.
    std::array<double, 32> redist_metric{};

    LevelControl& control(Level l) { return level_control[index_of(intf_level_of(l))]; }
    const LevelControl& control(Level l) const { return level_control[index_of(intf_level_of(l))]; }
    bool runs(Level l) const { return has_level(system_type, l); }
    bool wide_metrics(Level l) const {
        return (options & (l == Level::L2 ? sys_opt::kWideMetricsL2 : sys_opt::kWideMetricsL1)) != 0;
    }
    std::uint32_t max_link_metric(Level l) const {
        return wide_metrics(l) ? kMaxLinkMetricWide : kMaxLinkMetricNarrow;
    }
    std::uint32_t max_path_metric(Level l) const {
        return wide_metrics(l) ? kMaxPathMetricWide : kMaxPathMetricNarrow;
    }
    std::size_t num_interfaces() const { return intf_table.size(); }
    Interface* interface(std::int32_t index) {
        if (index < 0 || static_cast<std::size_t>(index) >= intf_table.size()) return nullptr;
        return intf_table[static_cast<std::size_t>(index)].get();
    }
    const Interface* interface(std::int32_t index) const {
        if (index < 0 || static_cast<std::size_t>(index) >= intf_table.size()) return nullptr;
        return intf_table[static_cast<std::size_t>(index)].get();
    }
    Id own_lsp_id() const { return Id::lsp_id(system_id, 0, 0); }
    System() { redist_metric.fill(-1.0); }
};

// The payload of a nested synchronous invocation (spec 10.5).
struct InvokeInfo {
    int code = 0;
    void* data = nullptr;
};

// What the root hands an interface FSM with `kMessageRcvd`: the PDU (ownership transfers to the
// child) and the interface it arrived on.
struct LevelPacketData {
    std::unique_ptr<Pdu> pdu;
    Interface* rcvd_intf = nullptr;
};

}  // namespace netlab::isis
