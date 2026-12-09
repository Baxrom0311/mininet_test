#include "netlab/ip/types.hpp"

namespace netlab::ip {

std::string_view to_string(DropReason r) {
    switch (r) {
        case DropReason::None: return "";
        case DropReason::NonIpPacket: return "Non IP packet received";
        case DropReason::MinorPortUnknown: return "Minor port could not be determined";
        case DropReason::ShutdownInterface: return "Shutdown Interface";
        case DropReason::RejectedAtShutdownInterface: return "Rejected at Shutdown Interface";
        case DropReason::VersionNotActive: return "Version not active";
        case DropReason::NoIpAddressInterface: return "No IP Address Interface";
        case DropReason::DroppedByPacketFilter: return "Dropped by Packet Filter";
        case DropReason::CarPolicyViolation: return "Rejected on CAR policy violation";
        case DropReason::RoutingBlackhole: return "Routing Blackhole";
        case DropReason::NoRouteToDestination: return "No route to destination";
        case DropReason::NoRouteToDestinationHost: return "No Route to Destination";
        case DropReason::DroppedOnNonRoutingNode: return "Dropped on a non-routing node";
        case DropReason::ForwardingInterfaceLoopback: return "Forwarding interface is Loopback";
        case DropReason::Null0NextHop: return "Null0 next hop";
        case DropReason::InvalidOutputInterface: return "Invalid Output interface";
        case DropReason::OutputInterfaceUnconnected: return "Output Interface is Unconnected";
        case DropReason::RoutingLoop: return "Routing Loop";
        case DropReason::DfBitSet: return "Packet with DF Bit Set Required Fragmentation";
        case DropReason::BufferOverflow: return "Buffer overflow";
        case DropReason::QueueOverflow: return "Output queue overflow";
        case DropReason::CloudDiscard: return "Cloud discard";
        case DropReason::UnknownInputStream: return "Unknown input stream";
        case DropReason::InvalidOutputAggregate: return "Invalid output aggregate interface";
        case DropReason::ReassemblyTimeout: return "Reassembly timeout";
    }
    return "";
}

std::string_view to_string(RouteProto p) {
    switch (p) {
        case RouteProto::DirectlyConnected: return "Direct";
        case RouteProto::Ospf: return "OSPF";
        case RouteProto::Rip: return "RIP";
        case RouteProto::Igrp: return "IGRP";
        case RouteProto::Bgp: return "BGP";
        case RouteProto::Eigrp: return "EIGRP";
        case RouteProto::Isis: return "IS-IS";
        case RouteProto::Static: return "Static";
        case RouteProto::ExternalEigrp: return "External EIGRP";
        case RouteProto::Ibgp: return "IBGP";
        case RouteProto::Default: return "Default";
        case RouteProto::Ripng: return "RIPng";
        case RouteProto::Tora: return "TORA";
        case RouteProto::Aodv: return "AODV";
        case RouteProto::Olsr: return "OLSR";
        case RouteProto::MobileIp: return "Mobile IP";
        case RouteProto::Ldp: return "LDP";
        case RouteProto::Custom: return "Custom";
        case RouteProto::Local: return "Local";
        case RouteProto::Haipe: return "HAIPE";
    }
    return "?";
}

std::uint32_t default_admin_distance(RouteProto p) {
    // Cisco's defaults, which is what the `Administrative Weights` table ships with; connected
    // and local are 0 (spec 13.1), static defaults to 1 but is normally configured per row.
    switch (p) {
        case RouteProto::DirectlyConnected:
        case RouteProto::Local: return 0;
        case RouteProto::Static: return 1;
        case RouteProto::Eigrp: return 90;
        case RouteProto::Igrp: return 100;
        case RouteProto::Ospf: return 110;
        case RouteProto::Isis: return 115;
        case RouteProto::Rip:
        case RouteProto::Ripng: return 120;
        case RouteProto::ExternalEigrp: return 170;
        case RouteProto::Bgp: return 20;
        case RouteProto::Ibgp: return 200;
        default: return 255;
    }
}

std::string_view to_string(QueueScheme s) {
    switch (s) {
        case QueueScheme::None: return "None";
        case QueueScheme::Fifo: return "FIFO";
        case QueueScheme::PriorityQueuing: return "PQ";
        case QueueScheme::CustomQueuing: return "CQ";
        case QueueScheme::Wfq: return "WFQ";
        case QueueScheme::Rr: return "RR";
        case QueueScheme::Wrr: return "WRR";
        case QueueScheme::Mwrr: return "MWRR";
        case QueueScheme::Dwrr: return "DWRR";
        case QueueScheme::Mdrr: return "MDRR";
    }
    return "?";
}

std::string_view to_string(IfaceStatus s) {
    switch (s) {
        case IfaceStatus::Active: return "Active";
        case IfaceStatus::Shutdown: return "Shutdown";
        case IfaceStatus::Loopback: return "Loopback";
        case IfaceStatus::Tunnel: return "Tunnel";
        case IfaceStatus::Unconnected: return "Unconnected";
        case IfaceStatus::Group: return "Group";
    }
    return "?";
}

}  // namespace netlab::ip
