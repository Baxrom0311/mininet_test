#pragma once
// The interface table as the control plane sees it (spec 5), the connected and local routes
// (spec 12) and interface up/down events (spec 5.5).
//
// The interface table itself is the one `sim/modules/ip` already builds from the node's
// `Interface Information` attribute; the routing core only reads the subset of section 5.1.
#include <cstdint>
#include <vector>

#include "netlab/ip/iface.hpp"
#include "netlab/rtesupport/table.hpp"

namespace netlab::rtesupport {

// The four questions the table asks about the interface table (spec 7.1), answered from an
// `ip::IfaceTable`. The table must outlive the view.
IfaceView make_iface_view(const ip::IfaceTable& ifaces);

// Spec 12: for every interface that is not shut down, whose link has not failed, that has an
// IPv4 address and is not unnumbered, and for the primary address and each secondary address, a
// Directly Connected route at administrative distance 0 and metric 0, plus -- when the mask is
// not /32 -- a hidden `Local` /32 host route owned by protocol code 18.
//
// Returns the number of entries inserted. `manet` makes the connected prefix a /32.
std::size_t insert_connected_routes(CommonRouteTable& table, const ip::IfaceTable& ifaces, bool manet = false);

// The connected and local routes of one interface only.
std::size_t insert_connected_routes_of(CommonRouteTable& table, const ip::IfaceTable& ifaces, std::int32_t index,
                                       bool manet = false);

// Spec 5.5/12: on fail the connected and local routes of that physical interface AND of every
// sub-interface on it are deleted, which runs the ordinary withdrawal path (including backup
// promotion and the WITHDRAW redistribution); on recover they are re-inserted through the
// ordinary add path. Sub-interfaces are the rows of the same `Interface Information` row, i.e.
// the records sharing `addr_index`.
//
// `manet` must match the flag the insert was made with, because a MANET interface's connected
// prefix is the /32 and not the configured range. Returns the number of entries that really left
// the table.
std::size_t withdraw_connected_routes_of(CommonRouteTable& table, const ip::IfaceTable& ifaces, std::int32_t index,
                                         bool manet = false);

// The observer codes the IP root receives (spec 5.5). `up` is false for a failure.
void iface_link_event(CommonRouteTable& table, ip::IfaceTable& ifaces, std::int32_t index, bool up,
                      bool manet = false);

// Spec 5.3: the node-wide routing-protocol bitmask, ORed from every interface.
std::uint32_t node_routing_protocol_mask(const ip::IfaceTable& ifaces, bool bgp_configured_on_node = false);

// Spec 6.2: "the node has a first IPv4 loopback interface index that is not -50".
bool node_ipv4_active(const ip::IfaceTable& ifaces);

}  // namespace netlab::rtesupport
