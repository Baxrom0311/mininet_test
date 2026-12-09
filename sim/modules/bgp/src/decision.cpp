#include "netlab/bgp/decision.hpp"

namespace netlab::bgp {

std::string_view to_string(DecisionStep s) {
    switch (s) {
        case DecisionStep::Weight: return "weight";
        case DecisionStep::DegreeOfPreference: return "degree of preference";
        case DecisionStep::LocalPref: return "LOCAL_PREF";
        case DecisionStep::LocallyOriginated: return "locally originated";
        case DecisionStep::AsPathLength: return "AS-path length";
        case DecisionStep::Origin: return "ORIGIN";
        case DecisionStep::Med: return "MED";
        case DecisionStep::EbgpOverIbgp: return "eBGP over iBGP";
        case DecisionStep::IgpMetric: return "IGP metric to NEXT_HOP";
        case DecisionStep::AdvertisingRouterId: return "advertising router id";
        case DecisionStep::Incumbent: return "incumbent";
    }
    return "?";
}

ConnType neighbor_type_determine(const RteEntry& e, AsNumber my_as) {
    if (e.advertising_rtr_as_number == my_as) return ConnType::Ibgp;
    // "The AS-path list has more than one segment" -- which, in this model, happens exactly when
    // a confederation prepend has happened (10.4).
    if (e.path_attrs && e.path_attrs->as_path_list.size() > 1) return ConnType::ConfedEbgp;
    return ConnType::Ebgp;
}

double igp_metric_to_next_hop(const RteEntry& e, const IgpMetricQuery& igp, const Deviations& dev) {
    double metric = kInfiniteMetric;
    if (!e.path_attrs) return metric;
    const Addr& nh = e.path_attrs->next_hop;
    if (!nh.is_valid) return metric;
    const netaddr::Ipv4Address addr = nh.family == AddrFamily::Ipv6 ? nh.embedded_v4() : nh.v4;
    const IgpMetricQuery::Entry first = igp.at(addr);
    if (!first.found) return metric;
    // The reference's "the source protocol is not BGP" test is `bgp_proc_id != src ||
    // ibgp_proc_id != src`, which is always true because the two ids differ -- so the else
    // branch, the one-level recursion, is dead code (18.4 row 37).
    const bool treat_as_non_bgp = dev.igp_metric_skips_bgp_recursion || !first.source_is_bgp;
    if (treat_as_non_bgp) return first.least_cost;
    const IgpMetricQuery::Entry second = igp.at(first.first_hop);
    if (second.found && !second.source_is_bgp) return second.least_cost;
    // A second level of BGP indirection leaves the metric at infinity.
    return metric;
}

DecisionResult best_rte_find_explained(const RteEntry& a, const RteEntry& b, AsNumber my_as,
                                       const IgpMetricQuery& igp, const Deviations& dev) {
    const auto pick = [](bool a_wins, DecisionStep s) {
        return DecisionResult{a_wins ? Better::A : Better::B, s};
    };
    // Step 0: weight. The function's own documentation starts at "degree of preference", but the
    // code checks weight first (10.1).
    if (a.weight != b.weight) return pick(a.weight > b.weight, DecisionStep::Weight);
    if (a.degree_of_preference != b.degree_of_preference) {
        return pick(a.degree_of_preference > b.degree_of_preference, DecisionStep::DegreeOfPreference);
    }
    const PathAttrs& pa = *a.path_attrs;
    const PathAttrs& pb = *b.path_attrs;
    if (pa.local_pref != pb.local_pref) return pick(pa.local_pref > pb.local_pref, DecisionStep::LocalPref);
    // Step 3: "locally originated" is NEXT_HOP == 0.0.0.0 (10.2).
    const bool a_local = pa.next_hop.is_unspecified();
    const bool b_local = pb.next_hop.is_unspecified();
    if (a_local && !b_local) return {Better::A, DecisionStep::LocallyOriginated};
    if (b_local && !a_local) return {Better::B, DecisionStep::LocallyOriginated};
    if (pa.as_path_length != pb.as_path_length) {
        return pick(pa.as_path_length < pb.as_path_length, DecisionStep::AsPathLength);
    }
    if (pa.origin != pb.origin) return pick(pa.origin < pb.origin, DecisionStep::Origin);
    // Step 6: MED, only within one AS (10.3).
    if (first_as_in_path_get(pa) == first_as_in_path_get(pb) && pa.multi_exit_disc != pb.multi_exit_disc) {
        return pick(pa.multi_exit_disc < pb.multi_exit_disc, DecisionStep::Med);
    }
    // Step 7: eBGP over iBGP, only when the two advertising AS numbers differ (10.4).
    if (a.advertising_rtr_as_number != b.advertising_rtr_as_number) {
        const ConnType ta = neighbor_type_determine(a, my_as);
        const ConnType tb = neighbor_type_determine(b, my_as);
        if (ta == ConnType::Ebgp && tb != ConnType::Ebgp) return {Better::A, DecisionStep::EbgpOverIbgp};
        if (tb == ConnType::Ebgp && ta != ConnType::Ebgp) return {Better::B, DecisionStep::EbgpOverIbgp};
    }
    // Step 8: the IGP metric, only when BOTH advertisers sit in the local AS (10.5).
    if (a.advertising_rtr_as_number == my_as && b.advertising_rtr_as_number == my_as &&
        !(pa.next_hop == pb.next_hop)) {
        const double d1 = igp_metric_to_next_hop(a, igp, dev);
        // The reference only assigns d2 when d1 is finite and relies on && short-circuiting;
        // initialising it to infinity is the same behaviour without the fragility (10.5).
        double d2 = kInfiniteMetric;
        if (d1 != kInfiniteMetric) d2 = igp_metric_to_next_hop(b, igp, dev);
        if (d1 != kInfiniteMetric && d2 != kInfiniteMetric && d1 != d2) {
            return pick(d1 < d2, DecisionStep::IgpMetric);
        }
    }
    if (a.advertising_rtr_bgp_id != b.advertising_rtr_bgp_id) {
        return pick(a.advertising_rtr_bgp_id < b.advertising_rtr_bgp_id, DecisionStep::AdvertisingRouterId);
    }
    // Two routers with the same BGP identifier: the incumbent keeps the prefix.
    return {Better::A, DecisionStep::Incumbent};
}

Better best_rte_find(const RteEntry& a, const RteEntry& b, AsNumber my_as, const IgpMetricQuery& igp,
                     const Deviations& dev) {
    return best_rte_find_explained(a, b, my_as, igp, dev).winner;
}

}  // namespace netlab::bgp
