// The attribute trees, the administrative-distance defaults, the statistic and log inventories
// and the constants table (spec sections 17-21).
#include <catch2/catch_test_macros.hpp>

#include "netlab/rtesupport/attributes.hpp"
#include "netlab/rtesupport/table.hpp"

using namespace netlab::rtesupport;

namespace {

const AttrSpec& attr(const std::vector<AttrSpec>& list, std::string_view name) {
    const AttrSpec* a = find_attr(list, name);
    REQUIRE(a != nullptr);
    return *a;
}

}  // namespace

TEST_CASE("spec 18.1: `ip router parameters` defaults and symbol maps") {
    const auto& v = ip_router_parameters();
    REQUIRE(attr(v, "Router ID").default_label == "Auto Assigned");
    REQUIRE(attr(v, "Autonomous System Number").default_value == -1);
    REQUIRE(attr(v, "Static Routing Table").default_label == "None");
    REQUIRE(attr(v, "Default Network(s)").default_label == "None");
    // `Multipath Routes Threshold`: Unlimited = -1, with 1, 2 and 3 offered.
    const AttrSpec& mp = attr(v, "Multipath Routes Threshold");
    REQUIRE(mp.default_label == "Unlimited");
    REQUIRE(mp.default_value == -1);
    REQUIRE(symbol_value(mp, "Unlimited").value() == -1);
    REQUIRE(symbol_value(mp, "1").value() == 1);
    REQUIRE(symbol_value(mp, "3").value() == 3);
    REQUIRE_FALSE(symbol_value(mp, "4").has_value());
    // `Load Balancing Options`: Packet-Based = 0, Destination-Based = 1, default the latter.
    const AttrSpec& lb = attr(v, "Load Balancing Options");
    REQUIRE(lb.default_label == "Destination-Based");
    REQUIRE(lb.default_value == 1);
    REQUIRE(symbol_value(lb, "Packet-Based").value() == 0);
    REQUIRE(symbol_value(lb, "Destination-Based").value() == 1);
    REQUIRE(attr(v, "Extended ACL Configuration").default_label == "None");
    REQUIRE(attr(v, "Prefix Filter Configuration").default_label == "None");
    REQUIRE(attr(v, "Route Map Configuration").default_label == "None");
    // Present but not supported, and its default label is `Unassigned`: the model's own read
    // tests the string against exactly that (spec 18.1).
    REQUIRE(attr(v, "Default Gateway").default_label == "Unassigned");
    // `(....)` is OPNET's placeholder label for a populated compound attribute, not a word.
    REQUIRE(attr(v, "Administrative Weights").default_label == "(....)");
    // The ATTRIBUTE default is None; a node model's row named `Loopback` is row content.
    REQUIRE(attr(v, "Loopback Interfaces").default_label == "None");
}

TEST_CASE("spec 18.1/6.2: the correction -- the attribute default and the creation value differ") {
    // The attribute default is Destination-Based (1) while the table is CREATED with per-packet
    // balancing (0), so a host balances per packet and a router per destination.
    REQUIRE(attr(ip_router_parameters(), "Load Balancing Options").default_value == 1);
    CommonRouteTable t;
    REQUIRE(t.load_type() == 0);
    REQUIRE(t.usage_threshold() == 1);
    REQUIRE(attr(ip_router_parameters(), "Multipath Routes Threshold").default_value == -1);
}

TEST_CASE("spec 18.3: the static routing table has seven columns on a router and five on a host") {
    const auto& r = static_routing_table_columns_router();
    REQUIRE(r.size() == 7);
    REQUIRE(r[0].name == "Destination Address");
    REQUIRE(r[1].name == "Subnet Mask");
    REQUIRE(r[2].name == "Next Hop");
    REQUIRE(r[3].name == "Administrative Weight");
    REQUIRE(r[4].name == "VRF Name");
    REQUIRE(r[5].name == "Route Tag");
    REQUIRE(r[6].name == "Community");
    REQUIRE(r[1].default_label == "Class Based");
    // The router column's default really is 1 (correction 23.3): the 10 belongs to the host tree.
    REQUIRE(r[3].default_value == 1);
    REQUIRE(symbol_value(r[2], "Null0").has_value());
    REQUIRE(r[6].default_label == "Not Specified");

    const auto& h = static_routing_table_columns_host();
    REQUIRE(h.size() == 5);
    REQUIRE(h[3].default_value == 10);
    REQUIRE(symbol_value(h[3], "10").value() == 10);
    REQUIRE(symbol_value(h[3], "20").value() == 20);
    REQUIRE_FALSE(symbol_value(h[2], "Null0").has_value());  // no Null0 symbol in the host table

    const auto& v6 = v6_static_routing_table_columns_host();
    REQUIRE(v6.size() == 4);
    REQUIRE(v6[1].name == "Prefix Length");
    REQUIRE(v6[1].default_value == 64);  // a plain integer default of 64, not 0
    REQUIRE(v6[3].default_value == 1);
}

TEST_CASE("spec 18.4: the administrative-distance defaults") {
    REQUIRE(default_admin_weight(RouteProto::DirectlyConnected) == 0);
    REQUIRE(default_admin_weight(RouteProto::Local) == 0);
    REQUIRE(default_admin_weight(RouteProto::Static) == 1);
    REQUIRE(default_admin_weight(RouteProto::Ospf) == 110);
    REQUIRE(default_admin_weight(RouteProto::Rip) == 120);
    REQUIRE(default_admin_weight(RouteProto::Ripng) == 120);
    REQUIRE(default_admin_weight(RouteProto::Igrp) == 100);
    REQUIRE(default_admin_weight(RouteProto::Eigrp) == 90);
    REQUIRE(default_admin_weight(RouteProto::ExternalEigrp) == 170);
    REQUIRE(default_admin_weight(RouteProto::Isis) == 115);
    REQUIRE(default_admin_weight(RouteProto::Bgp) == 20);
    REQUIRE(default_admin_weight(RouteProto::Ibgp) == 200);
    const auto& table = administrative_weight_defaults();
    REQUIRE(table.size() == 16);
    bool saw_summary = false;
    bool saw_bgp_local = false;
    for (const AdminWeightDefault& d : table) {
        if (d.protocol == "EIGRP summary") {
            REQUIRE(d.value == 5);
            REQUIRE(d.attribute.empty());  // a header constant, not an attribute
            saw_summary = true;
        }
        if (d.protocol == "BGP local") {
            REQUIRE(d.value == 200);
            REQUIRE(d.attribute == "Administrative Weight (Local)");
            saw_bgp_local = true;
        }
    }
    REQUIRE(saw_summary);
    REQUIRE(saw_bgp_local);
    // The symbol map offered on the OSPF and EIGRP weights.
    const std::vector<double> expected = {20, 90, 100, 110, 115, 120, 170, 220};
    REQUIRE(administrative_weight_symbols() == expected);
}

TEST_CASE("spec 18.5/18.6: the per-interface and host-side attributes") {
    const auto& iface = interface_routing_attributes();
    REQUIRE(attr(iface, "Routing Protocol(s)").default_label == "None");
    REQUIRE(attr(iface, "Policy Routing").default_label == "None");
    REQUIRE(attr(iface, "Packet Filter").default_label == "None");
    REQUIRE(attr(iface, "Routing Instance").default_label == "None");
    REQUIRE(attr(iface, "Status").default_label == "Active");
    REQUIRE(attr(iface, "Operational Status").default_label == "Infer");
    REQUIRE(attr(iface, "Reliability").default_value == 255);
    REQUIRE(attr(iface, "Load").default_value == 255);
    REQUIRE(attr(iface, "Bandwidth").default_label == "Link Bandwidth");
    REQUIRE(attr(iface, "Delay").default_label == "Default");

    const auto& host = ip_host_parameters();
    REQUIRE(attr(host, "Default Route").default_label == "Auto Assigned");
    REQUIRE(attr(host, "IPv6 Default Route").default_label == "Auto Assigned");
    REQUIRE(attr(host, "Passive RIP Routing").default_label == "Disabled");
    REQUIRE(attr(host, "Static Routing Table").default_label == "None");
    REQUIRE(attr(host, "Multicast Mode").default_label == "Disabled");
}

TEST_CASE("spec 17.2/17.3: `ip processing information` and Efficiency Mode") {
    const auto& v = ip_processing_information();
    REQUIRE(attr(v, "Processing Scheme").default_label == "Central Processing");
    const AttrSpec& rate = attr(v, "Datagram Forwarding Rate");
    REQUIRE(rate.default_value == 100000);
    REQUIRE(symbol_value(rate, "5,000").value() == 5000);
    REQUIRE(symbol_value(rate, "50,000").value() == 50000);
    REQUIRE(symbol_value(rate, "100,000").value() == 100000);
    // `Infinity` is Efficiency Mode, and the CPU compares the attribute against the literal -1.0.
    REQUIRE(symbol_value(rate, "Infinity").value() == kEfficiencyModeRate);
    REQUIRE(kEfficiencyModeRate == -1.0);
    REQUIRE(attr(v, "Forwarding Rate Units").default_label == "packets/second");
    REQUIRE(attr(v, "Datagram Switching Rate").default_value == 500000);
    REQUIRE(attr(v, "Memory Size").default_value == 16 * 1024 * 1024);
    REQUIRE(attr(v, "Backplane Transfer Rate").default_label == "Not Used");
    REQUIRE(attr(v, "Backplane Transfer Rate").default_value == kBackplaneNotUsed);
}

TEST_CASE("spec 17.4: the seven CPU statistics come out of a nine-slot name array") {
    const auto& names = cpu_statistic_names();
    REQUIRE(names.size() == 9);
    std::size_t used = 0;
    for (const std::string_view n : names) {
        if (!n.empty()) ++used;
    }
    REQUIRE(used == 7);
    REQUIRE(names[0] == "IP Processor.Forwarding Memory Overflows");
    REQUIRE(names[1] == "IP Processor.Forwarding Memory Free Size (bytes)");
    REQUIRE(names[2].empty());  // free size in packets: suppressed
    REQUIRE(names[3] == "IP Processor.Forwarding Memory Queue Size (bytes)");
    REQUIRE(names[4] == "IP Processor.Forwarding Memory Queue Size (packets)");
    REQUIRE(names[5] == "IP Processor.Forwarding Memory Queue Size (incoming bytes)");
    REQUIRE(names[6] == "IP Processor.Forwarding Memory Queue Size (incoming packets)");
    REQUIRE(names[7] == "IP Processor.Forwarding Memory Queuing Delay");
    REQUIRE(names[8].empty());  // delay variation: ignored
}

TEST_CASE("spec 18.7: the simulation attributes the routing core reads") {
    const auto& v = simulation_attributes();
    const AttrSpec& ei = attr(v, "IP Routing Table Export/Import");
    REQUIRE(ei.default_label == "Not Used");
    REQUIRE(symbol_value(ei, "Not Used").value() == 0);
    REQUIRE(symbol_value(ei, "Export").value() == 1);
    REQUIRE(symbol_value(ei, "Import").value() == 2);
    const AttrSpec& src = attr(v, "IP Routing Table Source");
    REQUIRE(src.default_label == "Flow Analysis");
    REQUIRE(symbol_value(src, "DES").value() == 1);
    REQUIRE(symbol_value(src, "Flow Analysis").value() == 2);
    REQUIRE(attr(v, "IP Dynamic Routing Protocol").default_label == "Default");
    REQUIRE(attr(v, "Routing Activity Idle Timer").default_value == 20);
}

TEST_CASE("spec 14.1: the Redistribution sub-tree is named Redistribution, not Route Redistribution") {
    const auto& v = redistribution_attributes();
    REQUIRE(find_attr(v, "Redistribution") != nullptr);
    REQUIRE(find_attr(v, "Route Redistribution") == nullptr);
    REQUIRE(attr(v, "Redistribution").default_label == "Disabled");
    REQUIRE(attr(v, "Default Metric").default_label == "Not Configured");
    REQUIRE(attr(v, "Routing Protocols").default_label == "None");
    REQUIRE(attr(v, "Redistribution Limit").default_label == "None");
    const auto& pair = redistribution_pair_attributes();
    REQUIRE(attr(pair, "Redistribution").default_label == "Enabled");
    REQUIRE(attr(pair, "Metric").default_label == "Use Default Metric");
    REQUIRE(attr(pair, "Route Filter").default_label == "None");
    REQUIRE(attr(pair, "Route Map / Route Policy").default_label == "None");
    REQUIRE(attr(pair, "Subnet Redistribution").default_label == "Enabled");
    REQUIRE(attr(pair, "Metric Type").default_label == "External Type-2");
}

TEST_CASE("spec 20: the log categories of the routing core") {
    REQUIRE(category_of(LogKind::RecursiveLookupLoop) == LogCategory::ProtocolError);
    REQUIRE(category_of(LogKind::InvalidRoutingTable) == LogCategory::ProtocolError);
    REQUIRE(category_of(LogKind::InvalidPortInfo) == LogCategory::ProtocolWarning);
    REQUIRE(category_of(LogKind::PortInfoNotSpecified) == LogCategory::ProtocolWarning);
    REQUIRE(category_of(LogKind::RouteLostBackupExists) == LogCategory::ProtocolWarning);
    REQUIRE(category_of(LogKind::RedistDefaultMetricZero) == LogCategory::ProtocolWarning);
    REQUIRE(category_of(LogKind::MissingRoutingProcess) == LogCategory::ProtocolWarning);
    REQUIRE(category_of(LogKind::DefaultGatewayIgnored) == LogCategory::ConfigWarning);
    REQUIRE(category_of(LogKind::ForwardingTableFromFile) == LogCategory::ConfigWarning);
    REQUIRE(category_of(LogKind::PolicyConfigurationError) == LogCategory::ConfigError);
    REQUIRE_FALSE(log_name(LogKind::InvalidPortInfo).empty());
    REQUIRE_FALSE(log_name(LogKind::RouteLostBackupExists).empty());
}

TEST_CASE("spec 21: the constants of the routing core") {
    REQUIRE(kAdminDistanceInfinity > 0);
    REQUIRE(kCustomProtoBase == 100);
    REQUIRE(kNumFamilies == 2);
    REQUIRE(family_bits(Family::Ipv4) == 32);
    REQUIRE(family_bits(Family::Ipv6) == 128);
    REQUIRE(kRecursiveLookupLimit == 15);
    REQUIRE(kMaxLookupIndex == 14);
    REQUIRE(kBgpEbgpOnly == 0);
    REQUIRE(kBgpIbgpAndEbgp == 1);
    REQUIRE(kBgpNotBgp == -1);
    REQUIRE(entry_flag::kDefault == 0x01);
    REQUIRE(entry_flag::kDefaultNetwork == 0x02);
    REQUIRE(entry_flag::kStatic == 0x04);
    REQUIRE(entry_flag::kCandidateDefault == 0x08);
    REQUIRE(entry_flag::kDontDisplay == 0x10);
    REQUIRE(family_flag(Family::Ipv4) == 0x01);
    REQUIRE(family_flag(Family::Ipv6) == 0x02);
}

TEST_CASE("spec 21: the routing core schedules nothing of its own but the redistribution") {
    // The table has no timer: the only event it produces is the redistribution interrupt, at the
    // current simulation time. A table driven for a simulated hour with no protocol activity
    // writes no statistic at all.
    CommonRouteTable t;
    std::size_t writes = 0;
    t.set_stat_sink([&writes](TableStat, double) { ++writes; });
    netlab::SimTime clock{};
    t.set_clock([&clock] { return clock; });
    for (int i = 0; i < 3600; ++i) clock = clock + netlab::SimTime::from_seconds(1);
    REQUIRE(writes == 0);
    REQUIRE(t.num_entries() == 0);
}
