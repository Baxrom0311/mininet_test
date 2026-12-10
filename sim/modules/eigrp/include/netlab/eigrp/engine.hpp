#pragma once
// The per-AS EIGRP engine: everything `eigrp_as` does, as protocol logic that talks to the node
// only through `AsHost` (sim/docs/spec-eigrp.md sections 5-13). The process model in
// processes.hpp owns one of these per configured AS and drives it from its FSM.
//
// Function names follow the spec's, so each one can be read against the section that specifies
// it. Everything is deterministic: interfaces in index order, neighbours in discovery order,
// destinations sorted by (network, length, summary rank), routes by ascending cost with
// insertion-order stability for ties (spec 20.7).
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/eigrp/config.hpp"
#include "netlab/eigrp/host.hpp"
#include "netlab/eigrp/message.hpp"
#include "netlab/eigrp/metric.hpp"
#include "netlab/eigrp/tables.hpp"

namespace netlab::eigrp {

// One IP interface as the engine needs to see it (spec 5.1, 5.4, 7.3). The process fills this
// from `ip::IfaceTable`; a test fills it by hand.
struct IfaceInit {
    std::int32_t index = -1;
    std::string name;
    Ipv4Address addr{};
    Ipv4Prefix prefix{};
    std::uint32_t mtu = 1500;
    double link_bandwidth = 0;  // bit/s, 0 = unknown
    double load_bps = 0;
    double reliability = 1.0;  // 0..1, as IP keeps it
    bool loopback = false;
    bool runs_eigrp = false;
    bool link_up = true;
    // Secondary address ranges, handled as separate connected destinations (spec 5.4).
    std::vector<Ipv4Prefix> secondary;
};

// The per-packet interface measurements the `ip_encap_ind_v4` ICI carries (spec 7.3, 15.2).
struct IfaceSample {
    double iface_speed = 0;
    double iface_load = 0;
    double iface_reliability = 0;
    double iface_mtu = 1500;
    bool valid = false;
};

// A received EIGRP message, as the root hands it over (spec 4.1).
struct RxMessage {
    Opcode opcode = Opcode::Invalid;
    Ipv4Address src_addr{};
    Ipv4Address iface_received{};  // the ICI's `interface_received`
    IfaceSample sample{};
    std::optional<ParametersTlv> params;
    std::vector<RouteTlv> tlvs;
    // The sequence and acknowledgement numbers the 120-bit header field carried (spec 14.1),
    // read only in `reliable_transport` mode (19.22).
    std::uint32_t sequence = 0;
    std::uint32_t ack = 0;
    std::uint64_t total_bits = 0;
};

// What the common receive path worked out; the FSM's transition conditions read it (spec 4.2).
struct RxPrepared {
    Opcode opcode = Opcode::Invalid;
    std::int32_t intf_index = -1;
    bool have_neighbour = false;
    std::size_t neighbour_index = 0;
    Ipv4Address src_addr{};
    std::vector<RouteTlv> tlvs;
    std::optional<ParametersTlv> params;
};

// One redistribution notification (spec 12.1). `action` is the routing core's redistribution
// type; `components` are the metric the configuration resolved, or the sentinels of spec 12.4.
enum class RedistAction : std::uint8_t { Add = 0, Withdraw = 1, Update = 2, UpdateDirect = 4 };
struct RedistRoute {
    RedistAction action = RedistAction::Add;
    Ipv4Prefix prefix{};
    std::string source_protocol;      // the name the `Redistribution` row matches on
    ExtProtocolId ext_prot_id = ExtProtocolId::Undef;
    double ext_prot_metric = 0;
    Ipv4Address orig_router{};
    std::int32_t out_iface = -1;      // the interface the other protocol's route points at
    MetricComponents configured{};    // from `Metric` / `Default Metric`, or the sentinels
    bool have_configured = false;
};

class AsEngine {
public:
    AsEngine(AsConfig cfg, Deviations dev, AsHost& host);

    // ---- configuration and start-up ----------------------------------------------------------
    const AsConfig& config() const { return cfg_; }
    AsConfig& config() { return cfg_; }
    const Deviations& deviations() const { return dev_; }
    void set_metric_table(const MetricComponentTable* t) { metric_table_ = t; }
    void set_stop_time(std::optional<SimTime> t) { stop_time_ = t; }
    const std::optional<SimTime>& stop_time() const { return stop_time_; }
    void set_router_id(Ipv4Address a) { cfg_.router_id = a; }
    void set_module_auto_summary(bool* flag) { module_auto_summary_ = flag; }

    // spec 3.2 step 7 / 5.4 / 11.4 / 11.6, in the order the root runs them.
    void interfaces_init(const std::vector<IfaceInit>& ifaces, const std::vector<IfaceConfig>& rows,
                         std::vector<std::pair<ConfigLog, AttrKind>>& log);
    void tables_conn_ntwrk_init();
    void manual_summary_addr_tables_add();
    void passive_ifaces_read(std::vector<std::pair<ConfigLog, AttrKind>>& log);
    void auto_summary_init_start();
    void summary_init_complete();
    // spec 6.1: the INIT -> WAIT action.
    void first_hello_send();

    // ---- state ------------------------------------------------------------------------------
    TopologyTable& topology() { return topo_; }
    const TopologyTable& topology() const { return topo_; }
    InterfaceTable& interfaces() { return ifaces_; }
    const InterfaceTable& interfaces() const { return ifaces_; }
    std::int32_t as_id() const { return cfg_.effective_as(); }
    bool auto_summary_enabled() const;
    // `eigrp_route_table_size_get` (spec 17.2): the number of installed successor routes.
    std::size_t route_table_size() const;

    // ---- the common receive path and the message handlers ------------------------------------
    // spec 4.1. Returns the parsed state the FSM's conditions test; `opcode == Invalid` means
    // the message was discarded (and the reason logged).
    // Taken by value so the FSM can hand over its parsed TLV list instead of copying it; a
    // caller with an lvalue it still needs is unaffected.
    RxPrepared prepare_receive(RxMessage rx);
    // spec 6.2 / 6.3 / 6.4
    void hello_send(std::int32_t intf_index, bool schedule_next);
    void unicast_hello_send(const Neighbour& n, std::int32_t intf_index);
    void hello_process(Ipv4Address src, std::int32_t intf_index, const ParametersTlv& p);
    void neighbor_down_process(int code);
    // spec 8.3 / 9.3 / 9.5
    void update_process(std::vector<RouteTlv> tlvs, std::int32_t intf_index, std::size_t neighbour_index);
    void query_process(std::vector<RouteTlv> tlvs, std::int32_t intf_index, Ipv4Address src,
                       std::size_t neighbour_index);
    void reply_process(std::vector<RouteTlv> tlvs, std::int32_t intf_index);
    // spec 13
    void down_node_process();
    void node_recover(const std::vector<IfaceInit>& ifaces);
    void link_fail_rec(EventType ev, std::int32_t intf_index);
    // spec 12
    void redistribute(const RedistRoute& r);
    // The optional modes (19.10, 19.22).
    void sia_timeout(int code);
    void rtp_retransmit(int code);
    // The self-interrupt code space of spec 1.2, extended for the optional timers.
    int hello_code(std::int32_t intf_index) const { return static_cast<int>(intf_index); }
    int hold_code(std::int32_t intf_index) const {
        return static_cast<int>(ifaces_.num_interfaces()) + static_cast<int>(intf_index);
    }
    // A stuck-in-active timer's self-interrupt code is `kSiaCodeBase` plus a slot number taken
    // from the live SIA timers, NOT the destination id: ids count every destination ever created
    // and are never reused (a flapping network consumes them continuously), so a code derived
    // from one eventually leaves the SIA range, is dispatched as an RTP retransmission and is
    // swallowed -- after which nothing resolves a destination stuck in active.
    int sia_code(int slot) const { return kSiaCodeBase + slot; }
    // The code currently armed for a destination, if it has a timer (tests assert on this).
    std::optional<int> sia_code_of(DestId id) const;
    int rtp_code(std::int32_t intf_index, std::size_t neighbour_index) const {
        return kRtpCodeBase + static_cast<int>(intf_index) * kRtpCodeStride + static_cast<int>(neighbour_index);
    }
    static constexpr int kSiaCodeBase = 100000;
    static constexpr int kRtpCodeBase = 1'000'000'000;
    static constexpr int kRtpCodeStride = 256;
    // The slot space is bounded by the destinations simultaneously active, so a disjointness that
    // holds by construction only needs the ranges to be far enough apart to state it as a fact.
    static_assert(kRtpCodeBase - kSiaCodeBase > 100'000'000,
                  "the SIA slot space must exceed any live destination count by a wide margin");
    bool is_hello_code(int code) const {
        return code >= 0 && code < static_cast<int>(ifaces_.num_interfaces());
    }
    bool is_hold_code(int code) const {
        const int n = static_cast<int>(ifaces_.num_interfaces());
        return code >= n && code < 2 * n;
    }
    static bool is_sia_code(int code) { return code >= kSiaCodeBase && code < kRtpCodeBase; }
    static bool is_rtp_code(int code) { return code >= kRtpCodeBase; }

    // ---- counters the tests assert on --------------------------------------------------------
    std::uint64_t messages_sent() const { return messages_sent_; }
    std::uint64_t queries_sent() const { return queries_sent_; }
    std::uint64_t updates_sent() const { return updates_sent_; }
    std::uint64_t replies_sent() const { return replies_sent_; }
    std::uint64_t hellos_sent() const { return hellos_sent_; }

private:
    // The handlers' working lists ("updated", "dual", "replied", "deleted", "summary"). They
    // hold stable destination ids, not topology-table indices (deviation 19.33), and keep the
    // order in which the handler added them, which is the order a message lists them in.
    //
    // A link failure pushes every affected destination onto these lists, so they grow to the size
    // of the table and the duplicate test `add_unique` performs was quadratic in it (31 million
    // comparisons at 8 000 routes). Membership is therefore answered by an ordered set, which the
    // list builds once it is long enough for a scan to matter and then keeps exact; short lists,
    // which is nearly all of them, stay a bare vector and allocate nothing. The set is never
    // iterated, so it cannot affect any order a result depends on.
    class Indices {
    public:
        using const_iterator = std::vector<DestId>::const_iterator;
        const_iterator begin() const { return v_.begin(); }
        const_iterator end() const { return v_.end(); }
        std::size_t size() const { return v_.size(); }
        bool empty() const { return v_.empty(); }
        DestId front() const { return v_.front(); }
        DestId operator[](std::size_t i) const { return v_[i]; }
        bool contains(DestId id) const {
            if (!set_.empty()) return set_.contains(id);
            return std::find(v_.begin(), v_.end(), id) != v_.end();
        }
        void push_back(DestId id) {
            v_.push_back(id);
            note(id);
        }
        // The summary scan builds its list from the bottom up, so the summary nearest the top
        // ends up first.
        void push_front(DestId id) {
            v_.insert(v_.begin(), id);
            note(id);
        }
        void pop_front() { erase_at(0); }
        void erase_at(std::size_t i) {
            set_.erase(v_[i]);
            v_.erase(v_.begin() + static_cast<std::ptrdiff_t>(i));
        }
        template <class Pred>
        void erase_if(Pred pred) {
            const auto it = std::remove_if(v_.begin(), v_.end(), pred);
            for (auto k = it; k != v_.end(); ++k) set_.erase(*k);
            v_.erase(it, v_.end());
        }
        void clear() {
            v_.clear();
            set_.clear();
        }

    private:
        void note(DestId id) {
            if (!set_.empty()) {
                set_.insert(id);
            } else if (v_.size() > kSetFrom) {
                set_.insert(v_.begin(), v_.end());
            }
        }
        // Below this length the scan is cheaper than a node allocation.
        static constexpr std::size_t kSetFrom = 32;
        std::vector<DestId> v_;
        std::set<DestId> set_;
    };

    // ---- metric ------------------------------------------------------------------------------
    double metric_compute(const MetricComponents& c) const;
    // spec 7.3: refresh `curr_` from the ICI sample of the receiving interface.
    double intf_metric_update(const IfaceSample& s, std::int32_t intf_index);
    // spec 7.4: the connected-interface metric, filling `route`'s components.
    double metric_intf_compute(const IfaceInit& ip_iface, const IfaceConfig* row, Route& route,
                               std::int32_t intf_index, bool loopback);
    // spec 7.6
    void offsets_apply(RouteTlv& tlv, const Interface& intf, MetricOffsetDir dir) const;
    bool filter_rejects(const Interface& intf, const Ipv4Prefix& p, bool inbound) const;

    // ---- DUAL (spec 8) -----------------------------------------------------------------------
    Route route_from_tlv(const RouteTlv& tlv, std::int32_t intf_index) const;
    Indices new_destination_from_tlv_add(const RouteTlv& tlv, std::int32_t intf_index, std::size_t* index_out);
    bool new_route_from_tlv_add(std::size_t di, const RouteTlv& tlv, std::int32_t intf_index);
    bool route_from_tlv_update(std::size_t di, std::size_t ri, const RouteTlv& tlv, std::int32_t intf_index,
                               bool* went_active);
    bool route_move_up(std::size_t di, std::size_t ri);
    bool route_move_down(std::size_t di, std::size_t ri);
    void successors_update(std::size_t di);
    bool route_remove(std::size_t di, std::size_t ri);
    void feasibility_check(std::size_t di);
    bool feasible(double advertised_cost, double fd, bool pruning) const;
    // spec 9
    int messages_to_neighbors_send(std::int32_t excluded_intf, const Indices& dests, Opcode type,
                                   const Ipv4Address* excluded_neighbour);
    void reply_to_query_send(Ipv4Address src, std::int32_t intf_index, const Indices& replied,
                             const std::vector<RouteTlv>& unreach);
    void delayed_replies_send(Indices replied);
    void reply_from_tlv_update(std::size_t di, const RouteTlv& tlv, std::int32_t intf_index);
    void one_reply_process(std::size_t di, const RouteTlv& tlv, std::int32_t intf_index, Indices& replied,
                           Indices& updated, Indices& deleted);
    void dual_computation_complete(std::size_t di, Indices& replied, Indices& updated, Indices& deleted);
    void stuck_in_active_check(std::size_t di, const Neighbour& n, Indices& replied, Indices& updated,
                               Indices& deleted);
    // spec 14.4: build and emit the messages for one neighbour.
    int message_send(const Neighbour& n, std::int32_t intf_index, const Indices& dests,
                     const std::vector<RouteTlv>& unreach, Opcode type, bool all_routes);
    void pk_send(OutMessage m);
    // spec 11
    bool summary_dest_advertise(const Destination& d, Ipv4Address intf_addr) const;
    Indices summary_dest_update(std::size_t di, bool new_dest, bool follow_upward);
    void summary_update(Indices& updated, Indices& deleted);
    void summary_auto_ifaces_list_set(std::size_t summary_index);
    std::vector<Ipv4Prefix> summary_auto_addr_find() const;
    bool summary_component_insert(std::size_t summary_index, std::size_t dest_index);
    bool summary_component_replace(std::size_t summary_index, std::size_t dest_index, bool follow_upward);
    // Re-derives a summary's own route as the cheapest of its components, which is the only way
    // its metric can follow a component upward (spec 11.6, 19.36). Returns true when the chosen
    // component or its cost changed.
    bool summary_best_reselect(std::size_t summary_index);
    void summary_ifaces_update(std::size_t summary_index, std::size_t dest_index);
    bool best_route_is_external(const Destination& d) const;
    void summary_install_discard_route(const Destination& d);
    void summary_dest_route_update_dest_deleted(std::size_t summary_index, const Ipv4Prefix& component);
    // spec 13
    void down_interface_process(std::int32_t intf_index, Indices& updated, Indices& dual, Indices& replied,
                                Indices& deleted, Indices& summary, bool more_neighbours);
    void down_neighbor_process_many(const Neighbour& n, Indices& updated, Indices& dual, Indices& replied,
                                    Indices& deleted, Indices& summary, bool more_neighbours);
    void down_route_process(std::size_t di, Ipv4Address nbr, Indices& updated, Indices& dual, Indices& replied,
                            Indices& deleted, Indices& summary, bool more_neighbours);
    void down_link_process(std::int32_t intf_index);
    void link_recovery_process(std::int32_t intf_index);
    bool more_neighbors_exist(std::int32_t intf_index, const Indices* failed) const;
    void network_recovery_process(std::int32_t intf_index, Indices& updated);
    void triggered_updates_and_queries_send(const Indices& updated, const Indices& dual);
    void dest_delete(Indices deleted);
    void neighbour_remove(std::int32_t intf_index, std::size_t pos);
    void neighbour_add(Ipv4Address src, std::int32_t intf_index, const ParametersTlv& p);

    // ---- helpers -----------------------------------------------------------------------------
    void fib_add(const Destination& d, const Route& r);
    void fib_delete(const Destination& d, const Route& r);
    void fib_route_delete(const Destination& d, bool external);
    void fib_update(const Destination& d, const Route& r, double metric);
    void write_table_size();
    void sort_tables();
    static void add_unique(Indices& v, DestId id);
    static void merge_unique(Indices& into, const Indices& from);
    void exclude_active_destinations(Indices& updated) const;
    void arm_sia(std::size_t di);
    void disarm_sia(std::size_t di);
    // The slot a destination's timer occupies: the one it already holds, or the lowest free one.
    int sia_slot_acquire(DestId id);
    void sia_slot_release(DestId id);
    void rtp_enqueue(Neighbour& n, std::int32_t intf_index, OutMessage m);
    void rtp_send_next(Neighbour& n, std::int32_t intf_index);
    void rtp_ack_received(Neighbour& n, std::int32_t intf_index, std::uint32_t ack);
    // RFC 7868 section 5.3.3: an acknowledgement is a unicast Hello carrying the ack number.
    void rtp_ack_send(const Neighbour& n, std::int32_t intf_index);
    double redist_metric_resolve(Route& route, const MetricComponents& set, const RedistRoute& r);
    bool stub_suppresses_query(const Neighbour& n) const;
    bool stub_allows_advertise(const Destination& d) const;

    AsConfig cfg_;
    Deviations dev_;
    AsHost* host_;
    TopologyTable topo_;
    InterfaceTable ifaces_;
    std::vector<IfaceInit> ip_ifaces_;
    std::vector<IfaceConfig> rows_;
    const MetricComponentTable* metric_table_ = nullptr;
    std::optional<SimTime> stop_time_;
    // `curr_metric_elements`: the receiving (or examined) interface's components, which every
    // later metric computation of the same invocation reads (spec 4.1, 7.2).
    MetricComponents curr_{};
    bool* module_auto_summary_ = nullptr;  // 19.12: the module-wide flag, when reproducing it
    bool manual_summary_ = false;         // `as_params->manual_summary_status` (spec 11.5)
    std::uint64_t messages_sent_ = 0;
    std::uint64_t queries_sent_ = 0;
    std::uint64_t updates_sent_ = 0;
    std::uint64_t replies_sent_ = 0;
    std::uint64_t hellos_sent_ = 0;
    bool unknown_neighbour_logged_ = false;
    // Live stuck-in-active timers, slot -> destination (19.10). Ordered, so the lowest free slot
    // is found by one walk and nothing a result depends on is ordered by a hash.
    std::map<int, DestId> sia_slots_;
};

}  // namespace netlab::eigrp
