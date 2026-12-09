// spec-bgp.md section 10 and acceptance tests 30-34: the best-path decision process.
#include <catch2/catch_test_macros.hpp>

#include "bgpfix.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;

namespace {

const Deviations kDev{};

// Two routes that are equal in every rule, so a test can perturb exactly one of them.
std::pair<RteEntryPtr, RteEntryPtr> twins() {
    EntryOpts o;
    o.prefix = "10.0.0.0/24";
    o.advertiser_id = "1.1.1.1";
    o.advertiser_as = 65002;
    auto a = entry(o);
    auto b = entry(o);
    a->attrs().next_hop = nh("10.0.0.1");
    b->attrs().next_hop = nh("10.0.0.1");
    return {a, b};
}

DecisionResult decide(const RteEntryPtr& a, const RteEntryPtr& b, AsNumber my_as = 65001,
                      const IgpMetricQuery& igp = {}) {
    return best_rte_find_explained(*a, *b, my_as, igp, kDev);
}

}  // namespace

TEST_CASE("20.5 test 30 rule 0: the higher weight wins, and the code checks it first") {
    auto [a, b] = twins();
    a->weight = 100;
    b->weight = 50;
    // b is better in every later rule, and still loses.
    b->degree_of_preference = 500;
    b->attrs().local_pref = 500;
    auto r = decide(a, b);
    CHECK(r.winner == Better::A);
    CHECK(r.step == DecisionStep::Weight);
    a->weight = 10;
    CHECK(decide(a, b).winner == Better::B);
}

TEST_CASE("20.5 test 30 rule 1: degree of preference") {
    auto [a, b] = twins();
    a->degree_of_preference = 120;
    auto r = decide(a, b);
    CHECK(r.winner == Better::A);
    CHECK(r.step == DecisionStep::DegreeOfPreference);
}

TEST_CASE("20.5 test 30 rule 2: LOCAL_PREF") {
    auto [a, b] = twins();
    b->attrs().local_pref = 200;
    auto r = decide(a, b);
    CHECK(r.winner == Better::B);
    CHECK(r.step == DecisionStep::LocalPref);
}

TEST_CASE("20.5 test 30 rule 3: the locally originated route, detected by NEXT_HOP 0.0.0.0") {
    auto [a, b] = twins();
    a->attrs().next_hop = Addr::zero_v4();
    auto r = decide(a, b);
    CHECK(r.winner == Better::A);
    CHECK(r.step == DecisionStep::LocallyOriginated);
    b->attrs().next_hop = Addr::zero_v4();
    // Both local: fall through.
    CHECK(decide(a, b).step != DecisionStep::LocallyOriginated);
}

TEST_CASE("20.5 test 30 rule 4: the shorter AS path") {
    auto [a, b] = twins();
    a->path_attrs = attrs_with_path({65002});
    b->path_attrs = attrs_with_path({65002, 65003});
    a->attrs().next_hop = nh("10.0.0.1");
    b->attrs().next_hop = nh("10.0.0.2");
    auto r = decide(a, b);
    CHECK(r.winner == Better::A);
    CHECK(r.step == DecisionStep::AsPathLength);
}

TEST_CASE("20.5 test 30 rule 5: the lower ORIGIN ordinal") {
    auto [a, b] = twins();
    a->attrs().origin = PathOrigin::Igp;
    b->attrs().origin = PathOrigin::Incomplete;
    auto r = decide(a, b);
    CHECK(r.winner == Better::A);
    CHECK(r.step == DecisionStep::Origin);
    a->attrs().origin = PathOrigin::Egp;
    CHECK(decide(a, b).winner == Better::A);
    b->attrs().origin = PathOrigin::Igp;
    CHECK(decide(a, b).winner == Better::B);
}

TEST_CASE("20.5 tests 30, 31 rule 6: MED decides only when the first AS of both paths is equal") {
    auto [a, b] = twins();
    a->path_attrs = attrs_with_path({65001});
    b->path_attrs = attrs_with_path({65002});
    a->attrs().next_hop = nh("10.0.0.1");
    b->attrs().next_hop = nh("10.0.0.1");
    a->attrs().multi_exit_disc = 10;
    b->attrs().multi_exit_disc = 50;
    // Different first AS: MED is skipped. Both advertisers are 65002, so step 7 is skipped too,
    // and both bgp ids are 1.1.1.1, so the incumbent wins.
    auto r = decide(a, b);
    CHECK(r.step == DecisionStep::Incumbent);

    b->path_attrs = attrs_with_path({65001});
    b->attrs().next_hop = nh("10.0.0.1");
    b->attrs().multi_exit_disc = 50;
    auto r2 = decide(a, b);
    CHECK(r2.winner == Better::A);
    CHECK(r2.step == DecisionStep::Med);
}

TEST_CASE("20.5 test 32 two locally originated routes do compare MEDs") {
    auto [a, b] = twins();
    a->attrs().next_hop = Addr::zero_v4();
    b->attrs().next_hop = Addr::zero_v4();
    // Both have the empty head segment, so both report first AS 0.
    CHECK(first_as_in_path_get(a->attrs()) == 0);
    CHECK(first_as_in_path_get(b->attrs()) == 0);
    a->attrs().multi_exit_disc = 5;
    b->attrs().multi_exit_disc = 7;
    auto r = decide(a, b);
    CHECK(r.winner == Better::A);
    CHECK(r.step == DecisionStep::Med);
}

TEST_CASE("10.3 MEDs are compared across member ASes of a confederation") {
    // Every confederation-internal route reports first AS 0, because the confederation prepend
    // goes into a second segment and leaves the head As_Sequence empty.
    auto a = entry({.prefix = "10.0.0.0/24", .attrs = attrs_of(), .advertiser_id = "1.1.1.1",
                    .advertiser_as = 65002});
    auto b = entry({.prefix = "10.0.0.0/24", .attrs = attrs_of(), .advertiser_id = "1.1.1.1",
                    .advertiser_as = 65003});
    local_as_add(a->attrs(), 65002, PathSegType::AsConfedSequence);
    local_as_add(b->attrs(), 65003, PathSegType::AsConfedSequence);
    a->attrs().next_hop = nh("10.0.0.1");
    b->attrs().next_hop = nh("10.0.0.2");
    CHECK(first_as_in_path_get(a->attrs()) == 0);
    CHECK(first_as_in_path_get(b->attrs()) == 0);
    a->attrs().multi_exit_disc = 100;
    b->attrs().multi_exit_disc = 10;
    auto r = decide(a, b);
    CHECK(r.winner == Better::B);
    CHECK(r.step == DecisionStep::Med);
}

TEST_CASE("20.5 test 30 rule 7: eBGP beats iBGP, only when the advertising AS numbers differ") {
    auto [a, b] = twins();
    a->advertising_rtr_as_number = 65002;  // eBGP: a foreign AS, one path segment
    b->advertising_rtr_as_number = 65001;  // iBGP: our own AS
    a->attrs().next_hop = nh("10.0.0.1");
    b->attrs().next_hop = nh("10.0.0.2");
    CHECK(neighbor_type_determine(*a, 65001) == ConnType::Ebgp);
    CHECK(neighbor_type_determine(*b, 65001) == ConnType::Ibgp);
    auto r = decide(a, b);
    CHECK(r.winner == Better::A);
    CHECK(r.step == DecisionStep::EbgpOverIbgp);

    // A confederation-external advertiser counts as iBGP for this rule.
    b->advertising_rtr_as_number = 65003;
    local_as_add(b->attrs(), 65003, PathSegType::AsConfedSequence);
    CHECK(neighbor_type_determine(*b, 65001) == ConnType::ConfedEbgp);
    auto r2 = decide(a, b);
    CHECK(r2.winner == Better::A);
    CHECK(r2.step == DecisionStep::EbgpOverIbgp);

    // Same advertising AS: the rule is skipped altogether.
    b->advertising_rtr_as_number = 65002;
    b->path_attrs = attrs_of();
    b->attrs().next_hop = nh("10.0.0.2");
    CHECK(decide(a, b).step == DecisionStep::Incumbent);
}

TEST_CASE("20.5 test 30 rule 8: the IGP metric, only when both advertisers are in the local AS") {
    IgpTable igp;
    igp.add("10.0.0.1/32", 5);
    igp.add("10.0.0.2/32", 9);
    auto [a, b] = twins();
    a->advertising_rtr_as_number = 65001;
    b->advertising_rtr_as_number = 65001;
    a->attrs().next_hop = nh("10.0.0.1");
    b->attrs().next_hop = nh("10.0.0.2");
    auto r = decide(a, b, 65001, igp.query());
    CHECK(r.winner == Better::A);
    CHECK(r.step == DecisionStep::IgpMetric);

    // Equal next hops: skipped.
    b->attrs().next_hop = nh("10.0.0.1");
    CHECK(decide(a, b, 65001, igp.query()).step != DecisionStep::IgpMetric);

    // One advertiser outside the local AS: skipped, and then rule 7 catches it.
    b->attrs().next_hop = nh("10.0.0.2");
    b->advertising_rtr_as_number = 65002;
    auto r2 = decide(a, b, 65001, igp.query());
    CHECK(r2.step == DecisionStep::EbgpOverIbgp);
    CHECK(r2.winner == Better::B);

    // An unresolvable next hop leaves the metric infinite, so the rule cannot decide.
    b->advertising_rtr_as_number = 65001;
    b->attrs().next_hop = nh("11.0.0.9");
    CHECK(decide(a, b, 65001, igp.query()).step != DecisionStep::IgpMetric);
}

TEST_CASE("10.5 the dead recursion of the BGP next-hop test") {
    IgpTable igp;
    // The covering entry of 10.0.0.1 is itself a BGP route whose first hop is 172.16.0.1.
    igp.add("10.0.0.0/8", 7, /*bgp=*/true, "172.16.0.1");
    igp.add("172.16.0.1/32", 3);
    auto e = entry({.prefix = "192.168.0.0/16"});
    e->attrs().next_hop = nh("10.0.0.1");
    // The reference's `||` test is always true, so the covering BGP entry's own cost is used.
    CHECK(igp_metric_to_next_hop(*e, igp.query(), Deviations::opnet_bug_compat()) == 7);
    // With the defect off, one level of recursion gives the first hop's cost.
    CHECK(igp_metric_to_next_hop(*e, igp.query(), Deviations{}) == 3);

    // A second level of BGP indirection leaves the metric at infinity.
    IgpTable deep;
    deep.add("10.0.0.0/8", 7, true, "172.16.0.1");
    deep.add("172.16.0.0/16", 3, true, "192.168.1.1");
    CHECK(igp_metric_to_next_hop(*e, deep.query(), Deviations{}) == kInfiniteMetric);
    // And an unknown address is infinite in both modes.
    auto f = entry({.prefix = "192.168.0.0/16"});
    f->attrs().next_hop = nh("8.8.8.8");
    CHECK(igp_metric_to_next_hop(*f, igp.query(), Deviations{}) == kInfiniteMetric);
    CHECK(igp_metric_to_next_hop(*f, igp.query(), Deviations::opnet_bug_compat()) == kInfiniteMetric);
}

TEST_CASE("20.5 test 30 rule 9 and the fall-through to the incumbent") {
    auto [a, b] = twins();
    a->advertising_rtr_bgp_id = a4("1.1.1.1");
    b->advertising_rtr_bgp_id = a4("2.2.2.2");
    auto r = decide(a, b);
    CHECK(r.winner == Better::A);
    CHECK(r.step == DecisionStep::AdvertisingRouterId);
    b->advertising_rtr_bgp_id = a4("0.0.0.9");
    CHECK(decide(a, b).winner == Better::B);
    // Everything equal: the incumbent `a` wins and the function answers 1.
    b->advertising_rtr_bgp_id = a4("1.1.1.1");
    auto r2 = decide(a, b);
    CHECK(r2.winner == Better::A);
    CHECK(r2.step == DecisionStep::Incumbent);
    CHECK(best_rte_find(*a, *b, 65001, IgpMetricQuery{}, kDev) == Better::A);
}

TEST_CASE("10.1 what the decision process does NOT have") {
    // No lowest-neighbour-address last resort: the final tie-break is the advertising BGP id and
    // then the incumbent. Two entries differing only in the peer that sent them tie.
    auto [a, b] = twins();
    a->local_adv_receive_peer_id = 0;
    b->local_adv_receive_peer_id = 7;
    CHECK(decide(a, b).step == DecisionStep::Incumbent);
    // The comparator is deliberately not a strict weak ordering.
    CHECK_FALSE(is_strict_weak_ordering_safe());
}

TEST_CASE("20.5 test 33 degree of preference is inert, and test 34 the local weight") {
    // Nothing in the module ever assigns a degree of preference other than 100.
    for (int peer_id : {BGPC_NETWORK_REACHABILITY_PEER_ID, BGPC_REDIST_ROUTE_PEER_ID, 0}) {
        auto e = rte_entry_create(mp("10.0.0.0/24"), attrs_of(), peer_id, 0);
        CHECK(e->degree_of_preference == BGPC_DEFAULT_DEGREE_OF_PREF);
        CHECK(e->weight == BGPC_DEFAULT_LOCAL_RTE_WEIGHT);
    }
    // A peer route configured with weight 32768 ties at rule 0 and the decision falls through.
    auto [a, b] = twins();
    a->weight = BGPC_DEFAULT_LOCAL_RTE_WEIGHT;
    b->weight = BGPC_DEFAULT_LOCAL_RTE_WEIGHT;
    b->degree_of_preference = 101;
    auto r = decide(a, b);
    CHECK(r.step == DecisionStep::DegreeOfPreference);
    CHECK(r.winner == Better::B);
}
