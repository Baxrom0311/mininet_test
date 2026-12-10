#include "netlab/rtesupport/ids.hpp"

#include <array>

namespace netlab::rtesupport {
namespace {

// Spec 2.1/2.4: the twenty printed names, in code order 0..19. They are the strings the exported
// forwarding table carries in its protocol column, so an implementation must spell them
// identically.
constexpr std::array<std::string_view, 20> kNames = {
    "Direct", "OSPF", "RIP",  "IGRP",  "BGP",   "EIGRP", "IS-IS",     "Static", "EXT_EIGRP", "IBGP",
    "Default", "RIPng", "TORA", "AODV", "OLSR", "Mobile IP", "LDP", "Custom", "Local", "HAIPE"};

}  // namespace

std::string_view proto_name(std::int32_t code) {
    if (code >= 0 && code < kProtoCount) return kNames[static_cast<std::size_t>(code)];
    if (code >= kCustomProtoBase) return kNames[static_cast<std::size_t>(RouteProto::Custom)];
    return "Invalid";
}

std::string_view proto_name_for_reason(std::int32_t code) {
    if (code == static_cast<std::int32_t>(RouteProto::DirectlyConnected)) return "Local";
    return proto_name(code);
}

std::int32_t CustomProtoRegistry::register_label(std::string_view label) {
    if (auto it = by_label_.find(label); it != by_label_.end()) return it->second;
    const std::int32_t id = next_++;
    by_label_.emplace(std::string(label), id);
    order_.emplace_back(std::string(label), id);
    return id;
}

std::optional<std::int32_t> CustomProtoRegistry::id_of(std::string_view label) const {
    if (auto it = by_label_.find(label); it != by_label_.end()) return it->second;
    return std::nullopt;
}

std::optional<std::string> CustomProtoRegistry::label_of(std::int32_t id) const {
    for (const auto& [label, value] : order_) {
        if (value == id) return label;
    }
    return std::nullopt;
}

std::int32_t iface_proto_to_route_proto(IfaceRteProtocol p) {
    switch (p) {
        case IfaceRteProtocol::None: return kProtoInvalid;
        case IfaceRteProtocol::Igrp: return static_cast<std::int32_t>(RouteProto::Igrp);
        case IfaceRteProtocol::Ospf: return static_cast<std::int32_t>(RouteProto::Ospf);
        case IfaceRteProtocol::Isis: return static_cast<std::int32_t>(RouteProto::Isis);
        case IfaceRteProtocol::Bgp: return static_cast<std::int32_t>(RouteProto::Bgp);
        case IfaceRteProtocol::Eigrp: return static_cast<std::int32_t>(RouteProto::Eigrp);
        case IfaceRteProtocol::Rip: return static_cast<std::int32_t>(RouteProto::Rip);
        case IfaceRteProtocol::Ripng: return static_cast<std::int32_t>(RouteProto::Ripng);
        default: return static_cast<std::int32_t>(RouteProto::Custom);
    }
}

std::string_view rte_bit::name_of_bit(std::uint32_t k) {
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

std::uint32_t rte_bit_of(IfaceRteProtocol p) {
    switch (p) {
        case IfaceRteProtocol::Rip: return rte_bit::rip;
        case IfaceRteProtocol::Igrp: return rte_bit::igrp;
        case IfaceRteProtocol::Ospf:
        case IfaceRteProtocol::Ospfv3: return rte_bit::ospf;
        case IfaceRteProtocol::Bgp: return rte_bit::bgp;
        case IfaceRteProtocol::Eigrp: return rte_bit::eigrp;
        case IfaceRteProtocol::Isis:
        case IfaceRteProtocol::MobileIsis: return rte_bit::isis;
        case IfaceRteProtocol::Ripng: return rte_bit::ripng;
        case IfaceRteProtocol::Static: return rte_bit::stat;
        case IfaceRteProtocol::Dsr: return rte_bit::dsr;
        case IfaceRteProtocol::Tora: return rte_bit::tora;
        case IfaceRteProtocol::Aodv: return rte_bit::aodv;
        case IfaceRteProtocol::Olsr: return rte_bit::olsr;
        default: return 0;
    }
}

}  // namespace netlab::rtesupport
