#pragma once
// The forwarding decision and the three label-stack operations (spec-mpls.md sections 3.3, 3.4,
// 3.5 and 22.3).
//
// `mpls_mgr` is *called*, not interrupted: the IP forwarding process invokes it synchronously
// inside IP's own event, hands it the packet and the FEC name it already computed, and MPLS
// either forwards the packet onto an interface or hands it back to IP by delivering it to its
// own input stream. Everything below is therefore a free function over NodeData plus a host
// interface, which is what makes the data plane testable without a whole node.
//
// One deliberate difference from the reference model (spec 3.3, 23 item 39): the label operation
// is kept in the per-packet forwarding state rather than written into the shared NHLFE record.
// The observable behaviour is the same because the invocation is synchronous and non-reentrant.
#include <cstdint>
#include <string>
#include <string_view>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/mpls/node.hpp"
#include "netlab/mpls/shim.hpp"

namespace netlab::mpls {

// The header fields the forwarding plane reads and writes. The caller fills it from the packet
// and writes `ttl` back afterwards, so this code never needs the IP datagram accessors.
struct DgramView {
    std::int32_t ttl = 0;
    std::int32_t tos = 0;
    bool ipv6_payload = false;  // the 6PE flag: a bottom label 2 is pushed first
};

// What `mpls_mgr` was given (the `IpT_Rte_Ind_Ici_Fields` members it reads).
struct Invocation {
    std::int32_t intf_recvd_index = kNoOutgoingInterface;
    std::int32_t instrm = -1;
    std::string mpls_fec_name;
    std::string pe_vrf_name;
};

enum class Outcome : std::uint8_t {
    None,
    ForwardedToInterface,
    DeliveredToIp,
    Dropped,
    VpnHandled,
};

struct ForwardResult {
    Outcome outcome = Outcome::None;
    std::string_view drop_reason;
    LabelOperation operation = LabelOperation::Label_Operation_Push;
    bool operation_chosen = false;
    std::int32_t nhlfe_index = NHLFE_INDEX_NOT_SET;
    std::int32_t out_iface = kNoOutgoingInterface;
    netaddr::Ipv4Address next_hop{};
    std::int32_t traffic_class = 0;
    bool bypass_used = false;
    std::size_t unknown_labels_popped = 0;
};

// What the forwarding plane needs from the rest of the node. The MPLS manager process
// implements it against IP; a test implements it by recording.
class ForwardHost {
public:
    virtual ~ForwardHost() = default;
    virtual SimTime now() const = 0;
    // One uniform(0,1) per forwarded packet, from the forwarding process's own RNG stream.
    virtual double uniform() = 0;
    // Hand the packet back to IP on the stream it arrived on (a self-delivery in the model).
    virtual void deliver_to_ip(packet::Packet pk, std::int32_t instrm) = 0;
    // Forward on `iface` towards `next_hop`, through that interface's QoS process when it has
    // one. `traffic_class` is what the ICI carries.
    virtual void forward_on_interface(packet::Packet pk, std::int32_t iface, netaddr::Ipv4Address next_hop,
                                      std::int32_t traffic_class) = 0;
    virtual void discard(packet::Packet pk, std::string_view reason) = 0;
    // Rate statistics (spec 19.1, 19.2). `delay` is now - the packet's "MPLS Info" timestamp.
    virtual void stats_in(const Nhlfe& n, std::uint64_t bits) { (void)n, (void)bits; }
    virtual void stats_out(const Nhlfe& n, std::uint64_t bits, SimTime delay) { (void)n, (void)bits, (void)delay; }
    // The egress-PE/VRF lookup a pop that empties the stack tries with the bottom label. False
    // means "not a VPN packet", and the packet goes out of the interface instead.
    virtual bool egress_pe_lookup(packet::Packet& pk, std::int32_t bottom_label) { (void)pk, (void)bottom_label; return false; }
    // BGP/MPLS VPN ingress classification, out of scope for this module.
    virtual bool vpn_packet_process(packet::Packet& pk, std::string_view vrf) { (void)pk, (void)vrf; return false; }
};

// `mpls_mgr_packet_process`: the whole forwarding decision, including the push/pop/swap.
ForwardResult packet_process(NodeData& nd, ForwardHost& host, packet::Packet pk, const Invocation& inv, DgramView& dg);

// `mpls_nhlfe_for_bypass_tunnel_get` (spec 22.3): the bypass NHLFE of a dead hop. It also
// rewrites the top label in place to the label the *protected* LSP recorded for the bypass's
// merge node, using the node-wide EXP map (never the NHLFE's own one).
std::int32_t nhlfe_for_bypass_tunnel_get(NodeData& nd, const Nhlfe& original, LabelStack& stack,
                                         std::int32_t traffic_class);

}  // namespace netlab::mpls
