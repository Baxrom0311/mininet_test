#pragma once
// Identity of the IP routing core: protocol codes, routing-process ids, normalisation, printed
// names, custom-protocol registration, the per-interface routing-protocol enumeration and the
// interface pseudo-indices.
//
// Behaviour recorded in sim/docs/spec-ip-routing-core.md sections 2, 5.2-5.4 and 21, derived
// from a clean-room study of the real OPNET 14.5 standard models. Nothing is copied from them.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/ip/types.hpp"

namespace netlab::rtesupport {

// The route-table protocol codes (spec 2.1) are exactly `ip::RouteProto`; the routing core adds
// the sentinel and the custom-protocol base.
using RouteProto = ip::RouteProto;

inline constexpr std::int32_t kProtoInvalid = -1;   // the "no protocol" sentinel
inline constexpr std::int32_t kProtoCount = 20;     // one past the last standard code
inline constexpr std::int32_t kCustomProtoBase = 100;
// The AS number a single-process protocol passes ("ignore multiple processes").
inline constexpr std::uint32_t kAsIgnoreMultiProc = 0;

// Administrative distance "poison": the value a withdrawal writes into an entry so that any
// later add wins case 3 of the insertion algorithm (spec 8.3, 21).
inline constexpr std::int64_t kAdminDistanceInfinity = 0x7FFFFFFF;

// A routing process: protocol code in the high 32 bits, process/AS number in the low 32.
using RouteProcId = std::uint64_t;

constexpr RouteProcId routeproc_id(std::int32_t proto, std::uint32_t as = kAsIgnoreMultiProc) {
    return (static_cast<RouteProcId>(static_cast<std::uint32_t>(proto)) << 32) | static_cast<RouteProcId>(as);
}
constexpr RouteProcId routeproc_id(RouteProto proto, std::uint32_t as = kAsIgnoreMultiProc) {
    return routeproc_id(static_cast<std::int32_t>(proto), as);
}
constexpr std::int32_t protocol_of(RouteProcId id) { return static_cast<std::int32_t>(id >> 32); }
constexpr std::uint32_t as_of(RouteProcId id) { return static_cast<std::uint32_t>(id & 0xFFFFFFFFu); }
constexpr RouteProto proto_of(RouteProcId id) { return static_cast<RouteProto>(protocol_of(id)); }

// The invalid routeproc id used for "no removed protocol" arguments: protocol code -1.
inline constexpr RouteProcId kRouteProcInvalid = routeproc_id(kProtoInvalid, 0xFFFFFFFFu);
constexpr bool routeproc_valid(RouteProcId id) { return protocol_of(id) != kProtoInvalid; }

// Spec 2.2: External EIGRP -> EIGRP, IBGP -> BGP, every custom code -> Custom. The AS number is
// preserved; every other code maps to itself.
constexpr std::int32_t normalise_protocol(std::int32_t code) {
    if (code >= kCustomProtoBase) return static_cast<std::int32_t>(RouteProto::Custom);
    switch (static_cast<RouteProto>(code)) {
        case RouteProto::ExternalEigrp: return static_cast<std::int32_t>(RouteProto::Eigrp);
        case RouteProto::Ibgp: return static_cast<std::int32_t>(RouteProto::Bgp);
        default: return code;
    }
}
constexpr RouteProcId normalise(RouteProcId id) {
    if (!routeproc_valid(id)) return id;
    return routeproc_id(normalise_protocol(protocol_of(id)), as_of(id));
}

// Spec 2.4: the printed name of a standard protocol code, indexed 0..19. These strings are the
// protocol column of the exported forwarding table (spec 16.6), so the spelling is load-bearing.
std::string_view proto_name(std::int32_t code);
inline std::string_view proto_name(RouteProto p) { return proto_name(static_cast<std::int32_t>(p)); }

// `Direct` is printed for Directly Connected everywhere except in seven of the ten convergence
// reason strings, which say `Local` instead (spec 2.4, 19.1).
std::string_view proto_name_for_reason(std::int32_t code);

// Custom protocols register by label and are handed ids from 100 upwards; a repeated label
// returns the id it already has (spec 2.3).
class CustomProtoRegistry {
public:
    std::int32_t register_label(std::string_view label);
    std::optional<std::int32_t> id_of(std::string_view label) const;
    std::optional<std::string> label_of(std::int32_t id) const;
    std::size_t size() const { return by_label_.size(); }
    // Registration order: (label, id) pairs with ascending ids.
    const std::vector<std::pair<std::string, std::int32_t>>& all() const { return order_; }

private:
    std::map<std::string, std::int32_t, std::less<>> by_label_;
    std::vector<std::pair<std::string, std::int32_t>> order_;
    std::int32_t next_ = kCustomProtoBase;
};

// Spec 2.3/7: a custom protocol's routes have restricted table semantics (inserted only into a
// free prefix, never entered into a backup list). Code 10 ("Default") takes the same branch.
constexpr bool restricted_insert(std::int32_t code) {
    return code >= kCustomProtoBase || code == static_cast<std::int32_t>(RouteProto::Default);
}
// Spec 7.2: not eligible for a backup list.
constexpr bool backup_eligible(std::int32_t code) {
    return code < kCustomProtoBase && code != static_cast<std::int32_t>(RouteProto::DirectlyConnected);
}

// ---- the per-interface routing-protocol enumeration (spec 5.2) --------------------------------
// A *different* enumeration from the route-table codes: this is what an interface's
// `Routing Protocol(s)` attribute maps to.
enum class IfaceRteProtocol : std::int32_t {
    Default = -99,  // take the value configured on the IP interface above
    Custom = -2,
    None = -1,
    Rip = 0,
    Igrp = 1,
    Ospf = 2,
    Bgp = 3,
    Eigrp = 4,
    Isis = 5,
    MobileIsis = 6,
    Dsr = 7,
    Tora = 8,
    Aodv = 9,
    Olsr = 10,
    Grp = 11,
    Ripng = 12,
    Ospfv3 = 13,
    Static = 14,
};

// Spec 5.2: the plain switch into a route-table protocol code. Note the asymmetry: Static,
// OSPFv3, DSR, TORA, AODV, OLSR, GRP and Mobile IS-IS all collapse to Custom(17).
std::int32_t iface_proto_to_route_proto(IfaceRteProtocol p);

// ---- the node-wide routing-protocol bitmask (spec 5.3) ---------------------------------------
namespace rte_bit {
inline constexpr std::uint32_t rip = 1u << 0;
inline constexpr std::uint32_t igrp = 1u << 1;
inline constexpr std::uint32_t ospf = 1u << 2;
inline constexpr std::uint32_t bgp = 1u << 3;
inline constexpr std::uint32_t eigrp = 1u << 4;
inline constexpr std::uint32_t isis = 1u << 5;
inline constexpr std::uint32_t ripng = 1u << 6;
inline constexpr std::uint32_t stat = 1u << 7;  // `Static`
inline constexpr std::uint32_t dsr = 1u << 8;
inline constexpr std::uint32_t tora = 1u << 9;
inline constexpr std::uint32_t aodv = 1u << 10;
inline constexpr std::uint32_t olsr = 1u << 11;
// The wake-up scan runs from this bit down to 0 (spec 4.1); RIPng (6) shares RIP's module.
inline constexpr std::uint32_t highest_woken = 5;
// The registry name of the process that owns bit `k`.
std::string_view name_of_bit(std::uint32_t k);
}  // namespace rte_bit

// The bit an interface protocol contributes to the node-wide mask (0 = none). OSPFv3 maps onto
// the OSPF bit and Mobile IS-IS onto the IS-IS bit (spec 5.3).
std::uint32_t rte_bit_of(IfaceRteProtocol p);

// ---- interface pseudo-indices (spec 5.4) -----------------------------------------------------
inline constexpr std::int32_t kIfaceNull0 = -10;
inline constexpr std::int32_t kIfaceLsp = -20;
inline constexpr std::int32_t kIfaceLdpBinding = -30;
inline constexpr std::int32_t kIfaceMpls6Pe = -35;
inline constexpr std::int32_t kIfaceMpls = -40;
inline constexpr std::int32_t kIfaceInvalid = -50;
inline constexpr std::int32_t kIfaceAllMajorPorts = -60;

// The pseudo-interfaces the port-info verification accepts unchanged (spec 7.1).
constexpr bool iface_skips_connectivity_check(std::int32_t index) {
    return index == kIfaceNull0 || index == kIfaceLsp || index == kIfaceMpls || index == kIfaceLdpBinding ||
           index == kIfaceMpls6Pe;
}

// ---- interrupt codes and add options (spec 21) ------------------------------------------------
inline constexpr int kCodeRedistribute = -100;
inline constexpr int kCodeWakeOperate = 0;
inline constexpr int kCodeWakeImport = 1;
inline constexpr int kCodeSlotHandoff = 89;
inline constexpr int kCodeLinkFail = -9001;
inline constexpr int kCodeLinkRecover = -9002;
inline constexpr int kCodeNodeFail = -9003;
inline constexpr int kCodeNodeRecover = -9004;

// ICI formats of the routing core (spec 13.6, 17.5).
namespace fmt_name {
inline constexpr std::string_view ext_route = "ip_ext_route";
inline constexpr std::string_view rte_slot = "ip_rte_slot";
}  // namespace fmt_name

namespace ici_attr {
inline constexpr std::string_view redist_info = "redist info";
inline constexpr std::string_view slot_packet = "packet";
}  // namespace ici_attr

}  // namespace netlab::rtesupport
