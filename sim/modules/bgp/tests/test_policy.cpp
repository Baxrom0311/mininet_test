// spec-bgp.md section 13 and acceptance tests 51-56: policy.
#include <catch2/catch_test_macros.hpp>

#include "bgpfix.hpp"
#include "netlab/bgp/policy.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;
namespace rs = netlab::rtesupport;

namespace {

// A policy world: the shared engine with BGP's callbacks plus BGP's own list tables.
struct PolicyFixture {
    rs::PolicyEngine engine;
    PathLists path_lists;
    CommunityLists community_lists;
    Deviations dev{};

    PolicyContext ctx() {
        PolicyContext c;
        c.engine = &engine;
        c.path_lists = &path_lists;
        c.community_lists = &community_lists;
        c.dev = dev;
        return c;
    }
    void bind() { register_policy_callbacks(engine, ctx()); }

    // A prefix list that permits or denies exactly one prefix and has no other entry.
    void add_prefix_list(const std::string& name, std::string_view prefix, unsigned len, bool permit) {
        rs::PrefixList l;
        l.name = name;
        // The override field defaults to 0, which is OverrideAction::Permit, so it has to be
        // spelled out: OverrideAction::None is -1.
        l.entries.push_back(rs::PrefixListEntry{a4(prefix), len,
                                                permit ? rs::AclMatch::Permit : rs::AclMatch::Deny,
                                                {}, {}, rs::OverrideAction::None});
        engine.filters().prefix_lists[name] = std::move(l);
    }
    // A route map with one term that matches everything and permits or denies.
    void add_route_map(const std::string& label, bool permit, std::vector<rs::SetInfo> sets = {}) {
        rs::RouteMapEntry e;
        e.label = label;
        rs::RouteMapTerm t;
        t.term_name = "1";
        t.match_info.push_back(rs::MatchInfo{rs::MatchProperty::None, rs::MatchCondition::Equals, 0, "", {}, {}});
        t.set_info = std::move(sets);
        t.action = permit ? rs::TermAction::Permit : rs::TermAction::Deny;
        e.term_array.push_back(std::move(t));
        engine.maps().add(std::move(e));
    }
    void add_path_list(const std::string& name, AsNumber as, PathMatchCondition cond, bool permit) {
        PathList l;
        l.name = name;
        l.terms.push_back(PathTerm{permit ? RtmapAction::Permit : RtmapAction::Deny, cond, as});
        path_lists.lists[name] = std::move(l);
    }
};

}  // namespace

TEST_CASE("20.8 test 53 the well-known communities, and only on export") {
    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    a.community_set = {kNoAdvertise};
    for (ConnType t : {ConnType::Ibgp, ConnType::Ebgp, ConnType::ConfedEbgp}) {
        CHECK(well_known_community_suppresses(a, t));
    }
    // Inbound the caller passes conn_type None, so the block is skipped entirely.
    CHECK_FALSE(well_known_community_suppresses(a, ConnType::None));

    a.community_set = {kNoExport};
    CHECK(well_known_community_suppresses(a, ConnType::Ebgp));
    CHECK_FALSE(well_known_community_suppresses(a, ConnType::Ibgp));
    CHECK_FALSE(well_known_community_suppresses(a, ConnType::ConfedEbgp));

    a.community_set = {kNoExportSubconfed};
    CHECK(well_known_community_suppresses(a, ConnType::Ebgp));
    CHECK(well_known_community_suppresses(a, ConnType::ConfedEbgp));
    CHECK_FALSE(well_known_community_suppresses(a, ConnType::Ibgp));

    // BGPC_COMMUNITY_INTERNET (0) is never tested.
    a.community_set = {std_community(static_cast<std::uint32_t>(BGPC_COMMUNITY_INTERNET))};
    CHECK_FALSE(well_known_community_suppresses(a, ConnType::Ebgp));
}

TEST_CASE("13.3 a well-known-community rejection leaves the caller's own entry in place") {
    PolicyFixture f;
    f.bind();
    auto e = entry({.prefix = "10.0.0.0/24"});
    e->attrs().community_set = {kNoAdvertise};
    RteEntryPtr held = e;
    const RteEntry* before = e.get();
    bool edited = true;
    CHECK_FALSE(rte_filter_policy_apply(e, FilterSpec{}, /*rte_received=*/false, &edited, ConnType::Ebgp, f.ctx()));
    // The block returns before the copy exists, so the pointer still names the original.
    CHECK(e.get() == before);
    CHECK_FALSE(edited);
}

TEST_CASE("13.3 after the copy exists it replaces the caller's route on every exit") {
    PolicyFixture f;
    f.add_prefix_list("deny24", "10.0.0.0", 24, /*permit=*/false);
    f.bind();
    auto e = entry({.prefix = "10.0.0.0/24"});
    const RteEntry* before = e.get();
    FilterSpec spec;
    spec.pre_filter = "deny24";
    CHECK_FALSE(rte_filter_policy_apply(e, spec, /*rte_received=*/false, nullptr, ConnType::Ebgp, f.ctx()));
    CHECK(e.get() != before);  // the copy replaced it even though the filter rejected it

    // And on acceptance too.
    f.add_prefix_list("permit24", "10.0.0.0", 24, /*permit=*/true);
    auto g = entry({.prefix = "10.0.0.0/24"});
    const RteEntry* gbefore = g.get();
    spec.pre_filter = "permit24";
    CHECK(rte_filter_policy_apply(g, spec, false, nullptr, ConnType::Ebgp, f.ctx()));
    CHECK(g.get() != gbefore);
}

TEST_CASE("20.8 test 51 inbound, the route map outranks the prefix list") {
    PolicyFixture f;
    f.add_route_map("permit_all", /*permit=*/true);
    f.add_prefix_list("deny24", "10.0.0.0", 24, /*permit=*/false);
    f.bind();
    FilterSpec spec;
    spec.route_map = "permit_all";
    spec.pre_filter = "deny24";
    auto e = entry({.prefix = "10.0.0.0/24"});
    // The chain is `else if`, so the prefix list is never consulted.
    CHECK(rte_filter_policy_apply(e, spec, /*rte_received=*/true, nullptr, ConnType::None, f.ctx()));
}

TEST_CASE("20.8 test 52 outbound, the prefix list comes first") {
    PolicyFixture f;
    f.add_route_map("permit_all", /*permit=*/true);
    f.add_prefix_list("deny24", "10.0.0.0", 24, /*permit=*/false);
    f.bind();
    FilterSpec spec;
    spec.route_map = "permit_all";
    spec.pre_filter = "deny24";
    auto e = entry({.prefix = "10.0.0.0/24"});
    CHECK_FALSE(rte_filter_policy_apply(e, spec, /*rte_received=*/false, nullptr, ConnType::Ebgp, f.ctx()));
}

TEST_CASE("13.2 the AS-path filter sits between the two in both directions") {
    PolicyFixture f;
    f.add_route_map("permit_all", true);
    f.add_prefix_list("deny24", "10.0.0.0", 24, false);
    f.add_path_list("deny65002", 65002, PathMatchCondition::Contains, /*permit=*/false);
    f.bind();
    auto e = entry({.prefix = "10.0.0.0/24", .attrs = attrs_with_path({65002})});
    // Inbound with no route map configured: the AS-path filter runs, the prefix list does not.
    FilterSpec in;
    in.path_filter = "deny65002";
    in.pre_filter = "deny24";
    auto a = rte_entry_copy(*e);
    CHECK_FALSE(rte_filter_policy_apply(a, in, true, nullptr, ConnType::None, f.ctx()));
    // Outbound with no prefix list configured: the AS-path filter runs, the route map does not.
    FilterSpec out;
    out.path_filter = "deny65002";
    out.route_map = "permit_all";
    auto b = rte_entry_copy(*e);
    CHECK_FALSE(rte_filter_policy_apply(b, out, false, nullptr, ConnType::Ebgp, f.ctx()));
    // Nothing configured at all: accepted.
    auto c = rte_entry_copy(*e);
    CHECK(rte_filter_policy_apply(c, FilterSpec{}, false, nullptr, ConnType::Ebgp, f.ctx()));
}

TEST_CASE("13.5 an AS-path list with no matching term denies") {
    PolicyFixture f;
    f.add_path_list("only65003", 65003, PathMatchCondition::Contains, true);
    f.bind();
    FilterSpec spec;
    spec.path_filter = "only65003";
    auto hit = entry({.prefix = "10.0.0.0/24", .attrs = attrs_with_path({65003})});
    CHECK(rte_filter_policy_apply(hit, spec, true, nullptr, ConnType::None, f.ctx()));
    auto miss = entry({.prefix = "10.0.0.0/24", .attrs = attrs_with_path({65002})});
    CHECK_FALSE(rte_filter_policy_apply(miss, spec, true, nullptr, ConnType::None, f.ctx()));
    // An unknown list name denies too.
    FilterSpec unknown;
    unknown.path_filter = "nope";
    auto u = entry({.prefix = "10.0.0.0/24", .attrs = attrs_with_path({65003})});
    CHECK_FALSE(rte_filter_policy_apply(u, unknown, true, nullptr, ConnType::None, f.ctx()));
}

TEST_CASE("20.8 test 55 match on the original, set on the copy") {
    PolicyFixture f;
    // One map, two terms: the first matches MED 50 and sets MED 10, the second matches MED 10.
    rs::RouteMapEntry m;
    m.label = "med";
    rs::RouteMapTerm t1;
    t1.term_name = "10";
    t1.match_info.push_back(rs::MatchInfo{rs::MatchProperty::Metric, rs::MatchCondition::Equals, 50, "", {}, {}});
    t1.set_info.push_back(rs::SetInfo{rs::SetAttr::Med, rs::SetOper::SetAs, 10, "", {}, {}});
    t1.action = rs::TermAction::NextTerm;
    m.term_array.push_back(std::move(t1));
    rs::RouteMapTerm t2;
    t2.term_name = "20";
    t2.match_info.push_back(rs::MatchInfo{rs::MatchProperty::Metric, rs::MatchCondition::Equals, 10, "", {}, {}});
    t2.set_info.push_back(rs::SetInfo{rs::SetAttr::LocalPreference, rs::SetOper::SetAs, 999, "", {}, {}});
    t2.action = rs::TermAction::Permit;
    m.term_array.push_back(std::move(t2));
    f.engine.maps().add(std::move(m));
    f.bind();

    auto e = entry({.prefix = "10.0.0.0/24"});
    e->attrs().multi_exit_disc = 50;
    FilterSpec spec;
    spec.route_map = "med";
    bool edited = false;
    (void)rte_filter_policy_apply(e, spec, true, &edited, ConnType::None, f.ctx());
    CHECK(edited);
    CHECK(e->attrs().multi_exit_disc == 10);
    // The second term read the unmodified route, which still had MED 50, so it did not match and
    // LOCAL_PREF was left alone.
    CHECK(e->attrs().local_pref == 100);
}

TEST_CASE("13.6.2 the set callback: every supported attribute and the refused ones") {
    auto e = entry({.prefix = "10.0.0.0/24"});
    const auto set = [&e](rs::SetAttr attr, rs::SetOper oper, std::int64_t n,
                          std::vector<std::int64_t> numbers = {}, netaddr::Ipv4Address addr = {}) {
        return rte_entry_alter(*e, rs::SetInfo{attr, oper, n, "", addr, std::move(numbers)});
    };
    CHECK(set(rs::SetAttr::LocalPreference, rs::SetOper::SetAs, 300));
    CHECK(e->attrs().local_pref == 300);
    CHECK(set(rs::SetAttr::LocalPreference, rs::SetOper::AddTo, 20));
    CHECK(e->attrs().local_pref == 320);
    CHECK(set(rs::SetAttr::LocalPreference, rs::SetOper::SubtractFrom, 20));
    CHECK(e->attrs().local_pref == 300);
    CHECK(set(rs::SetAttr::Med, rs::SetOper::SetAs, 7));
    CHECK(e->attrs().multi_exit_disc == 7);
    CHECK(set(rs::SetAttr::Metric, rs::SetOper::AddTo, 3));
    CHECK(e->attrs().multi_exit_disc == 10);
    CHECK(set(rs::SetAttr::Weight, rs::SetOper::SetAs, 500));
    CHECK(e->weight == 500);
    CHECK(set(rs::SetAttr::Community, rs::SetOper::SetAs, 0, {static_cast<std::int64_t>(std_community(11))}));
    CHECK(e->attrs().community_set.size() == 1);
    CHECK(set(rs::SetAttr::NextHop, rs::SetOper::SubtractFrom, 0, {}, a4("10.9.9.9")));
    CHECK(e->attrs().next_hop == nh("10.9.9.9"));  // the operation is ignored: set only
    CHECK(set(rs::SetAttr::AsPath, rs::SetOper::Prepend, 0, {65010, 65011}));
    CHECK(e->attrs().as_path_list.front().segment_value_array == std::vector<AsNumber>{65011, 65010});
    CHECK(set(rs::SetAttr::Origin, rs::SetOper::SetAs, 2));
    CHECK(e->attrs().origin == PathOrigin::Incomplete);
    CHECK_FALSE(set(rs::SetAttr::Origin, rs::SetOper::SetAs, 9));
    // `DegreeOfPref` is listed in the BGP-local enum and deliberately not implemented, and
    // everything else is refused too.
    CHECK_FALSE(set(rs::SetAttr::RouteTag, rs::SetOper::SetAs, 1));
    CHECK_FALSE(set(rs::SetAttr::LocalPreference, rs::SetOper::Prepend, 1));
    CHECK(e->degree_of_preference == BGPC_DEFAULT_DEGREE_OF_PREF);
}

TEST_CASE("13.6.1 the match callback: MED is an equality test, and the unsupported ones do not match") {
    PolicyFixture f;
    f.bind();
    auto e = entry({.prefix = "10.0.0.0/24", .attrs = attrs_with_path({65002, 65003})});
    e->attrs().multi_exit_disc = 50;
    e->attrs().next_hop = nh("10.0.0.1");
    const auto m = [&](rs::MatchProperty prop, rs::MatchCondition cond, std::int64_t n,
                       netaddr::Ipv4Address addr = {}, std::vector<std::int64_t> numbers = {}) {
        return rte_entry_match(*e, rs::MatchInfo{prop, cond, n, "", std::move(numbers), addr},
                               f.engine.filters(), f.ctx());
    };
    CHECK(m(rs::MatchProperty::None, rs::MatchCondition::Equals, 0) == std::optional<bool>{true});
    CHECK(m(rs::MatchProperty::Metric, rs::MatchCondition::Equals, 50) == std::optional<bool>{true});
    CHECK(m(rs::MatchProperty::Metric, rs::MatchCondition::Equals, 40) == std::optional<bool>{false});
    // There is no greater/less comparison: a LessThan condition still compares for equality.
    CHECK(m(rs::MatchProperty::Metric, rs::MatchCondition::LessThan, 50) == std::optional<bool>{true});
    CHECK(m(rs::MatchProperty::NextHop, rs::MatchCondition::Equals, 0, a4("10.0.0.1")) ==
          std::optional<bool>{true});
    CHECK(m(rs::MatchProperty::AsPath, rs::MatchCondition::StartsWith, 65002) == std::optional<bool>{true});
    CHECK(m(rs::MatchProperty::AsPath, rs::MatchCondition::EndsWith, 65003) == std::optional<bool>{true});
    CHECK(m(rs::MatchProperty::AsPath, rs::MatchCondition::Contains, 65003) == std::optional<bool>{true});
    CHECK(m(rs::MatchProperty::IpAddress, rs::MatchCondition::Equals, 0, a4("10.0.0.0")) ==
          std::optional<bool>{true});
    CHECK(m(rs::MatchProperty::IpAddress, rs::MatchCondition::Equals, 0, a4("10.1.0.0")) ==
          std::optional<bool>{false});
    CHECK(m(rs::MatchProperty::RedistSourceProtocol, rs::MatchCondition::Equals, 0, {},
            {static_cast<std::int64_t>(rs::RouteProto::Bgp)}) == std::optional<bool>{true});
    CHECK(m(rs::MatchProperty::RedistSourceProtocol, rs::MatchCondition::Equals, 0, {},
            {static_cast<std::int64_t>(rs::RouteProto::Ospf)}) == std::optional<bool>{false});
    // A property BGP does not implement answers nullopt, which is the reference's "write the
    // invalid-match log and do not match".
    CHECK(m(rs::MatchProperty::Interface, rs::MatchCondition::Equals, 0) == std::nullopt);
    CHECK(m(rs::MatchProperty::AsPath, rs::MatchCondition::IsOneOf, 1) == std::nullopt);
}

TEST_CASE("13.7 community lists and the exact match") {
    CommunityList l;
    l.community_list_number = 1;
    l.groups.push_back(CommunityGroup{true, {std_community(10), std_community(20)}});
    // Contains: any one community of the group is enough.
    CHECK(community_match({std_community(10)}, MatchCondition::Contains, l, /*any_comm=*/true));
    // All of them, when any_comm is off.
    CHECK_FALSE(community_match({std_community(10)}, MatchCondition::Contains, l, /*any_comm=*/false));
    CHECK(community_match({std_community(10), std_community(20)}, MatchCondition::Contains, l, false));
    // Equals: the sets must be identical.
    CHECK(community_match({std_community(10), std_community(20)}, MatchCondition::Equals, l, false));
    CHECK_FALSE(community_match({std_community(10), std_community(20), std_community(30)},
                                MatchCondition::Equals, l, false));
    // A route with no community set never matches.
    CHECK_FALSE(community_match({}, MatchCondition::Contains, l, true));
    // A deny group answers false when it matches.
    CommunityList d;
    d.community_list_number = 2;
    d.groups.push_back(CommunityGroup{false, {std_community(10)}});
    CHECK_FALSE(community_match({std_community(10)}, MatchCondition::Contains, d, true));

    // And through the match callback.
    PolicyFixture f;
    f.community_lists.lists[1] = l;
    f.bind();
    auto e = entry({.prefix = "10.0.0.0/24"});
    e->attrs().community_set = {std_community(10)};
    CHECK(rte_entry_match(*e, rs::MatchInfo{rs::MatchProperty::Community, rs::MatchCondition::Contains, 1, "", {}, {}},
                          f.engine.filters(), f.ctx()) == std::optional<bool>{true});
    CHECK(rte_entry_match(*e, rs::MatchInfo{rs::MatchProperty::Community, rs::MatchCondition::Contains, 9, "", {}, {}},
                          f.engine.filters(), f.ctx()) == std::optional<bool>{false});
}

TEST_CASE("13.4 the prefix-list override outranks the list's own verdict") {
    PolicyFixture f;
    rs::PrefixList l;
    l.name = "ovr";
    l.entries.push_back(rs::PrefixListEntry{a4("10.0.0.0"), 24, rs::AclMatch::Deny, {}, {},
                                            rs::OverrideAction::Permit});
    f.engine.filters().prefix_lists["ovr"] = std::move(l);
    f.bind();
    FilterSpec spec;
    spec.pre_filter = "ovr";
    auto e = entry({.prefix = "10.0.0.0/24"});
    CHECK(rte_filter_policy_apply(e, spec, false, nullptr, ConnType::Ebgp, f.ctx()));

    rs::PrefixList d;
    d.name = "ovrd";
    d.entries.push_back(rs::PrefixListEntry{a4("10.0.0.0"), 24, rs::AclMatch::Permit, {}, {},
                                            rs::OverrideAction::Deny});
    f.engine.filters().prefix_lists["ovrd"] = std::move(d);
    spec.pre_filter = "ovrd";
    auto g = entry({.prefix = "10.0.0.0/24"});
    CHECK_FALSE(rte_filter_policy_apply(g, spec, false, nullptr, ConnType::Ebgp, f.ctx()));
}
