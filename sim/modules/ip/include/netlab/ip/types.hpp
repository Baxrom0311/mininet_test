#pragma once
// Vocabulary of the IP layer: constants, drop reasons, route sources, protocol numbers.
// Everything here is the behaviour recorded in sim/docs/spec-ip-icmp.md, re-derived from the
// real OPNET 14.5 standard models; nothing is copied from them.
#include <cstdint>
#include <string_view>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"

namespace netlab::ip {

// ---- sizes and limits (spec 18) --------------------------------------------------------------
inline constexpr std::uint64_t kIpv4HeaderBits = 160;   // 20 bytes
inline constexpr std::uint64_t kIpv4HeaderBytes = 20;
inline constexpr std::uint64_t kOptionsBits = 320;      // the record-route option placeholder
// One MPLS label-stack entry, which the MPLS module writes into the datagram's shim-header
// field (sim/docs/spec-mpls.md 4.4): the whole field is this many bits per label.
inline constexpr std::uint64_t kMplsShimEntryBits = 32;
inline constexpr std::uint64_t kPppHeaderBits = 56;     // added/removed on PPP interfaces
inline constexpr std::uint64_t kIcmpEchoHeaderBits = 64;
inline constexpr std::uint64_t kIcmpDestUnreachBits = 288;
inline constexpr std::int32_t kDefaultTtl = 32;         // IPC_DEFAULT_TTL
inline constexpr std::int32_t kTtlUnset = -1;
inline constexpr std::int32_t kHopStatBase = 33;        // hops = 33 - ttl at delivery
inline constexpr double kReassemblyTimeoutSec = 120.0;  // IPC_REASSEMBLY_TIMEOUT
inline constexpr std::int32_t kIcmpMaxDimension = 32;   // ping specifications that get statistics
inline constexpr std::int32_t kRecursiveLookupLimit = 15;
inline constexpr std::uint32_t kMinMtu = 20;            // the attribute's minimum
inline constexpr double kInterfaceCongestionThreshold = 0.8;

// ---- interface-table index constants (spec 3.1) ----------------------------------------------
inline constexpr std::int32_t kIfaceInvalid = -50;   // IPC_INTF_INDEX_INVALID
inline constexpr std::int32_t kIfaceNull0 = -10;     // the Null0 pseudo-interface
inline constexpr std::int32_t kIfaceAll = -1;        // "broadcast on all interfaces"
// IPC_INTF_TBL_INDEX_LDP_BIND: a next hop whose traffic goes into an LSP. Topology-driven LDP
// writes it in place of the interface index and parks the FEC name beside it, which is how IP
// later knows to invoke MPLS (sim/docs/spec-mpls.md 11.7).
inline constexpr std::int32_t kIfaceLdpBind = -30;
inline constexpr std::int32_t kPortNumInvalid = -1;  // logical interfaces have no stream
inline constexpr std::int32_t kMinorPortPhysical = -1;
inline constexpr std::int32_t kMinorPortInvalid = -50;

// ---- interrupt codes (spec 18) ---------------------------------------------------------------
inline constexpr int kCodeRoutingWakeOperate = 0;
inline constexpr int kCodeRoutingWakeImport = 1;
inline constexpr int kCodeRedistribute = -100;
inline constexpr int kCodeLinkFail = -9001;
inline constexpr int kCodeLinkRecover = -9002;
inline constexpr int kCodeNodeFail = -9003;
inline constexpr int kCodeNodeRecover = -9004;
inline constexpr int kCodeObserverUpper = -9000;  // the window is (-9010, -9000), exclusive
inline constexpr int kCodeObserverLower = -9010;
inline constexpr int kCodeDynAssignment = -10000;
// Our own codes (OPNET uses kernel services our process engine does not provide yet):
// the reassembly-buffer flush timer (OPNET sets a kernel SAR "timed flush", spec 10.5) and the
// ICMP child's request/timeout timers.
inline constexpr int kCodeReassemblyFlush = -20001;
inline constexpr int kCodeIcmpReplyHandover = -20002;
inline constexpr bool is_observer_code(int code) { return code > kCodeObserverLower && code < kCodeObserverUpper; }

// ---- protocol numbers as the model's higher-layer registry hands them out (spec 7.1) ---------
namespace proto {
inline constexpr std::int32_t unspecified = -1;
inline constexpr std::int32_t background = -2;
inline constexpr std::int32_t icmp = 1;
inline constexpr std::int32_t igmp = 2;
inline constexpr std::int32_t ip_in_ip = 4;
inline constexpr std::int32_t tcp = 6;
inline constexpr std::int32_t igrp = 9;
inline constexpr std::int32_t udp = 17;
inline constexpr std::int32_t ipv6 = 41;
inline constexpr std::int32_t rsvp = 46;
inline constexpr std::int32_t gre = 47;
inline constexpr std::int32_t icmpv6 = 58;
inline constexpr std::int32_t eigrp = 88;
inline constexpr std::int32_t ospf = 89;
inline constexpr std::int32_t pim = 103;
inline constexpr std::int32_t isis = 124;
inline constexpr std::int32_t dsr = 200;
inline constexpr std::int32_t aodv = 201;
inline constexpr std::int32_t tora = 254;
inline constexpr std::int32_t custom_base = 500;
// Routing-protocol packets bypass the per-queue limits of the output queues (spec 14.3 check 2)
// and are dropped at a host by ip_encap (spec 7.3 rule 3).
constexpr bool is_routing_protocol(std::int32_t p) { return p == ospf || p == igrp || p == eigrp; }
// The *other* control-traffic predicate: which datagrams are excluded from the `IP.Number of
// Hops` statistics (spec 8 step 4, 11 step 3). It is deliberately not the same set as the one
// above -- IGRP counts here, and `connection_class == 1` (the control-traffic marker a transport
// may set in the encapsulation ICI) excludes a datagram whatever its protocol.
constexpr bool is_routing_packet_ext(std::int32_t p, std::uint32_t connection_class) {
    return p == ospf || p == eigrp || p == aodv || p == tora || p == dsr || connection_class == 1;
}
}  // namespace proto

// ---- `Routing Protocol(s)` bitmask of an interface row (spec 6.5) ----------------------------
// The bit positions the interface row uses and `ip_dispatch` scans from the highest down, so the
// wake-up order is IS-IS, EIGRP, BGP, OSPF, IGRP, RIP. RIPng shares the RIP module.
namespace rte_proto_bit {
inline constexpr std::uint32_t rip = 1u << 0;
inline constexpr std::uint32_t igrp = 1u << 1;
inline constexpr std::uint32_t ospf = 1u << 2;
inline constexpr std::uint32_t bgp = 1u << 3;
inline constexpr std::uint32_t eigrp = 1u << 4;
inline constexpr std::uint32_t isis = 1u << 5;
inline constexpr std::uint32_t ripng = 1u << 6;
inline constexpr std::uint32_t highest_woken = 5;  // RIPng is woken through RIP
// The registry name of the process that owns bit `k`.
constexpr std::string_view name_of_bit(std::uint32_t k) {
    switch (k) {
        case 0: return "rip";
        case 1: return "igrp";
        case 2: return "ospf";
        case 3: return "bgp";
        case 4: return "eigrp";
        case 5: return "isis";
        case 6: return "ripng";
        default: return {};
    }
}
}  // namespace rte_proto_bit

// ---- ICMP message types the model uses (spec 4.2) --------------------------------------------
namespace icmp {
inline constexpr std::int32_t msg_dest_unreachable = 3;
inline constexpr std::int32_t msg_echo_request = 128;
inline constexpr std::int32_t msg_echo_reply = 129;
inline constexpr std::int32_t msg_router_solicit = 133;
inline constexpr std::int32_t msg_router_advertise = 134;
inline constexpr std::int32_t msg_neighbor_solicit = 135;
inline constexpr std::int32_t msg_neighbor_advertise = 136;
// Our RFC-mode additions (never generated in OPNET-compatible mode, spec 15.6 / 20.1).
inline constexpr std::int32_t msg_time_exceeded = 11;
inline constexpr std::int32_t msg_redirect = 5;
inline constexpr std::int32_t msg_parameter_problem = 12;

// The `type` field of ip_icmp_echo (spec 4.3).
inline constexpr std::int32_t echo_type_request = 8;
inline constexpr std::int32_t echo_type_reply = 0;

// RFC 792 codes used by the RFC-mode error messages.
inline constexpr std::int32_t code_net_unreachable = 0;
inline constexpr std::int32_t code_host_unreachable = 1;
inline constexpr std::int32_t code_proto_unreachable = 2;
inline constexpr std::int32_t code_port_unreachable = 3;
inline constexpr std::int32_t code_frag_needed = 4;
inline constexpr std::int32_t code_ttl_exceeded = 0;
inline constexpr std::int32_t code_reassembly_exceeded = 1;
inline constexpr std::int32_t code_pointer_problem = 0;
}  // namespace icmp

// ---- the link-local multicast control block ---------------------------------------------------
// 224.0.0.0/24 carries the routing protocols' own groups (224.0.0.5/6 OSPF, 224.0.0.9 RIPv2,
// 224.0.0.10 EIGRP). A datagram addressed there never leaves the link and is always meant for
// this router's own protocol process.
constexpr bool is_link_local_multicast(netaddr::Ipv4Address a) { return (a.value() >> 8) == 0xE00000u; }

// ---- destination type carried in the routing record (spec 3.3) -------------------------------
enum class PktDestType : std::uint8_t { Unicast = 1, Multicast = 2, Broadcast = 3 };

// ---- drop reasons --------------------------------------------------------------------------
// The strings are the reasons the model stores in the routing record and reports; they are what
// `IP.Traffic Dropped` samples are explained by. Spelling follows the spec tables.
enum class DropReason : std::uint8_t {
    None = 0,
    NonIpPacket,
    MinorPortUnknown,
    ShutdownInterface,
    RejectedAtShutdownInterface,
    VersionNotActive,
    NoIpAddressInterface,
    DroppedByPacketFilter,
    CarPolicyViolation,
    RoutingBlackhole,
    NoRouteToDestination,
    NoRouteToDestinationHost,  // the host-path wording "No Route to Destination"
    DroppedOnNonRoutingNode,
    ForwardingInterfaceLoopback,
    Null0NextHop,
    InvalidOutputInterface,
    OutputInterfaceUnconnected,
    RoutingLoop,           // TTL reached 0
    DfBitSet,              // fragmentation required but DF set
    BufferOverflow,        // forwarding-memory byte limit
    QueueOverflow,         // output-queue byte/packet limit or RED
    CloudDiscard,
    UnknownInputStream,
    InvalidOutputAggregate,
};
std::string_view to_string(DropReason r);

// ---- route sources (spec 13.1) ---------------------------------------------------------------
enum class RouteProto : std::uint8_t {
    DirectlyConnected = 0,
    Ospf = 1,
    Rip = 2,
    Igrp = 3,
    Bgp = 4,
    Eigrp = 5,
    Isis = 6,
    Static = 7,
    ExternalEigrp = 8,
    Ibgp = 9,
    Default = 10,
    Ripng = 11,
    Tora = 12,
    Aodv = 13,
    Olsr = 14,
    MobileIp = 15,
    Ldp = 16,
    Custom = 17,
    Local = 18,
    Haipe = 19,
};
std::string_view to_string(RouteProto p);
// `Directly Connected` and `Local` routes are the node's own; a packet matching them terminates
// locally or is on-link (spec 9.3 step 3).
constexpr bool is_connected_proto(RouteProto p) {
    return p == RouteProto::DirectlyConnected || p == RouteProto::Local;
}
// Default administrative distances. OPNET's `Administrative Weights` table may override them
// per protocol instance; connected/local/static come from the spec (13.1, 13.4).
std::uint32_t default_admin_distance(RouteProto p);

// ---- queuing schemes (spec 14) ---------------------------------------------------------------
enum class QueueScheme : std::uint8_t {
    None = 0,   // no output process: packets go straight down
    Fifo,
    PriorityQueuing,
    CustomQueuing,
    Wfq,
    Rr,
    Wrr,
    Mwrr,
    Dwrr,
    Mdrr,
};
std::string_view to_string(QueueScheme s);

enum class RedMode : std::uint8_t { None = 0, Red, Wred };

// `Bandwidth Type` of a QoS scheme / queue weight.
// The reference's `IpC_QoS_*_Bandwidth` (ip_qos_support.h:193-196), values included: the LLQ
// policer switches on this, and `Not_Used` is its "no limit, use the whole interface" case.
enum class BandwidthType : std::int8_t { NotUsed = -1, Relative = 0, Absolute = 1, Remaining = 2 };

// ---- processing scheme (spec 16.4) -----------------------------------------------------------
enum class ProcessingScheme : std::uint8_t { Central = 0, SlotBased = 1 };

// ---- interface status / type (spec 3.1) ------------------------------------------------------
enum class IfaceStatus : std::uint8_t { Active, Shutdown, Loopback, Tunnel, Unconnected, Group };
std::string_view to_string(IfaceStatus s);
// "Dumb" point-to-point interfaces cannot consume an ICI; "Smart" LAN/ATM/FR interfaces receive
// the next hop in an `ip_arp_req_v4` ICI.
enum class IfaceType : std::uint8_t { Unspecified, Dumb, Smart };
enum class LowerLayer : std::uint8_t { Unspecified, Lan, Ppp, FrameRelay, Atm };

// How faithful to OPNET the model stays where OPNET's own behaviour is a defect (spec 20.17,
// 20.20) or where the RFCs ask for more than OPNET does (spec 20.1).
struct Compatibility {
    // Register the fallback "Default" ping pattern under the key the ICMP process reads, so a
    // ping demand works without an "IP Attribute Config" node (spec 20.20). `true` reproduces
    // OPNET exactly: the demand is ignored with a log.
    bool strict_ping_pattern_key = false;
    // Generate the ICMP error messages RFC 792/1812 require (Destination Unreachable, Time
    // Exceeded, Parameter Problem, Redirect). OPNET generates none (spec 15.6); the default is
    // therefore off, and every drop stays silent.
    bool rfc_icmp_errors = false;
};

}  // namespace netlab::ip
