#pragma once
// Route maps, prefix lists, access lists and the policy-routing hooks the routing protocols use
// (spec section 15).
//
// The engine is protocol-agnostic: each protocol registers an access, a match and an alter
// callback indexed by protocol code, matching uses the SOURCE protocol's callback and altering
// the TARGET protocol's, which is why a redistribution route map matches on the source
// protocol's own route object and writes into the target protocol's (spec 15.8). A generic
// route object (`PolicyRoute`) and the default callbacks over it are provided so that the
// routing core works before any protocol has registered its own.
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/rtesupport/ids.hpp"
#include "netlab/rtesupport/prefix.hpp"

namespace netlab::rtesupport {

// 15.1
enum class PolicyType : std::uint8_t { RouteMap = 0, FirewallFilter = 1, Rpl = 2 };

// 15.2 -- note that 4 is not used.
enum class TermAction : std::int32_t {
    NoAction = -1,
    Permit = 0,
    Deny = 1,
    NextTerm = 2,
    NextMap = 3,
    Accept = 5,
    Discard = 6,
    Reject = 7,
};
enum class SetOper : std::uint8_t { SetAs = 0, AddTo = 1, SubtractFrom = 2, Prepend = 3 };

// 15.3
enum class MatchProperty : std::int32_t {
    None = 0,
    IpAddress = 1,
    AsPath = 2,
    Community = 3,
    AsPathLength = 4,
    Med = 5,
    NextHop = 6,
    Origin = 7,
    RouteType = 8,
    RedistSourceProtocol = 9,
    RouteTag = 10,
    Metric = 11,
    LsaType = 12,
    PacketLength = 13,
    SourceIpAddress = 14,
    DestinationIpAddress = 15,
    NotApplicable = 16,
    SourcePort = 17,
    DestinationPort = 18,
    Tos = 19,
    IpPrecedence = 20,
    Neighbour = 21,
    Interface = 22,
    DestinationMac = 30,
    Dscp = 31,
    FragmentOffset = 32,
    IcmpCode = 33,
    IcmpType = 34,
    IpProtocol = 35,
    FragmentFlags = 36,
    IpOptions = 37,
    TcpFlags = 38,
    Keyword = 39,
    Port = 40,
    SourceMac = 41,
};

enum class MatchCondition : std::int32_t {
    Equals = 0,
    Contains = 1,
    StartsWith = 2,
    EndsWith = 3,
    IsOneOf = 4,
    IsNotOneOf = 5,
    ExtendedAcl = 6,
    AsPathList = 7,
    CommunityList = 8,
    PrefixList = 9,
    LessThan = 10,
    GreaterThan = 11,
    NotEquals = 12,
    PrefixOrAccessList = 13,
};

// 15.4
enum class SetAttr : std::int32_t {
    None = 0,
    LocalPreference = 1,
    Med = 2,
    Metric = 3,
    Community = 4,
    NextHop = 5,
    Origin = 6,
    Weight = 7,
    RouteTag = 8,
    Interface = 9,
    IpPrecedence = 10,
    IpTos = 11,
    IpSource = 12,
    IpDestination = 13,
    IpSourcePort = 14,
    IpDestinationPort = 15,
    MetricType = 16,
    AsPath = 17,
    CompositeMetric = 18,
    DefaultNextHop = 19,
    DefaultInterface = 20,
    Dscp = 21,
    ForwardingClass = 30,
    LossPriority = 31,
    Policer = 32,
    IpsecSa = 33,
    Syslog = 34,
    Sample = 35,
    Count = 36,
    Log = 37,
};

// 15.6
enum class AclType : std::int32_t {
    ExtendedAcl = 0,
    Ipv6Extended = 1,
    PixExtended = 2,
    PrefixList = 3,
    Ipv6PrefixList = 4,
    AsPathList = 5,
    CommunityList = 6,
    StandardAcl = 7,
    FirewallFilter = 8,
};
enum class AclMatch : std::int32_t { Deny = 0, Permit = 1, NoMatch = 2 };
enum class OverrideAction : std::int32_t { None = -1, Permit = 0, Deny = 1, NextTerm = 2, NextMap = 3 };
enum class PortOpcode : std::int32_t { None = -1, NotEqual = 0, Equal = 1, GreaterThan = 2, LessThan = 3 };
enum class CommunityListKind : std::int32_t { Standard = 0, Expanded = 1 };

// 15.7
enum class LookupMode : std::int32_t { Normal = 0, Bypass = 1, WithoutDefaults = 2 };

// ---- filters ----------------------------------------------------------------------------------

struct PrefixListEntry {
    netaddr::Ipv4Address network{};
    unsigned net_length = 0;
    AclMatch action = AclMatch::Permit;
    // The `ge`/`le` pair of the IOS `ip prefix-list` command. Unset (nullopt) means "exactly
    // net_length".
    std::optional<unsigned> ge;
    std::optional<unsigned> le;
    OverrideAction override_action = OverrideAction::None;
};

struct PrefixList {
    std::string name;
    std::vector<PrefixListEntry> entries;
    // The first entry that matches decides; no entry at all is NoMatch (an implicit deny at the
    // caller's discretion, as in IOS).
    AclMatch match(const Prefix& p, OverrideAction* override_out = nullptr) const;
};

struct StandardAclEntry {
    AclMatch action = AclMatch::Permit;
    netaddr::Ipv4Address addr{};
    netaddr::Ipv4Address wildcard{};  // 0 = exact match
    bool matches(netaddr::Ipv4Address a) const;
};

struct StandardAcl {
    std::string name;
    std::vector<StandardAclEntry> entries;
    AclMatch match(netaddr::Ipv4Address a) const;
};

struct PortSpec {
    PortOpcode opcode = PortOpcode::None;
    std::uint32_t low = 0;
    std::uint32_t high = 0;
    bool matches(std::uint32_t port) const;
};

struct ExtendedAclEntry {
    AclMatch action = AclMatch::Permit;
    bool fragments = false;
    std::int32_t protocol = -1;  // -1 = any
    netaddr::Ipv4Address src{}, src_wildcard{};
    netaddr::Ipv4Address dest{}, dest_wildcard{};
    std::int32_t tos = -1;
    std::int32_t precedence = -1;
    std::int32_t dscp = -1;
    PortSpec src_port{};
    PortSpec dest_port{};
};

struct PolicyPacket {
    netaddr::Ipv4Address src{}, dest{};
    std::uint32_t src_port = 0, dest_port = 0;
    std::int32_t protocol = -1;
    std::uint64_t length = 0;
    std::uint32_t tos = 0;
    std::uint32_t precedence = 0;
    std::uint32_t dscp = 0;
    std::int32_t in_iface = -1;
};

struct ExtendedAcl {
    std::string name;
    std::vector<ExtendedAclEntry> entries;
    AclMatch match(const PolicyPacket& pk) const;
};

struct AsPathList {
    std::string name;
    std::vector<std::vector<std::int64_t>> terms;  // each term is a sequence that must appear
    AclMatch match(const std::vector<std::int64_t>& as_path) const;
};

struct CommunityList {
    std::string name;
    CommunityListKind kind = CommunityListKind::Standard;
    std::vector<std::vector<std::int64_t>> groups;  // every member of one group must be present
    AclMatch match(const std::vector<std::int64_t>& communities) const;
};

// Named filter tables the policy engine consults (ordered maps: nothing about the iteration can
// reach a result).
struct FilterTables {
    std::map<std::string, PrefixList, std::less<>> prefix_lists;
    std::map<std::string, StandardAcl, std::less<>> standard_acls;
    std::map<std::string, ExtendedAcl, std::less<>> extended_acls;
    std::map<std::string, AsPathList, std::less<>> as_path_lists;
    std::map<std::string, CommunityList, std::less<>> community_lists;
};

// ---- route maps -------------------------------------------------------------------------------

struct MatchInfo {
    MatchProperty property = MatchProperty::None;
    MatchCondition condition = MatchCondition::Equals;
    std::int64_t number = 0;
    std::string text;                      // a filter name for the list conditions
    std::vector<std::int64_t> numbers;     // the "is one of" value array
    netaddr::Ipv4Address address{};
};

struct SetInfo {
    SetAttr attr = SetAttr::None;
    SetOper oper = SetOper::SetAs;
    std::int64_t number = 0;
    std::string text;
    netaddr::Ipv4Address address{};
    std::vector<std::int64_t> numbers;
};

struct RouteMapTerm {
    std::string term_name;
    std::vector<MatchInfo> match_info;
    std::vector<SetInfo> set_info;
    TermAction action = TermAction::Permit;
};

struct RouteMapEntry {
    std::string label;
    std::vector<RouteMapTerm> term_array;
    std::string next_label;  // the map a "go to the next map" action recurses into
};

class RouteMapTable {
public:
    RouteMapEntry& add(RouteMapEntry e);
    const RouteMapEntry* find(std::string_view label) const;
    std::size_t size() const { return maps_.size(); }

private:
    std::map<std::string, RouteMapEntry, std::less<>> maps_;
};

// ---- the generic route object the default callbacks work on ----------------------------------
struct PolicyRoute {
    Prefix prefix{};
    Address next_hop{};
    double metric = 0;
    std::int64_t route_tag = 0;
    std::int32_t src_proto = kProtoInvalid;
    std::int32_t out_iface = kIfaceInvalid;
    std::int64_t local_pref = 0;
    std::int64_t med = 0;
    std::int64_t weight = 0;
    std::int32_t metric_type = 0;
    std::int32_t origin = 0;
    std::int32_t route_type = 0;
    std::vector<std::int64_t> as_path;
    std::vector<std::int64_t> communities;
};

// 15.8: the three per-protocol callbacks plus the print procedure.
using MatchProc = std::function<std::optional<bool>(const void* route_obj, const MatchInfo&, const FilterTables&)>;
using AlterProc = std::function<bool(void* route_obj, const SetInfo&)>;
using PrintProc = std::function<std::string(const void* route_obj)>;

class PolicyEngine {
public:
    PolicyEngine();

    void register_protocol(std::int32_t proto_code, MatchProc m, AlterProc a, PrintProc p = {});
    bool has_protocol(std::int32_t proto_code) const;

    RouteMapTable& maps() { return maps_; }
    const RouteMapTable& maps() const { return maps_; }
    FilterTables& filters() { return filters_; }
    const FilterTables& filters() const { return filters_; }

    // 15.5: evaluate a map against a route. `neu` is the route the set clauses are applied to
    // when redistributing (or when the caller passed a copy); otherwise they are applied in
    // place to `orig`. An unknown map passes everything.
    struct ApplyResult {
        TermAction action = TermAction::NoAction;
        bool edited = false;
        const RouteMapTerm* term = nullptr;
    };
    ApplyResult apply_to_route(const RouteMapEntry* map, const void* orig, void* neu, bool redist,
                               std::int32_t src_proto, std::int32_t dest_proto) const;
    // The Boolean wrapper: true exactly for permit and accept.
    bool route_permitted(const RouteMapEntry* map, const void* orig, void* neu, bool redist, std::int32_t src_proto,
                         std::int32_t dest_proto) const;
    static bool action_permits(TermAction a) { return a == TermAction::Permit || a == TermAction::Accept; }

    // 15.7: the packet-side entry point. Returns the lookup mode and fills the next hop and the
    // output interface when the map set them.
    struct PacketResult {
        LookupMode mode = LookupMode::Normal;
        bool matched = false;
        bool permitted = true;
        std::optional<netaddr::Ipv4Address> next_hop;
        std::optional<std::int32_t> out_iface;
    };
    PacketResult apply_to_packet(std::string_view map_label, const PolicyPacket& pk) const;

    // Configuration-error log entries the policy parser can write (spec 15.8).
    enum class ConfigError : std::uint8_t {
        InvalidMatchProperty,
        InvalidMatchCondition,
        InvalidCombination,
        InvalidFilterName,
        // 22.23: the `next map` chain of a route map is cyclic. The real model recurses into it
        // without a visited set or a depth bound, so one self-referential map overflows the stack
        // and takes the whole simulation with it; we report the configuration error and stop.
        RouteMapNextLoop,
    };
    using ConfigErrorSink = std::function<void(ConfigError, std::string_view)>;
    void set_config_error_sink(ConfigErrorSink s) { errors_ = std::move(s); }
    // Validates one match statement, writing a configuration error when it is not usable.
    bool validate(const MatchInfo& m) const;

private:
    struct Procs {
        MatchProc match;
        AlterProc alter;
        PrintProc print;
    };
    // The recursion `next map` drives, carrying the maps already entered on this chain.
    ApplyResult apply_chain(const RouteMapEntry* map, const void* orig, void* neu, bool redist,
                            std::int32_t src_proto, std::int32_t dest_proto,
                            std::vector<const RouteMapEntry*>& entered) const;
    bool term_match(const RouteMapTerm& term, const void* orig, const Procs* match_procs,
                    OverrideAction& override_out) const;
    bool term_set(const RouteMapTerm& term, void* target, const Procs* alter_procs) const;
    const Procs* procs_of(std::int32_t proto_code) const;

    RouteMapTable maps_;
    FilterTables filters_;
    std::map<std::int32_t, Procs> procs_;
    ConfigErrorSink errors_{};
};

// The default callbacks over `PolicyRoute`; the routing core registers them for Directly
// Connected (code 0) and Static (code 7) at creation time, mirroring the real model.
MatchProc default_match_proc();
AlterProc default_alter_proc();
PrintProc default_print_proc();

}  // namespace netlab::rtesupport
