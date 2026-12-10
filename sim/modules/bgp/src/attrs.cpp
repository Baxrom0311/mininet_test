#include "netlab/bgp/attrs.hpp"

#include <algorithm>
#include <charconv>

namespace netlab::bgp {

// ---- Addr -------------------------------------------------------------------------------------

bool Addr::is_v4_mapped() const {
    return is_valid && family == AddrFamily::Ipv6 && v6.is_ipv4_mapped();
}

bool Addr::is_v4_compatible() const {
    if (!is_valid || family != AddrFamily::Ipv6) return false;
    // ::a.b.c.d with a non-zero low word and no 0xFFFF marker.
    return v6.hi() == 0 && (v6.lo() >> 32) == 0 && (v6.lo() & 0xFFFFFFFFull) != 0;
}

netaddr::Ipv4Address Addr::embedded_v4() const {
    if (family == AddrFamily::Ipv6) {
        return netaddr::Ipv4Address{static_cast<std::uint32_t>(v6.lo() & 0xFFFFFFFFull)};
    }
    return v4;
}

Addr Addr::v4_mapped(netaddr::Ipv4Address a) { return v6_of(netaddr::Ipv6Address::ipv4_mapped(a)); }

Addr Addr::v4_compatible(netaddr::Ipv4Address a) { return v6_of(netaddr::Ipv6Address{0, a.value()}); }

std::string Addr::to_string() const {
    if (!is_valid) return "<invalid>";
    return family == AddrFamily::Ipv6 ? v6.to_string() : v4.to_string();
}

std::strong_ordering operator<=>(const Addr& a, const Addr& b) {
    if (auto c = a.is_valid <=> b.is_valid; c != std::strong_ordering::equal) return c;
    if (auto c = a.family <=> b.family; c != std::strong_ordering::equal) return c;
    if (a.family == AddrFamily::Ipv6) return a.v6 <=> b.v6;
    return a.v4 <=> b.v4;
}

// ---- MpPrefix ---------------------------------------------------------------------------------

std::string MpPrefix::to_string() const {
    std::string out;
    if (family == AddrFamily::Vpnv4) out += std::to_string(route_distinguisher) + ":";
    out += family == AddrFamily::Ipv6 ? v6.to_string() : v4.to_string();
    out += "/" + std::to_string(mask_len);
    return out;
}

std::strong_ordering operator<=>(const MpPrefix& a, const MpPrefix& b) {
    if (auto c = a.family <=> b.family; c != std::strong_ordering::equal) return c;
    if (a.family == AddrFamily::Ipv6) {
        if (auto c = a.v6 <=> b.v6; c != std::strong_ordering::equal) return c;
    } else {
        if (auto c = a.v4 <=> b.v4; c != std::strong_ordering::equal) return c;
    }
    if (auto c = a.mask_len <=> b.mask_len; c != std::strong_ordering::equal) return c;
    return a.route_distinguisher <=> b.route_distinguisher;
}

PrefixOverlap ip_prefix_compare(const MpPrefix& a, const MpPrefix& b) {
    if (a.family != b.family || a.route_distinguisher != b.route_distinguisher) return PrefixOverlap::NoOverlap;
    const unsigned shorter = std::min(a.mask_len, b.mask_len);
    if (a.family == AddrFamily::Ipv6) {
        const netaddr::Ipv6Prefix pa{a.v6, shorter};
        const netaddr::Ipv6Prefix pb{b.v6, shorter};
        if (pa.network() != pb.network()) return PrefixOverlap::NoOverlap;
    } else {
        const netaddr::Ipv4Prefix pa{a.v4, shorter};
        const netaddr::Ipv4Prefix pb{b.v4, shorter};
        if (pa.network() != pb.network()) return PrefixOverlap::NoOverlap;
    }
    if (a.mask_len == b.mask_len) return PrefixOverlap::Identical;
    return a.mask_len > b.mask_len ? PrefixOverlap::AMoreSpecific : PrefixOverlap::BMoreSpecific;
}

// ---- 8.3 default path attributes --------------------------------------------------------------

PathAttrs default_path_attrs_create(PathOrigin origin) {
    PathAttrs a;
    a.origin = origin;
    // One empty As_Sequence segment, length 0, no value array. Everything downstream relies on
    // this segment existing: it is why `first_as_in_path_get` answers 0 for a locally originated
    // route and why a confederation prepend produces a SECOND segment (10.3, 10.4).
    a.as_path_list.push_back(PathSegment{PathSegType::AsSequence, {}});
    a.as_path_length = 0;
    a.next_hop = Addr::zero_v4();
    // BGPC_IGP_LOCAL_PREF and BGPC_DEFAULT_LOCAL_PREF are both 100, so the reference's branch on
    // the origin has no observable effect; the value is 100 either way.
    a.local_pref = origin == PathOrigin::Igp ? BGPC_IGP_LOCAL_PREF : BGPC_DEFAULT_LOCAL_PREF;
    a.multi_exit_disc = BGPC_DEFAULT_MULTI_EXIT_DISC;
    a.originator_id = netaddr::Ipv4Address{};
    return a;
}

// ---- 8.2 AS_PATH ------------------------------------------------------------------------------

void local_as_add(PathAttrs& attrs, AsNumber as, PathSegType seg_type) {
    if (attrs.as_path_list.empty() || attrs.as_path_list.back().segment_type != seg_type) {
        attrs.as_path_list.push_back(PathSegment{seg_type, {}});
    }
    PathSegment& seg = attrs.as_path_list.back();
    seg.segment_value_array.insert(seg.segment_value_array.begin(), as);
    if (seg_type == PathSegType::AsSequence || seg_type == PathSegType::AsSet) ++attrs.as_path_length;
}

int as_path_length_get(const std::vector<PathSegment>& segs, bool unique) {
    int length = 0;
    for (const PathSegment& s : segs) {
        if (is_set_segment(s.segment_type)) {
            length += 1;
        } else if (unique) {
            AsNumber prev = -1;
            for (AsNumber as : s.segment_value_array) {
                if (as != prev) {
                    ++length;
                    prev = as;
                }
            }
        } else {
            length += static_cast<int>(s.segment_length());
        }
    }
    return length;
}

std::string as_path_str_create(const PathAttrs& attrs) {
    std::string out;
    for (auto it = attrs.as_path_list.rbegin(); it != attrs.as_path_list.rend(); ++it) {
        const bool set = is_set_segment(it->segment_type);
        if (set) {
            if (!out.empty()) out += " ";
            out += "{";
        }
        for (std::size_t i = 0; i < it->segment_value_array.size(); ++i) {
            if (!out.empty() && out.back() != '{') out += " ";
            out += std::to_string(it->segment_value_array[i]);
        }
        if (set) out += "}";
    }
    return out;
}

namespace {

bool segment_contains(const PathSegment& s, AsNumber as) {
    return std::find(s.segment_value_array.begin(), s.segment_value_array.end(), as) !=
           s.segment_value_array.end();
}

bool positional_match(const PathSegment& s, AsNumber as, MatchCondition cond) {
    if (s.empty()) return false;
    switch (cond) {
        case MatchCondition::Equals:
        case MatchCondition::StartsWith: return s.segment_value_array.front() == as;
        case MatchCondition::EndsWith: return s.segment_value_array.back() == as;
        case MatchCondition::Contains: return segment_contains(s, as);
    }
    return false;
}

}  // namespace

bool as_path_match(const PathAttrs& attrs, AsNumber as, MatchCondition cond, bool head_segment_only) {
    for (const PathSegment& s : attrs.as_path_list) {
        if (cond == MatchCondition::Contains) {
            if (segment_contains(s, as)) return true;
            continue;
        }
        if (head_segment_only) {
            // The reference returns from inside the first iteration (18.5 row 43), so an empty
            // head segment ends the search with "no match" even when a later segment would hit.
            return positional_match(s, as, cond);
        }
        if (positional_match(s, as, cond)) return true;
    }
    return false;
}

bool as_path_match(const PathAttrs& attrs, AsNumber as, PathMatchCondition cond, bool head_segment_only) {
    MatchCondition c = MatchCondition::Contains;
    switch (cond) {
        case PathMatchCondition::Contains: c = MatchCondition::Contains; break;
        case PathMatchCondition::StartsWith: c = MatchCondition::StartsWith; break;
        case PathMatchCondition::EndsWith: c = MatchCondition::EndsWith; break;
    }
    return as_path_match(attrs, as, c, head_segment_only);
}

AsNumber first_as_in_path_get(const PathAttrs& attrs) {
    if (attrs.as_path_list.empty()) return BGPC_DEFAULT_AS_NUMBER;
    const PathSegment& head = attrs.as_path_list.front();
    if (head.segment_length() == 0) return BGPC_DEFAULT_AS_NUMBER;
    return head.segment_value_array.front();
}

std::vector<std::int64_t> as_path_flatten(const PathAttrs& attrs) {
    std::vector<std::int64_t> out;
    for (auto it = attrs.as_path_list.rbegin(); it != attrs.as_path_list.rend(); ++it) {
        for (AsNumber as : it->segment_value_array) out.push_back(as);
    }
    return out;
}

bool confed_path_segments_remove(PathAttrs& attrs) {
    const std::size_t before = attrs.as_path_list.size();
    std::erase_if(attrs.as_path_list,
                  [](const PathSegment& s) { return is_confed_segment(s.segment_type); });
    if (attrs.as_path_list.size() == before) return false;
    // The cached length never counted the confederation segments, so it does not change.
    return true;
}

// ---- 8.6 route-reflector attributes -----------------------------------------------------------

void local_cluster_id_add(PathAttrs& attrs, netaddr::Ipv4Address cluster_id) {
    attrs.cluster_list.insert(attrs.cluster_list.begin(), cluster_id);
}

bool cluster_attrs_remove(PathAttrs& attrs) {
    const bool changed = !attrs.originator_id.is_unspecified() || !attrs.cluster_list.empty();
    attrs.originator_id = netaddr::Ipv4Address{};
    attrs.cluster_list.clear();
    return changed;
}

bool cluster_id_find(const std::vector<netaddr::Ipv4Address>& list, netaddr::Ipv4Address id) {
    return std::find(list.begin(), list.end(), id) != list.end();
}

// ---- 8.8 AS override --------------------------------------------------------------------------

bool rte_entry_as_override(std::vector<PathSegment>& segs, AsNumber peer_as, AsNumber my_as) {
    bool changed = false;
    for (PathSegment& s : segs) {
        for (AsNumber& as : s.segment_value_array) {
            if (as == peer_as) {
                as = my_as;
                changed = true;
            }
        }
    }
    return changed;
}

void as_path_prepend(PathAttrs& attrs, std::span<const AsNumber> as_numbers) {
    for (AsNumber as : as_numbers) local_as_add(attrs, as, PathSegType::AsSequence);
}

// ---- 8.5 communities --------------------------------------------------------------------------

bool community_set_contains(const std::vector<CommunityNumber>& set, CommunityNumber v) {
    return std::find(set.begin(), set.end(), v) != set.end();
}

bool community_set_apply(PathAttrs& attrs, RtmapSetOper oper, CommunityNumber v) {
    switch (oper) {
        case RtmapSetOper::SetAs: {
            const bool changed = attrs.community_set.size() != 1 || attrs.community_set.front() != v;
            attrs.community_set.assign(1, v);
            return changed;
        }
        case RtmapSetOper::AddTo: {
            if (community_set_contains(attrs.community_set, v)) return false;
            attrs.community_set.push_back(v);
            return true;
        }
        case RtmapSetOper::SubtractFrom: {
            const std::size_t before = attrs.community_set.size();
            std::erase(attrs.community_set, v);
            return attrs.community_set.size() != before;
        }
    }
    return false;
}

bool community_list_array_set(PathAttrs& attrs, RtmapSetOper oper, std::span<const CommunityNumber> values) {
    bool changed = false;
    if (oper == RtmapSetOper::SetAs) {
        std::vector<CommunityNumber> neu(values.begin(), values.end());
        changed = neu != attrs.community_set;
        attrs.community_set = std::move(neu);
        return changed;
    }
    for (CommunityNumber v : values) changed = community_set_apply(attrs, oper, v) || changed;
    return changed;
}

bool communities_remove(PathAttrs& attrs) {
    if (attrs.community_set.empty()) return false;
    attrs.community_set.clear();
    return true;
}

bool specific_communities_remove(std::vector<CommunityNumber>& set, bool ext) {
    const std::size_t before = set.size();
    std::erase_if(set, [ext](CommunityNumber c) { return ip_acl_comm_is_ext(c) == ext; });
    return set.size() != before;
}

std::size_t count_communities(const std::vector<CommunityNumber>& set, bool ext) {
    return static_cast<std::size_t>(
        std::count_if(set.begin(), set.end(), [ext](CommunityNumber c) { return ip_acl_comm_is_ext(c) == ext; }));
}

// ---- 14.3 route-file AS paths -----------------------------------------------------------------

bool as_path_parse(std::string_view s, PathAttrs& attrs) {
    // Everything from the first '.' on is the AS_SET part, which is discarded because
    // aggregation is unsupported (12.3).
    if (const auto dot = s.find('.'); dot != std::string_view::npos) s = s.substr(0, dot);
    attrs.as_path_list.assign(1, PathSegment{PathSegType::AsSequence, {}});
    attrs.as_path_length = 0;
    // Trim surrounding blanks so " 100, 200 " parses.
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    if (s.empty()) return true;
    PathSegment& seg = attrs.as_path_list.front();
    std::size_t pos = 0;
    while (pos <= s.size()) {
        const std::size_t comma = s.find(',', pos);
        std::string_view tok = s.substr(pos, comma == std::string_view::npos ? std::string_view::npos : comma - pos);
        while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t')) tok.remove_prefix(1);
        while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\t')) tok.remove_suffix(1);
        if (tok.empty()) return false;
        AsNumber as = 0;
        const auto r = std::from_chars(tok.data(), tok.data() + tok.size(), as);
        if (r.ec != std::errc{} || r.ptr != tok.data() + tok.size()) return false;
        seg.segment_value_array.push_back(as);
        ++attrs.as_path_length;
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    return true;
}

// ---- 7.4.3 the multiprotocol block ------------------------------------------------------------

namespace {

void fill_mp(MpNlri& mp, AddrFamily fam, std::span<const MpPrefix> list) {
    if (fam == AddrFamily::Vpnv4) {
        mp.afi = BGPC_AFI_IPV4;
        mp.safi = BGPC_SAFI_VPNV4;
    } else {
        mp.afi = BGPC_AFI_IPV6;
        mp.safi = BGPC_SAFI_UNICAST;
    }
    mp.prefixes.assign(list.begin(), list.end());
}

}  // namespace

std::optional<PathAttrsInPkt> create_path_attrs_for_update(std::optional<PathAttrs> attrs,
                                                           std::span<const MpPrefix> withdrawn,
                                                           std::span<const MpPrefix> nlri,
                                                           std::vector<MpPrefix>& withdrawn_in_pkt,
                                                           std::vector<MpPrefix>& nlri_in_pkt) {
    withdrawn_in_pkt.assign(withdrawn.begin(), withdrawn.end());
    nlri_in_pkt.assign(nlri.begin(), nlri.end());
    PathAttrsInPkt out;
    if (!withdrawn.empty() && withdrawn.front().family != AddrFamily::Ipv4) {
        MpNlri mp;
        fill_mp(mp, withdrawn.front().family, withdrawn);
        out.mp_unreach = std::move(mp);
        withdrawn_in_pkt.clear();
    }
    if (!nlri.empty() && nlri.front().family != AddrFamily::Ipv4) {
        MpNlri mp;
        fill_mp(mp, nlri.front().family, nlri);
        if (attrs) {
            mp.nhop_address = attrs->next_hop;
            // Zeroing the base NEXT_HOP is what suppresses the base attribute in the size
            // calculation.
            attrs->next_hop = Addr::zero_v4();
        }
        out.mp_reach = std::move(mp);
        nlri_in_pkt.clear();
    }
    out.base = std::move(attrs);
    if (!out.base && !out.mp_reach && !out.mp_unreach) return std::nullopt;
    return out;
}

// ---- 7.4.2 the bit-size accounting ------------------------------------------------------------

std::uint64_t prefix_size_bits(const MpPrefix& p, bool* ok) {
    const std::uint64_t padded = 8 * ((p.mask_len + 7) / 8);
    switch (p.family) {
        case AddrFamily::Ipv4: return BGPC_PREFIX_LEN_SIZE + padded;
        case AddrFamily::Vpnv4:
            return BGPC_MP_NLRI_LEN_SIZE + BGPC_MP_VPNV4_NLRI_LABEL_SIZE + BGPC_MP_RTE_DIST_SIZE + padded;
        case AddrFamily::Ipv6: return BGPC_PREFIX_LEN_SIZE + padded;
    }
    if (ok != nullptr) *ok = false;
    return 0;
}

std::uint64_t prefix_list_size_bits(std::span<const MpPrefix> prefixes, bool* ok) {
    std::uint64_t bits = 0;
    for (const MpPrefix& p : prefixes) bits += prefix_size_bits(p, ok);
    return bits;
}

std::uint64_t path_attr_size_bits(const PathAttrsInPkt& attrs, const Deviations& dev) {
    constexpr std::uint64_t T = BGPC_PATH_ATTR_TYPE_SIZE;
    constexpr std::uint64_t L = BGPC_PATH_ATTR_LENGTH_SIZE;
    std::uint64_t bits = 0;
    if (attrs.base) {
        const PathAttrs& a = *attrs.base;
        bits += T + L + BGPC_PATH_ORIGIN_SIZE;
        if (!a.next_hop.is_unspecified()) bits += T + L + BGPC_IPV4_NEXT_HOP_SIZE;
        const bool local_pref_set = a.local_pref != BGPC_LOCAL_PREF_UNSET;
        if (local_pref_set) bits += T + L + BGPC_LOCAL_PREF_SIZE;
        // 18.2 row 17: the reference guards the MED term with LOCAL_PREF, not with the MED.
        const bool med_charged = dev.med_size_guarded_by_local_pref
                                     ? local_pref_set
                                     : a.multi_exit_disc != BGPC_MULTI_EXIT_DISC_UNSET;
        if (med_charged) bits += T + L + BGPC_MED_SIZE;
        bits += T + L;  // the AS_PATH attribute header
        bits += a.as_path_list.size() * (BGPC_SEGMENT_TYPE_SIZE + BGPC_SEGMENT_LENGTH_SIZE);
        for (const PathSegment& s : a.as_path_list) bits += BGPC_AS_NUMBER_SIZE * s.segment_length();
        if (!a.cluster_list.empty()) bits += T + L + BGPC_CLUSTER_ID_SIZE * a.cluster_list.size();
        if (!a.originator_id.is_unspecified()) bits += T + L + BGPC_ORIGINATOR_ID_SIZE;
        if (!a.community_set.empty()) {
            const std::size_t num_std = count_communities(a.community_set, false);
            const std::size_t num_ext = count_communities(a.community_set, true);
            if (num_std > 0) bits += T + L + BGPC_STD_COMM_NUMBER_SIZE * num_std;
            if (num_ext > 0) {
                // 18.2 row 18: the reference multiplies by the STANDARD count.
                const std::size_t n = dev.ext_comm_size_uses_std_count ? num_std : num_ext;
                bits += T + L + BGPC_EXT_COMM_NUMBER_SIZE * n;
            }
        }
    }
    if (attrs.mp_reach) {
        bits += T + L + BGPC_MP_AFI_SAFI_SIZE + BGPC_MP_NEXT_HOP_LEN_SIZE +
                (attrs.mp_reach->afi == BGPC_AFI_IPV4 ? BGPC_IPV4_NEXT_HOP_SIZE : BGPC_IPV6_NEXT_HOP_SIZE);
        bits += prefix_list_size_bits(attrs.mp_reach->prefixes);
    }
    if (attrs.mp_unreach) {
        bits += T + L + BGPC_MP_AFI_SAFI_SIZE;
        bits += prefix_list_size_bits(attrs.mp_unreach->prefixes);
    }
    return bits;
}

std::uint64_t update_size_bits(std::span<const MpPrefix> withdrawn, std::span<const MpPrefix> nlri,
                               const PathAttrsInPkt* attrs, const Deviations& dev) {
    std::uint64_t bits = 0;
    if (!withdrawn.empty()) bits += prefix_list_size_bits(withdrawn);
    if (attrs != nullptr) bits += path_attr_size_bits(*attrs, dev);
    if (!nlri.empty()) bits += prefix_list_size_bits(nlri);
    return bits;
}

}  // namespace netlab::bgp
