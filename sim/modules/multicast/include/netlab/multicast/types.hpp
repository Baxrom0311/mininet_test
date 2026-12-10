#pragma once
// Vocabulary of the IP multicast layer: the well-known groups, the sentinels the two protocols
// use for "infinite" and "local", the interrupt-code encodings, the message type codes and the
// discard reasons. Everything here is the behaviour recorded in sim/docs/spec-ip-multicast.md,
// re-derived from a clean-room study of the real OPNET 14.5 standard models; nothing is copied
// from them.
#include <cstdint>
#include <limits>
#include <string_view>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"

namespace netlab::multicast {

// ---- well-known groups (spec 4.3, 24) --------------------------------------------------------
inline constexpr netaddr::Ipv4Address kAllSystems{224, 0, 0, 1};
inline constexpr netaddr::Ipv4Address kAllRouters{224, 0, 0, 2};
inline constexpr netaddr::Ipv4Address kAllPimRouters{224, 0, 0, 13};
// The whole class-D space, the prefix a static RP row with no group list covers (spec 22.3).
inline constexpr netaddr::Ipv4Prefix kAllGroups{netaddr::Ipv4Address{224, 0, 0, 0}, 4};

// An IPv4 address is multicast iff its first octet is in 224..239 (spec 4.1).
constexpr bool is_group(netaddr::Ipv4Address a) { return a.octet(0) > 223 && a.octet(0) < 240; }

// ---- sentinels (spec 24) ---------------------------------------------------------------------
// "never expire" on the wire, in an oif record, in a neighbour record and in a timer field. A
// timer whose period is this value is NOT scheduled at all (spec 14.7).
inline constexpr double kInfiniteHoldtime = 65535.0;  // IPC_PIM_INFINITE_HOLDTIME = 0xffff
inline constexpr std::int32_t kAttrInfinite = -1;         // the "Infinite" attribute encoding
inline constexpr std::int32_t kAttrDefaultHoldtime = -2;  // "3.5 x Interval"
inline constexpr double kSwitchAfterFirstPacket = -1.0;   // the `First Packet` threshold/interval
// The `Infinity` symbolic value both `PIM-SM Source Threshold` and `PIM-SM Interval` offer
// (spec 19.8): for the threshold it means "never switch to the SPT", because no measured rate can
// exceed it, and for the interval it means "never run the data-rate timer" (correction 29.15).
inline constexpr double kSptInfinity = std::numeric_limits<double>::infinity();
inline constexpr std::int32_t kAllInterfaces = -1;        // IPC_PIM_ALL_INTERFACES
// The outgoing-interface value a child uses for "unicast this, let IP route it" (spec 19.5).
inline constexpr std::int32_t kUnicastSend = -1;
inline constexpr std::int32_t kComputeInterface = -2;     // IPC_PIM_COMPUTE_INTERFACE
// "statically configured membership" / "deliver locally" (spec 9.5, 14.3). OPNET uses it as a
// negative interface index, which `rte_minus` would then index an array with; we keep the value
// for wire and log compatibility but never index with it (deviation 26.4n).
inline constexpr std::int32_t kLocalGroupIface = -5;
inline constexpr std::int32_t kIfaceUndef = -50;  // OPC_INT_UNDEF in an iif / oif field
inline constexpr std::int32_t kNoPort = -1;       // IP_MCAST_NO_PORT / IP_MCAST_ALL_INTFS
inline constexpr std::int32_t kPimControlTtl = 1;
inline constexpr std::int32_t kRegisterTtl = 32;  // IP_DEFAULT_TTL
inline constexpr std::uint32_t kPimTos = 0;

// The two symbolic IGMP timer values (spec 9.4).
inline constexpr std::int32_t kIgmpAutoCalculate = -1;
inline constexpr std::int32_t kIgmpAsRouterWide = -2;

// Seconds after the start time of the first periodic RPF update (spec 15.2).
inline constexpr double kRpfTimerOffset = 50.0;
// `ip_dispatch` clamps the node's multicast start time up to this value (spec 3).
inline constexpr double kMinStartTime = 5.0;
inline constexpr double kDefaultStartTime = 65.0;

// ---- PIM-SM interrupt codes (spec 15.7, 24) --------------------------------------------------
inline constexpr int kCodeDataRateTimer = 1;
inline constexpr int kCodeStart = 2;
inline constexpr int kCodeRpfUpdate = 3;
inline constexpr int kCodeSendJoinPrune = 4;
inline constexpr int kCodeDrTimeoutBase = 1000;  // + interface index
inline constexpr int kCodeSendHelloBase = 2000;  // + interface index
constexpr int dr_timeout_code(std::int32_t iface) { return kCodeDrTimeoutBase + static_cast<int>(iface); }
constexpr int send_hello_code(std::int32_t iface) { return kCodeSendHelloBase + static_cast<int>(iface); }

// ---- IGMP interrupt codes (spec 11.2, 12.2) --------------------------------------------------
inline constexpr int kCodeIgmpQueryTimer = 0;
inline constexpr int kCodeIgmpOtherQuerierTimer = 1;
inline constexpr int kCodeIgmpGroupTimer = 0;
inline constexpr int kCodeIgmpRexmtTimer = 1;

// ---- IGMP message types (spec 6.1) -----------------------------------------------------------
enum class IgmpType : std::int32_t { Invalid = 0, MembershipQuery = 17, MembershipReport = 22, LeaveGroup = 23 };
std::string_view to_string(IgmpType t);

// ---- PIM message types (spec 6.3) ------------------------------------------------------------
// Types 4, 5 and 8 are declared by OPNET and never built, sent or parsed (spec 17.1, 19.6);
// 6 and 7 (Graft / Graft-Ack, PIM-DM only) do not exist at all.
enum class PimType : std::int32_t {
    Invalid = -1,
    Hello = 0,
    Register = 1,
    RegisterStop = 2,
    JoinPrune = 3,
    Bootstrap = 4,
    Assert = 5,
    CandidateRpAdv = 8,
};
std::string_view to_string(PimType t);

// ---- the IGMP<->PIM membership notification (spec 8.3) ---------------------------------------
enum class MemberChange : std::int32_t { Plus = 0, Minus = 1 };

// What a multicast child hands to IP, or IP to a child (spec 8.1).
enum class McastPtcType : std::int32_t { IgmpMessage = -1, AppJoin = 0, AppLeave = 1 };

// ---- route-entry classification (spec 14.2) --------------------------------------------------
enum class EntryType : std::uint8_t {
    Invalid,
    SharedTree,  // ST: wc=1, rpt=1, spt=0 -- the (*,G) entry, src_addr = the RP
    SgRpt,       // wc=0, rpt=1, spt=0 -- an (S,G) entry still pointing at the RP
    SgSpt,       // wc=0, rpt=0, spt=1 -- an (S,G) entry on the source tree
    Sg,          // wc=0, rpt=0, spt=0 -- created but not yet switched to the source tree
};
std::string_view to_string(EntryType t);

// ---- the per-interface PIM mode (spec 22.2) --------------------------------------------------
enum class PimMode : std::uint8_t { Disabled = 0, Sparse = 1, Dense = 2, SparseDense = 3 };
// `Sparse-Dense` is treated exactly like `Sparse`; `Dense` is treated as disabled (spec 16.0).
constexpr bool runs_pim_sm(PimMode m) { return m == PimMode::Sparse || m == PimMode::SparseDense; }

// ---- the node's multicast routing protocol (spec 22.1) ---------------------------------------
enum class McastProtocol : std::uint8_t { AsSpecifiedOnInterface = 0, Custom = 1 };

// ---- where a group-to-RP entry came from (spec 17.2) -----------------------------------------
// The ranking of the four sources is in rp.hpp; `ConfObject` ranks like `Static`.
enum class RpSource : std::uint8_t { Invalid = 0, Static, AutoRp, Bootstrap, ConfObject };
std::string_view to_string(RpSource s);

// ---- discard reasons (spec 20.4) -------------------------------------------------------------
// These strings are output vocabulary: they reach the packet's record-route annotation and
// therefore any trace a validation run compares against. OPNET ships two spellings of
// "No host joined ... multicast group"; we normalise to one (deviation 26.4k).
enum class DiscardReason : std::uint8_t {
    None = 0,
    InterfaceNoPimSm,
    IncomingInterfaceNoPimSm,
    NoRendezvousPoint,
    NoRouteToRendezvousPoint,
    SelfTerminatingDemand,
    NotTheDr,
    NoMulticastRoute,
    NoHostJoinedGroup,
    OutgoingInterfaceNoMulticast,
    MulticastOnBroadcastMedia,
};
std::string_view to_string(DiscardReason r);

// ---- helpers ---------------------------------------------------------------------------------
// The IGMP querier election and the PIM-SM DR election both compare interface addresses with one
// macro, `(int)(a - b)`: the signed reading of the 32-bit DIFFERENCE (spec 11.2, 16.3). That is a
// circular relation, not an ordering of the two values, and it is not the same as either a signed
// or an unsigned comparison of them:
//
//   100.0.0.1 vs 200.0.0.1  ->  0x64000001 - 0xC8000001 = 0x9C000000, read signed: NEGATIVE,
//                               so 100.0.0.1 is the lower, where comparing the values as signed
//                               int32 makes it the higher;
//   16.0.0.0  vs 144.0.0.1  ->  0x10000000 - 0x90000001 = 0x7FFFFFFF, POSITIVE, so 16.0.0.0 is
//                               the higher, where comparing the values as unsigned makes it the
//                               lower.
//
// Addresses that far apart on one segment need manual addressing, but the relation is reproduced
// exactly so that such a scenario is still bit-identical. Returns < 0, 0 or > 0 like a C
// comparator; the sign is all a caller may read.
constexpr std::int32_t compare_fast(netaddr::Ipv4Address a, netaddr::Ipv4Address b) {
    return static_cast<std::int32_t>(a.value() - b.value());
}

// A NUMERIC "higher address wins", for the comparisons the reference makes with its library
// functions `ip_address_ptr_compare` (the RP tie-breaks, spec 17.4) and `ip_address_compare` (the
// candidate-BSR election, 17.3) rather than with the macro above. Those are separate relations,
// and nothing about them says they are the difference comparison.
constexpr bool address_greater(netaddr::Ipv4Address a, netaddr::Ipv4Address b) { return a.value() > b.value(); }

// A holdtime that means "never expire".
constexpr bool is_infinite(double holdtime) { return holdtime == kInfiniteHoldtime; }

}  // namespace netlab::multicast
