#pragma once
// The OSPF data model: the router, its areas, its interfaces and their neighbours, the
// link-state database and everything that operates on them -- the DR/BDR election, LSA
// origination, installation, flooding, acknowledgement and the MaxAge rules
// (spec-ospf.md sections 1, 5, 6, 8, 10).
//
// An area is a plain structure hanging off the router, not a process, exactly as in the
// reference model. Interfaces and neighbours are structures too; their *process* is the FSM
// that drives them (processes.hpp).
//
// Ownership and determinism: every list is a vector in insertion order, addressed by index.
// Interfaces and neighbours are held in `std::vector<std::unique_ptr<>>` so their addresses are
// stable; LSAs are held as `shared_ptr` so that a neighbour's retransmission list can keep an
// instance alive exactly as the reference model's `rxmt_count` does. No container is iterated
// in an order that depends on a hash or an address.
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <string>
#include <vector>

#include "netlab/ip/routing_api.hpp"
#include "netlab/ospf/config.hpp"
#include "netlab/ospf/convergence.hpp"
#include "netlab/ospf/formats.hpp"
#include "netlab/ospf/graph.hpp"
#include "netlab/ospf/log.hpp"
#include "netlab/ospf/lsa.hpp"
#include "netlab/ospf/stats.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/rng/generator.hpp"

namespace netlab::ospf {

// A uniform draw in [0, limit) from a process's own stream, or 0 when the stream is absent.
double ospf_uniform(rng::Rng* r, double limit);

using LsaRef = std::shared_ptr<Lsa>;

struct OspfInterface;
struct OspfArea;
struct OspfRouter;
struct OspfModuleData;

// ---- neighbour (spec 6.15) --------------------------------------------------------------------
struct OspfNeighbor {
    OspfInterface* interface = nullptr;
    process::ProHandle proc_handle{};
    // The owning process's own RNG substream. Timer handlers run as call interrupts, where our
    // KP layer has no "current process", so the uniform draws of spec 13 go through this
    // pointer instead of op_dist_uniform. It is the same stream either way.
    rng::Rng* rng = nullptr;
    process::ObjId objid = process::kInvalidObjId;

    NeighborState state = NeighborState::Down;
    Ipv4Address nbr_id{};      // router id
    Ipv4Address ip_address{};  // the neighbour's address on this interface
    int priority = 1;
    bool master_status = false;
    std::int32_t sequence_num = 0;
    Ipv4Address dr_id{};
    Ipv4Address backup_dr_id{};
    int options = 0;
    std::size_t last_dd_lsa_header_index = 0;

    std::vector<LsaRef> ls_transmit_list;    // LS retransmission list (instances)
    std::vector<LsaHeader> dbase_sum_list;   // deep copies of headers
    std::vector<LsaHeader> ls_request_list;  // what we still need
    std::vector<LsaHeader> pending_req;      // what we have asked for

    process::Evhandle inactive_timer{};
    process::Evhandle rxmt_timer{};
    process::Evhandle lsa_rxmt_timer{};
    std::optional<packet::Packet> last_message;  // the copy the rxmt timer resends
    // The remembered DD the slave replays while its summary list is still alive (spec 6.18).
    process::Evhandle dbase_sum_free_timer{};

    // Diagnostics the tests read; never used for a decision.
    std::vector<NeighborState> state_history;
    SimTime last_hello{};  // when the inactivity timer was last reset
    SimTime went_down{};   // when the inactivity timer took the neighbour down
    std::uint64_t ls_request_packets_sent = 0;
    std::uint64_t dd_packets_sent = 0;
    std::uint64_t acks_direct = 0;
    std::uint64_t retransmitted_lsas = 0;

    bool adjacent() const { return state >= NeighborState::Exchange; }
};

// ---- virtual link (spec 10.8) -----------------------------------------------------------------
struct VirtualLink {
    Ipv4Address neighbor_router_id{};
    Ipv4Address transit_area_id{};
    OspfArea* transit_area = nullptr;
    OspfInterface* virtual_intf = nullptr;
    bool virtual_interface_up = false;
    VirtualLinkConfig cfg{};
};

// ---- interface (spec 5.12) --------------------------------------------------------------------
struct OspfInterface {
    OspfRouter* router = nullptr;
    OspfArea* parent_area = nullptr;
    process::ProHandle proc_handle{};
    rng::Rng* rng = nullptr;  // see OspfNeighbor::rng
    InterfaceConfig cfg{};

    InterfaceState oper_state = InterfaceState::Down;
    InterfaceType interface_type = InterfaceType::PtToPt;
    Ipv4Address interface_address{};
    Ipv4Address interface_mask{};
    std::vector<netaddr::Ipv4Prefix> secondary;
    std::int32_t interface_num = -1;  // IP interface table index
    std::uint32_t mtu = 1500;
    bool intf_unnumbered = false;
    bool connected = true;
    bool passive_mode = false;
    int cost = 1;
    int router_priority = 1;
    double hello_interval = 10.0;
    double router_dead_interval = 40.0;
    double transmit_delay = 1.0;
    double retransmit_interval = 5.0;
    double delay_seconds = 1e-4;
    int ospf_version = 2;

    Ipv4Address dr_id{}, dr_intf_addr{};
    std::int32_t dr_intf_id = -1;
    Ipv4Address backup_dr_id{}, backup_dr_intf_addr{};
    std::int32_t backup_dr_intf_id = -1;
    Ipv4Address prev_dr_id{};
    std::size_t previous_num_adj_nbr = 0;

    std::vector<std::unique_ptr<OspfNeighbor>> neighbors;  // insertion order
    std::vector<LsaHeader> delayed_ack_list;               // belongs to the INTERFACE (spec 8.16)

    process::Evhandle hello_timer{};
    process::Evhandle wait_timer{};
    process::Evhandle network_lsa_regen{};
    process::Evhandle delayed_ack_timer{};
    process::Evhandle lsa_generation_event{};
    bool in_all_dr_group = false;

    // The virtual link this interface serves, when it is a virtual interface.
    VirtualLink* vlink = nullptr;

    // Diagnostics.
    std::vector<InterfaceState> state_history;
    std::vector<SimTime> state_times;  // when each of those changes happened
    std::vector<SimTime> hello_times;  // when each Hello was sent (record_history only)
    SimTime came_up{};                 // when the interface last left Down
    std::uint64_t hellos_sent = 0;
    std::uint64_t elections = 0;
    std::uint64_t acks_delayed_packets = 0;

    OspfNeighbor* find_neighbor_by_address(Ipv4Address a) const;
    OspfNeighbor* find_neighbor_by_router_id(Ipv4Address id) const;
    OspfNeighbor* find_neighbor_by_dr_address(Ipv4Address a) const;
    std::size_t count_state(NeighborState s) const;
    std::size_t count_at_least(NeighborState s) const;
    bool is_virtual() const { return interface_type == InterfaceType::VirtualLink; }
};

// A position index over one LSA list, so that `lsa_lookup` is not a scan. The lists themselves
// stay exactly as they are -- their order drives flooding, the database-summary list and the SPF
// vertex order -- and this sits beside them.
//
// It is a self-validating cache, never an authority: a hit is only believed when the element it
// points at still carries the key, and the index is rebuilt otherwise. So a mutation site that
// forgets to tell the index cannot make a lookup wrong, only slow. `std::map`, not
// `unordered_map`, so no result can depend on a hash.
//
// Growing the list by appending leaves every existing position untouched, which is why the usual
// case -- installing N LSAs and looking each one up -- costs O(log N) each and not a rebuild
// each: only the new tail is indexed. An erase shifts positions and forces one rebuild.
class LsaIndex {
public:
    using Key = std::tuple<std::uint8_t, std::uint32_t, std::uint32_t>;  // type, link state id, adv router
    static Key key_of(const LsaHeader& h) {
        return Key{static_cast<std::uint8_t>(h.type), h.link_state_id.value(), h.router_id.value()};
    }
    // The LSA with this key, or nullptr. `list` is the authority.
    LsaRef find(const std::vector<LsaRef>& list, const Key& k);
    // Must be called by every site that ERASES from the indexed list, because an erase moves the
    // positions after it and can leave the list's size unchanged if an append follows. Appends
    // and in-place replacements (which keep the key) need no call: `find` picks them up itself.
    void invalidate() {
        pos_.clear();
        indexed_ = 0;
    }

private:
    void sync(const std::vector<LsaRef>& list);
    void rebuild(const std::vector<LsaRef>& list);
    std::map<Key, std::size_t> pos_;
    std::size_t indexed_ = 0;  // how many leading elements of the list are known to be indexed
};

// ---- area (spec 10.1) -------------------------------------------------------------------------
struct OspfArea {
    OspfRouter* router = nullptr;
    Ipv4Address area_id{};
    std::size_t area_index = 0;  // contiguous index for the per-area statistics
    AreaType area_type = AreaType::Normal;
    int default_cost = 1;
    bool transit_capability = false;

    std::vector<OspfInterface*> interfaces;      // insertion order
    std::vector<VirtualLink*> virtual_links;
    std::vector<OspfInterface*> loopbacks;
    std::vector<netaddr::Ipv4Prefix> address_list;       // advertised aggregates
    std::vector<netaddr::Ipv4Prefix> hidden_addr_list;   // ranges that advertise nothing
    std::vector<bool> address_active;                    // recomputed every SPF run

    std::vector<LsaRef> router_lsas;
    std::vector<LsaRef> network_lsas;
    std::vector<LsaRef> summary_lsas;
    std::vector<LsaRef> asbr_summary_lsas;

    process::Evhandle router_lsa_regen{};

    // One index per list of this area; the AS-external one lives on the router, beside its list.
    LsaIndex router_lsa_index;
    LsaIndex network_lsa_index;
    LsaIndex summary_lsa_index;
    LsaIndex asbr_summary_lsa_index;

    bool stubby() const { return area_type == AreaType::Stub || area_type == AreaType::TotallyStub; }
    bool normal() const { return area_type == AreaType::Normal; }
    std::vector<LsaRef>* list_for(LsaType t);
    const std::vector<LsaRef>* list_for(LsaType t) const;
    // The lookup index that belongs to that list; `nullptr` for a type with no list.
    LsaIndex* index_for(LsaType t);
};

// ---- routing-table entry (spec 9.2) -----------------------------------------------------------
struct RtePath {
    Ipv4Address next_hop{};
    Ipv4Address adv_router{};
    std::int32_t out_intf_index = -1;
    friend bool operator==(const RtePath& a, const RtePath& b) {
        return a.next_hop == b.next_hop && a.out_intf_index == b.out_intf_index;
    }
};

struct RteEntry {
    RouteDestType route_dest_type = RouteDestType::Invalid;
    RouteDestType additional_route_dest_type = RouteDestType::Invalid;
    netaddr::Ipv4Prefix dest_prefix{};
    Ipv4Address area_id{};
    PathType path_type = PathType::IntraArea;
    int cost = 0;
    std::vector<RtePath> path_list;
    Ipv4Address adv_router{};

    bool same_key(const RteEntry& o) const {
        return dest_prefix == o.dest_prefix && route_dest_type == o.route_dest_type;
    }
};

// The OSPF routing table: the "new" version an SPF run writes, the current version it is
// corroborated against, and the administrative distances (spec 9.2).
struct OspfRteTable {
    std::vector<RteEntry> current;
    std::vector<RteEntry> next;
    std::int64_t admin_intra_area = 110;
    std::int64_t admin_inter_area = 110;
    std::int64_t admin_external = 110;
    bool dirty_flag = true;
    SimTime last_calc_time{};
    SimTime next_sched_time{};
    std::uint64_t calculations = 0;

    const RteEntry* find(const netaddr::Ipv4Prefix& p, RouteDestType t) const;
    RteEntry* find_mut(const netaddr::Ipv4Prefix& p, RouteDestType t);
    const RteEntry* find_next(const netaddr::Ipv4Prefix& p, RouteDestType t) const;
    RteEntry* find_next_mut(const netaddr::Ipv4Prefix& p, RouteDestType t);
    std::int64_t admin_for(PathType t) const;
};

// ---- the router: one per OSPF process (spec 1) ------------------------------------------------
struct OspfRouter {
    OspfModuleData* module_data = nullptr;
    std::size_t index = 0;
    std::int32_t tag = 1;
    std::uint8_t instance_id = 0;
    int ospf_version = 2;
    ProcessConfig cfg{};
    Ipv4Address router_id{};
    bool ospf_active = false;
    bool started = false;

    std::vector<std::unique_ptr<OspfArea>> areas;  // insertion order
    OspfArea* backbone_area = nullptr;
    std::vector<std::unique_ptr<OspfInterface>> interfaces;
    std::vector<std::unique_ptr<VirtualLink>> vlinks;
    std::vector<LsaRef> as_external_lsas;
    LsaIndex as_external_lsa_index;
    std::vector<LsaRef> static_as_external_lsas;

    OspfRteTable table;
    process::ProHandle proc_handle{};
    int ip_outstrm = 0;
    int options = 0;  // the ASBR announcement guard of spec 10.7

    // The LSA sequence counter. The reference model has ONE counter for the whole simulation
    // (spec 8.3); a global mutable integer touched by every partition would destroy
    // determinism, so ours is per router with a reproducible base (spec 17.4).
    std::int32_t lsa_seq_counter = 0;

    double spf_calc_delay = 5.0;  // -1 means "periodic" (spec 9.6)
    double spf_hold_time = 10.0;

    // Diagnostics.
    std::uint64_t lsas_originated = 0;
    std::uint64_t lsas_installed = 0;
    std::uint64_t spf_runs = 0;
    std::uint64_t routes_installed = 0;

    ProcessStats stats{};

    std::int32_t next_lsa_seq() { return lsa_seq_counter++; }
    OspfArea* find_area(Ipv4Address id);
    const OspfArea* find_area(Ipv4Address id) const;
    OspfArea* ensure_area(Ipv4Address id, AreaType type, int default_cost);
    OspfInterface* find_interface_by_address(Ipv4Address a);
    OspfInterface* find_interface_by_index(std::int32_t iface);
    bool is_abr() const;    // at least two areas with an active interface
    bool is_asbr() const;   // originates any AS-external LSA
    std::size_t neighbors_in_exchange_or_loading() const;
    std::vector<LsaRef>* external_list() { return &as_external_lsas; }
};

// ---- the module's shared memory ---------------------------------------------------------------
struct OspfModuleData {
    process::ObjId module = process::kInvalidObjId;
    process::ObjId node = process::kInvalidObjId;
    std::string node_name;
    OspfSetup setup{};
    std::vector<std::unique_ptr<OspfRouter>> routers;
    GlobalStats stats{};
    // The per-router routing-convergence object of spec 14.5 (convergence.hpp). One per node,
    // as in the reference model, where the object is keyed by the node and shared by every OSPF
    // process running on it.
    Convergence convergence{};
    Journal journal;
    ip::RouteApi ip{};
    int ip_outstrm = 0;
    bool ip_discovered = false;
    // Simulation attributes, read once (spec 12.1).
    bool sim_efficiency = kSimEffDefault;
    double stop_time = kStopTimeDefault;
    std::string vendor_name;
    // The hand-over of the packet currently being dispatched: the root process reads the
    // indication ICI and the child reads these three (the reference model's
    // `ospf_message_src_addr` / `ospf_message_ici_ptr`, spec 1.2).
    Ipv4Address pending_src{};
    Ipv4Address pending_dest{};
    Ipv4Address pending_rcv_intf{};
    // Diagnostics the tests read.
    std::uint64_t packets_sent = 0;
    std::uint64_t packets_received = 0;
    std::uint64_t packets_dropped = 0;

    OspfRouter* router_of_tag(std::int32_t tag);
    OspfRouter* router_at(std::size_t index);
};

// The configuration seam: a module's setup is handed over before the run.
void set_ospf_setup(process::ObjId module, OspfSetup setup);
void clear_ospf_setups();
// The configuration of one `ospf` module, BY VALUE: the process-wide map it comes out of is
// shared between the worker threads, and a pointer into it would be read without the mutex.
std::optional<OspfSetup> ospf_setup_of(process::ObjId module);
// The module data of a running module, for the tests.
OspfModuleData* module_data_of(process::ObjId module);

// ---- simulation-efficiency gate (spec 11.4) ---------------------------------------------------
// True when the model must stop doing periodic work: efficiency is on and `at` is at or past
// the stop time.
bool efficiency_blocks(const OspfModuleData& md, double at_seconds);

// ---- LSA database operations (spec 8) ---------------------------------------------------------
// Lookup by (Link State ID, Advertising Router, type) in the right list; type 5 is router-wide.
LsaRef lsa_lookup(OspfArea& area, LsaType type, Ipv4Address link_state_id, Ipv4Address adv_router);
LsaRef lsa_lookup(const OspfRouter& router, const OspfArea* area, LsaType type, Ipv4Address link_state_id,
                  Ipv4Address adv_router);
// Installs (replacing any instance with the same identity), stamps, writes the installation
// statistic, purges older copies from every neighbour's retransmission list, marks the routing
// table dirty and schedules SPF when SPF is LSA-driven (spec 8.17).
void lsa_install(OspfArea& area, LsaRef lsa);
// Sets the age to MaxAge and floods that one LSA into the area (spec 8.14).
void lsa_flush(OspfArea& area, const LsaRef& lsa);
// Deletes every MaxAge LSA with rxmt_count 0 from the router-LSA, network-LSA and
// network-summary lists of every area -- exactly those three lists (spec 8.14).
void lsa_max_age_purge(OspfRouter& router);
// Purges equal-or-older copies of `lsa` from every neighbour's retransmission list.
void lsa_neighbor_rxmt_list_purge(OspfRouter& router, const Lsa& lsa);
// Schedules the SPF calculation (spec 9.6).
void lsa_spf_calc_schedule(OspfRouter& router);

// ---- LSA origination (spec 8.7, 8.8, 8.18) ----------------------------------------------------
// The area's router-LSA. Returns nothing when the MinLSInterval guard suppressed it, when the
// process is not active, or when nothing would be advertised.
LsaRef area_router_links_lsa_create(OspfArea& area, bool override_timer_check);
// Installs it and appends it to `flood_list`.
bool area_router_links_lsa_originate(OspfArea& area, std::vector<LsaRef>& flood_list, bool override_timer_check);
// The interface's network-LSA (only in state DR with at least one Full neighbour).
LsaRef interface_network_links_lsa_create(OspfInterface& intf, bool override_timer_check);
bool interface_network_links_originate(OspfInterface& intf, std::vector<LsaRef>& flood_list,
                                       bool override_timer_check);
// The deferred ("lazy") origination of spec 8.18.
void lsa_lazy_generate(OspfInterface& intf, int code);

// ---- flooding and acknowledgement (spec 8.15, 8.16) -------------------------------------------
struct FloodContext {
    OspfNeighbor* rcvd_nbr = nullptr;
    OspfInterface* originated_intf = nullptr;
    bool self_orig = false;
    bool received_from_dr = false;
};
void area_flood(OspfArea& area, std::vector<LsaRef> lsa_list, const FloodContext& ctx);
bool interface_flood(OspfArea& area, OspfInterface& intf, const LsaRef& lsa, const FloodContext& ctx);
void lsa_ack_direct_send(OspfNeighbor& nbr, const LsaHeader& h);
void lsa_ack_delayed_send(OspfNeighbor& nbr, const LsaHeader& h);

// ---- arrival rules (spec 8.12, 8.13) ----------------------------------------------------------
void lsa_list_process(std::vector<Lsa> arriving, OspfArea& area, OspfNeighbor& nbr, bool is_dest_multicast);
void lsa_self_orig_rcvd(OspfRouter& router, OspfArea& area, OspfInterface& intf, const Lsa& lsa);

// ---- sending (spec 6.14, 8.15, 5.7) -----------------------------------------------------------
// Unicast to one neighbour; `rxmt_message` arms the per-message retransmission timer and stores
// the copy the timer resends.
// Sends one packet to a neighbour. `rxmt_message` stores a copy and arms the per-message
// retransmission timer (spec 6.14); `is_retransmission` says this packet IS that stored copy
// going out again, which is what decides the statistics it is counted in (spec 14.3).
void neighbor_message_send(OspfNeighbor& nbr, packet::Packet pk, bool rxmt_message,
                           bool is_retransmission = false);
// Out of one interface to the right multicast group, or as successive unicasts (spec 8.15).
void interface_message_adj_send(OspfInterface& intf, packet::Packet pk);
// The Hello send path of spec 5.7.
void interface_hello_message_send(OspfInterface& intf, packet::Packet pk);
packet::Packet message_hello_create(OspfInterface& intf);

// ---- DR/BDR election (spec 5.9) ---------------------------------------------------------------
// The candidate filter and the choice of spec 5.9.
const OspfNeighbor* interface_dr_choose(const OspfInterface& intf, Ipv4Address exclude, bool want_backup);
// Runs the election. Returns false when the election was abandoned (no candidate and own
// priority 0), in which case nothing was written.
bool interface_dr_elect(OspfInterface& intf);
// Classifies this router after the election.
DrStatus interface_dr_status(const OspfInterface& intf);

// ---- state changes (spec 5.10, 6.10) ----------------------------------------------------------
void interface_state_change(OspfInterface& intf, InterfaceState new_state, InterfaceEvent event);
void neighbor_state_change(OspfNeighbor& nbr, NeighborState new_state, NeighborEvent event);

// ---- adjacency helpers (spec 6.3, 6.6, 6.12) --------------------------------------------------
bool neighbor_adj_eval(const OspfNeighbor& nbr);
void neighbor_dbase_summary_list(OspfNeighbor& nbr);
OspfNeighbor& interface_neighbor_add(OspfInterface& intf, std::unique_ptr<OspfNeighbor> nbr);
void neighbor_rxmt_list_release(OspfNeighbor& nbr);
void neighbor_adj_tear(OspfNeighbor& nbr);
void neighbor_lsa_rxmt_add(OspfNeighbor& nbr, const LsaRef& lsa);
bool neighbor_lsa_rxmt_remove(OspfNeighbor& nbr, const LsaHeader& h);
LsaRef neighbor_lsa_rxmt_find(const OspfNeighbor& nbr, const LsaHeader& h);
// Sends one LS-Request packet filled to the MTU from the head of the request list, tracking
// every requested header in `pending_req` (spec 6.7, and the same code in spec 8.15).
void neighbor_send_ls_request(OspfNeighbor& nbr);
// The zero-delay purge a neighbour schedules on entering Full (spec 6.9).
void neighbor_max_age_lsa_handle(OspfNeighbor& nbr);
// The slave's "keep the last DD for RouterDeadInterval" timer (spec 6.18).
void neighbor_dbase_sum_free(OspfNeighbor& nbr);
// Builds and sends one Database Description packet (spec 6.5, 6.18). `flags` is OR-ed with the
// MASTER bit whenever `master_status` is set, as the builder of spec 7.3 does.
void neighbor_send_dd(OspfNeighbor& nbr, int flags, const std::vector<LsaHeader>& headers, bool rxmt);

// ---- virtual links (spec 10.8) ----------------------------------------------------------------
bool virtual_link_endpoint_check(const OspfArea& area);
VirtualLink* virtual_link_find(OspfRouter& router, const OspfArea& transit_area, Ipv4Address nbr_router_id);

// ---- the auto cost and the interface bring-up (spec 5.11) -------------------------------------
void interface_sv_init(OspfInterface& intf, const ip::Iface& f, double reference_bandwidth);

// ---- trace / warning helpers ------------------------------------------------------------------
// Is this trace tag switched on? Every `ospf_trace` call site tests this first, because the
// text is built by the caller: with no tag enabled -- the normal case in a simulation run -- the
// `std::format` call and its heap allocation would otherwise run for a line that is thrown away
// (a 32-router chain over 200 s made 9172 of them, 5% of the run's allocations).
bool ospf_tracing(const OspfModuleData& md, std::string_view tag);
void ospf_trace(OspfModuleData& md, std::string_view tag, std::string text);
void ospf_warn(OspfModuleData& md, std::string_view name, std::string text);
void ospf_config_warn(OspfModuleData& md, std::string_view name, std::string text);

}  // namespace netlab::ospf
