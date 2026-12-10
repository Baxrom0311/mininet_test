#pragma once
// The group-to-RP mapping (spec 17): the merged RP list, the four configuration sources, the
// selection rules and the PIM hash.
//
// There is NO RP discovery protocol in OPNET 14.5: no Bootstrap message and no
// Candidate-RP-Advertisement is ever created, sent or parsed. Every router instead reads every
// other router's candidate-RP configuration out of the shared simulation image through two
// file-static lists, and merges them at its own start time. We reproduce that exactly with a
// network-wide configuration pass before the first event, ordered by (node objid, row index)
// so the merged list never depends on process-initialisation order (deviation 26.7).
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/multicast/types.hpp"

namespace netlab::multicast {

// ---- one group-to-RP entry (spec 17.2) -------------------------------------------------------
struct RpInfo {
    netaddr::Ipv4Prefix group{};  // the group prefix; meaningful only when `has_prefix`
    bool has_prefix = true;       // false: the row named an ACL instead of a group list
    std::string acl_name;         // the ACL that was named (not applied, see below)
    netaddr::Ipv4Address rp_addr{};
    RpSource source = RpSource::Invalid;
    bool overwrite = false;       // static entries only: this entry beats a dynamic one
    std::int32_t priority = 0;    // bootstrap entries only
};

constexpr bool rp_source_is_dynamic(RpSource s) { return s == RpSource::AutoRp || s == RpSource::Bootstrap; }
constexpr bool rp_source_is_static(RpSource s) { return s == RpSource::Static || s == RpSource::ConfObject; }

// ---- the configuration (spec 17.3, 22.3-22.5) ------------------------------------------------
inline constexpr std::string_view kNotConfigured = "Not Configured";
inline constexpr std::string_view kAutoAssign = "Auto Assign";
inline constexpr std::string_view kAllGroupsSymbol = "All";  // = 224.0.0.0/4

struct GroupFilterConfig {
    // `Group Filter ACL`; `Not Configured` (the default) means the `Groups` list is used.
    std::string acl = std::string(kNotConfigured);
    // `Groups` rows, each a `Destination Address/Mask`. Zero rows mean one entry covering
    // 224.0.0.0/4 (spec 22.3).
    std::vector<std::string> groups;
};

struct StaticRpRow {
    std::string address = std::string(kNotConfigured);
    bool override_flag = false;  // `Override`
    GroupFilterConfig filter;
};

struct CandidateRpRow {
    bool status = false;  // the row is skipped when Disabled
    std::string address_or_interface = std::string(kNotConfigured);
    std::int32_t priority = 0;  // bootstrap rows only
    GroupFilterConfig filter;
};

struct AutoRpConfig {
    bool map_agent_status = false;  // `Map Configuration -> Status`: this router is a mapping agent
    bool discover = false;          // `Discover`; forced on when the node's Vendor is Cisco Systems
    std::vector<CandidateRpRow> candidates;
};

struct BootstrapConfig {
    std::vector<CandidateRpRow> candidates;
    std::int32_t bsr_priority = 0;
    // Read into a local and then DISCARDED by the model, so the effective hash mask length is 0
    // (spec 17.3). We keep the configured value and use it only under the RFC switch.
    std::int32_t hash_mask_length = 0;
    std::string bsr_local_interface = std::string(kNotConfigured);
};

// Why a configuration row was rejected; OPNET accumulates these and writes one consolidated log
// entry at end of simulation (spec 20.5).
enum class RpConfigError : std::uint8_t {
    InvalidStaticRpAddress,
    InvalidStaticGroupPrefix,
    StaticGroupAclUnsupported,
    InvalidCandidateRpAddress,
    InvalidCandidateGroupPrefix,
    CandidateGroupAclUnsupported,
};
std::string_view to_string(RpConfigError e);

// `Destination Address/Mask`: `a.b.c.d[/len]` with a missing length meaning /32, or the symbolic
// `All` meaning 224.0.0.0/4 (spec 22.3).
std::optional<netaddr::Ipv4Prefix> parse_group_prefix(std::string_view text);

// Resolves an `Address/Interface` value: a literal IPv4 address, or the name of one of this
// router's own interfaces.
using IfaceAddressLookup = std::function<std::optional<netaddr::Ipv4Address>(std::string_view)>;

struct RpReadResult {
    std::vector<RpInfo> entries;
    std::vector<RpConfigError> errors;  // in the order the rows were read
};

// `PIM Parameters -> Static RP Configuration` (spec 17.3).
RpReadResult read_static_rp(const std::vector<StaticRpRow>& rows);
// `... -> Auto-RP / Bootstrap Configuration -> Candidate RP Configuration` (spec 17.3). The two
// differ only in the source they stamp and in whether `Priority` is read.
RpReadResult read_candidate_rp(const std::vector<CandidateRpRow>& rows, bool bootstrap,
                              const IfaceAddressLookup& iface_addr);

// ---- the PIM hash ----------------------------------------------------------------------------
// RFC 2362 / draft-ietf-pim-sm-v2-new:
//     h(G, M, R) = (1103515245 * ((1103515245 * (G & M) + 12345) XOR R) + 12345) mod 2^31
//
// The reference stores the result in a `double` but evaluates the expression itself in
// `unsigned int` (the group, the mask and the RP address are all `unsigned int`, and `^` forces
// integral operands), so every step wraps mod 2^32 and only the final value is reduced mod 2^31.
// We reproduce that exactly in 64-bit arithmetic, which is wide enough for every product.
//
// The modulus applied to the INNER product is immaterial -- mod 2^31, mod 2^32 or none at all
// give the same hash -- because the inner value reaches the result only through
// `A * mixed + C (mod 2^31)`, and dropping high bits of the inner moves `mixed` by a multiple of
// 2^31, which `A *` turns into a multiple of 2^31 that the final reduction removes. See the
// proof-by-exhaustion test in `tests/test_rp.cpp`.
//
// The reference's own hash tie-break can never fire, because it computes both hash values from
// the same RP address (defect 26.3b), so the function is reached only under the
// `rfc_bsr_priority` switch (deviation 26.5).
std::uint32_t pim_hash(netaddr::Ipv4Address group, unsigned mask_length, netaddr::Ipv4Address rp);

// ---- the merged table ------------------------------------------------------------------------
struct RpSwitches {
    // 26.3a: OPNET's bootstrap tie-break prefers the HIGHER priority, against its own help text.
    // With this switch on, the RFC's "lowest priority wins" is used instead and the hash
    // tie-break uses the configured hash mask length.
    bool rfc_bsr_priority = false;
};

class RpTable {
public:
    void set_switches(RpSwitches s) { sw_ = s; }
    const RpSwitches& switches() const { return sw_; }
    // The effective hash mask length: 0 in OPNET-compatible mode, the configured value under
    // the RFC switch (spec 17.3).
    void set_hash_mask_length(std::int32_t bits) { hash_mask_length_ = bits; }
    std::int32_t hash_mask_length() const { return sw_.rfc_bsr_priority ? hash_mask_length_ : 0; }

    void add(RpInfo e) { list_.push_back(std::move(e)); }
    void add_all(const std::vector<RpInfo>& e) { list_.insert(list_.end(), e.begin(), e.end()); }
    const std::vector<RpInfo>& all() const { return list_; }
    std::size_t size() const { return list_.size(); }
    void clear() {
        list_.clear();
        memo_.clear();
        scans_ = 0;
    }

    // The RP of `group`, or an unspecified address when there is none. The answer is memoised on
    // first use and never invalidated, including the "no RP" answer, so a group with no RP
    // produces exactly ONE full list scan (and therefore one "RP unknown" log entry) per router
    // (spec 17.5).
    netaddr::Ipv4Address rp_for(netaddr::Ipv4Address group) const;
    bool known(netaddr::Ipv4Address group) const { return !rp_for(group).is_unspecified(); }
    // How many full list scans have happened: the count of distinct groups looked up.
    std::size_t scans() const { return scans_; }
    bool memoised(netaddr::Ipv4Address group) const { return memo_.contains(group.value()); }

    // The entry the selection chose, for `show ip pim rp-mapping` (spec 20.6).
    const RpInfo* selected_entry(netaddr::Ipv4Address group) const;

private:
    bool replaces(const RpInfo& best, const RpInfo& cand, netaddr::Ipv4Address group) const;
    const RpInfo* select(netaddr::Ipv4Address group) const;

    std::vector<RpInfo> list_;
    RpSwitches sw_{};
    std::int32_t hash_mask_length_ = 0;
    mutable std::map<std::uint32_t, netaddr::Ipv4Address> memo_;
    mutable std::size_t scans_ = 0;
};

}  // namespace netlab::multicast
