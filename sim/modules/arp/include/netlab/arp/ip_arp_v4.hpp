#pragma once
// `ip_arp_v4`: the ARP process model, written as a process model on netlab::process (FSM table
// plus op_* KPs), 1:1 with the OPNET Modeler 14.5 model described in
// sim/docs/spec-ethernet-arp.md section 13.
//
// Six states, five of them traversed once at time 0:
//   INIT -> wait -> wait_0 -> wait_1 -> arp_table -> WAIT
// WAIT then handles everything with self-loops: a packet from IP, a packet from the lower layer,
// the ageing timer, a node failure/recovery (handed to the IPv6 neighbour-discovery child), and
// an arrival on any other stream (destroyed).
//
// Not in this model, because the real one does not have it (verified in the installed
// `ip_arp_v4` sources): proxy ARP, gratuitous ARP and duplicate-address detection. IPv6
// neighbour discovery is a separate child process model (`ipv6_nd`) and belongs to a later wave;
// this model only keeps the hand-off points.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/arp/cache.hpp"
#include "netlab/arp/constants.hpp"
#include "netlab/arp/formats.hpp"
#include "netlab/arp/interface.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"

namespace netlab::arp {

// Observable counters. ARP registers no statistics at all in the real model, so these exist for
// tests and tracing, never as a result channel.
struct ArpCounters {
    std::uint64_t from_ip = 0;              // packets handed down by IP
    std::uint64_t sent_to_mac = 0;          // packets (IP or ARP) handed to the lower layer
    std::uint64_t to_ip = 0;                // packets handed up to IP
    std::uint64_t broadcast_sends = 0;      // IP packets sent to the broadcast address
    std::uint64_t requests_sent = 0;
    std::uint64_t replies_sent = 0;
    std::uint64_t requests_received = 0;
    std::uint64_t replies_received = 0;
    std::uint64_t arp_not_for_us = 0;       // ARP frames destroyed: target address not ours
    std::uint64_t learned = 0;              // sender mappings merged into an existing entry
    std::uint64_t resolutions = 0;          // pending entries that became resolved
    std::uint64_t queued = 0;               // packets appended to a pending entry's queue
    std::uint64_t queue_drops = 0;          // packets destroyed because that queue was full
    std::uint64_t entries_created = 0;
    std::uint64_t entries_expired = 0;      // resolved entries removed by the sweep
    std::uint64_t entries_failed = 0;       // pending entries removed after the last retry
    std::uint64_t sweeps = 0;
    std::uint64_t lookup_failures = 0;      // efficiency mode: next hop in no interface's table
    std::uint64_t unknown_stream_drops = 0;
    std::uint64_t vlan_drops = 0;           // tagged frames with no matching sub-interface
    std::uint64_t ipv6_handoffs = 0;        // packets handed to the neighbour-discovery child
    std::uint64_t ipv6_dropped = 0;         // ... or destroyed because there is no child
};

// The initialisation record the ARP hands to the IPv6 neighbour-discovery child on its first
// invocation, mirroring the reference model's. `ipv6_nd` belongs to the IPv6 wave; what the child
// does with the record is its business, but the record itself is part of this hand-off point.
// Everything in it is borrowed and valid only for the duration of the invocation.
struct Ipv6NdInitInfo {
    IpInterfaceTable* table = nullptr;          // IP's interface table
    std::int32_t interface_index = -1;          // the physical interface in that table
    std::int32_t strm_to_ip = -1;
    std::int32_t strm_to_mac = -1;
    const packet::Ici* mac_ici = nullptr;       // the ICI template towards the lower layer
    const std::vector<std::int32_t>* subintf_to_vlan = nullptr;  // sub-interface index -> VID
};

class IpArpV4 final : public process::Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    // ---- observation (tests, tracing) --------------------------------------------------------
    const ArpCache& cache() const { return cache_; }
    const ArpCounters& counters() const { return counters_; }
    bool sim_efficiency() const { return arp_sim_eff_; }
    bool operational() const { return interface() != nullptr; }
    std::int64_t hardware_address() const { return hardware_addr_; }
    const Interface* interface() const { return local_intf(); }
    std::int32_t stream_from_ip() const { return instrm_from_ip_; }
    std::int32_t stream_to_ip() const { return outstrm_to_ip_; }
    std::int32_t stream_from_mac() const { return instrm_from_mac_; }
    std::int32_t stream_to_mac() const { return outstrm_to_mac_; }
    std::int32_t supported_vlan_count() const { return supported_vlan_count_; }
    // -1 when `vid` maps to no sub-interface.
    std::int32_t subinterface_of_vid(std::int32_t vid) const;
    std::int32_t vid_of_subinterface(std::int32_t index) const;

private:
    // ---- state executives --------------------------------------------------------------------
    void init_enter();
    void init_exit();
    void wait_enter();      // the three time-0 holding states and arp_table all do the same
    void arp_table_exit();  // runs arp_init
    void wait_state_exit();

    // ---- transition conditions ---------------------------------------------------------------
    bool self_notif() const;
    bool ip_arrival() const;
    bool dll_arrival() const;
    bool timer_exp() const;
    bool node_failrec() const;
    bool unknown_packet() const;

    // ---- transition executives ---------------------------------------------------------------
    void ip_packet_handle();
    void mac_packet_handle();
    void arp_timer_handle();
    void ipv6_nd_invoke();
    void drop_packet();

    // ---- procedures (the model's own function block) -----------------------------------------
    void arp_init();
    bool connected_ip_find(IpInterfaceTable** table, process::ObjId* ip_module);
    // True when the node has no lower layer at all ("unconnected").
    bool connected_mac_find(process::ObjId* mac_module, process::ObjId* mac_if, std::int64_t* phys_addr);
    void vlan_tables_create(const Interface& intf);
    void request_bcast(netaddr::Ipv4Address target, std::int32_t subintf_index);
    void packet_send(bool is_arp, packet::Packet pk, std::int64_t dest_phys_addr, std::int32_t subintf_index);
    void response_ucast(packet::Packet pk, std::int64_t src_phys_addr, netaddr::Ipv4Address src_ip,
                        netaddr::Ipv4Address dest_ip, std::int32_t subintf_index);
    void enq_pkt_send(std::size_t index);
    void ip_packet_from_mac(packet::Packet pk, std::int32_t subintf_index);
    // Sub-interface the arriving frame belongs to; sets *drop when the frame was destroyed.
    std::int32_t mac_pkt_subintf_index_get(packet::Packet& pk, const packet::Ici* ici, bool* drop);
    bool is_local_address(netaddr::Ipv4Address a) const;
    void fatal(std::string_view msg);
    void warn(std::string_view msg);
    bool trace_data() const;

    // The interface this ARP serves, resolved from the table on every use. ARP keeps the
    // *index*, never the address of a vector element: IP owns the table and may append to it
    // while the simulation runs, which would invalidate any stored element pointer.
    Interface* local_intf();
    const Interface* local_intf() const;

    // ---- state -------------------------------------------------------------------------------
    process::ObjId my_id_ = process::kInvalidObjId;
    process::ObjId my_node_id_ = process::kInvalidObjId;
    packet::Ici mac_ici_;
    packet::Ici ind_ici_;  // ip_arp_ind_v4, built once like mac_ici_
    std::int32_t local_intf_index_ = -1;
    IpInterfaceTable* ip_table_ = nullptr;
    AddressTable* addr_table_ = nullptr;
    process::ProHandle ipv6_nd_{};

    // VID <-> sub-interface tables. `vlan_to_subintf_` is sorted by VID (binary search);
    // `subintf_to_vlan_` is indexed by sub-interface index.
    struct VlanEntry {
        std::int32_t vid = 0;
        std::int32_t subintf_index = 0;
    };
    std::vector<VlanEntry> vlan_to_subintf_;
    std::vector<std::int32_t> subintf_to_vlan_;
    std::int32_t supported_vlan_count_ = 0;
    bool subinterfaces_configured_ = false;

    bool arp_sim_eff_ = true;
    // The six timer/size attributes passed validation (efficiency off only). A model with a
    // non-positive `Timer Granularity` would otherwise reschedule the sweep at the current
    // instant for ever.
    bool cfg_ok_ = true;
    bool warned_no_table_ = false;  // the "no address table bound" warning is written once
    bool warned_contested_ = false;  // ... and so is the "address claimed twice" one
    ArpCache cache_;
    ArpCounters counters_;
    std::int64_t hardware_addr_ = kMacInvalid;
    std::int64_t hsrp_info_ = 0;

    std::int32_t instrm_from_ip_ = -1;
    std::int32_t outstrm_to_ip_ = -1;
    std::int32_t instrm_from_mac_ = -1;
    std::int32_t outstrm_to_mac_ = -1;

    // Interrupt parameters, cached by the state exit executives the way the model does.
    process::IntrptType intrpt_type_ = process::IntrptType::Invalid;
    std::int32_t intrpt_strm_ = -1;
};

}  // namespace netlab::arp
