#pragma once
// spec-bgp.md section 13: policy.
//
// Policy is applied in exactly one place on each side: `rte_filter_policy_apply`, called from
// the import path (9.6) and from export step 9 (11.2). Three facts shape the whole design:
//
//  * the well-known communities are checked FIRST and only on export, and they return before the
//    working copy is made (13.1, 13.3);
//  * the three filter kinds are chained with `else if`, so exactly ONE of them runs, and the
//    precedence is reversed between the two directions (13.2);
//  * the match clauses see the original route and the set clauses write into the copy, and the
//    copy replaces the caller's route on every exit after it exists (13.3).
//
// The route maps and the prefix/distribute lists live in the shared engine of
// `netlab_rtesupport` (the IP module owns the policy engine in the reference too, and BGP only
// supplies the two callbacks). The AS-path lists and the community lists are BGP's own
// structures, because the reference keeps them in `BgpT_Path_List` and `BgpT_Community_List`.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/bgp/constants.hpp"
#include "netlab/bgp/rib.hpp"
#include "netlab/rtesupport/policy.hpp"

namespace netlab::bgp {

// 13.5: one term matches ONE AS number with one of three positional conditions. There is no
// regular-expression support.
struct PathTerm {
    RtmapAction action = RtmapAction::Permit;
    PathMatchCondition match_condition = PathMatchCondition::Contains;
    AsNumber path = 0;
};

struct PathList {
    std::string name;
    std::vector<PathTerm> terms;
    // The first matching term decides. No term at all is a deny, as an empty ACL is.
    bool permits(const PathAttrs& attrs, bool head_segment_only) const;
};

struct PathLists {
    std::map<std::string, PathList, std::less<>> lists;
    const PathList* find(std::string_view name) const;
};

// 13.7: a numbered community list is a sequence of groups; every member of one group must be
// present for that group to match.
struct CommunityGroup {
    bool permit = true;
    std::vector<CommunityNumber> communities;
};

struct CommunityList {
    int community_list_number = 0;
    std::vector<CommunityGroup> groups;
};

struct CommunityLists {
    std::map<int, CommunityList> lists;
    const CommunityList* find(int number) const;
};

// 8.5 / 13.7: `bgp_support_community_match`. `any_comm` matches when any one community of the
// group is present instead of all of them; `Equals` demands the sets be identical.
bool community_match(const std::vector<CommunityNumber>& set, MatchCondition condition, const CommunityList& list,
                     bool any_comm);

// `BgpT_Acl_Filter_Info` (13.4, 13.5) plus the two route-map labels of 15.4.
struct FilterOpts {
    std::string pre_filter_in;    // `Receive Prefix/Distribute List`
    std::string pre_filter_out;   // `Send Prefix/Distribute List`
    std::string path_filter_in;   // `Receive Path List`
    std::string path_filter_out;  // `Send Path List`
    std::string incoming_update_pib;  // the inbound route-map / route-policy label
    std::string outgoing_update_pib;  // the outbound one
};

// What one call of the filter applies: the three names for one direction.
struct FilterSpec {
    std::string route_map;
    std::string pre_filter;
    std::string path_filter;

    static FilterSpec inbound(const FilterOpts& o) {
        return FilterSpec{o.incoming_update_pib, o.pre_filter_in, o.path_filter_in};
    }
    static FilterSpec outbound(const FilterOpts& o) {
        return FilterSpec{o.outgoing_update_pib, o.pre_filter_out, o.path_filter_out};
    }
    bool empty() const { return route_map.empty() && pre_filter.empty() && path_filter.empty(); }
};

// Everything the filter needs besides the route: the shared engine, BGP's own list tables and
// the compatibility flags.
struct PolicyContext {
    rtesupport::PolicyEngine* engine = nullptr;
    const PathLists* path_lists = nullptr;
    const CommunityLists* community_lists = nullptr;
    Deviations dev{};
};

// Registers BGP's match and alter callbacks for the BGP protocol code on `engine`. The engine
// matches with the SOURCE protocol's callback and alters with the TARGET protocol's, so both the
// BGP code and the iBGP code are registered.
void register_policy_callbacks(rtesupport::PolicyEngine& engine, const PolicyContext& ctx);

// 13.6.1 / 13.6.2: the two callbacks, exposed so a test can drive them directly. The match
// callback answers nullopt for a property it does not implement (which is also the reference's
// "write the invalid-match log and do not match").
std::optional<bool> rte_entry_match(const RteEntry& e, const rtesupport::MatchInfo& m,
                                    const rtesupport::FilterTables& filters, const PolicyContext& ctx);
bool rte_entry_alter(RteEntry& e, const rtesupport::SetInfo& s);

// 13.1: the well-known-community block. True means "suppress", and it is evaluated only when
// `conn_type != None`, i.e. only on export.
bool well_known_community_suppresses(const PathAttrs& attrs, ConnType conn_type);

// 13: the single entry point. `rte` is replaced by the edited copy on every exit AFTER the copy
// is made; on a well-known-community rejection the caller keeps its original entry, because
// that block returns before the copy exists.
bool rte_filter_policy_apply(RteEntryPtr& rte, const FilterSpec& spec, bool rte_received, bool* edited,
                             ConnType conn_type, const PolicyContext& ctx);

}  // namespace netlab::bgp
