#pragma once
// spec-bgp.md section 8: the path attributes, the AS-path representation and the whole bit-size
// accounting of 7.4.2. Plain data plus free functions, so the acceptance tests of section 20 can
// drive them without building a network (19.7).
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/bgp/constants.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"

namespace netlab::bgp {

using AsNumber = std::int32_t;

// `InetT_Address`: a family-tagged address that also models `INETC_ADDRESS_INVALID`, which the
// reference model keeps distinct from 0.0.0.0 (an invalid update source versus a NEXT_HOP of
// 0.0.0.0, which means "locally originated", section 10.2).
struct Addr {
    AddrFamily family = AddrFamily::Ipv4;
    bool is_valid = false;
    netaddr::Ipv4Address v4{};
    netaddr::Ipv6Address v6{};

    static Addr invalid() { return Addr{}; }
    static Addr v4_of(netaddr::Ipv4Address a) { return Addr{AddrFamily::Ipv4, true, a, {}}; }
    static Addr v4_of(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
        return v4_of(netaddr::Ipv4Address{a, b, c, d});
    }
    static Addr v6_of(const netaddr::Ipv6Address& a) { return Addr{AddrFamily::Ipv6, true, {}, a}; }
    // 0.0.0.0 -- a valid address that the decision process reads as "locally originated".
    static Addr zero_v4() { return v4_of(netaddr::Ipv4Address{}); }

    bool is_unspecified() const {
        if (!is_valid) return false;
        return family == AddrFamily::Ipv6 ? v6.is_unspecified() : v4.is_unspecified();
    }
    // 11.2 step 8: ::FFFF:a.b.c.d, the 6PE form.
    bool is_v4_mapped() const;
    // ::a.b.c.d, the IPv4-compatible form.
    bool is_v4_compatible() const;
    // The embedded IPv4 address of a mapped or compatible address.
    netaddr::Ipv4Address embedded_v4() const;
    static Addr v4_mapped(netaddr::Ipv4Address a);
    static Addr v4_compatible(netaddr::Ipv4Address a);

    std::string to_string() const;
    friend std::strong_ordering operator<=>(const Addr& a, const Addr& b);
    friend bool operator==(const Addr& a, const Addr& b) { return (a <=> b) == std::strong_ordering::equal; }
};

// `BgpT_Mp_Prefix`: a destination with its address family. A VPNv4 prefix also carries its route
// distinguisher, which the size formula charges for (7.4.2).
struct MpPrefix {
    AddrFamily family = AddrFamily::Ipv4;
    netaddr::Ipv4Address v4{};
    netaddr::Ipv6Address v6{};
    unsigned mask_len = 0;
    std::uint64_t route_distinguisher = 0;

    static MpPrefix of(netaddr::Ipv4Prefix p) {
        return MpPrefix{AddrFamily::Ipv4, p.network(), {}, p.length(), 0};
    }
    static MpPrefix of_v6(const netaddr::Ipv6Prefix& p) {
        return MpPrefix{AddrFamily::Ipv6, {}, p.network(), p.length(), 0};
    }
    static MpPrefix vpnv4(netaddr::Ipv4Prefix p, std::uint64_t rd) {
        return MpPrefix{AddrFamily::Vpnv4, p.network(), {}, p.length(), rd};
    }
    netaddr::Ipv4Prefix as_v4() const { return netaddr::Ipv4Prefix{v4, mask_len}; }
    netaddr::Ipv6Prefix as_v6() const { return netaddr::Ipv6Prefix{v6, mask_len}; }
    bool is_host() const { return mask_len == (family == AddrFamily::Ipv6 ? 128u : 32u); }
    std::string to_string() const;

    // `bgp_support_mp_prefix_compare` (9.2): a signed total order, which is what the RIB's
    // sorted array and its binary search need. Ordered by (family, network, length, RD), so a
    // prefix sorts before every longer prefix it contains.
    friend std::strong_ordering operator<=>(const MpPrefix& a, const MpPrefix& b);
    friend bool operator==(const MpPrefix& a, const MpPrefix& b) {
        return (a <=> b) == std::strong_ordering::equal;
    }
};

// `bgp_support_ip_prefix_compare` (9.2): 0 identical, 1 `a` more specific, 2 `b` more specific,
// -1 no overlap. NOT an ordering -- it cannot be used as a sort comparator.
enum class PrefixOverlap : std::int8_t { NoOverlap = -1, Identical = 0, AMoreSpecific = 1, BMoreSpecific = 2 };
PrefixOverlap ip_prefix_compare(const MpPrefix& a, const MpPrefix& b);

// ---- 8.2 AS_PATH ------------------------------------------------------------------------------
// `segment_length` is the count of AS numbers, and index 0 is the most recently prepended AS.
struct PathSegment {
    PathSegType segment_type = PathSegType::AsSequence;
    std::vector<AsNumber> segment_value_array;

    std::size_t segment_length() const { return segment_value_array.size(); }
    bool empty() const { return segment_value_array.empty(); }
    bool operator==(const PathSegment&) const = default;
};

inline bool is_confed_segment(PathSegType t) {
    return t == PathSegType::AsConfedSet || t == PathSegType::AsConfedSequence;
}
inline bool is_set_segment(PathSegType t) {
    return t == PathSegType::AsSet || t == PathSegType::AsConfedSet;
}

// ---- 8.1 the modelled path attributes ---------------------------------------------------------
// ATOMIC_AGGREGATE (6) and AGGREGATOR (7) are deliberately absent: aggregation is not
// implemented (12.3). An empty `community_set` / `cluster_list` stands for the reference model's
// NIL pointer; the two are indistinguishable everywhere the model tests them.
struct PathAttrs {
    PathOrigin origin = PathOrigin::Igp;
    std::vector<PathSegment> as_path_list;
    // The cached length of 8.2, which deliberately EXCLUDES confederation segments.
    int as_path_length = 0;
    Addr next_hop = Addr::zero_v4();
    std::int64_t multi_exit_disc = BGPC_DEFAULT_MULTI_EXIT_DISC;
    std::int64_t local_pref = BGPC_DEFAULT_LOCAL_PREF;
    netaddr::Ipv4Address originator_id{};
    std::vector<netaddr::Ipv4Address> cluster_list;
    std::vector<CommunityNumber> community_set;

    bool operator==(const PathAttrs&) const = default;
};

// 8.3: `bgp_support_default_path_attrs_create`.
PathAttrs default_path_attrs_create(PathOrigin origin);

// 8.2: `bgp_support_local_as_add`. Appends a new segment at the tail when the last segment is of
// another type, then prepends `as` at index 0. Only AsSequence and AsSet bump `as_path_length`.
void local_as_add(PathAttrs& attrs, AsNumber as, PathSegType seg_type);

// 8.2: `bgp_support_as_path_length_get`. Counts an unordered set as one hop; `unique` collapses
// runs of the same AS (so AS-path prepending does not count). Unlike the cached
// `as_path_length`, this DOES count confederation sequences.
int as_path_length_get(const std::vector<PathSegment>& segs, bool unique);

// 8.2: the human-readable path -- the list walked backwards, each segment forwards, so the
// nearest neighbour is leftmost and the origin rightmost.
std::string as_path_str_create(const PathAttrs& attrs);

// 12.1: `bgp_support_as_path_match`. With `head_segment_only` (the reference behaviour) the
// positional conditions return from inside the first loop iteration, so only the head segment is
// ever examined; only `Contains` iterates over all segments either way.
bool as_path_match(const PathAttrs& attrs, AsNumber as, MatchCondition cond, bool head_segment_only = true);
bool as_path_match(const PathAttrs& attrs, AsNumber as, PathMatchCondition cond, bool head_segment_only = true);

// 10.3: `bgp_support_first_as_in_path_get` -- the head segment's element 0, or
// BGPC_DEFAULT_AS_NUMBER when that segment is empty or the path has no segment at all.
AsNumber first_as_in_path_get(const PathAttrs& attrs);

// The flattened AS path the policy layer's AS-path lists match against (13.5).
std::vector<std::int64_t> as_path_flatten(const PathAttrs& attrs);

// 8.7: strip every confederation segment.
bool confed_path_segments_remove(PathAttrs& attrs);

// 8.6 route-reflector attributes.
void local_cluster_id_add(PathAttrs& attrs, netaddr::Ipv4Address cluster_id);
bool cluster_attrs_remove(PathAttrs& attrs);
bool cluster_id_find(const std::vector<netaddr::Ipv4Address>& list, netaddr::Ipv4Address id);

// 8.8: replace every occurrence of `peer_as` with `my_as`; reports whether anything changed.
bool rte_entry_as_override(std::vector<PathSegment>& segs, AsNumber peer_as, AsNumber my_as);

// 13.6.2: the route map's `set as-path prepend`. Prepends the numbers left to right, so the
// last one ends up leftmost, as a sequence of single prepends does.
void as_path_prepend(PathAttrs& attrs, std::span<const AsNumber> as_numbers);

// ---- 8.5 communities --------------------------------------------------------------------------
bool community_set_contains(const std::vector<CommunityNumber>& set, CommunityNumber v);
// One set/add/subtract operation for a single community. Reports whether anything changed.
bool community_set_apply(PathAttrs& attrs, RtmapSetOper oper, CommunityNumber v);
bool community_list_array_set(PathAttrs& attrs, RtmapSetOper oper, std::span<const CommunityNumber> values);
bool communities_remove(PathAttrs& attrs);
// Delete only the standard (`ext=false`) or only the extended (`ext=true`) communities.
bool specific_communities_remove(std::vector<CommunityNumber>& set, bool ext);
std::size_t count_communities(const std::vector<CommunityNumber>& set, bool ext);

// ---- 14.3 route-file AS paths -----------------------------------------------------------------
// `bgp_support_as_path_parse`: a comma-separated list of AS numbers, optionally followed by a
// '.'-introduced set part which is thrown away because aggregation is unsupported. Returns false
// when a component does not parse.
bool as_path_parse(std::string_view s, PathAttrs& attrs);

// ---- 7.4.3 the multiprotocol block ------------------------------------------------------------
struct MpNlri {
    int afi = BGPC_AFI_IPV4;
    int safi = BGPC_SAFI_UNICAST;
    Addr nhop_address = Addr::invalid();  // MP_REACH only
    std::vector<MpPrefix> prefixes;
    bool operator==(const MpNlri&) const = default;
};

// `BgpT_Path_Attrs_In_Pkt`: what actually rides on an UPDATE.
struct PathAttrsInPkt {
    std::optional<PathAttrs> base;
    std::optional<MpNlri> mp_reach;
    std::optional<MpNlri> mp_unreach;
    bool operator==(const PathAttrsInPkt&) const = default;
};

// 7.4.3: `bgp_support_create_path_attrs_for_update`. The family of the FIRST prefix of each list
// decides for the whole list. Returns nullopt when nothing at all would be carried.
// `attrs` is modified: building an MP_REACH moves the next hop into it and zeroes the base
// NEXT_HOP, which suppresses the base attribute.
std::optional<PathAttrsInPkt> create_path_attrs_for_update(std::optional<PathAttrs> attrs,
                                                           std::span<const MpPrefix> withdrawn,
                                                           std::span<const MpPrefix> nlri,
                                                           std::vector<MpPrefix>& withdrawn_in_pkt,
                                                           std::vector<MpPrefix>& nlri_in_pkt);

// ---- 7.4.2 the bit-size accounting ------------------------------------------------------------
// Per prefix: 8 bits of prefix length plus the prefix padded to an octet boundary, plus the
// VPNv4 label and route distinguisher. An unsupported family is a hard error, which the
// reference answers with op_sim_end; here it contributes 0 and `ok` is cleared.
std::uint64_t prefix_list_size_bits(std::span<const MpPrefix> prefixes, bool* ok = nullptr);
std::uint64_t prefix_size_bits(const MpPrefix& p, bool* ok = nullptr);

// `bgp_support_path_attr_size_bits_get`. Two of the reference's terms are defective (18.2 rows
// 17 and 18); `dev` selects which arithmetic is used.
std::uint64_t path_attr_size_bits(const PathAttrsInPkt& attrs, const Deviations& dev);

// `bgp_support_update_size_bits_get`: the bulk size of one UPDATE.
std::uint64_t update_size_bits(std::span<const MpPrefix> withdrawn, std::span<const MpPrefix> nlri,
                               const PathAttrsInPkt* attrs, const Deviations& dev);

}  // namespace netlab::bgp
