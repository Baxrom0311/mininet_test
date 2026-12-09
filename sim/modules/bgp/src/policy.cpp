#include "netlab/bgp/policy.hpp"

#include <algorithm>

namespace netlab::bgp {

namespace {

using rtesupport::AclMatch;
using rtesupport::OverrideAction;

// A prefix list / distribute list, applied the way `Inet_Acl_Apply_Route` is: the ACL layer may
// return an explicit override that outranks the accept/deny the list itself computed (13.4).
bool prefix_list_accepts(const rtesupport::PrefixList& list, const MpPrefix& prefix) {
    rtesupport::Prefix p;
    p.family = prefix.family == AddrFamily::Ipv6 ? rtesupport::Family::Ipv6 : rtesupport::Family::Ipv4;
    p.a4 = prefix.v4;
    p.a6 = prefix.v6;
    p.len = prefix.mask_len;
    OverrideAction override_action = OverrideAction::None;
    const AclMatch m = list.match(p, &override_action);
    bool accepted = m == AclMatch::Permit;
    if (override_action == OverrideAction::Permit) accepted = true;
    if (override_action == OverrideAction::Deny) accepted = false;
    return accepted;
}

}  // namespace

const PathList* PathLists::find(std::string_view name) const {
    const auto it = lists.find(name);
    return it == lists.end() ? nullptr : &it->second;
}

const CommunityList* CommunityLists::find(int number) const {
    const auto it = lists.find(number);
    return it == lists.end() ? nullptr : &it->second;
}

bool PathList::permits(const PathAttrs& attrs, bool head_segment_only) const {
    for (const PathTerm& t : terms) {
        if (!as_path_match(attrs, t.path, t.match_condition, head_segment_only)) continue;
        return t.action == RtmapAction::Permit || t.action == RtmapAction::Default;
    }
    return false;
}

bool community_match(const std::vector<CommunityNumber>& set, MatchCondition condition, const CommunityList& list,
                     bool any_comm) {
    // A route with no community set never matches (13.6.1).
    if (set.empty()) return false;
    for (const CommunityGroup& g : list.groups) {
        if (g.communities.empty()) continue;
        bool hit = false;
        if (condition == MatchCondition::Equals) {
            // The two sets must hold exactly the same communities.
            if (g.communities.size() == set.size()) {
                hit = std::all_of(g.communities.begin(), g.communities.end(),
                                  [&set](CommunityNumber c) { return community_set_contains(set, c); });
            }
        } else if (any_comm) {
            hit = std::any_of(g.communities.begin(), g.communities.end(),
                              [&set](CommunityNumber c) { return community_set_contains(set, c); });
        } else {
            hit = std::all_of(g.communities.begin(), g.communities.end(),
                              [&set](CommunityNumber c) { return community_set_contains(set, c); });
        }
        if (hit) return g.permit;
    }
    return false;
}

// ---- 13.6.1 the match callback ----------------------------------------------------------------

std::optional<bool> rte_entry_match(const RteEntry& e, const rtesupport::MatchInfo& m,
                                    const rtesupport::FilterTables& filters, const PolicyContext& ctx) {
    const PathAttrs& a = e.attrs();
    switch (m.property) {
        case rtesupport::MatchProperty::None:
            return true;  // always matches
        case rtesupport::MatchProperty::IpAddress: {
            if (m.condition == rtesupport::MatchCondition::PrefixList ||
                m.condition == rtesupport::MatchCondition::PrefixOrAccessList) {
                const auto it = filters.prefix_lists.find(m.text);
                if (it == filters.prefix_lists.end()) return false;
                return prefix_list_accepts(it->second, e.dest_prefix);
            }
            // The destination prefix against the configured address and mask.
            if (e.dest_prefix.family == AddrFamily::Ipv6) return false;
            const netaddr::Ipv4Prefix configured{m.address, e.dest_prefix.mask_len};
            return configured.network() == e.dest_prefix.as_v4().network();
        }
        case rtesupport::MatchProperty::AsPath: {
            if (m.condition == rtesupport::MatchCondition::AsPathList) {
                // An array of AS-path lists: any one matching is a match.
                if (ctx.path_lists == nullptr) return false;
                const std::vector<std::string> names = m.text.empty() ? std::vector<std::string>{}
                                                                      : std::vector<std::string>{m.text};
                for (const std::string& n : names) {
                    const PathList* l = ctx.path_lists->find(n);
                    if (l != nullptr && l->permits(a, ctx.dev.as_path_match_head_segment_only)) return true;
                }
                return false;
            }
            MatchCondition cond = MatchCondition::Contains;
            switch (m.condition) {
                case rtesupport::MatchCondition::Contains: cond = MatchCondition::Contains; break;
                case rtesupport::MatchCondition::StartsWith: cond = MatchCondition::StartsWith; break;
                case rtesupport::MatchCondition::EndsWith: cond = MatchCondition::EndsWith; break;
                case rtesupport::MatchCondition::Equals: cond = MatchCondition::Equals; break;
                default: return std::nullopt;
            }
            return as_path_match(a, static_cast<AsNumber>(m.number), cond,
                                 ctx.dev.as_path_match_head_segment_only);
        }
        case rtesupport::MatchProperty::Community: {
            if (ctx.community_lists == nullptr) return false;
            const CommunityList* l = ctx.community_lists->find(static_cast<int>(m.number));
            if (l == nullptr) return false;
            const MatchCondition cond = m.condition == rtesupport::MatchCondition::Equals ? MatchCondition::Equals
                                                                                          : MatchCondition::Contains;
            // `exact` is true only for Equals; otherwise any one community of a group matches.
            return community_match(a.community_set, cond, *l, /*any_comm=*/cond != MatchCondition::Equals);
        }
        case rtesupport::MatchProperty::RedistSourceProtocol:
            // True when the BGP protocol code falls inside one of the configured ranges.
            if (m.numbers.empty()) return false;
            return std::any_of(m.numbers.begin(), m.numbers.end(), [](std::int64_t v) {
                return v == static_cast<std::int64_t>(rtesupport::RouteProto::Bgp) ||
                       v == static_cast<std::int64_t>(rtesupport::RouteProto::Ibgp);
            });
        case rtesupport::MatchProperty::NextHop:
            if (!a.next_hop.is_valid) return false;
            return a.next_hop.family != AddrFamily::Ipv6 && a.next_hop.v4 == m.address;
        case rtesupport::MatchProperty::Metric:
        case rtesupport::MatchProperty::Med:
            // "Metric" means MED, and it is an EQUALITY test only (13.6.1).
            return a.multi_exit_disc == m.number;
        default:
            // Everything else writes the IP layer's "invalid route-map match" log and does not
            // match.
            return std::nullopt;
    }
}

// ---- 13.6.2 the set callback ------------------------------------------------------------------

namespace {

bool apply_number(std::int64_t& target, rtesupport::SetOper oper, std::int64_t value) {
    switch (oper) {
        case rtesupport::SetOper::SetAs: target = value; return true;
        case rtesupport::SetOper::AddTo: target += value; return true;
        case rtesupport::SetOper::SubtractFrom: target -= value; return true;
        case rtesupport::SetOper::Prepend: return false;
    }
    return false;
}

RtmapSetOper to_bgp_oper(rtesupport::SetOper o) {
    switch (o) {
        case rtesupport::SetOper::AddTo: return RtmapSetOper::AddTo;
        case rtesupport::SetOper::SubtractFrom: return RtmapSetOper::SubtractFrom;
        case rtesupport::SetOper::SetAs:
        case rtesupport::SetOper::Prepend: break;
    }
    return RtmapSetOper::SetAs;
}

}  // namespace

bool rte_entry_alter(RteEntry& e, const rtesupport::SetInfo& s) {
    if (!e.path_attrs) return false;
    PathAttrs& a = e.attrs();
    switch (s.attr) {
        case rtesupport::SetAttr::LocalPreference: return apply_number(a.local_pref, s.oper, s.number);
        case rtesupport::SetAttr::Med:
        case rtesupport::SetAttr::Metric: return apply_number(a.multi_exit_disc, s.oper, s.number);
        case rtesupport::SetAttr::Weight: {
            std::int64_t w = e.weight;
            if (!apply_number(w, s.oper, s.number)) return false;
            e.weight = static_cast<int>(w);
            return true;
        }
        case rtesupport::SetAttr::Community: {
            std::vector<CommunityNumber> values;
            values.reserve(s.numbers.size());
            for (std::int64_t v : s.numbers) values.push_back(static_cast<CommunityNumber>(v));
            (void)community_list_array_set(a, to_bgp_oper(s.oper), values);
            return true;
        }
        case rtesupport::SetAttr::NextHop:
            // Set only: the operation is ignored.
            a.next_hop = Addr::v4_of(s.address);
            return true;
        case rtesupport::SetAttr::AsPath: {
            // Prepend only.
            std::vector<AsNumber> as_numbers;
            as_numbers.reserve(s.numbers.size());
            for (std::int64_t v : s.numbers) as_numbers.push_back(static_cast<AsNumber>(v));
            if (as_numbers.empty() && s.number != 0) as_numbers.push_back(static_cast<AsNumber>(s.number));
            as_path_prepend(a, as_numbers);
            return true;
        }
        case rtesupport::SetAttr::Origin:
            // Set only.
            if (s.number < 0 || s.number > 2) return false;
            a.origin = static_cast<PathOrigin>(s.number);
            return true;
        default:
            // Anything else writes the IP layer's "invalid route-map set" log and fails. Note
            // that `DegreeOfPref`, which the BGP-local enum still lists, is deliberately not
            // implemented (13.6.2).
            return false;
    }
}

void register_policy_callbacks(rtesupport::PolicyEngine& engine, const PolicyContext& ctx) {
    const PolicyContext captured = ctx;
    rtesupport::MatchProc match = [captured](const void* obj, const rtesupport::MatchInfo& m,
                                             const rtesupport::FilterTables& filters) {
        return rte_entry_match(*static_cast<const RteEntry*>(obj), m, filters, captured);
    };
    rtesupport::AlterProc alter = [](void* obj, const rtesupport::SetInfo& s) {
        return rte_entry_alter(*static_cast<RteEntry*>(obj), s);
    };
    rtesupport::PrintProc print = [](const void* obj) {
        const auto* e = static_cast<const RteEntry*>(obj);
        return e->dest_prefix.to_string();
    };
    engine.register_protocol(static_cast<std::int32_t>(rtesupport::RouteProto::Bgp), match, alter, print);
    engine.register_protocol(static_cast<std::int32_t>(rtesupport::RouteProto::Ibgp), match, alter, print);
}

// ---- 13.1 the well-known communities ----------------------------------------------------------

bool well_known_community_suppresses(const PathAttrs& attrs, ConnType conn_type) {
    if (conn_type == ConnType::None || attrs.community_set.empty()) return false;
    if (community_set_contains(attrs.community_set, kNoAdvertise)) return true;
    if (community_set_contains(attrs.community_set, kNoExport) && conn_type == ConnType::Ebgp) return true;
    // NO_EXPORT_SUBCONFED rejects towards ANY non-iBGP peer, Confed_Ebgp included, which is what
    // RFC 3065 asks for.
    if (community_set_contains(attrs.community_set, kNoExportSubconfed) && conn_type != ConnType::Ibgp) return true;
    return false;
}

// ---- 13 the single entry point ----------------------------------------------------------------

bool rte_filter_policy_apply(RteEntryPtr& rte, const FilterSpec& spec, bool rte_received, bool* edited,
                             ConnType conn_type, const PolicyContext& ctx) {
    if (edited != nullptr) *edited = false;
    if (!rte) return false;
    // 13.1: before any configured policy, and only on export. These three exits happen BEFORE
    // the copy exists, so the caller keeps its original entry and still owns it.
    if (well_known_community_suppresses(rte->attrs(), conn_type)) return false;

    RteEntryPtr copy = rte_entry_copy(*rte);
    const RteEntry* match_target = rte.get();
    bool accepted = true;
    bool was_edited = false;

    const auto apply_route_map = [&]() {
        if (ctx.engine == nullptr) return true;
        const rtesupport::RouteMapEntry* map = ctx.engine->maps().find(spec.route_map);
        const auto r = ctx.engine->apply_to_route(map, match_target, copy.get(), /*redist=*/true,
                                                  static_cast<std::int32_t>(rtesupport::RouteProto::Bgp),
                                                  static_cast<std::int32_t>(rtesupport::RouteProto::Bgp));
        was_edited = r.edited;
        return rtesupport::PolicyEngine::action_permits(r.action);
    };
    const auto apply_path_filter = [&]() {
        if (ctx.path_lists == nullptr) return false;
        const PathList* l = ctx.path_lists->find(spec.path_filter);
        if (l == nullptr) return false;
        return l->permits(rte->attrs(), ctx.dev.as_path_match_head_segment_only);
    };
    const auto apply_pre_filter = [&]() {
        if (ctx.engine == nullptr) return false;
        const auto it = ctx.engine->filters().prefix_lists.find(spec.pre_filter);
        if (it == ctx.engine->filters().prefix_lists.end()) return false;
        return prefix_list_accepts(it->second, rte->dest_prefix);
    };

    // 13.2: an `else if` chain, so exactly one kind runs, and the order is reversed outbound.
    if (rte_received) {
        if (!spec.route_map.empty()) {
            accepted = apply_route_map();
        } else if (!spec.path_filter.empty()) {
            accepted = apply_path_filter();
        } else if (!spec.pre_filter.empty()) {
            accepted = apply_pre_filter();
        }
    } else {
        if (!spec.pre_filter.empty()) {
            accepted = apply_pre_filter();
        } else if (!spec.path_filter.empty()) {
            accepted = apply_path_filter();
        } else if (!spec.route_map.empty()) {
            accepted = apply_route_map();
        }
    }

    // 13.3: the copy replaces the caller's route on EVERY exit from here, even when nothing was
    // edited and even when a filter rejected it.
    rte = std::move(copy);
    if (edited != nullptr) *edited = was_edited;
    return accepted;
}

}  // namespace netlab::bgp
