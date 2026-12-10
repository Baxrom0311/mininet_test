#pragma once
// Constants, enumerations and architectural values of the OSPFv2 model (spec-ospf.md section 2).
//
// The names are the reference model's names, because our implementation has to expose the same
// interface; everything else here is our own. Nothing is copied from the reference sources.
#include <cstdint>
#include <string_view>

#include "netlab/netaddr/ipv4.hpp"

namespace netlab::ospf {

// ---- architectural constants (spec 2.1) ------------------------------------------------------
inline constexpr int kLsRefreshTime = 1800;    // OSPFC_LS_REFRESH_TIME, s -- defined, never used
inline constexpr double kMinLsArrival = 1.0;   // OSPFC_MIN_LS_ARRIVAL, s
inline constexpr double kMinLsInterval = 5.0;  // OSPFC_MIN_LS_INTERVAL, s
inline constexpr int kMaxAge = 3600;           // OSPFC_MAX_AGE, s
inline constexpr int kMaxAgeDiff = 900;        // OSPFC_MAX_AGE_DIFF, s
inline constexpr int kLsInfinity = -1;         // OSPFC_LS_INFINITY (the model's sign, not 0xFFFFFF)
inline constexpr int kMaxLinkMetric = 65535;   // OSPFC_MAX_LINK_METRIC
inline constexpr int kCostAutoCalculate = -1;  // OSPFC_COST_AUTO_CALCULATE
inline constexpr int kInterAreaId = -1;        // OSPFC_INTER_AREA_ID (routing-table key only)
inline constexpr int kSpfCalcCode = 60;        // OSPFC_SPF_CALC_CODE
inline constexpr int kStartCode = 150;         // OSPFC_START
inline constexpr std::size_t kMaxAreaStat = 16;  // OspfI_Max_Area_Stat
inline constexpr std::size_t kHelloNumStaticFields = 3;  // OSPFC_HELLO_NUM_STATIC_FIELDS
inline constexpr int kConnectionClass = 1;     // OSPFC_CONNECTION_CLASS
inline constexpr std::size_t kIntfNumStates = 7;
inline constexpr std::size_t kIntfNumEvents = 7;
inline constexpr std::size_t kNbrNumStates = 8;
inline constexpr std::size_t kNbrNumEvents = 13;
// Interrupt codes of the deferred ("lazy") LSA origination.
inline constexpr int kIntfLsaOriginateCode = 1;  // OSPFC_INTF_LSA_ORIGINATE_CODE
inline constexpr int kNbrLsaOriginateCode = 2;   // OSPFC_NBR_LSA_ORIGINATE_CODE
// `OSPF Sim Efficiency` / `OSPF Stop Time` fall-backs the model uses when the attribute is
// absent (spec 12.1): efficiency ON with a 260 s stop time.
inline constexpr bool kSimEffDefault = true;
inline constexpr double kStopTimeDefault = 260.0;
// `Routing Activity Idle Timer`: how long the shared routing-convergence package waits without
// an activity event before declaring a convergence cycle closed. The package's own fall-back
// when the simulation attribute is absent is 5 s (spec 14.5).
inline constexpr double kRoutingActivityIdleTimerDefault = 5.0;
// Default route origination (spec 10.7).
inline constexpr int kDefaultRouteDoNotOriginate = 0;
inline constexpr int kDefaultRouteOriginate = 1;
inline constexpr int kDefaultRouteOriginateAlways = 2;
// SPF calculation styles (spec 9.6); `spf_calc_delay == -1` means periodic.
inline constexpr int kSpfCalcPeriodic = 0;
inline constexpr int kSpfCalcLsaDriven = 1;
// Our stand-in for OPC_INT_INFINITY in the routing table (spec 9.8).
inline constexpr int kIntInfinity = 2147483647;
// The one input stream from IP (spec 1.3).
inline constexpr int kOspfInStrm = 0;
// The significant-change factor the MPLS/TE registration uses (spec 6.10).
inline constexpr double kSignificantChangeFactor = 10.0;
// The SPF hold-time comparison slack (spec 9.6); deliberate, and observable at boundaries.
inline constexpr double kSpfHoldSlack = 0.001;

// The two link-local multicast groups, created at init (spec 1.2).
inline netaddr::Ipv4Address all_spf_routers() { return netaddr::Ipv4Address{0xE0000005u}; }  // 224.0.0.5
inline netaddr::Ipv4Address all_dr_routers() { return netaddr::Ipv4Address{0xE0000006u}; }   // 224.0.0.6
inline netaddr::Ipv4Address area_id_backbone() { return netaddr::Ipv4Address{0u}; }          // 0.0.0.0

// ---- message types (spec 2.2) -----------------------------------------------------------------
enum class MsgType : std::uint8_t { Hello = 1, DbaseDesc = 2, LsRequest = 3, LsUpdate = 4, LsAck = 5 };
std::string_view to_string(MsgType t);

// ---- flag bitmasks (spec 2.3) -----------------------------------------------------------------
namespace dd_flag {
inline constexpr int kMaster = 1 << 0;  // OSPFC_MSG_DBASE_DESC_MASTER_SET
inline constexpr int kMore = 1 << 1;    // OSPFC_MSG_DBASE_DESC_MORE_SET
inline constexpr int kInit = 1 << 2;    // OSPFC_MSG_DBASE_DESC_INIT_SET
}  // namespace dd_flag

namespace router_lsa_flag {
inline constexpr int kAbr = 1 << 0;              // B bit
inline constexpr int kAsbr = 1 << 1;             // E bit
inline constexpr int kVirtualEndpoint = 1 << 2;  // V bit
}  // namespace router_lsa_flag

namespace msg_option {
inline constexpr int kTos = 1 << 0;   // OSPFC_MSG_TOS_SET (T bit)
inline constexpr int kExt = 1 << 1;   // OSPFC_MSG_EXT_SET (E bit)
inline constexpr int kLls = 1 << 9;   // MANET only, but policed on the v2 receive path
inline constexpr int kDiff = 1 << 10; // MANET only
}  // namespace msg_option

// ---- component sizes in bits (spec 2.4) -------------------------------------------------------
inline constexpr std::uint64_t kLsaHeaderBits = 160;        // OSPFC_MSG_LSAH_SIZE
inline constexpr std::uint64_t kRouterLinkBits = 96;        // OSPFC_MSG_ROUTER_LINKS_SIZE
inline constexpr std::uint64_t kNetworkRouterBits = 32;     // OSPFC_MSG_NETWORK_LINKS_SIZE
inline constexpr std::uint64_t kLsRequestEntryBits = 96;    // hard-coded in the Loading executive

// ---- enumerations (spec 2.5) ------------------------------------------------------------------
enum class InterfaceType : std::uint8_t {
    PtToPt = 0,
    Broadcast = 1,
    NonBroadcast = 2,
    PtToMultiPt = 3,
    Manet = 4,
    VirtualLink = 5,
};
std::string_view to_string(InterfaceType t);

// Ordered: the model compares interface states with < and >=.
enum class InterfaceState : std::uint8_t {
    Down = 0,
    Loopback = 1,
    Waiting = 2,
    PtToPt = 3,
    DrOther = 4,
    Backup = 5,
    Dr = 6,
};
std::string_view to_string(InterfaceState s);

enum class InterfaceEvent : std::uint8_t {
    IntfUp = 0,
    Wait = 1,
    BkupSeen = 2,
    NbrChange = 3,
    LoopInd = 4,
    UnloopInd = 5,
    IntfDown = 6,
};
std::string_view to_string(InterfaceEvent e);

// Ordered: the model compares neighbour states with < and >=.
enum class NeighborState : std::uint8_t {
    Down = 0,
    Attempt = 1,
    Init = 2,
    TwoWay = 3,
    ExStart = 4,
    Exchange = 5,
    Loading = 6,
    Full = 7,
};
std::string_view to_string(NeighborState s);

enum class NeighborEvent : std::uint8_t {
    HelloRcvd = 0,
    Start = 1,
    TwoWayRcvd = 2,
    NegDone = 3,
    ExchgDone = 4,
    BadLsReq = 5,
    LoadDone = 6,
    AdjOk = 7,
    SeqNumMismatch = 8,
    OneWayRcvd = 9,
    KillNbr = 10,
    InactiveTimer = 11,
    LlDown = 12,
};
std::string_view to_string(NeighborEvent e);

// The reference model has exactly three area types; NSSA has no enumerant (spec 10.2, 10.3).
enum class AreaType : std::uint8_t { Normal = 0, Stub = 1, TotallyStub = 2 };
std::string_view to_string(AreaType t);

enum class LsaType : std::uint8_t {
    RouterLinks = 1,
    NetworkLinks = 2,
    NetworkSummaryLinks = 3,
    AsbrSummaryLinks = 4,
    AsExternalLinks = 5,
};
std::string_view to_string(LsaType t);
bool lsa_type_valid_v2(int t);

enum class RouterLinkType : std::uint8_t { PointToPoint = 1, TransitNet = 2, StubNet = 3, VirtualLink = 4 };
std::string_view to_string(RouterLinkType t);

// E1 / E2 metric types of an AS-external LSA.
enum class ExternalMetricType : std::uint8_t { Type1 = 1, Type2 = 2 };
std::string_view to_string(ExternalMetricType t);

enum class DrStatus : std::uint8_t { Dr = 0, Backup = 1, Other = 2 };

// Routing-table vocabulary (spec 9.2).
enum class RouteDestType : std::uint8_t { Invalid = 0, Network = 1, Abr = 2, Asbr = 3 };
std::string_view to_string(RouteDestType t);

enum class PathType : std::uint8_t { IntraArea = 0, InterArea = 1, Type1External = 2, Type2External = 3 };
std::string_view to_string(PathType t);

// Dijkstra vertex kinds (spec 9.3).
enum class NodeType : std::uint8_t { Router = 1, TransitNet = 2, StubNet = 3, All = 4 };
std::string_view to_string(NodeType t);

// How an event reached a child process (spec 1.1).
enum class InvokeKind : std::uint8_t { Direct, Parent };

}  // namespace netlab::ospf
