#pragma once
// spec-bgp.md section 10: the best-path decision process.
//
// The whole decision process is the pairwise comparator `best_rte_find`, which answers which of
// exactly two candidates -- the incumbent Loc-RIB entry and the newcomer -- is better. It is NOT
// a strict weak ordering (steps 7 and 8 are conditional on the pair), so it must never be handed
// to a sort algorithm; `is_strict_weak_ordering_safe()` says so in code.
#include <cstdint>
#include <functional>
#include <string_view>

#include "netlab/bgp/constants.hpp"
#include "netlab/bgp/rib.hpp"

namespace netlab::bgp {

// Which candidate won: 1 == `a`, 2 == `b`, as the reference's return value.
enum class Better : std::uint8_t { A = 1, B = 2 };

// What the decision process and the next-hop gate ask of the IP common route table (19.3).
struct IgpMetricQuery {
    struct Entry {
        bool found = false;
        double least_cost = 0;
        bool source_is_bgp = false;
        netaddr::Ipv4Address first_hop{};
    };
    // The entry that covers `a` by longest-prefix match, without recursive resolution: the
    // IGP-metric rule wants the cost of the covering entry, not of the resolved path.
    std::function<Entry(netaddr::Ipv4Address)> lookup;

    Entry at(netaddr::Ipv4Address a) const { return lookup ? lookup(a) : Entry{}; }
};

// 10.4: `bgp_support_neighbor_type_determine`. The classification is "more than one AS-path
// segment means a confederation peer", which is reachable only through a confederation prepend
// (10.4), and a confederation-external advertiser deliberately counts as iBGP for step 7.
ConnType neighbor_type_determine(const RteEntry& e, AsNumber my_as);

// 10.5: `bgp_support_igp_metric_to_next_hop_get`. Returns kInfiniteMetric when nothing resolves.
// With `igp_metric_skips_bgp_recursion` (the reference behaviour) the "is this a BGP route" test
// is always true, so the one-level recursion is dead code and the covering entry's cost is used
// even when that entry is itself a BGP route.
double igp_metric_to_next_hop(const RteEntry& e, const IgpMetricQuery& igp, const Deviations& dev);

// 10.1/10.7: the nine rules plus the weight rule the code checks first, in the reference's exact
// evaluation order. With everything equal the incumbent `a` wins.
Better best_rte_find(const RteEntry& a, const RteEntry& b, AsNumber my_as, const IgpMetricQuery& igp,
                     const Deviations& dev);

// The comparator is intentionally not a strict weak ordering; this exists so a reader (and a
// test) can see the claim asserted rather than only written down.
inline bool is_strict_weak_ordering_safe() { return false; }

// Which decision step decided a pair. Only used by diagnostics and by the rule-order tests of
// acceptance test 30, so that a test can assert *why* a route won, not only that it won.
enum class DecisionStep : std::uint8_t {
    Weight = 0,
    DegreeOfPreference = 1,
    LocalPref = 2,
    LocallyOriginated = 3,
    AsPathLength = 4,
    Origin = 5,
    Med = 6,
    EbgpOverIbgp = 7,
    IgpMetric = 8,
    AdvertisingRouterId = 9,
    Incumbent = 10,
};
std::string_view to_string(DecisionStep s);

struct DecisionResult {
    Better winner = Better::A;
    DecisionStep step = DecisionStep::Incumbent;
};
DecisionResult best_rte_find_explained(const RteEntry& a, const RteEntry& b, AsNumber my_as,
                                       const IgpMetricQuery& igp, const Deviations& dev);

}  // namespace netlab::bgp
