#pragma once
// EIGRP vocabulary: the constants, enumerations and sentinels of sim/docs/spec-eigrp.md section 2.
// Every name is the one the reference model exposes, because our implementation has to expose the
// same names; the values are facts about the protocol interface, not copied text.
#include <cstdint>
#include <string_view>

namespace netlab::eigrp {

// ---- self-interrupt codes and architectural sentinels (spec 2, 1.2) --------------------------
inline constexpr int kStart = -98;             // EIGRPC_START: start of all activity of one AS
inline constexpr int kShutdown = -99;          // EIGRPC_SHUTDOWN: the simulation-efficiency stop
inline constexpr double kStartTimeJitter = 1.0e-5;   // EIGRPC_START_TIME_JITTER, seconds
inline constexpr double kPassiveIface = -1.0;        // EIGRP_PASSIVE_IFACE, stored in hello_period
inline constexpr int kConnectionClass1 = 1;          // CONNECTION_CLASS_1 on the request ICI
inline constexpr int kInvalidIntfIndex = -1;         // EIGRPC_INVALID_INTF_INDEX ("exclude none")
inline constexpr int kInvalidAs = -1;                // EIGRP_INVALID_AS
inline constexpr int kAsIdSameAsProcessId = -1;      // EIGRPC_AS_ID_SAME_AS_PROCESS_ID
inline constexpr int kIndexInvalid = -2;             // EIGRPC_INDEX_INVALID

// ---- metric constants (spec 2, 7) -----------------------------------------------------------
inline constexpr double kInfiniteMetric = 4294967295.0;  // EIGRPC_INFINITE_METRIC, 0xFFFFFFFF
inline constexpr double kMetricCoefficient = 256.0;      // EIGRPC_METRIC_COEFFICIENT
// IGRP's own infinity, which is NOT EIGRP's: IGRPC_METRIC_INFINITY = 0x7FFFFFFF (spec 7.7).
inline constexpr double kIgrpInfiniteMetric = 2147483647.0;
inline constexpr double kBwNormalizationKbps = 1.0e7;    // EIGRPC_BW_NORMALIZATION_FACTOR_KBPS
inline constexpr double kLoopbackIfaceDelay = 500.0;     // EIGRPC_LOOPBACK_IFACE_DELAY, 10 us units
inline constexpr double kLoopbackIfaceBandwidth = 8.0e6; // EIGRPC_LOOPBACK_IFACE_BANDWIDTH
inline constexpr bool kConnectedNetworkMetricUpdate = false;  // compile-time switch, off (19.26)
inline constexpr double kMaxDelay = 16700000.0;          // EIGRPC_MAX_DELAY, 167 s in 10 us units
inline constexpr double kMaxLoad = 255.0;                // EIGRPC_MAX_LOAD
inline constexpr double kMaxReliability = 255.0;         // EIGRPC_MAX_RELIABILITY
inline constexpr double kMaxMtu = 8192.0;                // EIGRPC_MAX_MTU
// `load == 256` is the model's infinity marker inside a route TLV (spec 7.1).
inline constexpr double kLoadInfinite = 256.0;
// The routing core's route-table-side metric sentinels (spec-ip-routing-core 14.4), which
// EIGRP's redistribution reads: "the metric is not configured" and "take it off the interface".
inline constexpr double kInvalidMetric = -7.0;            // IpC_Invalid_Metric
inline constexpr double kUseInterfaceInfoMetric = -5.0;   // IpC_Use_Interface_Info_Metric
// The redistribution API fills all five components with 256 for a static route, which the model
// reads as "the metric is simply 256" (spec 12.4).
inline constexpr double kStaticRedistMetric = 256.0;

// ---- message sizes, in bits (spec 2, 14) ----------------------------------------------------
inline constexpr std::uint64_t kPacketHeaderSize = 160;        // EIGRPC_PACKET_HEADER_SIZE
inline constexpr std::uint64_t kParametersTlvSize = 96;        // EIGRPC_PARAMETERS_TLV_SIZE
inline constexpr std::uint64_t kInternalRouteTlvSize = 224;    // EIGRPC_INTERNAL_ROUTE_TLV_SIZE
inline constexpr std::uint64_t kMaxIpHeaderSize = 32;          // EIGRPC_MAX_IP_HEADER_SIZE, bytes
// The real external-route TLV of RFC 7868, available only in `rfc_external_tlv` mode (19.16).
inline constexpr std::uint64_t kExternalRouteTlvSize = 352;
// The Stub TLV of RFC 7868, used by the optional stub mode. The Sequence TLV's size is part of
// the format inventory of spec 14.2 and nothing emits one: the reliable-transport mode carries its
// numbers in the 120-bit header field, and the conditional-receive address list the real Sequence
// TLV exists for presupposes a multicast Update this model never sends (19.22).
inline constexpr std::uint64_t kSequenceTlvSize = 64;
inline constexpr std::uint64_t kStubTlvSize = 48;

// ---- TLV types (spec 2, 14.2) ---------------------------------------------------------------
inline constexpr std::int32_t kTypeParameters = 0x0001;
inline constexpr std::int32_t kTypeSequence = 0x0003;
inline constexpr std::int32_t kTypeSwVersion = 0x0004;
inline constexpr std::int32_t kTypeStub = 0x0005;
inline constexpr std::int32_t kTypeIpInternalRoute = 0x0102;
inline constexpr std::int32_t kTypeIpExternalRoute = 0x0103;

// ---- opcodes (spec 2) -----------------------------------------------------------------------
enum class Opcode : std::int32_t {
    Invalid = -1,  // EIGRPC_OPCODE_INVALID, never on the wire
    Update = 1,
    Query = 3,
    Reply = 4,
    Hello = 5,
    IpxSap = 6,  // defined, never produced or consumed (spec 22.1)
};
std::string_view to_string(Opcode o);
// The article-and-name wording the "message from an unknown neighbour" log uses (spec 18.2).
std::string_view opcode_article_name(Opcode o);

// ---- streams (spec 2) -----------------------------------------------------------------------
inline constexpr int kInStrm = 0;   // EIGRPC_INSTRM
inline constexpr int kOutStrm = 0;  // EIGRPC_OUTSTRM

// ---- administrative distances (spec 10.3) ---------------------------------------------------
inline constexpr std::uint32_t kDefaultAdminInternal = 90;
inline constexpr std::uint32_t kDefaultAdminExternal = 170;
inline constexpr std::uint32_t kSummaryAdminWeight = 5;  // EIGRPC_SUMMARY_ADMIN_WEIGHT

// ---- the all-EIGRP-routers group and the IP protocol number ----------------------------------
inline constexpr std::uint32_t kAllEigrpRoutersValue = 0xE000000Au;  // 224.0.0.10
inline constexpr std::int32_t kIpProtocolNumber = 88;
inline constexpr std::string_view kRegistryProtocol = "eigrp";

// ---- enumerations (spec 2) -------------------------------------------------------------------
enum class SimEffMode : std::uint8_t { Disabled = 0, Enabled = 1 };
enum class TrafficShare : std::uint8_t { Minimum = 0, Balanced = 1 };
enum class MetricOffsetDir : std::uint8_t { In = 0, Out = 1 };

// EigrpT_Summary: the four roles a destination can have.
enum class SummaryRole : std::uint8_t { None = 0, ManualAddr = 1, AutoAddr = 2, SummarizedAddr = 3 };
// eigrp_dest_is_explicit: Summary_None or Summarized_Addr (spec 2).
constexpr bool dest_is_explicit(SummaryRole r) {
    return r == SummaryRole::None || r == SummaryRole::SummarizedAddr;
}
constexpr bool dest_is_manual_summary(SummaryRole r) { return r == SummaryRole::ManualAddr; }
constexpr bool dest_is_auto_summary(SummaryRole r) { return r == SummaryRole::AutoAddr; }
constexpr bool dest_is_summary(SummaryRole r) {
    return dest_is_manual_summary(r) || dest_is_auto_summary(r);
}
// The sort rank of spec 5.3.1: auto summary first, then manual, then explicit.
constexpr int summary_rank(SummaryRole r) {
    return dest_is_auto_summary(r) ? 0 : (dest_is_manual_summary(r) ? 1 : 2);
}

// EigrpT_Dest_Type: what a topology-table search is looking for.
enum class DestType : std::uint8_t { Explicit = 0, Summary = 1, Any = 2 };

// EigrpT_Ext_Protocol_ID (spec 2); 10 is skipped, matching the reference enumeration.
enum class ExtProtocolId : std::int32_t {
    Undef = -1,
    Igrp = 1,
    Eigrp = 2,
    StaticRoute = 3,
    Rip = 4,
    Hello = 5,
    Ospf = 6,
    IsIs = 7,
    Egp = 8,
    Bgp = 9,
    ConnLink = 11,
};
std::string_view to_string(ExtProtocolId p);

// EigrpT_Event_Type: how the root tells a child what happened (spec 1.1).
enum class EventType : std::uint8_t {
    MsgRcvd = 0,
    NodeFail = 1,
    NodeRec = 2,
    LinkFail = 3,
    LinkRec = 4,
    Redistr = 5,  // declared, never set by the root (spec 1.1)
};
std::string_view to_string(EventType e);

// Destination state: 'P' passive, 'A' active (spec 5.2).
enum class DestStatus : char { Passive = 'P', Active = 'A' };

// EigrpT_Attr: which attribute a configuration log entry is about (spec 16.2, 19.30).
enum class AttrKind : std::uint8_t { HelloInt = 0, HoldTime = 1, SplitHor = 2 };
std::string_view to_string(AttrKind a);

// ---- the stub modes of RFC 7868 5.6, configurable and inert by default (19.25) ---------------
namespace stub_flag {
inline constexpr std::uint32_t connected = 1u << 0;
inline constexpr std::uint32_t static_ = 1u << 1;
inline constexpr std::uint32_t summary = 1u << 2;
inline constexpr std::uint32_t redistributed = 1u << 3;
inline constexpr std::uint32_t receive_only = 1u << 4;
inline constexpr std::uint32_t leak_map = 1u << 5;
}  // namespace stub_flag

// ---- defaults that the attribute tree carries (spec 16) --------------------------------------
inline constexpr double kDefaultHelloInterval = 5.0;      // seconds
inline constexpr double kDefaultHoldTimeFactor = 3.0;     // "3 Hello Times"
inline constexpr double kHoldTimeThreeHelloTimes = -1.0;  // the symbol's value
inline constexpr double kDefaultHoldTime = 15.0;
inline constexpr double kDefaultStartTime = 5.0;          // "constant (5)" secs
inline constexpr int kDefaultProcessId = 1;
inline constexpr int kDefaultVariance = 1;
inline constexpr double kDefaultStopTime = 365.0;         // `EIGRP Stop Time`
inline constexpr double kStopTimeMinMargin = 125.0;       // forced to start + 125 s
inline constexpr int kDefaultConfLogLimit = 64;
inline constexpr int kDefaultProtocolLogLimit = 128;
inline constexpr int kDefaultResultsLogLimit = 128;
inline constexpr int kDefaultLowLevelLogLimit = 32;

// ---- ODB trace labels (spec 18.3) ------------------------------------------------------------
namespace trace {
inline constexpr std::string_view all = "eigrp_all";
inline constexpr std::string_view base = "eigrp";
inline constexpr std::string_view hello = "eigrp_hello";
inline constexpr std::string_view failure_recovery = "eigrp_failure_recovery";
inline constexpr std::string_view msg = "eigrp_msg";
inline constexpr std::string_view offsets = "eigrp_offsets";
inline constexpr std::string_view acl = "eigrp_acl";
inline constexpr std::string_view ot = "eigrp_ot";
inline constexpr std::string_view debug = "eigrp_debug";
inline constexpr std::string_view per_prefix_distance = "per_prefix_distance";
inline constexpr std::string_view ip_redist = "ip_redist";
}  // namespace trace

}  // namespace netlab::eigrp
