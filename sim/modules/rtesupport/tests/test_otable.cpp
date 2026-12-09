// Forwarding-table export and import (spec section 16; acceptance tests 65-67).
#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "netlab/rtesupport/otable.hpp"
#include "rtefix.hpp"

using namespace netlab::rtesupport;
using namespace netlab::rtesupport::testing;

namespace {

netlab::ip::IfaceTable two_ifaces() {
    netlab::ip::IfaceTable t;
    for (int i = 0; i < 2; ++i) {
        netlab::ip::Iface f;
        f.name = "IF" + std::to_string(i);
        f.primary.addr = a4("10.0." + std::to_string(i) + ".1");
        f.primary.prefix = Ipv4Prefix{f.primary.addr, 24};
        f.has_address = true;
        f.addr_index = i;
        f.config_row = i;
        t.add(f);
    }
    return t;
}

Fixture export_router() {
    Fixture f;
    f.add_local(0, "10.0.0.0", 24);
    f.add_local(1, "10.0.1.0", 24);
    return f;
}

}  // namespace

TEST_CASE("acceptance 65: the export has nine columns in order, one row per next hop") {
    Fixture f = export_router();
    const netlab::ip::IfaceTable ifaces = two_ifaces();
    // Three entries, one of them with two next hops, plus a hidden `Local` route.
    REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.9"), RouteProto::Rip, 120, 5).outcome ==
            AddOutcome::Created);
    REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.1.9"), RouteProto::Rip, 120, 5).outcome ==
            AddOutcome::HopAdded);
    REQUIRE(f.install(p4("192.0.2.0", 24), h4("10.0.0.8"), RouteProto::Ospf, 110, 2).outcome ==
            AddOutcome::Created);
    AddRequest conn;
    conn.prefix = p4("10.0.0.0", 24);
    conn.next_hop = h4("10.0.0.1");
    conn.port = PortInfo{0, 0};
    conn.proto = routeproc_id(RouteProto::DirectlyConnected);
    conn.admin_distance = 0;
    REQUIRE(f.table().add(conn).ok);
    AddRequest local = conn;
    local.prefix = p4("10.0.0.1", 32);
    local.proto = routeproc_id(RouteProto::Local);
    REQUIRE(f.table().add(local).ok);
    const_cast<RouteEntry*>(f.table().find(local.prefix))->set_flag(entry_flag::kDontDisplay);
    // A default candidate becomes the gateway of last resort.
    AddRequest def;
    def.prefix = p4("0.0.0.0", 0);
    def.next_hop = h4("10.0.0.254");
    def.port = PortInfo{0, 0};
    def.proto = routeproc_id(RouteProto::Static);
    def.admin_distance = 1;
    REQUIRE(f.table().add(def).outcome == AddOutcome::DefaultStored);

    const OtTable t = export_forwarding_table(f.table(), Family::Ipv4, std::nullopt, &ifaces);
    REQUIRE(t.name == "Performance.IP Forwarding Table at End of Simulation");
    REQUIRE(ot_column_tags().size() == 9);
    REQUIRE(ot_column_tags()[0] == "DestAddr");
    REQUIRE(ot_column_tags()[1] == "SrcProto");
    REQUIRE(ot_column_tags()[2] == "AdminDist");
    REQUIRE(ot_column_tags()[3] == "RouteMetric");
    REQUIRE(ot_column_tags()[4] == "NextHopAddr");
    REQUIRE(ot_column_tags()[5] == "NextHopNode");
    REQUIRE(ot_column_tags()[6] == "OutgoingIfc");
    REQUIRE(ot_column_tags()[7] == "NextHopLsp");
    REQUIRE(ot_column_tags()[8] == "InsertTime");
    REQUIRE(ot_column_titles()[0] == "Destination");
    REQUIRE(ot_column_titles()[2] == "Route Preference");
    REQUIRE(ot_column_titles()[8] == "Insertion Time (secs)");
    // 10.0.0.0/24 + 172.16.0.0/16 (two hops) + 192.0.2.0/24 = four route rows, plus the three
    // rows of the gateway-of-last-resort block (28.4); the hidden `Local` route is left out.
    REQUIRE(t.rows.size() == 7);
    std::size_t repeat_dest = 0;
    for (const OtRow& r : t.rows) {
        if (r.cells[0] == kOtRepeatDest) ++repeat_dest;
    }
    REQUIRE(repeat_dest == 1);  // the extra next hop of 172.16.0.0/16, a single space
    // The separator row, the gateway row and the legend row, in that order.
    const OtRow& blank = t.rows[t.rows.size() - 3];
    for (const std::string& c : blank.cells) REQUIRE(c.empty());
    const OtRow& golr = t.rows[t.rows.size() - 2];
    REQUIRE(golr.cells[0] == "Gateway of last resort is");
    REQUIRE(golr.cells[1].find("to network") != std::string::npos);
    REQUIRE(golr.cells[1].find("10.0.0.254") != std::string::npos);
    const OtRow& legend = t.rows.back();
    REQUIRE(legend.cells[0] == kOtCandidateDefaultLegend);
    for (std::size_t c = 1; c < kOtColumns; ++c) REQUIRE(legend.cells[c].empty());
    // The protocol column carries the printed names, the interface column the configured names.
    bool saw_rip = false;
    bool saw_if1 = false;
    for (const OtRow& r : t.rows) {
        if (r.cells[1] == "RIP") saw_rip = true;
        if (r.cells[6] == "IF1") saw_if1 = true;
    }
    REQUIRE(saw_rip);
    REQUIRE(saw_if1);
}

TEST_CASE("acceptance 66: re-importing an export reproduces the entries") {
    Fixture f = export_router();
    const netlab::ip::IfaceTable ifaces = two_ifaces();
    REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.9"), RouteProto::Rip, 120, 5).outcome ==
            AddOutcome::Created);
    REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.1.9"), RouteProto::Rip, 120, 5).outcome ==
            AddOutcome::HopAdded);
    REQUIRE(f.install(p4("192.0.2.0", 24), h4("10.0.0.8"), RouteProto::Ospf, 110, 2).outcome ==
            AddOutcome::Created);
    const OtTable exported = export_forwarding_table(f.table(), Family::Ipv4, 10.0, &ifaces);
    REQUIRE(exported.name == "Performance.IP Forwarding Table at 10 seconds");

    Fixture g = export_router();
    const ImportResult res = import_forwarding_table(g.table(), exported, &ifaces);
    REQUIRE(res.ok);
    REQUIRE(res.rows_added == 3);
    const RouteEntry* a = g.table().find(p4("172.16.0.0", 16));
    REQUIRE(a != nullptr);
    REQUIRE(proto_of(a->route_src_proto) == RouteProto::Rip);
    REQUIRE(a->admin_distance == 120);
    // A row with a blank destination became a further next hop of the previous prefix.
    REQUIRE(a->next_hop_list.size() == 2);
    REQUIRE(a->next_hop_list.front().route_metric == 5);
    REQUIRE(a->next_hop_list.front().port.iface == 0);
    REQUIRE(a->next_hop_list.back().port.iface == 1);
    const RouteEntry* b = g.table().find(p4("192.0.2.0", 24));
    REQUIRE(b != nullptr);
    REQUIRE(proto_of(b->route_src_proto) == RouteProto::Ospf);
    REQUIRE(b->admin_distance == 110);
    REQUIRE(b->next_hop_list.front().route_metric == 2);
}

TEST_CASE("acceptance 66b: the text form round-trips through the parser") {
    Fixture f = export_router();
    const netlab::ip::IfaceTable ifaces = two_ifaces();
    REQUIRE(f.install(p4("172.16.0.0", 16), h4("10.0.0.9"), RouteProto::Rip, 120, 5).outcome ==
            AddOutcome::Created);
    const OtTable exported = export_forwarding_table(f.table(), Family::Ipv4, 10.0, &ifaces);
    const std::string text = to_text(exported);
    const auto parsed = parse_text(text);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->name == exported.name);
    REQUIRE(parsed->rows.size() == exported.rows.size());
    for (std::size_t i = 0; i < parsed->rows.size(); ++i) {
        for (std::size_t c = 0; c < kOtColumns; ++c) REQUIRE(parsed->rows[i].cells[c] == exported.rows[i].cells[c]);
    }
}

TEST_CASE("acceptance 67: a missing import leaves the table empty") {
    Fixture f = export_router();
    const netlab::ip::IfaceTable ifaces = two_ifaces();
    // An empty table (the file had no table of that name for this node) adds nothing.
    OtTable empty;
    empty.name = "Performance.IP Forwarding Table at End of Simulation";
    const ImportResult res = import_forwarding_table(f.table(), empty, &ifaces);
    REQUIRE(res.ok);
    REQUIRE(res.rows_added == 0);
    REQUIRE(f.table().num_entries() == 0);
    REQUIRE_FALSE(parse_text("").has_value());
    REQUIRE(kImportFileName == "ot_import_bk");
}

TEST_CASE("spec 16.5: the parser's special cells") {
    Fixture f = export_router();
    const netlab::ip::IfaceTable ifaces = two_ifaces();
    OtTable t;
    t.name = "Performance.IP Forwarding Table at 1 seconds";
    auto row = [](std::string dest, std::string proto, std::string pref, std::string metric, std::string hop,
                  std::string iface) {
        OtRow r;
        r.cells[0] = std::move(dest);
        r.cells[1] = std::move(proto);
        r.cells[2] = std::move(pref);
        r.cells[3] = std::move(metric);
        r.cells[4] = std::move(hop);
        r.cells[5] = "N/A";
        r.cells[6] = std::move(iface);
        r.cells[8] = "1.000000";
        return r;
    };
    // A trailing "*" on the prefix length is cut off; "Unresolved" gives interface index -50;
    // "Null0" gives -10; EBGP maps to BGP; a bad route preference with a bad prefix is skipped.
    t.rows.push_back(row("172.16.0.0/16*", "RIP", "120", "5", "10.0.0.9", "IF0"));
    t.rows.push_back(row("192.0.2.0/24", "Static", "1", "0", "N/A", "Null0"));
    t.rows.push_back(row("198.51.100.0/24", "EBGP", "20", "1", "10.0.1.9", "IF1"));
    // "Unresolved" keeps the undefined interface index, because the next hop is unknown too and
    // the port-info verification has nothing to correct it to.
    t.rows.push_back(row("203.0.113.0/24", "OSPF 3", "110", "4", "N/A", "Unresolved"));
    t.rows.push_back(row("", "RIP", "not-a-number", "0", "", ""));
    const ImportResult res = import_forwarding_table(f.table(), t, &ifaces);
    REQUIRE(res.rows_added == 4);
    REQUIRE(res.rows_skipped == 1);
    REQUIRE(f.table().find(p4("172.16.0.0", 16)) != nullptr);
    const RouteEntry* null0 = f.table().find(p4("192.0.2.0", 24));
    REQUIRE(null0 != nullptr);
    REQUIRE(null0->next_hop_list.front().port.iface == kIfaceNull0);
    const RouteEntry* ebgp = f.table().find(p4("198.51.100.0", 24));
    REQUIRE(ebgp != nullptr);
    REQUIRE(proto_of(ebgp->route_src_proto) == RouteProto::Bgp);
    const RouteEntry* unresolved = f.table().find(p4("203.0.113.0", 24));
    REQUIRE(unresolved != nullptr);
    REQUIRE(unresolved->next_hop_list.front().port.iface == kIfaceInvalid);
    REQUIRE(as_of(unresolved->route_src_proto) == 3u);
}

TEST_CASE("spec 16.5: the gateway row's default network is imported") {
    Fixture f = export_router();
    const netlab::ip::IfaceTable ifaces = two_ifaces();
    OtTable t;
    t.name = "Performance.IP Forwarding Table at 1 seconds";
    OtRow major;
    major.cells[0] = "10.0.0.0/8";
    major.cells[1] = "OSPF";
    major.cells[2] = "110";
    major.cells[3] = "1";
    major.cells[4] = "10.0.0.9";
    major.cells[6] = "IF0";
    t.rows.push_back(major);
    OtRow golr;
    golr.cells[0] = "Gateway of last resort is";
    golr.cells[1] = "10.0.0.9 to network 10.0.0.0";
    t.rows.push_back(golr);
    const ImportResult res = import_forwarding_table(f.table(), t, &ifaces);
    REQUIRE(res.rows_added == 1);
    REQUIRE(f.table().gateway_of_last_resort() != nullptr);
    REQUIRE(f.table().gateway_of_last_resort()->is_default_network());
    // With a 0/0 route already seen the gateway row is ignored instead.
    Fixture g = export_router();
    OtTable t2 = t;
    OtRow def;
    def.cells[0] = "0.0.0.0/0";
    def.cells[1] = "Static";
    def.cells[2] = "1";
    def.cells[3] = "0";
    def.cells[4] = "10.0.0.254";
    def.cells[6] = "IF0";
    t2.rows.insert(t2.rows.begin(), def);
    const ImportResult res2 = import_forwarding_table(g.table(), t2, &ifaces);
    REQUIRE(res2.rows_added == 2);
    REQUIRE(g.table().gateway_of_last_resort() != nullptr);
    REQUIRE_FALSE(g.table().gateway_of_last_resort()->is_default_network());
}

TEST_CASE("spec 16.3/16.4/16.6: the table names and the protocol-name mapping") {
    REQUIRE(ot_table_name(Family::Ipv4, std::nullopt) == "Performance.IP Forwarding Table at End of Simulation");
    REQUIRE(ot_table_name(Family::Ipv4, 12.9) == "Performance.IP Forwarding Table at 12 seconds");
    REQUIRE(ot_table_name(Family::Ipv6, 7.0) == "Performance.IPv6 Forwarding Table at 7 seconds");
    REQUIRE(ot_flow_analysis_table_name() == "Performance.IPv4 Forwarding Table");
    REQUIRE(routeproc_from_name("RIP").value() == routeproc_id(RouteProto::Rip));
    REQUIRE(routeproc_from_name("Direct").value() == routeproc_id(RouteProto::DirectlyConnected));
    REQUIRE(routeproc_from_name("EBGP").value() == routeproc_id(RouteProto::Bgp));
    REQUIRE(routeproc_from_name("EIGRP 65000").value() == routeproc_id(RouteProto::Eigrp, 65000));
    REQUIRE_FALSE(routeproc_from_name("Nonsense").has_value());
    REQUIRE_FALSE(routeproc_from_name("").has_value());
    REQUIRE(static_cast<int>(ExportImportMode::NotUsed) == 0);
    REQUIRE(static_cast<int>(ExportImportMode::Export) == 1);
    REQUIRE(static_cast<int>(ExportImportMode::Import) == 2);
    REQUIRE(static_cast<int>(RoutingTableSource::Des) == 1);
    REQUIRE(static_cast<int>(RoutingTableSource::FlowAnalysis) == 2);
}
