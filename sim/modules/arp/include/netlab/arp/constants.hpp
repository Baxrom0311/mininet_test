#pragma once
// Constants and enumerations of the ARP model, with the values the real `ip_arp_v4` process
// model and the IP headers of OPNET Modeler 14.5 use. Numbers only (behaviour is described in
// sim/docs/spec-ethernet-arp.md section 13); no OPNET code or text is reproduced.
#include <cstdint>

namespace netlab::arp {

// ---- protocol numbers ------------------------------------------------------------------------
inline constexpr std::int32_t kNetProtIp = 0x0800;
inline constexpr std::int32_t kNetProtArp = 0x0806;
inline constexpr std::int32_t kNetProtIpv6 = 0x86DD;

// ---- ARP opcodes (RFC 826) -------------------------------------------------------------------
inline constexpr std::int64_t kOpRequest = 1;
inline constexpr std::int64_t kOpReply = 2;

// ---- hardware type / address lengths ---------------------------------------------------------
// The model hard-codes hardware type 1 (Ethernet) on every request and reply it builds; the
// length fields keep the packet format's defaults 6 and 4.
inline constexpr std::int64_t kHardwareEthernet = 1;
inline constexpr std::int64_t kHardwareLength = 6;
inline constexpr std::int64_t kProtocolLength = 4;

// ---- physical (MAC) address sentinels --------------------------------------------------------
// MAC addresses travel as signed integers, so the sentinels cannot collide with an assigned
// address. -1 is the broadcast destination.
inline constexpr std::int64_t kMacBroadcast = -1;
// The "no physical address" value a fresh cache entry carries. It is the same number as the
// "do not change the physical address" sentinel of the entry-update procedure, which is why no
// code path can ever reset a learnt address back to unset.
inline constexpr std::int64_t kMacInvalid = -2;

// ---- sub-interface indices -------------------------------------------------------------------
inline constexpr std::int32_t kSubintfPhysIntf = -1;   // the physical interface itself
inline constexpr std::int32_t kSubintfUndefined = -2;  // "no sub-interface index known"
inline constexpr std::int32_t kVlanNullVid = 0;        // "untagged" in an ICI
// An untagged frame arriving on an interface that has VLAN sub-interfaces is treated as VLAN 1.
inline constexpr std::int32_t kUntaggedVid = 1;

// ---- IPv4 address sentinels ------------------------------------------------------------------
// 254.254.254.254: the "invalid address" a fresh cache entry carries (0.0.0.0 is reserved).
inline constexpr std::uint32_t kIpAddrInvalid = 0xFEFEFEFEu;
// 0.0.0.0 doubles as the "do not change the IP address" sentinel of the entry-update procedure.
inline constexpr std::uint32_t kIpAddrDefault = 0u;

// ---- interface lower-layer type --------------------------------------------------------------
// "LAN", written into the interface record when simulation efficiency is off.
inline constexpr std::int32_t kLowerLayerLan = 1;

// ---- ICI defaults ----------------------------------------------------------------------------
inline constexpr std::int32_t kMinorPortNone = -1;
inline constexpr std::int32_t kTunnelIndexNone = -50;

// ---- cache entry states ----------------------------------------------------------------------
// Permanent exists in the vocabulary but the model never assigns it: no attribute and no code
// path creates a permanent entry. It is kept because every ageing and replacement rule tests
// for it, and because a later static-entry feature is exactly this state.
enum class EntryState : std::int32_t { Free = 10, Pending = 11, Resolved = 12, Permanent = 13 };

// ---- attribute defaults (`ARP Parameters`, one row) ------------------------------------------
inline constexpr std::int32_t kDefaultCacheSize = 10;
inline constexpr std::int32_t kDefaultRequestRetryLimit = 4;
inline constexpr double kDefaultResponseWaitTime = 5.0;
inline constexpr double kDefaultAgeTimeout = 600.0;
inline constexpr double kDefaultTimerGranularity = 5.0;
inline constexpr std::int32_t kDefaultMaximumQueueSize = 10;

// ---- names -----------------------------------------------------------------------------------
inline constexpr const char* kModelName = "ip_arp_v4";
inline constexpr const char* kAttrCompound = "ARP Parameters";
inline constexpr const char* kSimAttrSimEfficiency = "ARP Sim Efficiency";
// Our addition: the sim attribute that carries the network-wide lower-layer address table
// (OPNET reaches its table through a global function; we hold one per network). The value is an
// opaque handle and never influences a result.
inline constexpr const char* kSimAttrAddressTable = "ARP Lower Layer Address Table";
// The hand-off of a pointer through an integer attribute is tagged, so that a publisher of
// something else under the same key is diagnosed instead of dereferenced: the sim attribute
// below and the registry attribute `module data kind` must carry the matching type string
// before the handle beside them is cast. See sim/docs/spec-ethernet-arp.md section 13.9.
inline constexpr const char* kSimAttrAddressTableKind = "ARP Lower Layer Address Table Type";
inline constexpr const char* kAddressTableKind = "netlab::arp::AddressTable/1";
inline constexpr const char* kRegAttrModuleData = "module data";
inline constexpr const char* kRegAttrModuleDataKind = "module data kind";
inline constexpr const char* kIpInterfaceTableKind = "netlab::arp::IpInterfaceTable/1";
inline constexpr const char* kTraceData = "arp";
inline constexpr const char* kTraceTimer = "arp_timer";

}  // namespace netlab::arp
