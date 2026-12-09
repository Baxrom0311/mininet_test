#pragma once
// Registry-based discovery in both directions (spec section 3), the `routing information` record
// store, the ICI formats of the routing core and the default redistribution injector (13.6).
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/packet/format.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/rtesupport/table.hpp"

namespace netlab::rtesupport {

// The ICI formats: `ip_ext_route` with its single `redist info` attribute (spec 13.6) and
// `ip_rte_slot` with its single `packet` attribute (spec 17.5). Idempotent.
void register_formats(packet::FormatRegistry& reg);

// The attribute names of IP's own registry record (spec 3.1).
namespace reg_attr {
inline constexpr std::string_view protocol = "protocol";
inline constexpr std::string_view subnet = "subnet";
inline constexpr std::string_view address = "address";
inline constexpr std::string_view interface_information = "interface information";
inline constexpr std::string_view multicast_address_list = "multicast address list";
inline constexpr std::string_view radio_interface_list = "radio interface list";
inline constexpr std::string_view module_objid = "module objid";
inline constexpr std::string_view module_data = "module data";
inline constexpr std::string_view instrm_from_ip_encap = "instrm from ip_encap";
inline constexpr std::string_view gateway_node = "gateway node";
inline constexpr std::string_view ip_route_table = "ip route table";
inline constexpr std::string_view routing_information = "routing information";
inline constexpr std::string_view protocol_type = "protocol type";
inline constexpr std::string_view ip_table_handle = "ip table handle";
inline constexpr std::string_view ip_networks_table_handle = "ip networks table handle";
}  // namespace reg_attr

// The `{table handle, install proc, inet install proc}` records published under
// `routing information`. The real model publishes a pointer; we keep the record in a store keyed
// by (node, attribute name) and publish the node objid, so that no pointer value can influence a
// result while the exchange keeps the same shape.
class RouteInfoStore {
public:
    void publish(process::ObjId node, std::string_view attr, RouteInfo info);
    const RouteInfo* get(process::ObjId node, std::string_view attr) const;
    void clear();
    std::size_t size() const;

private:
    mutable std::mutex mu_;
    std::map<std::pair<process::ObjId, std::string>, RouteInfo> recs_;
};
RouteInfoStore& route_info_store();

// Spec 3.2/11.4: publish a protocol's (or IP's own static table's) record on its registry
// record, under the plain or the quoted per-process attribute name.
bool publish_routing_information(process::ProHandle self, process::ObjId node, RouteProcId id, RouteInfo info);
// IP's own static-table record is published under the plain name on IP's record (spec 11.4).
bool publish_static_routing_information(process::ProHandle self, process::ObjId node, RouteInfo info);

// Spec 8.3.1: the table-side lookup. It finds the owner's registry record in `node` by the
// protocol's registry name and reads the attribute of `routing_information_attr_name`.
RouteInfoLookup make_registry_route_info_lookup(process::ObjId node);

// Spec 3.5: the registry name a protocol registers under, by route-table protocol code
// ("rip", "igrp", "ospf", "bgp", "eigrp", "isis", "ripng"), or "" when there is none.
std::string_view protocol_registry_name(std::int32_t proto_code);

// Spec 3.5: a protocol finds IP. Exactly one record must match; zero or several is a fatal
// configuration error in the real model.
struct IpDiscovery {
    bool ok = false;
    process::ProHandle handle{};
    process::ObjId module = process::kInvalidObjId;
    bool gateway = false;
    std::size_t matches = 0;
};
IpDiscovery discover_ip(process::ObjId node);

// Spec 13.6: the default delivery -- an `ip_ext_route` ICI whose single `redist info` attribute
// carries the payload, plus a process interrupt at the current simulation time with code -100.
RedistInjector make_interrupt_injector();
// The receiving side: the payload of the current interrupt, or nullptr. The caller owns it and
// frees it with `CommonRouteTable::redist_info_destroy`.
RedistInfoPayload* redist_payload_of_current_interrupt();

}  // namespace netlab::rtesupport
