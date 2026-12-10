#pragma once
// The module data every IP child shares (spec 3.2): interface table, FIB, statistic handles,
// the per-packet routing records, the reassembly buffer and the configuration read from
// attributes. `ip_dispatch` owns it and installs it with op_pro_modmem_install; the children
// reach it through op_pro_modmem_access.
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/types.hpp"
#include "netlab/ip/fib.hpp"
#include "netlab/ip/iface.hpp"
#include "netlab/ip/qos.hpp"
#include "netlab/ip/types.hpp"

namespace netlab::ip {

// Argument of every direct invocation between the IP processes: the packet being handed over
// and the stream it arrived on (kPortNumInvalid for an injection from a child). The callee moves
// the packet out; `pk->valid()` tells the caller whether it still owns it.
struct ChildArg {
    packet::Packet* pk = nullptr;
    std::int32_t instrm = kPortNumInvalid;
};

// ---- per-packet routing record (the payload of an `ip_rte_ind_v4` ICI, spec 3.3) -------------
struct RteInfo {
    netaddr::Ipv4Address iface_received{};
    netaddr::Ipv4Address dest{};
    netaddr::Ipv4Address next_hop{};
    std::int32_t major_port = -1;
    std::int32_t minor_port_received = kMinorPortPhysical;
    std::int32_t iface_index = kIfaceInvalid;   // receiving interface table index
    std::int32_t slot_index = 1;
    std::int32_t in_strm = kPortNumInvalid;
    std::int32_t out_strm = kPortNumInvalid;
    std::int32_t out_iface = kIfaceInvalid;
    std::int32_t out_minor_port = 0;
    std::uint32_t in_mtu = 0;
    std::uint32_t out_mtu = 0;
    double in_load = 0;
    double in_speed = 0;
    double in_reliability = 1.0;
    double out_speed = 0;
    IfaceType out_iface_type = IfaceType::Dumb;
    PktDestType dest_type = PktDestType::Unicast;
    SimTime insertion_time{};
    bool processed = false;
    bool broadcast = false;
    bool higher_layer = false;
    bool destroy_pkt = false;
    bool from_higher_layer = false;
    bool force_fwd = false;
    DropReason drop = DropReason::None;
    RouteProto route_proto = RouteProto::Static;
    std::string in_iface_name;
    // MPLS hand-off (sim/docs/spec-mpls.md 1.2, 3.3): IP classifies the datagram into a FEC name
    // and puts it here before invoking the MPLS process, which reads the FEC out of the record
    // rather than classifying the packet itself. `pe_vrf_name` is the BGP/MPLS-VPN case.
    std::string mpls_fec_name;
    std::string pe_vrf_name;
    std::vector<netaddr::Ipv4Address> record_route;  // the record-route option's list
};

// Routing records live in a slab addressed by handle, never by pointer: a pointer value must
// never influence a result (spec 20.24, CONTRACT determinism rules).
class RteInfoPool {
public:
    std::int64_t create();
    RteInfo* get(std::int64_t handle);
    const RteInfo* get(std::int64_t handle) const;
    void destroy(std::int64_t handle);
    std::size_t live() const { return live_; }

private:
    struct Slot {
        RteInfo info;
        std::uint32_t gen = 1;
        bool used = false;
    };
    // A deque, not a vector: a record's address must stay stable while other records are
    // created, because the pipeline holds one while it copies it into a fragment's record.
    std::deque<Slot> slots_;
    std::vector<std::uint32_t> free_;
    std::size_t live_ = 0;
};

// ---- statistics (spec 17) --------------------------------------------------------------------
struct IpStats {
    process::Stathandle traffic_sent{}, mcast_sent{}, bcast_sent{};
    process::Stathandle traffic_received{}, mcast_received{}, bcast_received{};
    process::Stathandle traffic_dropped{}, traffic_dropped_global{};
    process::Stathandle mcast_dropped_pkts{}, mcast_dropped_bits{};
    process::Stathandle processing_delay{};
    process::Stathandle hops_dest{}, hops_src{}, hops_global{};
    process::Stathandle ete_probe{}, ete_var_probe{};
    process::Stathandle car_in_pkts{}, car_in_bits{}, car_out_pkts{}, car_out_bits{};
    // Route Table group (spec 13.8).
    process::Stathandle rt_additions{}, rt_deletions{}, rt_hop_updates{}, rt_total_updates{}, rt_size{},
        rt_between{};
    // IP Processor group (spec 17.3).
    process::Stathandle cpu_overflows{}, cpu_free_bytes{}, cpu_queue_bytes{}, cpu_queue_pkts{}, cpu_delay{};
};

// How many "src --> dest" dimensions one receiver registers before the rest are folded into the
// dimension-0 probe, the way ip_icmp caps its own ping dimensions. Without a ceiling one
// receiver facing many sources grows the result set without limit.
inline constexpr std::size_t kFlowMaxDimension = 1024;

// Per-flow end-to-end delay statistics: one dimension per "src --> dest" pair, allocated in
// first-sample order so the dimension index is a pure function of the event order. `index` is an
// ordered lookup beside the vector, so a delivery costs a map lookup rather than a scan of every
// flow seen so far.
struct FlowStats {
    struct Flow {
        netaddr::Ipv4Address src{};
        netaddr::Ipv4Address dest{};
        process::Stathandle delay{};
        process::Stathandle variation{};
        double mean = 0;
        std::uint64_t count = 0;
    };
    std::vector<Flow> flows;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t> index;
    // Dimension-0 fallback for the flows past `kFlowMaxDimension`, so the samples are still
    // written somewhere and the mean they are compared against is still a per-run quantity.
    Flow overflow{};
    std::int32_t index_of(netaddr::Ipv4Address src, netaddr::Ipv4Address dest) const;
    // Registers a flow (or returns the overflow row) and returns the row to write into.
    Flow& row_for(netaddr::Ipv4Address src, netaddr::Ipv4Address dest, const Flow& fresh);
};

// ---- reassembly (spec 10.5) -------------------------------------------------------------------
struct ReassemblyKey {
    netaddr::Ipv4Address src{};
    std::uint32_t ident = 0;
    std::int32_t protocol = 0;
    auto operator<=>(const ReassemblyKey&) const = default;
};

struct Reassembly {
    std::uint32_t orig_len = 0;
    std::uint32_t have = 0;
    SimTime first_insert{};
    std::optional<packet::Packet> last;  // the last arriving fragment's datagram
    std::int64_t last_rte = -1;          // its routing record
};

// ---- ping configuration (spec 15.2) -----------------------------------------------------------
struct PingPattern {
    std::string name = "Default";
    double interval = 1.0;
    std::uint32_t packet_size = 64;  // bytes
    std::int32_t count = 5;          // -1 = unlimited
    double timeout = 20.0;
    bool record_route = false;
};

struct PingDemand {
    std::string pattern = "Default";
    double start_time = 1.0;
    std::uint32_t tos = 0;
    netaddr::Ipv4Address dest{};           // 0.0.0.0 = resolve at send time (unsupported here)
    netaddr::Ipv4Address src{};            // 0.0.0.0 = let IP choose
    std::int32_t max_repetitions = 1;      // -1 = unlimited
    double inter_repetition_time = 0;
    std::string dest_node_name;
    std::string source_node_name;
};

// ---- processing model (spec 16.4) -------------------------------------------------------------
struct ProcessingInfo {
    ProcessingScheme scheme = ProcessingScheme::Central;
    double forwarding_rate = 100000;  // -1 = Efficiency Mode (infinite)
    bool rate_in_packets = true;      // `Forwarding Rate Units`
    double switching_rate = 500000;
    std::uint64_t memory_size = 16777216;  // bytes
};

struct ModuleData;

// The last failure/recovery event the observer delivered, read by the clients it woke
// (spec 13.9); a wave-4 protocol reads it in its handler for the interrupt code.
struct FailRecEvent {
    int code = 0;
    std::int32_t iface_index = kIfaceInvalid;
    process::ObjId object = process::kInvalidObjId;
    SimTime time{};
};

struct ModuleData {
    // identity
    process::ObjId module = process::kInvalidObjId;
    process::ObjId node = process::kInvalidObjId;
    std::string node_name;
    process::ProHandle root{};
    process::ProHandle routing_child{};
    process::ProHandle icmp_child{};

    // configuration
    bool gateway = false;
    bool passive_rip = false;
    bool lan_node = false;
    Compatibility compat{};
    ProcessingInfo processing{};

    // topology
    IfaceTable ifaces;
    std::int32_t instrm_from_ip_encap = kPortNumInvalid;
    std::int32_t outstrm_to_ip_encap = kPortNumInvalid;
    // Default route of a host: address plus interface, kept in module data, not in the FIB
    // (spec 13.5).
    std::optional<NextHop> host_default_route;
    // Link-local multicast groups a routing protocol has joined, per interface-table index. An
    // ordered map of insertion-ordered vectors, so neither the delivery decision nor any
    // iteration can depend on a hash. Empty means "this node joins no group", which is the
    // behaviour every earlier wave had.
    std::map<std::int32_t, std::vector<netaddr::Ipv4Address>> mcast_groups;

    // forwarding state
    Fib fib;
    RteInfoPool records;
    std::uint32_t dgram_id = 0;  // per-node datagram identification counter
    std::map<ReassemblyKey, Reassembly> reassembly;
    process::Evhandle reassembly_timer{};
    std::uint64_t reassembly_timeouts = 0;  // our diagnostic counter (OPNET writes nothing)

    // QoS
    // The node's single packet-buffer pool: the forwarding CPU's memory buffer and the output
    // queues of every interface share it (spec 12.1, 14.3, correction 20.36).
    BufferPool buffers{};
    std::vector<QueueProfile> qos_profiles;
    std::map<std::int32_t, process::ProHandle> output_ifaces;  // interface index -> child
    // The interface index `ip_dispatch` is about to hand to a freshly created output process.
    std::int32_t pending_output_iface = kIfaceInvalid;
    std::map<std::int32_t, CarPolicer> car_in, car_out;

    // ICMP
    std::vector<PingPattern> ping_patterns;
    std::vector<PingDemand> ping_demands;

    // statistics
    IpStats stats{};
    FlowStats flows{};

    // failure/recovery clients (spec 13.9): modules woken with the observer codes, in
    // registration order so the delivery order never depends on a container's hashing.
    std::vector<process::ObjId> fail_rec_clients;
    FailRecEvent last_fail_rec{};

    // diagnostics the tests read (never used for decisions).
    std::uint64_t dropped_packets = 0;
    std::map<DropReason, std::uint64_t> drops_by_reason;
    std::uint64_t forwarded_packets = 0;
    std::uint64_t delivered_packets = 0;
    std::uint64_t icmp_errors_sent = 0;
    // Datagrams IP handed to an interface whose link had failed. The real model has a link
    // object whose transmission pipeline destroys them; `IP.Traffic Sent` has already counted
    // them and no drop statistic is written (deviation 20.25).
    std::uint64_t link_lost_packets = 0;
    // Routing protocols this node woke, in wake-up order (spec 6.5).
    std::vector<std::string> woken_routing_protocols;
};

}  // namespace netlab::ip
