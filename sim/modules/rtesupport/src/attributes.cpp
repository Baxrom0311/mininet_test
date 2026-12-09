#include "netlab/rtesupport/attributes.hpp"

#include <algorithm>

namespace netlab::rtesupport {

namespace {
AttrSpec sym(std::string_view name, std::string_view label, double value, std::vector<SymbolValue> symbols) {
    return AttrSpec{name, label, value, true, std::move(symbols)};
}
AttrSpec num(std::string_view name, double value) { return AttrSpec{name, {}, value, true, {}}; }
AttrSpec text(std::string_view name, std::string_view label) { return AttrSpec{name, label, 0, false, {}}; }
}  // namespace

const std::vector<AttrSpec>& ip_router_parameters() {
    static const std::vector<AttrSpec> v = {
        text("Router ID", "Auto Assigned"),
        sym("Autonomous System Number", "Auto Assigned", -1, {{"Auto Assigned", -1}}),
        text("Static Routing Table", "None"),
        text("Default Network(s)", "None"),
        // Present but not supported; a warning is logged. The default label is `Unassigned`, and
        // the model's own read tests the string against exactly that (spec 18.1).
        text("Default Gateway", "Unassigned"),
        sym("Multipath Routes Threshold", "Unlimited", -1, {{"Unlimited", -1}, {"1", 1}, {"2", 2}, {"3", 3}}),
        sym("Load Balancing Options", "Destination-Based", 1, {{"Packet-Based", 0}, {"Destination-Based", 1}}),
        // `(....)` is the placeholder label of a populated compound attribute, not a word.
        text("Administrative Weights", "(....)"),
        text("Extended ACL Configuration", "None"),
        text("Prefix Filter Configuration", "None"),
        text("Route Map Configuration", "None"),
        text("Interface Information", "Default"),
        // The ATTRIBUTE's default is None. A node model may ship a row named `Loopback`, which is
        // the row's content and not this default (spec 18.1).
        text("Loopback Interfaces", "None"),
    };
    return v;
}

const std::vector<AttrSpec>& static_routing_table_columns_router() {
    static const std::vector<AttrSpec> v = {
        text("Destination Address", "Specify ..."),
        sym("Subnet Mask", "Class Based", 0, {{"Class Based", 0}}),
        sym("Next Hop", "Specify ...", 0, {{"Null0", 0}}),
        sym("Administrative Weight", "1", 1, {{"1", 1}}),
        text("VRF Name", "None"),
        text("Route Tag", "None"),
        text("Community", "Not Specified"),
    };
    return v;
}

const std::vector<AttrSpec>& static_routing_table_columns_host() {
    static const std::vector<AttrSpec> v = {
        text("Destination Address", "Specify ..."),
        sym("Subnet Mask", "Class Based", 0, {{"Class Based", 0}}),
        text("Next Hop", "Specify ..."),  // no Null0 symbol in the host table
        sym("Administrative Weight", "10", 10, {{"10", 10}, {"20", 20}}),
        text("VRF Name", "None"),
    };
    return v;
}

const std::vector<AttrSpec>& v6_static_routing_table_columns_host() {
    static const std::vector<AttrSpec> v = {
        text("Destination Address", "Specify ..."),
        num("Prefix Length", 64),
        text("Next Hop", "Specify ..."),
        num("Administrative Weight", 1),
    };
    return v;
}

const std::vector<AttrSpec>& interface_routing_attributes() {
    static const std::vector<AttrSpec> v = {
        // The attribute's top-level default is None; the per-row form inside a node model
        // defaults to RIP (spec 18.5).
        text("Routing Protocol(s)", "None"),
        text("Metric Information", "Default"),
        text("Bandwidth", "Link Bandwidth"),
        text("Delay", "Default"),
        num("Reliability", 255),
        num("Load", 255),
        text("Policy Routing", "None"),
        text("Packet Filter", "None"),
        text("Routing Instance", "None"),
        text("Status", "Active"),
        text("Operational Status", "Infer"),
        text("Address", "Auto Assigned"),
        text("Subnet Mask", "Auto Assigned"),
    };
    return v;
}

const std::vector<AttrSpec>& ip_host_parameters() {
    static const std::vector<AttrSpec> v = {
        text("Default Route", "Auto Assigned"),
        text("IPv6 Default Route", "Auto Assigned"),
        text("Passive RIP Routing", "Disabled"),
        text("Static Routing Table", "None"),
        text("Multicast Mode", "Disabled"),
    };
    return v;
}

const std::vector<AttrSpec>& ip_processing_information() {
    static const std::vector<AttrSpec> v = {
        text("Processing Scheme", "Central Processing"),
        sym("Datagram Forwarding Rate", "100,000", 100000,
            {{"5,000", 5000}, {"50,000", 50000}, {"100,000", 100000}, {"Infinity", kEfficiencyModeRate}}),
        text("Forwarding Rate Units", "packets/second"),
        num("Datagram Switching Rate", 500000),
        num("Memory Size", 16 * 1024 * 1024),
        sym("Backplane Transfer Rate", "Not Used", kBackplaneNotUsed, {{"Not Used", kBackplaneNotUsed}}),
    };
    return v;
}

const std::vector<AttrSpec>& simulation_attributes() {
    static const std::vector<AttrSpec> v = {
        sym("IP Routing Table Export/Import", "Not Used", 0, {{"Not Used", 0}, {"Export", 1}, {"Import", 2}}),
        sym("IP Routing Table Source", "Flow Analysis", 2, {{"DES", 1}, {"Flow Analysis", 2}}),
        text("IP Dynamic Routing Protocol", "Default"),
        sym("Routing Activity Idle Timer", "20", 20, {{"20", 20}, {"50", 50}, {"100", 100}, {"200", 200}, {"500", 500}}),
    };
    return v;
}

const std::vector<AttrSpec>& redistribution_attributes() {
    static const std::vector<AttrSpec> v = {
        // Spec 14.1: the sub-tree is named `Redistribution`, not `Route Redistribution`, which
        // appears in no model file.
        text("Redistribution", "Disabled"),
        text("Default Metric", "Not Configured"),
        text("Routing Protocols", "None"),
        // Present on OSPF, EIGRP and IS-IS only.
        text("Redistribution Limit", "None"),
    };
    return v;
}

const std::vector<AttrSpec>& redistribution_pair_attributes() {
    static const std::vector<AttrSpec> v = {
        text("Redistribution", "Enabled"),
        text("Metric", "Use Default Metric"),
        text("Route Filter", "None"),
        text("Route Map / Route Policy", "None"),
        text("Subnet Redistribution", "Enabled"),  // OSPF only
        text("Metric Type", "External Type-2"),    // OSPF only
        text("Process Tag", "None"),               // OSPF only
        text("AS Number", "None"),                 // EIGRP only
        text("Redistribution Type", "None"),       // BGP as the source only
    };
    return v;
}

const AttrSpec* find_attr(const std::vector<AttrSpec>& list, std::string_view name) {
    const auto it = std::find_if(list.begin(), list.end(), [name](const AttrSpec& a) { return a.name == name; });
    return it == list.end() ? nullptr : &*it;
}

std::optional<double> symbol_value(const AttrSpec& a, std::string_view label) {
    for (const SymbolValue& s : a.symbols) {
        if (s.label == label) return s.value;
    }
    return std::nullopt;
}

const std::vector<AdminWeightDefault>& administrative_weight_defaults() {
    static const std::vector<AdminWeightDefault> v = {
        {"Directly Connected", "", 0},
        {"Local", "", 0},
        {"Static", "Administrative Weight", 1},
        {"OSPF intra-area", "Administrative Weight (Intra-Area)", 110},
        {"OSPF inter-area", "Administrative Weight (Inter-Area)", 110},
        {"OSPF external", "Administrative Weight (External)", 110},
        {"RIP", "Administrative Weight", 120},
        {"RIPng", "Administrative Weight", 120},
        {"IGRP", "Administrative Weight", 100},
        {"EIGRP internal", "Administrative Weight (Internal)", 90},
        {"EIGRP external", "Administrative Weight (External)", 170},
        {"IS-IS", "Administrative Weight", 115},
        {"BGP EBGP", "Administrative Weight (EBGP)", 20},
        {"BGP IBGP", "Administrative Weight (IBGP)", 200},
        {"BGP local", "Administrative Weight (Local)", 200},
        {"EIGRP summary", "", 5},
    };
    return v;
}

const std::vector<double>& administrative_weight_symbols() {
    static const std::vector<double> v = {20, 90, 100, 110, 115, 120, 170, 220};
    return v;
}

std::int64_t default_admin_weight(RouteProto p) {
    switch (p) {
        case RouteProto::DirectlyConnected:
        case RouteProto::Local: return 0;
        case RouteProto::Static: return 1;
        case RouteProto::Ospf: return 110;
        case RouteProto::Rip:
        case RouteProto::Ripng: return 120;
        case RouteProto::Igrp: return 100;
        case RouteProto::Eigrp: return 90;
        case RouteProto::ExternalEigrp: return 170;
        case RouteProto::Isis: return 115;
        case RouteProto::Bgp: return 20;
        case RouteProto::Ibgp: return 200;
        default: return 255;
    }
}

const std::vector<std::string_view>& cpu_statistic_names() {
    static const std::vector<std::string_view> v = {
        "IP Processor.Forwarding Memory Overflows",
        "IP Processor.Forwarding Memory Free Size (bytes)",
        {},  // slot 2: free size in packets, suppressed because the buffer has no packet limit
        "IP Processor.Forwarding Memory Queue Size (bytes)",
        "IP Processor.Forwarding Memory Queue Size (packets)",
        "IP Processor.Forwarding Memory Queue Size (incoming bytes)",
        "IP Processor.Forwarding Memory Queue Size (incoming packets)",
        "IP Processor.Forwarding Memory Queuing Delay",
        {},  // slot 8: delay variation, ignored
    };
    return v;
}

}  // namespace netlab::rtesupport
