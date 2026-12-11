#pragma once
// The ATM process models (sim/docs/atm.md section 8), written in the house FSM style: a table of
// states and transitions plus executives bound by name, driven through the op_* layer.
//
// Two models, which between them cover the module graph of an ATM switch and of an ATM-attached
// host:
//
//   atm_switch  N ports. Cells arrive on input stream p, are looked up in the connection table,
//               policed, translated and queued on the output port's per-VC queue; each port
//               clocks cells out at its own rate.
//   atm_uni     one port and the AAL5 service above it. Takes SDUs from the higher layer on
//               input stream 0, segments them and clocks the cells out of its single port;
//               reassembles cells arriving on input stream 1 and delivers SDUs up on output
//               stream 0.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/atm/aal5.hpp"
#include "netlab/atm/stats.hpp"
#include "netlab/atm/switch.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/process.hpp"

namespace netlab::atm {

namespace model {
inline constexpr std::string_view atm_switch = "atm_switch";
inline constexpr std::string_view atm_uni = "atm_uni";
}  // namespace model

// Self-interrupt codes. They are module-local, so they only have to be distinct from each other.
namespace intrpt_code {
inline constexpr int kPortTransmitDone = 0x41'00;  // + port index
inline constexpr int kSegmentReady = 0x42'00;
inline constexpr int kReassemblyTimer = 0x43'00;
inline constexpr int kLookupDone = 0x44'00;
// `kPortTransmitDone + port` must stay below `kLookupDone`, or a high-numbered port's
// transmit-done interrupt would be read as a finished connection lookup. `atm_switch` checks it
// when it initialises.
inline constexpr std::size_t kMaxSwitchPorts =
    static_cast<std::size_t>(kLookupDone - kPortTransmitDone);
}  // namespace intrpt_code

// ---- what a scenario hands the switch process -------------------------------------------------
struct SwitchSetup {
    std::vector<SwitchPortConfig> ports;
    std::vector<ConnEntry> connections;
    SwitchDelays delays{};
    // Round-robin weight per connection, by conn_ref; absent means 1.
    std::map<std::int32_t, std::uint32_t> weights;
    // Input stream index of port p is in_strm[p]; output stream index is out_strm[p].
    std::vector<int> in_strm;
    std::vector<int> out_strm;
};

// ---- what a scenario hands a host ------------------------------------------------------------
// An outgoing connection of a host: where an SDU goes when the higher layer asks for this
// destination. With no signalling the mapping is static, which is what the reference's own
// IP-over-ATM example does with a text mapping table (atm.md fact F18).
struct HostConnection {
    std::int32_t conn_ref = -1;
    std::uint32_t vpi = 0;
    std::uint32_t vci = kFirstUserVci;
    ServiceCategory category = ServiceCategory::Ubr;
    TrafficDescriptor contract{};
    UpcPolicy policy{};
    std::uint32_t weight = 1;
    // The IP next hop this connection serves. An unset address makes it the default connection.
    netaddr::Ipv4Address next_hop{};
    bool is_default = false;
};

// An incoming VC this host terminates. One reassembly context per entry, and the category is
// what the per-class cell-delay statistics charge the arriving cells to.
struct HostTermination {
    std::uint32_t vpi = 0;
    std::uint32_t vci = kFirstUserVci;
    ServiceCategory category = ServiceCategory::Ubr;
};

struct HostSetup {
    SwitchPortConfig port{};
    std::vector<HostConnection> connections;
    // With a strict mapping, an SDU whose next hop is in neither the static table nor a default
    // connection is dropped. Without it the first connection is used, which is what a
    // point-to-point PVC wants. A silent wrong-VC send is never an option either way.
    bool strict_mapping = false;
    std::vector<HostTermination> terminating;
    int higher_in_strm = 0;   // SDUs from the higher layer arrive here
    int line_in_strm = 1;     // cells from the line arrive here
    int higher_out_strm = 0;  // reassembled SDUs leave here
    int line_out_strm = 1;    // cells leave here
    SimTime reassembly_timeout = SimTime::from_seconds(600.0);
    Aal5SendOptions aal5{};
};

// ---- atm_switch -------------------------------------------------------------------------------
class AtmSwitchProcess : public process::Process {
public:
    const process::FsmDef& fsm() const override;
    void bind(process::Binder& b) override;

    const AtmSwitch& fabric() const { return sw_; }
    AtmSwitch& fabric() { return sw_; }
    // Cells whose transmission had started but not finished when the run ended.
    std::uint32_t cells_in_flight() const;
    // Cells inside the switch waiting out their VP/VC lookup delay.
    std::size_t cells_in_lookup() const { return pending_.size(); }

private:
    void init_enter();
    void idle_exit();
    void arrival_enter();
    void lookup_done_enter();
    void transmit_enter();
    bool cond_transmit();
    bool cond_lookup_done();
    bool cond_arrival();
    bool cond_lookup();
    // Lookup, policing, translation and queueing of one cell that has already been counted as
    // received on `in_port` at `arrived_at` (which is earlier than `now` by the lookup delay).
    void handle_cell(PortId in_port, packet::Packet cell, SimTime now, SimTime arrived_at);

    // The second half of an arrival: connection lookup, policing, translation and queueing. Split
    // out of `arrival_enter` because the connection lookup takes the switch's configured lookup
    // time, after which this runs - at the same instant when that time is zero.
    void process_cell(packet::Packet cell, PortId in_port, SimTime arrived, SimTime now);
    void start_port_if_idle(PortId p);
    void register_statistics();
    void write_port_statistics(PortId p);

    std::shared_ptr<const SwitchSetup> setup_;
    AtmSwitch sw_;
    std::vector<bool> port_busy_;
    // The cell a port is clocking out right now. A port is a serialiser: the cell is handed to
    // the link when its last bit has gone, which is what charges one cell time per hop.
    std::vector<std::optional<packet::Packet>> in_flight_;
    std::vector<process::Stathandle> st_sent_pkts_, st_sent_bits_, st_rcvd_pkts_, st_rcvd_bits_;
    std::vector<process::Stathandle> st_drop_pkts_, st_drop_bits_, st_buf_pkts_, st_buf_bytes_;
    std::vector<process::Stathandle> st_qdelay_, st_qdev_, st_latency_;
    std::array<process::Stathandle, kServiceCategoryCount> st_clr_{};
    // Set by the exit executive of `idle`, read by the enter executives that follow it.
    int intrpt_strm_ = -1;
    int intrpt_code_ = 0;
    bool is_transmit_ = false;
    bool is_lookup_ = false;
    PortId transmit_port_ = kNoPort;
    std::map<packet::PacketId, SimTime> arrival_time_;
    // Cells whose connection lookup is still running. In arrival order; a cell is taken out when
    // its own due time has come, not when the n-th lookup interrupt fires, because a VP lookup is
    // cheaper than a VC lookup and the two can finish out of order.
    struct PendingLookup {
        packet::Packet cell;
        PortId in_port = kNoPort;
        SimTime arrived{};
        SimTime due{};
    };
    std::vector<PendingLookup> pending_;
};

// ---- atm_uni ----------------------------------------------------------------------------------
class AtmUniProcess : public process::Process {
public:
    const process::FsmDef& fsm() const override;
    void bind(process::Binder& b) override;

    std::uint64_t sdus_sent() const { return sdus_sent_; }
    std::uint64_t sdus_delivered() const { return sdus_delivered_; }
    std::uint64_t cells_sent() const { return cells_sent_; }
    std::uint64_t cells_received() const { return cells_received_; }
    std::uint64_t reassembly_errors() const { return reassembly_errors_; }
    // SDUs dropped because no VC serves their next hop.
    std::uint64_t sdus_unroutable() const { return sdus_unroutable_; }
    // SDUs dropped because no CPCS-PDU can carry them: over 65535 octets, the width of the
    // Length field. Counted so the drop is visible rather than silent.
    std::uint64_t sdus_oversized() const { return sdus_oversized_; }
    const PortQueues& queues() const { return q_; }
    std::uint32_t cells_in_flight() const { return in_flight_.has_value() ? 1u : 0u; }
    const DelayAccumulator& cell_delay() const { return cell_delay_; }
    const DelayAccumulator& aal5_delay() const { return aal5_delay_; }

private:
    void init_enter();
    void idle_exit();
    void from_higher_enter();
    void from_line_enter();
    void transmit_enter();
    bool cond_from_higher();
    bool cond_from_line();
    bool cond_transmit();

    void start_if_idle();
    const HostConnection* connection_for(const packet::Packet& sdu) const;

    std::shared_ptr<const HostSetup> setup_;
    PortQueues q_;
    std::map<std::int32_t, Policer> policers_;
    // One reassembly context per incoming VC, keyed by (vpi, vci) so the order is deterministic.
    std::map<std::pair<std::uint32_t, std::uint32_t>, Aal5Reassembler> rsm_;
    std::shared_ptr<const packet::Format> cell_fmt_, pdu_fmt_;
    std::optional<packet::Packet> in_flight_;
    bool busy_ = false;
    int intrpt_strm_ = -1;
    int intrpt_code_ = 0;
    bool is_transmit_ = false;
    std::uint64_t sdus_sent_ = 0, sdus_delivered_ = 0, cells_sent_ = 0, cells_received_ = 0;
    std::uint64_t reassembly_errors_ = 0, sdus_unroutable_ = 0, sdus_oversized_ = 0;
    DelayAccumulator cell_delay_, aal5_delay_;
    std::array<DelayAccumulator, kServiceCategoryCount> class_delay_{};
    process::Stathandle st_cell_delay_{}, st_cdv_{}, st_aal5_delay_{}, st_aal5_dv_{};
    // The reference registers each ATM-group statistic as a local and a global one under the
    // same name and writes both on every cell; so do we.
    process::Stathandle gst_cell_delay_{}, gst_cdv_{}, gst_aal5_delay_{}, gst_aal5_dv_{};
    std::array<process::Stathandle, kServiceCategoryCount> st_class_delay_{}, st_class_cdv_{};
    std::array<process::Stathandle, kServiceCategoryCount> gst_class_delay_{}, gst_class_cdv_{};
    // The connection a cell was received on, so the delay can be charged to its class.
    std::map<std::pair<std::uint32_t, std::uint32_t>, ServiceCategory> in_class_;
};

// ---- the setup registries ---------------------------------------------------------------------
// A process picks its configuration up when it initialises, from a registry keyed by the network
// and the module. Written before the run and read-only while it runs, so nothing about it can
// vary with the partition or thread count. `clear_atm_setups` drops every entry, which a test
// that builds a second network in the same process calls first.
//
// The network half of the key is an epoch stamped into the network's own simulation attributes,
// not its address: an address can be recycled, and a network built where a destroyed one used to
// live would otherwise find the dead one's entries and adopt a configuration that was never
// installed for it. Writing takes a non-const `Network&` for exactly that reason.
void set_switch_setup(process::Network& net, process::ObjId module, SwitchSetup setup);
void set_host_setup(process::Network& net, process::ObjId module, HostSetup setup);
std::shared_ptr<const SwitchSetup> switch_setup_of(const process::Network& net,
                                                  process::ObjId module);
std::shared_ptr<const HostSetup> host_setup_of(const process::Network& net,
                                              process::ObjId module);
void clear_atm_setups();
// Forgets just one network's setups, which is what a network about to be destroyed owes the
// registry: the key holds the network's address and addresses get reused.
void clear_atm_setups_for(const process::Network& net);

// The live switch fabric / host process of a module, for a test that wants its counters after a
// run. Null until the process has initialised.
AtmSwitchProcess* switch_process_of(process::Network& net, process::ObjId module);
AtmUniProcess* uni_process_of(process::Network& net, process::ObjId module);
const AtmSwitchProcess* switch_process_of(const process::Network& net, process::ObjId module);
const AtmUniProcess* uni_process_of(const process::Network& net, process::ObjId module);

// Registers both models and every ATM format in `net`. Idempotent.
void register_models(process::Network& net);

}  // namespace netlab::atm
