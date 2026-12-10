#include "netlab/multicast/rp.hpp"

#include <utility>

namespace netlab::multicast {

std::string_view to_string(RpConfigError e) {
    switch (e) {
        case RpConfigError::InvalidStaticRpAddress: return "invalid static RP address";
        case RpConfigError::InvalidStaticGroupPrefix: return "invalid static RP group prefix";
        case RpConfigError::StaticGroupAclUnsupported: return "static RP group filter ACL is not supported";
        case RpConfigError::InvalidCandidateRpAddress: return "invalid candidate RP address";
        case RpConfigError::InvalidCandidateGroupPrefix: return "invalid candidate RP group prefix";
        case RpConfigError::CandidateGroupAclUnsupported: return "candidate RP group filter ACL is not supported";
    }
    return "invalid RP configuration";
}

std::optional<netaddr::Ipv4Prefix> parse_group_prefix(std::string_view text) {
    if (text == kAllGroupsSymbol) return kAllGroups;
    const std::size_t slash = text.find('/');
    const std::string_view addr_text = slash == std::string_view::npos ? text : text.substr(0, slash);
    auto addr = netaddr::Ipv4Address::parse(addr_text);
    if (!addr) return std::nullopt;
    unsigned length = 32;  // a missing /len means /32 (spec 22.3)
    if (slash != std::string_view::npos) {
        const std::string_view len_text = text.substr(slash + 1);
        if (len_text.empty() || len_text.size() > 2) return std::nullopt;
        unsigned value = 0;
        for (const char c : len_text) {
            if (c < '0' || c > '9') return std::nullopt;
            value = value * 10 + static_cast<unsigned>(c - '0');
        }
        if (value > 32) return std::nullopt;
        length = value;
    }
    return netaddr::Ipv4Prefix{*addr, length};
}

namespace {

// The `Group Filter Configuration` handling shared by every RP source (spec 17.3).
void emit_filtered(const GroupFilterConfig& filter, const RpInfo& proto, RpReadResult& out, RpConfigError acl_error,
                   RpConfigError prefix_error) {
    if (filter.acl != kNotConfigured) {
        // Group-filter ACLs are an alternative to the group list and are not modelled; the entry
        // is recorded with `has_prefix == false` so it is never selected, and the reason is
        // logged (spec 25.3).
        RpInfo e = proto;
        e.has_prefix = false;
        e.acl_name = filter.acl;
        out.entries.push_back(std::move(e));
        out.errors.push_back(acl_error);
        return;
    }
    if (filter.groups.empty()) {
        RpInfo e = proto;
        e.group = kAllGroups;
        out.entries.push_back(std::move(e));
        return;
    }
    for (const std::string& text : filter.groups) {
        const auto prefix = parse_group_prefix(text);
        if (!prefix) {
            out.errors.push_back(prefix_error);
            continue;
        }
        RpInfo e = proto;
        e.group = *prefix;
        out.entries.push_back(std::move(e));
    }
}

}  // namespace

RpReadResult read_static_rp(const std::vector<StaticRpRow>& rows) {
    RpReadResult out;
    for (const StaticRpRow& row : rows) {
        const auto addr = netaddr::Ipv4Address::parse(row.address);
        if (!addr) {
            out.errors.push_back(RpConfigError::InvalidStaticRpAddress);
            continue;
        }
        RpInfo proto;
        proto.rp_addr = *addr;
        proto.source = RpSource::Static;
        proto.overwrite = row.override_flag;
        proto.priority = 0;
        emit_filtered(row.filter, proto, out, RpConfigError::StaticGroupAclUnsupported,
                      RpConfigError::InvalidStaticGroupPrefix);
    }
    return out;
}

RpReadResult read_candidate_rp(const std::vector<CandidateRpRow>& rows, bool bootstrap,
                              const IfaceAddressLookup& iface_addr) {
    RpReadResult out;
    for (const CandidateRpRow& row : rows) {
        if (!row.status) continue;
        netaddr::Ipv4Address rp{};
        if (const auto parsed = netaddr::Ipv4Address::parse(row.address_or_interface); parsed) {
            rp = *parsed;
        } else if (iface_addr) {
            const auto own = iface_addr(row.address_or_interface);
            if (!own) {
                out.errors.push_back(RpConfigError::InvalidCandidateRpAddress);
                continue;
            }
            rp = *own;
        } else {
            out.errors.push_back(RpConfigError::InvalidCandidateRpAddress);
            continue;
        }
        RpInfo proto;
        proto.rp_addr = rp;
        proto.source = bootstrap ? RpSource::Bootstrap : RpSource::AutoRp;
        proto.overwrite = false;
        proto.priority = bootstrap ? row.priority : 0;
        emit_filtered(row.filter, proto, out, RpConfigError::CandidateGroupAclUnsupported,
                      RpConfigError::InvalidCandidateGroupPrefix);
    }
    return out;
}

std::uint32_t pim_hash(netaddr::Ipv4Address group, unsigned mask_length, netaddr::Ipv4Address rp) {
    constexpr std::uint64_t kA = 1103515245ull;
    constexpr std::uint64_t kC = 12345ull;
    constexpr std::uint64_t kMod = 1ull << 31;
    const std::uint32_t mask =
        mask_length == 0 ? 0u : (mask_length >= 32 ? 0xFFFFFFFFu : ~((1u << (32 - mask_length)) - 1u));
    const std::uint64_t masked = static_cast<std::uint64_t>(group.value() & mask);
    // The reference evaluates the whole expression in `unsigned int` -- the group, the mask and
    // the RP address are all `unsigned int` and `^` forces integral operands -- and reduces only
    // the final value mod 2^31, so every step wraps mod 2^32. The inner product is masked to 32
    // bits here for exactly that reason.
    //
    // The reduction applied to the inner product does not in fact matter, which is worth stating
    // because it looks as though it must: the inner value reaches the result only through
    // `kA * mixed + kC` reduced mod 2^31, and dropping high bits of the inner changes `mixed` by
    // a multiple of 2^31, while kA * (k * 2^31) is a multiple of 2^31 and vanishes in the final
    // reduction. Reducing the inner mod 2^31, mod 2^32 or not at all therefore gives the same
    // hash, which `test_rp.cpp` checks over the whole input space it can sample.
    const std::uint64_t inner = (kA * masked + kC) & 0xFFFFFFFFull;
    const std::uint64_t mixed = inner ^ static_cast<std::uint64_t>(rp.value());
    return static_cast<std::uint32_t>((kA * mixed + kC) % kMod);
}

// ---- selection (spec 17.4, deviation 26.5) ---------------------------------------------------
bool RpTable::replaces(const RpInfo& best, const RpInfo& cand, netaddr::Ipv4Address group) const {
    if (best.source == RpSource::Invalid) return true;
    // Longest prefix wins.
    if (cand.group.length() != best.group.length()) return cand.group.length() > best.group.length();

    const bool best_static = rp_source_is_static(best.source);
    const bool cand_static = rp_source_is_static(cand.source);
    if (best_static != cand_static) {
        // static vs dynamic: the dynamic entry wins unless the static entry's Override is set.
        return cand_static ? cand.overwrite : !best.overwrite;
    }
    if (best_static) {
        // Two static entries: higher RP address wins.
        return address_greater(cand.rp_addr, best.rp_addr);
    }
    // Two dynamic entries: auto-RP always beats bootstrap.
    if (best.source != cand.source) return cand.source == RpSource::AutoRp;
    if (cand.source == RpSource::AutoRp) return address_greater(cand.rp_addr, best.rp_addr);

    // Two bootstrap entries: priority, then the PIM hash, then the higher RP address.
    if (cand.priority != best.priority) {
        return sw_.rfc_bsr_priority ? cand.priority < best.priority : cand.priority > best.priority;
    }
    const unsigned bits = static_cast<unsigned>(hash_mask_length() < 0 ? 0 : hash_mask_length());
    const std::uint32_t cand_hash = pim_hash(group, bits, cand.rp_addr);
    const std::uint32_t best_hash = pim_hash(group, bits, best.rp_addr);
    if (cand_hash != best_hash) return cand_hash > best_hash;
    return address_greater(cand.rp_addr, best.rp_addr);
}

const RpInfo* RpTable::select(netaddr::Ipv4Address group) const {
    const RpInfo* best = nullptr;
    for (const RpInfo& e : list_) {
        if (!e.has_prefix) continue;  // an ACL-named row: not modelled, never selected
        if (!e.group.contains(group)) continue;
        if (best == nullptr) {
            best = &e;
            continue;
        }
        if (replaces(*best, e, group)) best = &e;
    }
    return best;
}

netaddr::Ipv4Address RpTable::rp_for(netaddr::Ipv4Address group) const {
    const auto it = memo_.find(group.value());
    if (it != memo_.end()) return it->second;
    ++scans_;
    const RpInfo* best = select(group);
    const netaddr::Ipv4Address answer = best != nullptr ? best->rp_addr : netaddr::Ipv4Address{};
    memo_.emplace(group.value(), answer);
    return answer;
}

const RpInfo* RpTable::selected_entry(netaddr::Ipv4Address group) const { return select(group); }

}  // namespace netlab::multicast
