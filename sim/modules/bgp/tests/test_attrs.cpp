// spec-bgp.md section 8 and 7.4.2: the path attributes, the AS path and the bit-size accounting.
#include <catch2/catch_test_macros.hpp>

#include "bgpfix.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;

TEST_CASE("8.3 the default path attributes of a locally originated route") {
    const PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    CHECK(a.origin == PathOrigin::Igp);
    REQUIRE(a.as_path_list.size() == 1);
    CHECK(a.as_path_list.front().segment_type == PathSegType::AsSequence);
    CHECK(a.as_path_list.front().segment_length() == 0);
    CHECK(a.as_path_length == 0);
    CHECK(a.next_hop.is_unspecified());
    CHECK(a.local_pref == 100);
    CHECK(a.multi_exit_disc == 0);
    CHECK(a.originator_id.is_unspecified());
    CHECK(a.cluster_list.empty());
    CHECK(a.community_set.empty());
    // Both LOCAL_PREF constants are 100, so the origin branch has no observable effect.
    CHECK(default_path_attrs_create(PathOrigin::Egp).local_pref == 100);
    CHECK(default_path_attrs_create(PathOrigin::Incomplete).local_pref == 100);
}

TEST_CASE("8.2 local_as_add prepends at index 0 and appends a new segment per type") {
    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    local_as_add(a, 65001, PathSegType::AsSequence);
    REQUIRE(a.as_path_list.size() == 1);
    CHECK(a.as_path_list.front().segment_value_array == std::vector<AsNumber>{65001});
    CHECK(a.as_path_length == 1);

    local_as_add(a, 65002, PathSegType::AsSequence);
    REQUIRE(a.as_path_list.size() == 1);
    // Index 0 is the most recently prepended AS.
    CHECK(a.as_path_list.front().segment_value_array == std::vector<AsNumber>{65002, 65001});
    CHECK(a.as_path_length == 2);

    // A confederation prepend appends a SECOND segment and does not bump the cached length.
    local_as_add(a, 100, PathSegType::AsConfedSequence);
    REQUIRE(a.as_path_list.size() == 2);
    CHECK(a.as_path_list.back().segment_type == PathSegType::AsConfedSequence);
    CHECK(a.as_path_length == 2);
    // And the recomputed length does count it.
    CHECK(as_path_length_get(a.as_path_list, false) == 3);
}

TEST_CASE("20.6 test 37 one AS_SEQUENCE for eBGP, two segments for a confederation peer") {
    {
        PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
        local_as_add(a, 65001, PathSegType::AsSequence);
        REQUIRE(a.as_path_list.size() == 1);
        CHECK(a.as_path_list.front().segment_value_array == std::vector<AsNumber>{65001});
        CHECK(a.as_path_length == 1);
    }
    {
        PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
        local_as_add(a, 65001, PathSegType::AsConfedSequence);
        REQUIRE(a.as_path_list.size() == 2);
        CHECK(a.as_path_list.front().segment_type == PathSegType::AsSequence);
        CHECK(a.as_path_list.front().segment_length() == 0);
        CHECK(a.as_path_list.back().segment_type == PathSegType::AsConfedSequence);
        CHECK(a.as_path_list.back().segment_value_array == std::vector<AsNumber>{65001});
        CHECK(a.as_path_length == 0);
        // The empty leading segment is what makes first_as answer 0 (10.3).
        CHECK(first_as_in_path_get(a) == BGPC_DEFAULT_AS_NUMBER);
    }
}

TEST_CASE("20.6 test 38 confederation exit removes the confed segments and prepends the confed id") {
    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    local_as_add(a, 65002, PathSegType::AsConfedSequence);
    local_as_add(a, 65001, PathSegType::AsConfedSequence);
    REQUIRE(a.as_path_list.size() == 2);
    REQUIRE(confed_path_segments_remove(a));
    REQUIRE(a.as_path_list.size() == 1);
    CHECK(a.as_path_list.front().segment_type == PathSegType::AsSequence);
    local_as_add(a, 100, PathSegType::AsSequence);
    REQUIRE(a.as_path_list.size() == 1);
    CHECK(a.as_path_list.front().segment_value_array == std::vector<AsNumber>{100});
    // One segment again, so the receiver's decision step 7 classifies the route as eBGP.
    RteEntry e;
    e.path_attrs = std::make_shared<PathAttrs>(a);
    e.advertising_rtr_as_number = 100;
    CHECK(neighbor_type_determine(e, 200) == ConnType::Ebgp);
}

TEST_CASE("8.2 as_path_length_get: a set counts one hop, unique collapses prepends") {
    std::vector<PathSegment> segs = {
        PathSegment{PathSegType::AsSequence, {65001, 65001, 65002}},
        PathSegment{PathSegType::AsSet, {10, 20, 30}},
        PathSegment{PathSegType::AsConfedSequence, {5, 6}},
    };
    CHECK(as_path_length_get(segs, false) == 3 + 1 + 2);
    CHECK(as_path_length_get(segs, true) == 2 + 1 + 2);
}

TEST_CASE("8.2 as_path_str_create walks the list backwards and each segment forwards") {
    PathAttrs a;
    a.as_path_list = {PathSegment{PathSegType::AsSequence, {65002, 65001}},
                      PathSegment{PathSegType::AsConfedSequence, {100}}};
    CHECK(as_path_str_create(a) == "100 65002 65001");
}

TEST_CASE("20.6 test 44 the positional AS-path conditions read only the head segment") {
    PathAttrs a;
    a.as_path_list = {PathSegment{PathSegType::AsSequence, {65002, 65001}},
                      PathSegment{PathSegType::AsConfedSequence, {65010}}};
    CHECK(as_path_match(a, 65002, MatchCondition::StartsWith));
    CHECK(as_path_match(a, 65001, MatchCondition::EndsWith));
    CHECK_FALSE(as_path_match(a, 65010, MatchCondition::EndsWith));
    CHECK(as_path_match(a, 65010, MatchCondition::Contains));
    // Equals and StartsWith are treated identically: there is no length-one check.
    CHECK(as_path_match(a, 65002, MatchCondition::Equals));
    // With the deviation switched off, EndsWith reaches the later segment.
    CHECK(as_path_match(a, 65010, MatchCondition::EndsWith, /*head_segment_only=*/false));
    // An empty head segment ends the reference search at once, even though a later segment hits.
    PathAttrs b;
    b.as_path_list = {PathSegment{PathSegType::AsSequence, {}},
                      PathSegment{PathSegType::AsConfedSequence, {65010}}};
    CHECK_FALSE(as_path_match(b, 65010, MatchCondition::StartsWith));
    CHECK(as_path_match(b, 65010, MatchCondition::StartsWith, /*head_segment_only=*/false));
    CHECK(as_path_match(b, 65010, MatchCondition::Contains));
}

TEST_CASE("10.3 first_as_in_path_get reads the head segment's element 0") {
    CHECK(first_as_in_path_get(*attrs_with_path({65001, 65002})) == 65001);
    PathAttrs empty;
    CHECK(first_as_in_path_get(empty) == BGPC_DEFAULT_AS_NUMBER);
}

TEST_CASE("8.8 as_override replaces every occurrence of the peer AS") {
    std::vector<PathSegment> segs = {PathSegment{PathSegType::AsSequence, {65001, 200, 65001}},
                                     PathSegment{PathSegType::AsConfedSequence, {65001}}};
    CHECK(rte_entry_as_override(segs, 65001, 100));
    CHECK(segs[0].segment_value_array == std::vector<AsNumber>{100, 200, 100});
    CHECK(segs[1].segment_value_array == std::vector<AsNumber>{100});
    CHECK_FALSE(rte_entry_as_override(segs, 65001, 100));
}

TEST_CASE("8.6 cluster list and originator id") {
    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    local_cluster_id_add(a, a4("1.1.1.1"));
    local_cluster_id_add(a, a4("2.2.2.2"));
    CHECK(a.cluster_list == std::vector<Ipv4Address>{a4("2.2.2.2"), a4("1.1.1.1")});
    CHECK(cluster_id_find(a.cluster_list, a4("1.1.1.1")));
    CHECK_FALSE(cluster_id_find(a.cluster_list, a4("3.3.3.3")));
    a.originator_id = a4("9.9.9.9");
    CHECK(cluster_attrs_remove(a));
    CHECK(a.cluster_list.empty());
    CHECK(a.originator_id.is_unspecified());
    CHECK_FALSE(cluster_attrs_remove(a));
}

TEST_CASE("8.5 communities: the standard tag, the operations and the split by kind") {
    CHECK_FALSE(ip_acl_comm_is_ext(std_community(0x10203040u)));
    CHECK(ip_acl_comm_is_ext(0x0102030405060708ull));
    CHECK(std_community_value(kNoExport) == 0xFFFFFF01u);

    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    CHECK(community_set_apply(a, RtmapSetOper::AddTo, std_community(100)));
    CHECK(community_set_apply(a, RtmapSetOper::AddTo, 0x0102030405060708ull));
    CHECK_FALSE(community_set_apply(a, RtmapSetOper::AddTo, std_community(100)));
    CHECK(a.community_set.size() == 2);
    CHECK(count_communities(a.community_set, false) == 1);
    CHECK(count_communities(a.community_set, true) == 1);
    CHECK(community_set_contains(a.community_set, std_community(100)));

    // 20.8 test 56: stripping one kind leaves the other.
    auto only_std = a.community_set;
    CHECK(specific_communities_remove(only_std, /*ext=*/true));
    CHECK(only_std.size() == 1);
    CHECK_FALSE(ip_acl_comm_is_ext(only_std.front()));
    auto only_ext = a.community_set;
    CHECK(specific_communities_remove(only_ext, /*ext=*/false));
    CHECK(only_ext.size() == 1);
    CHECK(ip_acl_comm_is_ext(only_ext.front()));

    CHECK(community_set_apply(a, RtmapSetOper::SubtractFrom, std_community(100)));
    CHECK(a.community_set.size() == 1);
    CHECK(community_set_apply(a, RtmapSetOper::SetAs, std_community(7)));
    CHECK(a.community_set == std::vector<CommunityNumber>{std_community(7)});
    CHECK(communities_remove(a));
    CHECK_FALSE(communities_remove(a));
}

TEST_CASE("14.3 as_path_parse keeps the comma-separated list and discards the AS_SET part") {
    PathAttrs a;
    REQUIRE(as_path_parse("100,200,300", a));
    REQUIRE(a.as_path_list.size() == 1);
    CHECK(a.as_path_list.front().segment_value_array == std::vector<AsNumber>{100, 200, 300});
    CHECK(a.as_path_length == 3);

    REQUIRE(as_path_parse("100,200.{300,400}", a));
    CHECK(a.as_path_list.front().segment_value_array == std::vector<AsNumber>{100, 200});

    REQUIRE(as_path_parse("", a));
    CHECK(a.as_path_list.front().segment_length() == 0);
    CHECK(a.as_path_length == 0);
    REQUIRE(as_path_parse(".{1,2}", a));
    CHECK(a.as_path_list.front().segment_length() == 0);

    CHECK_FALSE(as_path_parse("100,,200", a));
    CHECK_FALSE(as_path_parse("100,abc", a));
}

TEST_CASE("9.2 prefix ordering and overlap") {
    // A prefix sorts before every longer prefix it contains.
    CHECK(mp("10.0.0.0/8") < mp("10.0.0.0/24"));
    CHECK(mp("10.0.0.0/8") < mp("192.168.0.0/16"));
    CHECK(mp("10.0.1.0/24") < mp("10.0.2.0/24"));
    CHECK(ip_prefix_compare(mp("10.0.0.0/8"), mp("10.0.0.0/8")) == PrefixOverlap::Identical);
    CHECK(ip_prefix_compare(mp("10.0.1.0/24"), mp("10.0.0.0/8")) == PrefixOverlap::AMoreSpecific);
    CHECK(ip_prefix_compare(mp("10.0.0.0/8"), mp("10.0.1.0/24")) == PrefixOverlap::BMoreSpecific);
    CHECK(ip_prefix_compare(mp("10.0.0.0/8"), mp("11.0.0.0/8")) == PrefixOverlap::NoOverlap);
}

TEST_CASE("20.2 test 12 prefix padding") {
    const auto bits = [](unsigned len) {
        return prefix_size_bits(MpPrefix{AddrFamily::Ipv4, a4("10.0.0.0"), {}, len, 0});
    };
    CHECK(bits(1) == 16);
    CHECK(bits(8) == 16);
    CHECK(bits(9) == 24);
    CHECK(bits(24) == 32);
    CHECK(bits(25) == 40);
    CHECK(bits(32) == 40);
    CHECK(bits(0) == 8);
    // A VPNv4 prefix is charged a length octet, a 24-bit label and a 64-bit route distinguisher.
    CHECK(prefix_size_bits(MpPrefix::vpnv4(p4("10.0.0.0/24"), 7)) == 8 + 24 + 64 + 24);
    CHECK(prefix_size_bits(MpPrefix::of_v6(netaddr::Ipv6Prefix{*netaddr::Ipv6Address::parse("2001:db8::"), 64})) ==
          8 + 64);
}

namespace {

// The route of acceptance tests 9 and 10: a `network`-statement /24, no matching FIB entry, so
// MED = 0, advertised onwards with one AS prepended.
PathAttrs network_route_attrs_for_ebgp() {
    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    a.next_hop = nh("10.0.0.1");
    a.local_pref = BGPC_LOCAL_PREF_UNSET;  // export step 11 for an eBGP peer
    local_as_add(a, 65001, PathSegType::AsSequence);
    return a;
}

PathAttrs network_route_attrs_for_ibgp() {
    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    a.next_hop = nh("10.0.0.1");
    local_as_add(a, 65001, PathSegType::AsSequence);
    return a;
}

std::uint64_t bulk_of(const PathAttrs& a, const std::vector<MpPrefix>& nlri, const Deviations& dev) {
    PathAttrsInPkt in_pkt;
    in_pkt.base = a;
    return update_size_bits({}, nlri, &in_pkt, dev);
}

}  // namespace

TEST_CASE("20.2 test 9 a locally originated /24 to an eBGP peer is 384 bits, 440 without the defect") {
    const std::vector<MpPrefix> nlri = {mp("10.0.0.0/24")};
    const PathAttrs a = network_route_attrs_for_ebgp();
    // NLRI 32 + ORIGIN 56 + NEXT_HOP 56 + AS_PATH (24 + 16 + 16) = 200.
    CHECK(bulk_of(a, nlri, Deviations::opnet_bug_compat()) == 200);
    CHECK(kUpdateFixedBits + 200 == 384);
    // With the MED term guarded by the MED itself, the MED the route really carries is charged.
    CHECK(bulk_of(a, nlri, Deviations{}) == 256);
    CHECK(kUpdateFixedBits + 256 == 440);
}

TEST_CASE("20.2 test 10 the same /24 to an iBGP peer is 496 bits either way") {
    const std::vector<MpPrefix> nlri = {mp("10.0.0.0/24")};
    const PathAttrs a = network_route_attrs_for_ibgp();
    CHECK(kUpdateFixedBits + bulk_of(a, nlri, Deviations::opnet_bug_compat()) == 496);
    CHECK(kUpdateFixedBits + bulk_of(a, nlri, Deviations{}) == 496);
}

TEST_CASE("20.2 test 11 a withdrawal-only UPDATE carries no path attributes") {
    const std::vector<MpPrefix> w = {mp("10.0.0.0/24")};
    CHECK(update_size_bits(w, {}, nullptr, Deviations{}) == 32);
    CHECK(kUpdateFixedBits + 32 == 216);
    // 20.13 test 77: two /24s.
    const std::vector<MpPrefix> w2 = {mp("10.0.0.0/24"), mp("10.0.1.0/24")};
    CHECK(kUpdateFixedBits + update_size_bits(w2, {}, nullptr, Deviations{}) == 248);
}

TEST_CASE("7.4.2 the extended-community size term and the cluster/originator terms") {
    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    a.next_hop = nh("10.0.0.1");
    a.community_set = {std_community(1), std_community(2), 0x0102030405060708ull};
    PathAttrsInPkt in_pkt;
    in_pkt.base = a;
    const std::uint64_t base = 56 /*ORIGIN*/ + 56 /*NEXT_HOP*/ + 56 /*LOCAL_PREF*/ + 56 /*MED*/ +
                               24 /*AS_PATH hdr*/ + 16 /*one segment hdr*/;
    // 2 standard communities: 24 + 2*32 = 88. Extended: 24 + 64 * (2 with the defect, 1 without).
    CHECK(path_attr_size_bits(in_pkt, Deviations::opnet_bug_compat()) == base + 88 + 24 + 64 * 2);
    CHECK(path_attr_size_bits(in_pkt, Deviations{}) == base + 88 + 24 + 64 * 1);

    a.cluster_list = {a4("1.1.1.1"), a4("2.2.2.2")};
    a.originator_id = a4("9.9.9.9");
    a.community_set.clear();
    in_pkt.base = a;
    CHECK(path_attr_size_bits(in_pkt, Deviations{}) == base + (24 + 32 * 2) + (24 + 32));
}

TEST_CASE("7.4.3 a non-IPv4 NLRI moves into MP_REACH and suppresses the base NEXT_HOP") {
    PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
    a.next_hop = nh("10.0.0.1");
    const std::vector<MpPrefix> nlri = {MpPrefix::vpnv4(p4("10.0.0.0/24"), 42)};
    std::vector<MpPrefix> w_in;
    std::vector<MpPrefix> n_in;
    auto in_pkt = create_path_attrs_for_update(a, {}, nlri, w_in, n_in);
    REQUIRE(in_pkt);
    CHECK(n_in.empty());
    REQUIRE(in_pkt->mp_reach);
    CHECK(in_pkt->mp_reach->afi == BGPC_AFI_IPV4);
    CHECK(in_pkt->mp_reach->safi == BGPC_SAFI_VPNV4);
    CHECK(in_pkt->mp_reach->nhop_address == nh("10.0.0.1"));
    REQUIRE(in_pkt->base);
    CHECK(in_pkt->base->next_hop.is_unspecified());

    // IPv6 withdrawals move into MP_UNREACH.
    const std::vector<MpPrefix> w = {
        MpPrefix::of_v6(netaddr::Ipv6Prefix{*netaddr::Ipv6Address::parse("2001:db8::"), 32})};
    auto in2 = create_path_attrs_for_update(std::nullopt, w, {}, w_in, n_in);
    REQUIRE(in2);
    CHECK(w_in.empty());
    REQUIRE(in2->mp_unreach);
    CHECK(in2->mp_unreach->afi == BGPC_AFI_IPV6);
    CHECK(in2->mp_unreach->safi == BGPC_SAFI_UNICAST);
    CHECK_FALSE(in2->base);

    // Nothing at all to carry.
    CHECK_FALSE(create_path_attrs_for_update(std::nullopt, {}, {}, w_in, n_in));
}

TEST_CASE("the invalid address is distinct from 0.0.0.0") {
    CHECK_FALSE(Addr::invalid().is_valid);
    CHECK_FALSE(Addr::invalid().is_unspecified());
    CHECK(Addr::zero_v4().is_valid);
    CHECK(Addr::zero_v4().is_unspecified());
    CHECK_FALSE(nh("10.0.0.1").is_unspecified());
    CHECK(Addr::v4_mapped(a4("10.0.0.1")).is_v4_mapped());
    CHECK(Addr::v4_mapped(a4("10.0.0.1")).embedded_v4() == a4("10.0.0.1"));
    CHECK(Addr::v4_compatible(a4("10.0.0.1")).is_v4_compatible());
    CHECK_FALSE(Addr::v4_compatible(a4("10.0.0.1")).is_v4_mapped());
    CHECK(Addr::v4_compatible(a4("10.0.0.1")).embedded_v4() == a4("10.0.0.1"));
}
