// Route maps, prefix lists, access lists and the policy-routing hooks (spec section 15;
// acceptance tests 58, 60-64).
#include <catch2/catch_test_macros.hpp>

#include "netlab/rtesupport/redist_config.hpp"
#include "rtefix.hpp"

using namespace netlab::rtesupport;
using namespace netlab::rtesupport::testing;

namespace {

PolicyRoute route(std::string_view net, unsigned len, double metric = 10) {
    PolicyRoute r;
    r.prefix = p4(net, len);
    r.next_hop = h4("10.0.0.1");
    r.metric = metric;
    r.src_proto = static_cast<std::int32_t>(RouteProto::Static);
    return r;
}

PrefixList list_of(std::string name, std::string_view net, unsigned len, AclMatch action,
                   OverrideAction override_action = OverrideAction::None) {
    PrefixList l;
    l.name = std::move(name);
    PrefixListEntry e;
    e.network = a4(net);
    e.net_length = len;
    e.action = action;
    e.override_action = override_action;
    l.entries.push_back(e);
    return l;
}

RouteMapTerm term(TermAction action, std::vector<MatchInfo> match, std::vector<SetInfo> set) {
    RouteMapTerm t;
    t.action = action;
    t.match_info = std::move(match);
    t.set_info = std::move(set);
    return t;
}

MatchInfo match_prefix_list(std::string name) {
    MatchInfo m;
    m.property = MatchProperty::IpAddress;
    m.condition = MatchCondition::PrefixList;
    m.text = std::move(name);
    return m;
}

SetInfo set_metric(std::int64_t v) {
    SetInfo s;
    s.attr = SetAttr::Metric;
    s.number = v;
    return s;
}

}  // namespace

TEST_CASE("acceptance 60: a term with no match statements matches and applies its sets") {
    PolicyEngine p;
    RouteMapEntry map;
    map.label = "m";
    map.term_array.push_back(term(TermAction::Permit, {}, {set_metric(55)}));
    p.maps().add(map);
    PolicyRoute r = route("10.1.0.0", 24);
    const auto res = p.apply_to_route(p.maps().find("m"), &r, &r, false,
                                      static_cast<std::int32_t>(RouteProto::Static),
                                      static_cast<std::int32_t>(RouteProto::Static));
    REQUIRE(res.action == TermAction::Permit);
    REQUIRE(res.edited);
    REQUIRE(r.metric == 55);
    REQUIRE(PolicyEngine::action_permits(res.action));
}

TEST_CASE("acceptance 61: the first matching term decides") {
    PolicyEngine p;
    p.filters().prefix_lists["A"] = list_of("A", "10.1.0.0", 24, AclMatch::Permit);
    RouteMapEntry map;
    map.label = "m";
    map.term_array.push_back(term(TermAction::Deny, {match_prefix_list("A")}, {}));
    map.term_array.push_back(term(TermAction::Permit, {}, {}));
    p.maps().add(map);
    PolicyRoute in_a = route("10.1.0.0", 24);
    PolicyRoute not_in_a = route("10.2.0.0", 24);
    const auto deny = p.apply_to_route(p.maps().find("m"), &in_a, nullptr, false,
                                       static_cast<std::int32_t>(RouteProto::Static),
                                       static_cast<std::int32_t>(RouteProto::Static));
    REQUIRE(deny.action == TermAction::Deny);
    REQUIRE_FALSE(PolicyEngine::action_permits(deny.action));
    const auto permit = p.apply_to_route(p.maps().find("m"), &not_in_a, nullptr, false,
                                         static_cast<std::int32_t>(RouteProto::Static),
                                         static_cast<std::int32_t>(RouteProto::Static));
    REQUIRE(permit.action == TermAction::Permit);
    // A denied term's set clauses are not applied.
    RouteMapEntry deny_with_set;
    deny_with_set.label = "d";
    deny_with_set.term_array.push_back(term(TermAction::Deny, {match_prefix_list("A")}, {set_metric(9)}));
    p.maps().add(deny_with_set);
    PolicyRoute again = route("10.1.0.0", 24, 10);
    const auto res = p.apply_to_route(p.maps().find("d"), &again, &again, false,
                                      static_cast<std::int32_t>(RouteProto::Static),
                                      static_cast<std::int32_t>(RouteProto::Static));
    REQUIRE(res.action == TermAction::Deny);
    REQUIRE(again.metric == 10);
}

TEST_CASE("acceptance 62: next term applies its sets and continues; next map recurses") {
    PolicyEngine p;
    p.filters().prefix_lists["A"] = list_of("A", "10.1.0.0", 24, AclMatch::Permit);
    SECTION("next term") {
        RouteMapEntry map;
        map.label = "m";
        map.term_array.push_back(term(TermAction::NextTerm, {}, {set_metric(1)}));
        map.term_array.push_back(term(TermAction::Permit, {}, {set_metric(2)}));
        p.maps().add(map);
        PolicyRoute r = route("10.1.0.0", 24);
        const auto res = p.apply_to_route(p.maps().find("m"), &r, &r, false,
                                          static_cast<std::int32_t>(RouteProto::Static),
                                          static_cast<std::int32_t>(RouteProto::Static));
        REQUIRE(res.action == TermAction::Permit);
        REQUIRE(r.metric == 2);
    }
    SECTION("next map") {
        RouteMapEntry first;
        first.label = "m";
        first.next_label = "n";
        first.term_array.push_back(term(TermAction::NextMap, {}, {set_metric(3)}));
        p.maps().add(first);
        RouteMapEntry second;
        second.label = "n";
        second.term_array.push_back(term(TermAction::Deny, {}, {}));
        p.maps().add(second);
        PolicyRoute r = route("10.1.0.0", 24);
        const auto res = p.apply_to_route(p.maps().find("m"), &r, &r, false,
                                          static_cast<std::int32_t>(RouteProto::Static),
                                          static_cast<std::int32_t>(RouteProto::Static));
        REQUIRE(res.action == TermAction::Deny);
        REQUIRE(r.metric == 3);  // the first map's set clause was applied on the way through
    }
    SECTION("a map naming a missing map passes the route") {
        RouteMapEntry first;
        first.label = "m";
        first.next_label = "absent";
        first.term_array.push_back(term(TermAction::NextMap, {}, {}));
        p.maps().add(first);
        PolicyRoute r = route("10.1.0.0", 24);
        const auto res = p.apply_to_route(p.maps().find("m"), &r, nullptr, false,
                                          static_cast<std::int32_t>(RouteProto::Static),
                                          static_cast<std::int32_t>(RouteProto::Static));
        REQUIRE(res.action == TermAction::Permit);
    }
    SECTION("an unknown map passes everything") {
        PolicyRoute r = route("10.1.0.0", 24);
        REQUIRE(p.route_permitted(nullptr, &r, nullptr, false, 7, 7));
    }
}

TEST_CASE("acceptance 63: a prefix-list override replaces the term's action") {
    PolicyEngine p;
    p.filters().prefix_lists["A"] = list_of("A", "10.1.0.0", 24, AclMatch::Permit, OverrideAction::Deny);
    RouteMapEntry map;
    map.label = "m";
    map.term_array.push_back(term(TermAction::Permit, {match_prefix_list("A")}, {}));
    p.maps().add(map);
    PolicyRoute r = route("10.1.0.0", 24);
    const auto res = p.apply_to_route(p.maps().find("m"), &r, nullptr, false,
                                      static_cast<std::int32_t>(RouteProto::Static),
                                      static_cast<std::int32_t>(RouteProto::Static));
    REQUIRE(res.action == TermAction::Deny);
}

TEST_CASE("acceptance 64: policy routing returns the three lookup modes") {
    PolicyEngine p;
    StandardAcl acl;
    acl.name = "src";
    acl.entries.push_back(StandardAclEntry{AclMatch::Permit, a4("10.0.0.0"), a4("0.0.0.255")});
    p.filters().standard_acls["src"] = acl;
    MatchInfo m;
    m.property = MatchProperty::SourceIpAddress;
    m.condition = MatchCondition::Equals;
    m.text = "src";
    PolicyPacket pk;
    pk.src = a4("10.0.0.7");
    pk.dest = a4("203.0.113.9");

    SECTION("a set output interface bypasses the lookup") {
        SetInfo s;
        s.attr = SetAttr::Interface;
        s.number = 2;
        RouteMapEntry map;
        map.label = "pr";
        map.term_array.push_back(term(TermAction::Permit, {m}, {s}));
        p.maps().add(map);
        const auto res = p.apply_to_packet("pr", pk);
        REQUIRE(res.matched);
        REQUIRE(res.mode == LookupMode::Bypass);
        REQUIRE(static_cast<int>(res.mode) == 1);
        REQUIRE(res.out_iface.value() == 2);
    }
    SECTION("a set default interface asks for a lookup without defaults") {
        SetInfo s;
        s.attr = SetAttr::DefaultInterface;
        s.number = 3;
        RouteMapEntry map;
        map.label = "pr";
        map.term_array.push_back(term(TermAction::Permit, {m}, {s}));
        p.maps().add(map);
        const auto res = p.apply_to_packet("pr", pk);
        REQUIRE(res.mode == LookupMode::WithoutDefaults);
        REQUIRE(static_cast<int>(res.mode) == 2);
        REQUIRE(res.out_iface.value() == 3);
    }
    SECTION("no such set leaves the normal lookup") {
        RouteMapEntry map;
        map.label = "pr";
        map.term_array.push_back(term(TermAction::Permit, {m}, {}));
        p.maps().add(map);
        const auto res = p.apply_to_packet("pr", pk);
        REQUIRE(res.matched);
        REQUIRE(res.mode == LookupMode::Normal);
        REQUIRE(static_cast<int>(res.mode) == 0);
    }
    SECTION("an unconfigured map leaves the normal lookup") {
        const auto res = p.apply_to_packet("absent", pk);
        REQUIRE_FALSE(res.matched);
        REQUIRE(res.mode == LookupMode::Normal);
    }
    SECTION("a deny term stops the packet") {
        RouteMapEntry map;
        map.label = "pr";
        map.term_array.push_back(term(TermAction::Deny, {m}, {}));
        p.maps().add(map);
        const auto res = p.apply_to_packet("pr", pk);
        REQUIRE(res.matched);
        REQUIRE_FALSE(res.permitted);
    }
}

TEST_CASE("acceptance 58: an invalid metric needs a route map with a set metric statement") {
    Fixture f;
    PolicyEngine p;
    RedistConfig cfg;
    cfg.enabled = true;
    RedistPairConfig pair;
    pair.metric = static_cast<double>(static_cast<std::int32_t>(RteMetricCode::Invalid));
    cfg.rows[RouteProto::Ospf] = {pair};
    SECTION("without a route map the pair is not installed") {
        REQUIRE(configure_redistribution(f.table(), p, routeproc_id(RouteProto::Rip), cfg) == 0);
        REQUIRE(f.table().redist_matrix().size() == 0);
    }
    SECTION("with a route map that has no set metric it is still not installed") {
        RouteMapEntry map;
        map.label = "rm";
        map.term_array.push_back(term(TermAction::Permit, {}, {}));
        p.maps().add(map);
        cfg.rows[RouteProto::Ospf].front().route_map = "rm";
        REQUIRE(configure_redistribution(f.table(), p, routeproc_id(RouteProto::Rip), cfg) == 0);
    }
    SECTION("with a set metric statement it is installed") {
        RouteMapEntry map;
        map.label = "rm";
        map.term_array.push_back(term(TermAction::Permit, {}, {set_metric(12)}));
        p.maps().add(map);
        REQUIRE(route_map_sets_metric(p, "rm"));
        cfg.rows[RouteProto::Ospf].front().route_map = "rm";
        REQUIRE(configure_redistribution(f.table(), p, routeproc_id(RouteProto::Rip), cfg) == 1);
        REQUIRE(f.table().redist_route_map(routeproc_id(RouteProto::Rip), routeproc_id(RouteProto::Ospf),
                                           Family::Ipv4) != nullptr);
    }
}

TEST_CASE("spec 14.2: the five configuration rules") {
    Fixture f;
    PolicyEngine p;
    SECTION("rule 1: a single-process protocol skips its own row") {
        RedistConfig cfg;
        cfg.enabled = true;
        cfg.single_process = true;
        RedistPairConfig pair;
        pair.metric = 5;
        cfg.rows[RouteProto::Rip] = {pair};
        REQUIRE(configure_redistribution(f.table(), p, routeproc_id(RouteProto::Rip), cfg) == 0);
    }
    SECTION("rule 2: no metric anywhere falls back to the vendor table, which may say off") {
        RedistConfig cfg;
        cfg.enabled = true;
        RedistPairConfig pair;  // metric = Use Default Metric, and no default metric configured
        cfg.rows[RouteProto::Ospf] = {pair};
        REQUIRE(configure_redistribution(f.table(), p, routeproc_id(RouteProto::Rip), cfg) == 0);
        // With a default metric configured the pair is installed with it.
        cfg.default_metric = 3;
        REQUIRE(configure_redistribution(f.table(), p, routeproc_id(RouteProto::Rip), cfg) == 1);
        REQUIRE(f.table().redist_metric(routeproc_id(RouteProto::Rip), routeproc_id(RouteProto::Ospf),
                                        Family::Ipv4) == 3);
    }
    SECTION("rule 4: several source rows are only honoured for OSPF and EIGRP") {
        RedistConfig cfg;
        cfg.enabled = true;
        RedistPairConfig a;
        a.metric = 1;
        a.process_tag = 1;
        a.as_number = 1;
        RedistPairConfig b = a;
        b.process_tag = 2;
        b.as_number = 2;
        cfg.rows[RouteProto::Ospf] = {a, b};
        cfg.rows[RouteProto::Isis] = {a, b};
        REQUIRE(configure_redistribution(f.table(), p, routeproc_id(RouteProto::Rip), cfg) == 3);
        REQUIRE(f.table()
                    .redist_metric(routeproc_id(RouteProto::Rip), routeproc_id(RouteProto::Ospf, 1), Family::Ipv4)
                    .has_value());
        REQUIRE(f.table()
                    .redist_metric(routeproc_id(RouteProto::Rip), routeproc_id(RouteProto::Ospf, 2), Family::Ipv4)
                    .has_value());
        REQUIRE(f.table().redist_matrix().row(routeproc_id(RouteProto::Isis))->targets.size() == 1);
    }
    SECTION("rule 5: Directly Connected is a source protocol like any other") {
        RedistConfig cfg;
        cfg.enabled = true;
        RedistPairConfig pair;
        pair.metric = 1;
        cfg.rows[RouteProto::DirectlyConnected] = {pair};
        REQUIRE(configure_redistribution(f.table(), p, routeproc_id(RouteProto::Ospf), cfg) == 1);
        REQUIRE(f.table().process_redistributes_direct(routeproc_id(RouteProto::Ospf), Family::Ipv4));
    }
    SECTION("a disabled Redistribution tree installs nothing") {
        RedistConfig cfg;
        RedistPairConfig pair;
        pair.metric = 1;
        cfg.rows[RouteProto::Ospf] = {pair};
        REQUIRE(configure_redistribution(f.table(), p, routeproc_id(RouteProto::Rip), cfg) == 0);
    }
    SECTION("a disabled row installs nothing") {
        RedistConfig cfg;
        cfg.enabled = true;
        RedistPairConfig pair;
        pair.enabled = false;
        pair.metric = 1;
        cfg.rows[RouteProto::Ospf] = {pair};
        REQUIRE(configure_redistribution(f.table(), p, routeproc_id(RouteProto::Rip), cfg) == 0);
    }
    SECTION("the BGP sub-selector travels into the matrix entry") {
        RedistConfig cfg;
        cfg.enabled = true;
        RedistPairConfig pair;
        pair.metric = 1;
        pair.bgp_redist_type = kBgpEbgpOnly;
        cfg.rows[RouteProto::Bgp] = {pair};
        REQUIRE(configure_redistribution(f.table(), p, routeproc_id(RouteProto::Ospf), cfg) == 1);
        const RedistMatrixRow* row = f.table().redist_matrix().row(routeproc_id(RouteProto::Bgp));
        REQUIRE(row != nullptr);
        REQUIRE(row->targets.front().bgp_redist_type == kBgpEbgpOnly);
    }
}

TEST_CASE("spec 15.6: prefix lists, standard and extended ACLs") {
    SECTION("the ge/le window") {
        PrefixList l;
        l.name = "A";
        PrefixListEntry e;
        e.network = a4("10.0.0.0");
        e.net_length = 8;
        e.action = AclMatch::Permit;
        e.ge = 16;
        e.le = 24;
        l.entries.push_back(e);
        REQUIRE(l.match(p4("10.1.0.0", 16)) == AclMatch::Permit);
        REQUIRE(l.match(p4("10.1.1.0", 24)) == AclMatch::Permit);
        REQUIRE(l.match(p4("10.0.0.0", 8)) == AclMatch::NoMatch);
        REQUIRE(l.match(p4("10.1.1.1", 32)) == AclMatch::NoMatch);
        REQUIRE(l.match(p4("192.168.0.0", 16)) == AclMatch::NoMatch);
    }
    SECTION("an entry without ge/le matches exactly that length") {
        PrefixList l = list_of("A", "10.1.0.0", 24, AclMatch::Permit);
        REQUIRE(l.match(p4("10.1.0.0", 24)) == AclMatch::Permit);
        REQUIRE(l.match(p4("10.1.0.0", 25)) == AclMatch::NoMatch);
    }
    SECTION("a standard ACL matches with a wildcard") {
        StandardAcl acl;
        acl.name = "s";
        acl.entries.push_back(StandardAclEntry{AclMatch::Deny, a4("10.0.0.0"), a4("0.0.0.255")});
        acl.entries.push_back(StandardAclEntry{AclMatch::Permit, a4("0.0.0.0"), a4("255.255.255.255")});
        REQUIRE(acl.match(a4("10.0.0.5")) == AclMatch::Deny);
        REQUIRE(acl.match(a4("10.0.1.5")) == AclMatch::Permit);
    }
    SECTION("an extended ACL matches protocol, addresses and ports") {
        ExtendedAcl acl;
        acl.name = "e";
        ExtendedAclEntry e;
        e.action = AclMatch::Permit;
        e.protocol = 6;
        e.src = a4("10.0.0.0");
        e.src_wildcard = a4("0.0.0.255");
        e.dest = a4("0.0.0.0");
        e.dest_wildcard = a4("255.255.255.255");
        e.dest_port.opcode = PortOpcode::Equal;
        e.dest_port.low = 80;
        acl.entries.push_back(e);
        PolicyPacket pk;
        pk.src = a4("10.0.0.9");
        pk.dest = a4("203.0.113.1");
        pk.protocol = 6;
        pk.dest_port = 80;
        REQUIRE(acl.match(pk) == AclMatch::Permit);
        pk.dest_port = 81;
        REQUIRE(acl.match(pk) == AclMatch::NoMatch);
        pk.dest_port = 80;
        pk.protocol = 17;
        REQUIRE(acl.match(pk) == AclMatch::NoMatch);
    }
    SECTION("the port opcodes") {
        PortSpec s;
        s.opcode = PortOpcode::GreaterThan;
        s.low = 1023;
        REQUIRE(s.matches(1024));
        REQUIRE_FALSE(s.matches(1023));
        s.opcode = PortOpcode::LessThan;
        REQUIRE(s.matches(1022));
        s.opcode = PortOpcode::NotEqual;
        s.low = 80;
        REQUIRE(s.matches(81));
        REQUIRE_FALSE(s.matches(80));
        s.opcode = PortOpcode::None;
        REQUIRE(s.matches(1));
    }
    SECTION("AS-path and community lists") {
        AsPathList ap;
        ap.name = "ap";
        ap.terms.push_back({65001, 65002});
        REQUIRE(ap.match({65000, 65001, 65002, 65003}) == AclMatch::Permit);
        REQUIRE(ap.match({65001, 65003}) == AclMatch::Deny);
        CommunityList cl;
        cl.name = "cl";
        cl.groups.push_back({100, 200});
        REQUIRE(cl.match({100, 200, 300}) == AclMatch::Permit);
        REQUIRE(cl.match({100}) == AclMatch::Deny);
    }
}

TEST_CASE("spec 15.8: configuration errors in a match statement are reported") {
    PolicyEngine p;
    std::vector<PolicyEngine::ConfigError> seen;
    p.set_config_error_sink([&seen](PolicyEngine::ConfigError e, std::string_view) { seen.push_back(e); });
    MatchInfo bad;
    bad.property = MatchProperty::None;
    REQUIRE_FALSE(p.validate(bad));
    MatchInfo wrong_combination;
    wrong_combination.property = MatchProperty::Metric;
    wrong_combination.condition = MatchCondition::PrefixList;
    wrong_combination.text = "A";
    REQUIRE_FALSE(p.validate(wrong_combination));
    MatchInfo missing_filter;
    missing_filter.property = MatchProperty::IpAddress;
    missing_filter.condition = MatchCondition::PrefixList;
    missing_filter.text = "absent";
    REQUIRE_FALSE(p.validate(missing_filter));
    p.filters().prefix_lists["A"] = list_of("A", "10.1.0.0", 24, AclMatch::Permit);
    MatchInfo good;
    good.property = MatchProperty::IpAddress;
    good.condition = MatchCondition::PrefixList;
    good.text = "A";
    REQUIRE(p.validate(good));
    REQUIRE(seen.size() == 3);
    REQUIRE(seen[0] == PolicyEngine::ConfigError::InvalidMatchProperty);
    REQUIRE(seen[1] == PolicyEngine::ConfigError::InvalidCombination);
    REQUIRE(seen[2] == PolicyEngine::ConfigError::InvalidFilterName);
}

TEST_CASE("spec 15.2-15.4: the action, match and set enumerations carry the model's numbers") {
    REQUIRE(static_cast<int>(TermAction::NoAction) == -1);
    REQUIRE(static_cast<int>(TermAction::Permit) == 0);
    REQUIRE(static_cast<int>(TermAction::Deny) == 1);
    REQUIRE(static_cast<int>(TermAction::NextTerm) == 2);
    REQUIRE(static_cast<int>(TermAction::NextMap) == 3);
    REQUIRE(static_cast<int>(TermAction::Accept) == 5);
    REQUIRE(static_cast<int>(TermAction::Discard) == 6);
    REQUIRE(static_cast<int>(TermAction::Reject) == 7);
    REQUIRE(static_cast<int>(MatchProperty::IpAddress) == 1);
    REQUIRE(static_cast<int>(MatchProperty::RedistSourceProtocol) == 9);
    REQUIRE(static_cast<int>(MatchProperty::Metric) == 11);
    REQUIRE(static_cast<int>(MatchProperty::NotApplicable) == 16);
    REQUIRE(static_cast<int>(MatchProperty::Interface) == 22);
    REQUIRE(static_cast<int>(MatchProperty::DestinationMac) == 30);
    REQUIRE(static_cast<int>(MatchProperty::SourceMac) == 41);
    REQUIRE(static_cast<int>(MatchCondition::PrefixList) == 9);
    REQUIRE(static_cast<int>(MatchCondition::PrefixOrAccessList) == 13);
    REQUIRE(static_cast<int>(SetAttr::Metric) == 3);
    REQUIRE(static_cast<int>(SetAttr::CompositeMetric) == 18);
    REQUIRE(static_cast<int>(SetAttr::DefaultNextHop) == 19);
    REQUIRE(static_cast<int>(SetAttr::Dscp) == 21);
    REQUIRE(static_cast<int>(SetAttr::Log) == 37);
    REQUIRE(static_cast<int>(AclType::PrefixList) == 3);
    REQUIRE(static_cast<int>(AclType::StandardAcl) == 7);
    REQUIRE(static_cast<int>(AclType::FirewallFilter) == 8);
    REQUIRE(static_cast<int>(AclMatch::Deny) == 0);
    REQUIRE(static_cast<int>(AclMatch::Permit) == 1);
    REQUIRE(static_cast<int>(AclMatch::NoMatch) == 2);
    REQUIRE(static_cast<int>(PolicyType::RouteMap) == 0);
    REQUIRE(static_cast<int>(PolicyType::Rpl) == 2);
}

TEST_CASE("spec 15.8: the routing core registers the connected and static callbacks") {
    PolicyEngine p;
    REQUIRE(p.has_protocol(static_cast<std::int32_t>(RouteProto::DirectlyConnected)));
    REQUIRE(p.has_protocol(static_cast<std::int32_t>(RouteProto::Static)));
    REQUIRE_FALSE(p.has_protocol(static_cast<std::int32_t>(RouteProto::Ospf)));
    // A protocol's own callbacks override the generic ones, and matching uses the SOURCE
    // protocol's while altering uses the TARGET's.
    int matched = 0;
    int altered = 0;
    p.register_protocol(static_cast<std::int32_t>(RouteProto::Rip),
                        [&matched](const void*, const MatchInfo&, const FilterTables&) -> std::optional<bool> {
                            ++matched;
                            return true;
                        },
                        [&altered](void*, const SetInfo&) {
                            ++altered;
                            return true;
                        });
    p.register_protocol(static_cast<std::int32_t>(RouteProto::Ospf),
                        [](const void*, const MatchInfo&, const FilterTables&) -> std::optional<bool> {
                            return false;
                        },
                        [&altered](void*, const SetInfo&) {
                            altered += 10;
                            return true;
                        });
    MatchInfo m;
    m.property = MatchProperty::Metric;
    RouteMapEntry map;
    map.label = "m";
    map.term_array.push_back(term(TermAction::Permit, {m}, {set_metric(1)}));
    p.maps().add(map);
    PolicyRoute orig = route("10.1.0.0", 24);
    PolicyRoute neu = orig;
    const auto res = p.apply_to_route(p.maps().find("m"), &orig, &neu, true,
                                      static_cast<std::int32_t>(RouteProto::Rip),
                                      static_cast<std::int32_t>(RouteProto::Ospf));
    REQUIRE(res.action == TermAction::Permit);
    REQUIRE(matched == 1);
    REQUIRE(altered == 10);
}
