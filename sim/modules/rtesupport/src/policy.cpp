#include "netlab/rtesupport/policy.hpp"

#include <algorithm>
#include <format>

namespace netlab::rtesupport {

// ---- filters ----------------------------------------------------------------------------------

AclMatch PrefixList::match(const Prefix& p, OverrideAction* override_out) const {
    for (const PrefixListEntry& e : entries) {
        // An entry matches a prefix whose network part equals `network` masked to `net_length`
        // and whose own length lies in [ge, le]; an unset ge/le pair means exactly net_length
        // (spec 15.6).
        const netaddr::Ipv4Prefix key{e.network, e.net_length};
        if (p.family != Family::Ipv4) continue;
        if (netaddr::Ipv4Prefix{p.a4, e.net_length}.network() != key.network()) continue;
        const unsigned lo = e.ge.value_or(e.net_length);
        const unsigned hi = e.le.value_or(e.ge.has_value() ? 32u : e.net_length);
        if (p.len < lo || p.len > hi) continue;
        if (override_out != nullptr) *override_out = e.override_action;
        return e.action;
    }
    return AclMatch::NoMatch;
}

bool StandardAclEntry::matches(netaddr::Ipv4Address a) const {
    const std::uint32_t mask = ~wildcard.value();
    return (a.value() & mask) == (addr.value() & mask);
}

AclMatch StandardAcl::match(netaddr::Ipv4Address a) const {
    for (const StandardAclEntry& e : entries) {
        if (e.matches(a)) return e.action;
    }
    return AclMatch::NoMatch;
}

bool PortSpec::matches(std::uint32_t port) const {
    switch (opcode) {
        case PortOpcode::None: return true;
        case PortOpcode::NotEqual: return port != low;
        case PortOpcode::Equal: return port == low || (high > low && port >= low && port <= high);
        case PortOpcode::GreaterThan: return port > low;
        case PortOpcode::LessThan: return port < low;
    }
    return true;
}

AclMatch ExtendedAcl::match(const PolicyPacket& pk) const {
    for (const ExtendedAclEntry& e : entries) {
        if (e.protocol >= 0 && e.protocol != pk.protocol) continue;
        const std::uint32_t smask = ~e.src_wildcard.value();
        if ((pk.src.value() & smask) != (e.src.value() & smask)) continue;
        const std::uint32_t dmask = ~e.dest_wildcard.value();
        if ((pk.dest.value() & dmask) != (e.dest.value() & dmask)) continue;
        if (e.tos >= 0 && static_cast<std::uint32_t>(e.tos) != pk.tos) continue;
        if (e.precedence >= 0 && static_cast<std::uint32_t>(e.precedence) != pk.precedence) continue;
        if (e.dscp >= 0 && static_cast<std::uint32_t>(e.dscp) != pk.dscp) continue;
        if (!e.src_port.matches(pk.src_port)) continue;
        if (!e.dest_port.matches(pk.dest_port)) continue;
        return e.action;
    }
    return AclMatch::NoMatch;
}

AclMatch AsPathList::match(const std::vector<std::int64_t>& as_path) const {
    for (const auto& term : terms) {
        if (term.empty()) continue;
        if (std::search(as_path.begin(), as_path.end(), term.begin(), term.end()) != as_path.end()) {
            return AclMatch::Permit;
        }
    }
    return terms.empty() ? AclMatch::NoMatch : AclMatch::Deny;
}

AclMatch CommunityList::match(const std::vector<std::int64_t>& communities) const {
    for (const auto& group : groups) {
        if (group.empty()) continue;
        const bool all = std::all_of(group.begin(), group.end(), [&communities](std::int64_t c) {
            return std::find(communities.begin(), communities.end(), c) != communities.end();
        });
        if (all) return AclMatch::Permit;
    }
    return groups.empty() ? AclMatch::NoMatch : AclMatch::Deny;
}

// ---- route maps -------------------------------------------------------------------------------

RouteMapEntry& RouteMapTable::add(RouteMapEntry e) {
    const std::string label = e.label;
    auto [it, inserted] = maps_.insert_or_assign(label, std::move(e));
    (void)inserted;
    return it->second;
}

const RouteMapEntry* RouteMapTable::find(std::string_view label) const {
    const auto it = maps_.find(label);
    return it == maps_.end() ? nullptr : &it->second;
}

// ---- the default callbacks over PolicyRoute ---------------------------------------------------

namespace {

std::optional<bool> match_generic(const PolicyRoute& r, const MatchInfo& m, const FilterTables& f) {
    auto cmp_number = [&m](std::int64_t value) -> bool {
        switch (m.condition) {
            case MatchCondition::Equals: return value == m.number;
            case MatchCondition::NotEquals: return value != m.number;
            case MatchCondition::LessThan: return value < m.number;
            case MatchCondition::GreaterThan: return value > m.number;
            case MatchCondition::IsOneOf:
                return std::find(m.numbers.begin(), m.numbers.end(), value) != m.numbers.end();
            case MatchCondition::IsNotOneOf:
                return std::find(m.numbers.begin(), m.numbers.end(), value) == m.numbers.end();
            default: return value == m.number;
        }
    };
    switch (m.property) {
        case MatchProperty::IpAddress: {
            if (m.condition == MatchCondition::PrefixList || m.condition == MatchCondition::PrefixOrAccessList) {
                const auto it = f.prefix_lists.find(m.text);
                if (it == f.prefix_lists.end()) return std::nullopt;
                return it->second.match(r.prefix) == AclMatch::Permit;
            }
            if (m.condition == MatchCondition::ExtendedAcl) {
                const auto it = f.standard_acls.find(m.text);
                if (it == f.standard_acls.end()) return std::nullopt;
                return it->second.match(r.prefix.a4) == AclMatch::Permit;
            }
            return r.prefix.a4 == m.address;
        }
        case MatchProperty::NextHop: return r.next_hop.a4 == m.address;
        case MatchProperty::Metric: return cmp_number(static_cast<std::int64_t>(r.metric));
        case MatchProperty::RouteTag: return cmp_number(r.route_tag);
        case MatchProperty::RedistSourceProtocol: return cmp_number(r.src_proto);
        case MatchProperty::Interface: return cmp_number(r.out_iface);
        case MatchProperty::Med: return cmp_number(r.med);
        case MatchProperty::Origin: return cmp_number(r.origin);
        case MatchProperty::RouteType: return cmp_number(r.route_type);
        case MatchProperty::AsPathLength: return cmp_number(static_cast<std::int64_t>(r.as_path.size()));
        case MatchProperty::AsPath: {
            const auto it = f.as_path_lists.find(m.text);
            if (it == f.as_path_lists.end()) return std::nullopt;
            return it->second.match(r.as_path) == AclMatch::Permit;
        }
        case MatchProperty::Community: {
            const auto it = f.community_lists.find(m.text);
            if (it == f.community_lists.end()) return std::nullopt;
            return it->second.match(r.communities) == AclMatch::Permit;
        }
        default: return std::nullopt;
    }
}

}  // namespace

MatchProc default_match_proc() {
    return [](const void* obj, const MatchInfo& m, const FilterTables& f) -> std::optional<bool> {
        if (obj == nullptr) return std::nullopt;
        return match_generic(*static_cast<const PolicyRoute*>(obj), m, f);
    };
}

AlterProc default_alter_proc() {
    return [](void* obj, const SetInfo& s) -> bool {
        if (obj == nullptr) return false;
        auto& r = *static_cast<PolicyRoute*>(obj);
        auto apply = [&s](std::int64_t& field) {
            switch (s.oper) {
                case SetOper::SetAs: field = s.number; break;
                case SetOper::AddTo: field += s.number; break;
                case SetOper::SubtractFrom: field -= s.number; break;
                case SetOper::Prepend: field = s.number; break;
            }
        };
        switch (s.attr) {
            case SetAttr::Metric:
                if (s.oper == SetOper::AddTo) {
                    r.metric += static_cast<double>(s.number);
                } else if (s.oper == SetOper::SubtractFrom) {
                    r.metric -= static_cast<double>(s.number);
                } else {
                    r.metric = static_cast<double>(s.number);
                }
                return true;
            case SetAttr::RouteTag: apply(r.route_tag); return true;
            case SetAttr::LocalPreference: apply(r.local_pref); return true;
            case SetAttr::Med: apply(r.med); return true;
            case SetAttr::Weight: apply(r.weight); return true;
            case SetAttr::MetricType: r.metric_type = static_cast<std::int32_t>(s.number); return true;
            case SetAttr::Origin: r.origin = static_cast<std::int32_t>(s.number); return true;
            case SetAttr::NextHop:
            case SetAttr::DefaultNextHop: r.next_hop = Address::v4(s.address); return true;
            case SetAttr::Interface:
            case SetAttr::DefaultInterface: r.out_iface = static_cast<std::int32_t>(s.number); return true;
            case SetAttr::Community:
                if (s.oper == SetOper::SetAs) {
                    r.communities = s.numbers;
                } else {
                    for (std::int64_t c : s.numbers) r.communities.push_back(c);
                }
                return true;
            case SetAttr::AsPath:
                if (s.oper == SetOper::Prepend) {
                    r.as_path.insert(r.as_path.begin(), s.numbers.begin(), s.numbers.end());
                } else {
                    r.as_path = s.numbers;
                }
                return true;
            default: return false;
        }
    };
}

PrintProc default_print_proc() {
    return [](const void* obj) -> std::string {
        if (obj == nullptr) return {};
        const auto& r = *static_cast<const PolicyRoute*>(obj);
        return std::format("{} via {} metric {}", r.prefix.to_string(), r.next_hop.to_string(), r.metric);
    };
}

// ---- the engine -------------------------------------------------------------------------------

PolicyEngine::PolicyEngine() {
    // The route table registers the callbacks for Directly Connected at creation time and the
    // static package registers its own for code 7 (spec 15.8).
    register_protocol(static_cast<std::int32_t>(RouteProto::DirectlyConnected), default_match_proc(),
                      default_alter_proc(), default_print_proc());
    register_protocol(static_cast<std::int32_t>(RouteProto::Static), default_match_proc(), default_alter_proc(),
                      default_print_proc());
}

void PolicyEngine::register_protocol(std::int32_t proto_code, MatchProc m, AlterProc a, PrintProc p) {
    procs_[proto_code] = Procs{std::move(m), std::move(a), std::move(p)};
}

bool PolicyEngine::has_protocol(std::int32_t proto_code) const { return procs_.contains(proto_code); }

const PolicyEngine::Procs* PolicyEngine::procs_of(std::int32_t proto_code) const {
    const auto it = procs_.find(proto_code);
    return it == procs_.end() ? nullptr : &it->second;
}

bool PolicyEngine::validate(const MatchInfo& m) const {
    auto fail = [this](ConfigError e, std::string_view what) {
        if (errors_) errors_(e, what);
        return false;
    };
    if (m.property == MatchProperty::None || m.property == MatchProperty::NotApplicable) {
        return fail(ConfigError::InvalidMatchProperty, "match property");
    }
    switch (m.condition) {
        case MatchCondition::PrefixList:
        case MatchCondition::PrefixOrAccessList:
            if (m.property != MatchProperty::IpAddress && m.property != MatchProperty::NextHop) {
                return fail(ConfigError::InvalidCombination, "prefix list on a non-address property");
            }
            if (!filters_.prefix_lists.contains(m.text)) return fail(ConfigError::InvalidFilterName, m.text);
            return true;
        case MatchCondition::AsPathList:
            if (!filters_.as_path_lists.contains(m.text)) return fail(ConfigError::InvalidFilterName, m.text);
            return true;
        case MatchCondition::CommunityList:
            if (!filters_.community_lists.contains(m.text)) return fail(ConfigError::InvalidFilterName, m.text);
            return true;
        case MatchCondition::ExtendedAcl:
            if (!filters_.extended_acls.contains(m.text) && !filters_.standard_acls.contains(m.text)) {
                return fail(ConfigError::InvalidFilterName, m.text);
            }
            return true;
        default: return true;
    }
}

bool PolicyEngine::term_match(const RouteMapTerm& term, const void* orig, const Procs* match_procs,
                              OverrideAction& override_out) const {
    override_out = OverrideAction::None;
    // A term with no match statements matches by default (spec 15.5).
    if (term.match_info.empty()) return true;
    // The match statements of one term are ANDed, and evaluation stops at the first false.
    for (const MatchInfo& m : term.match_info) {
        // A prefix-list entry can carry an override action, which REPLACES the term's own action.
        if (m.property == MatchProperty::IpAddress &&
            (m.condition == MatchCondition::PrefixList || m.condition == MatchCondition::PrefixOrAccessList)) {
            const auto it = filters_.prefix_lists.find(m.text);
            if (it != filters_.prefix_lists.end() && orig != nullptr) {
                OverrideAction ov = OverrideAction::None;
                const auto* route = static_cast<const PolicyRoute*>(orig);
                const AclMatch r = it->second.match(route->prefix, &ov);
                if (ov != OverrideAction::None) override_out = ov;
                if (r != AclMatch::Permit) return false;
                continue;
            }
        }
        std::optional<bool> ok;
        if (match_procs != nullptr && match_procs->match) ok = match_procs->match(orig, m, filters_);
        if (!ok.has_value()) return false;
        if (!*ok) return false;
    }
    return true;
}

bool PolicyEngine::term_set(const RouteMapTerm& term, void* target, const Procs* alter_procs) const {
    bool edited = false;
    if (alter_procs == nullptr || !alter_procs->alter) return false;
    for (const SetInfo& s : term.set_info) {
        if (alter_procs->alter(target, s)) edited = true;
    }
    return edited;
}

PolicyEngine::ApplyResult PolicyEngine::apply_to_route(const RouteMapEntry* map, const void* orig, void* neu,
                                                       bool redist, std::int32_t src_proto,
                                                       std::int32_t dest_proto) const {
    std::vector<const RouteMapEntry*> entered;
    return apply_chain(map, orig, neu, redist, src_proto, dest_proto, entered);
}

PolicyEngine::ApplyResult PolicyEngine::apply_chain(const RouteMapEntry* map, const void* orig, void* neu,
                                                    bool redist, std::int32_t src_proto, std::int32_t dest_proto,
                                                    std::vector<const RouteMapEntry*>& entered) const {
    ApplyResult out;
    // An unknown map passes everything (spec 15.5).
    if (map == nullptr) {
        out.action = TermAction::Permit;
        return out;
    }
    const Procs* match_procs = procs_of(src_proto);
    const Procs* alter_procs = procs_of(dest_proto);
    if (match_procs == nullptr) match_procs = procs_of(static_cast<std::int32_t>(RouteProto::Static));
    if (alter_procs == nullptr) alter_procs = procs_of(static_cast<std::int32_t>(RouteProto::Static));

    TermAction action = TermAction::NoAction;
    for (const RouteMapTerm& term : map->term_array) {
        OverrideAction override_action = OverrideAction::None;
        const bool matched = term_match(term, orig, match_procs, override_action);
        action = override_action == OverrideAction::None ? term.action
                                                        : static_cast<TermAction>(static_cast<std::int32_t>(
                                                              override_action));
        if (!matched) {
            action = TermAction::NoAction;
            continue;
        }
        out.term = &term;
        if (action != TermAction::Deny) {
            // The set clauses are applied to the NEW route when redistributing (or when the
            // caller passed a copy), otherwise in place on the original -- which is the
            // peer-to-peer advertising case. They are applied even on a `next term` action.
            void* target = (redist || neu != nullptr) ? neu : const_cast<void*>(orig);
            if (target != nullptr) out.edited = term_set(term, target, alter_procs);
        }
        if (action == TermAction::NextTerm) continue;
        break;
    }
    if (action == TermAction::NextMap) {
        const RouteMapEntry* next = maps_.find(map->next_label);
        // Deviation 22.23: the real model recurses with no visited set and no depth bound, so a
        // cyclic `next map` chain -- a map naming itself is enough -- overflows the stack. We
        // report the configuration error and stop the chain instead.
        if (next != nullptr && std::find(entered.begin(), entered.end(), next) != entered.end()) {
            if (errors_) errors_(ConfigError::RouteMapNextLoop, map->next_label);
            out.action = TermAction::NoAction;
            return out;
        }
        entered.push_back(map);
        ApplyResult deeper = apply_chain(next, orig, neu, redist, src_proto, dest_proto, entered);
        entered.pop_back();
        deeper.edited = deeper.edited || out.edited;
        return deeper;
    }
    out.action = action;
    return out;
}

bool PolicyEngine::route_permitted(const RouteMapEntry* map, const void* orig, void* neu, bool redist,
                                   std::int32_t src_proto, std::int32_t dest_proto) const {
    return action_permits(apply_to_route(map, orig, neu, redist, src_proto, dest_proto).action);
}

PolicyEngine::PacketResult PolicyEngine::apply_to_packet(std::string_view map_label, const PolicyPacket& pk) const {
    PacketResult out;
    const RouteMapEntry* map = maps_.find(map_label);
    if (map == nullptr) return out;  // normal lookup
    for (const RouteMapTerm& term : map->term_array) {
        bool matched = term.match_info.empty();
        if (!matched) {
            matched = true;
            for (const MatchInfo& m : term.match_info) {
                bool ok = false;
                switch (m.property) {
                    case MatchProperty::IpAddress:
                    case MatchProperty::SourceIpAddress: {
                        if (m.condition == MatchCondition::ExtendedAcl) {
                            const auto it = filters_.extended_acls.find(m.text);
                            ok = it != filters_.extended_acls.end() && it->second.match(pk) == AclMatch::Permit;
                        } else {
                            const auto it = filters_.standard_acls.find(m.text);
                            ok = it != filters_.standard_acls.end() && it->second.match(pk.src) == AclMatch::Permit;
                        }
                        break;
                    }
                    case MatchProperty::DestinationIpAddress: {
                        const auto it = filters_.standard_acls.find(m.text);
                        ok = it != filters_.standard_acls.end() && it->second.match(pk.dest) == AclMatch::Permit;
                        break;
                    }
                    case MatchProperty::PacketLength:
                        ok = m.condition == MatchCondition::GreaterThan
                                 ? pk.length > static_cast<std::uint64_t>(m.number)
                                 : (m.condition == MatchCondition::LessThan
                                        ? pk.length < static_cast<std::uint64_t>(m.number)
                                        : pk.length == static_cast<std::uint64_t>(m.number));
                        break;
                    case MatchProperty::IpProtocol: ok = pk.protocol == static_cast<std::int32_t>(m.number); break;
                    case MatchProperty::Port: ok = pk.dest_port == static_cast<std::uint32_t>(m.number); break;
                    case MatchProperty::SourcePort: ok = pk.src_port == static_cast<std::uint32_t>(m.number); break;
                    case MatchProperty::DestinationPort:
                        ok = pk.dest_port == static_cast<std::uint32_t>(m.number);
                        break;
                    case MatchProperty::Interface: ok = pk.in_iface == static_cast<std::int32_t>(m.number); break;
                    default: ok = false; break;
                }
                if (!ok) {
                    matched = false;
                    break;
                }
            }
        }
        if (!matched) continue;
        out.matched = true;
        out.permitted = term.action != TermAction::Deny && term.action != TermAction::Reject &&
                        term.action != TermAction::Discard;
        if (!out.permitted) return out;
        for (const SetInfo& s : term.set_info) {
            switch (s.attr) {
                case SetAttr::NextHop:
                    out.next_hop = s.address;
                    out.mode = LookupMode::Bypass;
                    break;
                case SetAttr::Interface:
                    out.out_iface = static_cast<std::int32_t>(s.number);
                    out.mode = LookupMode::Bypass;
                    break;
                case SetAttr::DefaultNextHop:
                    out.next_hop = s.address;
                    if (out.mode != LookupMode::Bypass) out.mode = LookupMode::WithoutDefaults;
                    break;
                case SetAttr::DefaultInterface:
                    out.out_iface = static_cast<std::int32_t>(s.number);
                    if (out.mode != LookupMode::Bypass) out.mode = LookupMode::WithoutDefaults;
                    break;
                default: break;
            }
        }
        if (term.action == TermAction::NextTerm) continue;
        break;
    }
    return out;
}

}  // namespace netlab::rtesupport
