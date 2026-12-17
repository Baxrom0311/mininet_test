#pragma once
// CSPF and the constraint attributes (spec-mpls.md section 16).
//
// The constrained-route graph is NOT built by MPLS: in the reference model it is the OSPF
// process's `CSPF Graph` registry attribute, or the IS-IS system pointer when IS-IS TE is
// present, and IS-IS TE is preferred over OSPF when both exist. A node with neither cannot
// compute a constrained route: the LDP manager treats a missing OSPF process as a fatal error
// while RSVP logs "route not found" (spec 16.3, 23 item 33).
//
// This module owns the graph type and the computation so that the two signalling protocols can
// be driven and tested before an ospf module exists; a node whose graph is empty behaves exactly
// like a node with neither IGP.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/mpls/path.hpp"

namespace netlab::mpls {

// The constraint types CSPF is asked about (`cspf_defs.h`).
enum class CspfResourceType : std::int32_t {
    CspfC_Resource_Type_Bandwidth = 1,
    CspfC_Resource_Type_Delay = 2,
    CspfC_Resource_Type_Hop_Count = 3,
    CspfC_Resource_Type_RC_Include_Any = 4,
    CspfC_Resource_Type_RC_Include_All = 5,
    CspfC_Resource_Type_RC_Exclude = 6,
};
enum class CspfMetric : std::int32_t { CspfC_Metric_Cost = 0, CspfC_Metric_Delay = 1 };

// The TE view of one directed link.
struct TeLink {
    std::string from_node;
    std::string to_node;
    netaddr::Ipv4Address from_addr{};
    netaddr::Ipv4Address to_addr{};
    double bandwidth = 0;           // bit/s
    double reservable = 0;          // bit/s still reservable
    double delay = 0;               // seconds
    std::uint32_t resource_classes = 0;
    // `TE Link Cost`: a 24-bit optional link cost whose default is Unspecified, which means
    // "use the normal IGP link cost". Higher is less desirable (spec 16.4).
    std::optional<double> te_link_cost;
    bool up = true;
};

// The reference bandwidth an unspecified TE link cost is derived from, the way OSPF derives a
// link cost from the link rate.
inline constexpr double kTeCostReferenceBandwidth = 1e8;
double te_link_cost(const TeLink& link);

// `Flooding Thresholds`: the reserved-bandwidth percentages at which MPLS-TE link management
// re-advertises a link. Up to sixteen values of which the first is mandatory. No code in the
// studied model consumes them (open item 26.11); they are here as the documented defaults.
inline constexpr std::array<int, 13> kFloodingThresholdsUp{5, 30, 45, 60, 75, 80, 85, 90, 95, 97, 98, 99, 100};
inline constexpr std::array<int, 14> kFloodingThresholdsDown{100, 99, 98, 97, 96, 95, 90, 85, 80, 75, 60, 45, 30, 15};

// The constrained-route graph. Deterministic by construction: the adjacency map is ordered by
// node name and a tie in the Dijkstra relaxation is broken by the neighbour's name, so the
// result is a pure function of the contents.
class CspfGraph {
public:
    void add_link(TeLink link);
    // Both directions of one link in one call.
    void add_duplex(const TeLink& link);
    void set_link_state(std::string_view from, std::string_view to, bool up);
    void set_reservable(std::string_view from, std::string_view to, double reservable);
    bool empty() const { return links_.empty(); }
    std::size_t link_count() const { return links_.size(); }
    const std::vector<TeLink>& links() const { return links_; }

    // `cspf_rte_compute`: the constrained shortest path from `src` to `dst`, as a list of node
    // names *excluding* the source. Empty when no path satisfies the constraints.
    std::vector<std::string> compute(std::string_view src, std::string_view dst, const ConstraintInfo& c,
                                     CspfMetric metric = CspfMetric::CspfC_Metric_Cost) const;
    // The cost the computation found, or infinity.
    double last_cost() const { return last_cost_; }
    // The address of a node, as the TE link database knows it: `compute` returns node names and
    // the explicit route carries addresses, which is the join the reference does with
    // `tpal_ip_addr_to_name` in the other direction (rsvp.pr.c:4001). The first link that ends at
    // the node decides, and the link list is append-ordered, so this is deterministic.
    std::optional<netaddr::Ipv4Address> address_of(std::string_view node) const;

private:
    bool admits(const TeLink& l, const ConstraintInfo& c) const;
    std::vector<TeLink> links_;
    std::map<std::string, std::vector<std::size_t>, std::less<>> out_;  // node -> link indices
    mutable double last_cost_ = 0;
};

}  // namespace netlab::mpls
